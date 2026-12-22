// Ripper - a sample player for the MPC, by embymatthews
//
// Signal flow:
//   WAV file -> up to 8 voices (pitch from the pad/key, start/end region, short fades) -> volume -> stereo out
//   YouTube audio from the Ripper Link browser extension (YouTubeLink.h) -> volume -> stereo out, or grabbed to a WAV
//
// Samples are WAV files in a folder named "Ripper Samples" at the top of the drive that holds "VST2 Plugins".
// They live outside the plugin folder, so updating the plugin never touches them.
//
// Files are never read on the audio thread: a worker thread loads the chosen WAV and hands it over through
// the atomic `pending_`; the audio thread fades the old sample out, swaps, and returns the old one through
// `retired_` for the worker to free.

#include "mpc_plugin.h"
#include "YouTubeLink.h"
#include "dsp/voice.h"
#include "dsp/wav.h"

#include <dirent.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>

namespace {

// Order is permanent once projects exist: append only.
enum ParamIndex
{
    kVolume = 0,   // dB (parameter 0 is nudged by the MPC on load, so it must be harmless)
    kSample,       // position in the alphabetical file list
    kStart,        // % of the sample
    kStartFine,    // ms added to Start
    kEnd,          // % of the sample
    kEndFine,      // ms added to End
    kTranspose,    // semitones
    kLink,         // listen for the browser extension
    kStatus,       // read-only text: pairing code or connection state
    kNow,          // read-only text: title of the open video
    kVideo,        // which video in the browser's list
    kOpen,         // opens it; springs back to Off
    kPlay,
    kPosition,     // % of the video
    kGrab,         // records while On
    kMode,         // Keys: chromatic. Slice: each pad plays one part of the region between Start and End
    kSlices,       // 4 / 8 / 16
    kFirstPad,     // the note that plays slice 1
    kLearn,        // On: the next pad hit becomes slice 1
    kPad,          // tap a slice on the screen: 1..16, springs back to 0
    kPrev, kNext,          // step through the samples; spring back
    kListUp, kListDown,    // scroll the video list; spring back
    kRow,                  // tap a video: 1..6, springs back to 0
    kTitle,                // read-only text: the 6 visible video titles
    kWave = kTitle + 6,    // read-only picture: 64 waveform bars (see drawWave)
    kClear = kWave + 64,   // 0 closed, 1 asking, 2 unload the sample, 3 delete its file
    kNumParams
};

constexpr int    kNumVoices = 8;
constexpr int    kMaxFiles = 128;
constexpr int    kRootNote = 60;            // this note plays the sample at its original pitch
constexpr size_t kNameChars = 48;           // longest text the screen has room for
constexpr int    kRows = 6;                 // visible videos
constexpr int    kBars = 64, kBarLevels = 24;   // bar value = level + kBarLevels * (0 slice A, 1 slice B, 2 outside)
// shortcut: only the first 24 MB of a file is loaded (about 2 min of 16-bit stereo at 44.1 kHz), to protect
// the MPC's memory; stream from disk when longer samples matter.
constexpr size_t kMaxFileBytes = 24u * 1024u * 1024u;

constexpr int kKeyNothing = -1, kKeyTone = -2, kKeyNotLoaded = -3;   // otherwise a file index

struct Sample
{
    dsp::WavData wav;
};

struct Voice
{
    double pos = 0.0;       // in sample frames
    double end = 0.0;
    float  baseInc = 1.0f;  // frames per output frame, before pitch bend
    float  gain = 0.0f;     // velocity
    float  env = 0.0f;
    bool   active = false;
    bool   releasing = false;
    bool   oneShot = false; // a slice: plays to its end whatever the pad does
};

bool isWavName(const std::string& n)
{
    if (n.size() < 5 || n[0] == '.') return false;   // also skips macOS "._" files
    std::string ext = n.substr(n.size() - 4);
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return ext == ".wav";
}

// 4-point Hermite interpolation; reads outside the sample are silence.
float readAt(const std::vector<float>& d, double pos)
{
    const int32_t n = (int32_t)d.size(), i = (int32_t)pos;
    const float f = (float)(pos - i);
    auto at = [&](int32_t k) { return k >= 0 && k < n ? d[(size_t)k] : 0.0f; };
    const float a = at(i - 1), b = at(i), c = at(i + 1), e = at(i + 2);
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * e, c3 = 0.5f * (e - a) + 1.5f * (b - c);
    return ((c3 * f + c2) * f + c1) * f + b;
}

} // namespace

class Ripper : public mpc::Plugin
{
public:
    Ripper() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("volume",    "Volume",     -40.0f, 6.0f, -6.0f, "dB", 1));
        addParam(mpc::intParam  ("sample",    "Sample",     1, kMaxFiles, 1));
        addParam(mpc::floatParam("start",     "Start",      0.0f, 100.0f, 0.0f, "s", 2));
        addParam(mpc::floatParam("startfine", "Start Fine", -1000.0f, 1000.0f, 0.0f, "ms", 0));
        addParam(mpc::floatParam("end",       "End",        0.0f, 100.0f, 100.0f, "s", 2));
        addParam(mpc::floatParam("endfine",   "End Fine",   -1000.0f, 1000.0f, 0.0f, "ms", 0));
        addParam(mpc::intParam  ("transpose", "Transpose",  -24, 24, 0, "st"));

        auto live = [this](mpc::Param p) { p.automatable = false; addParam(p); };   // the browser moves these, not the song
        live(mpc::boolParam ("link",     "YouTube",  false));
        live(mpc::intParam  ("status",   "Status",   0, 1, 0));
        live(mpc::intParam  ("now",      "Now",      0, 1, 0));
        live(mpc::intParam  ("video",    "Video",    1, YouTubeLink::kMaxTitles, 1));
        live(mpc::boolParam ("open",     "Open",     false));
        live(mpc::boolParam ("play",     "Play",     false));
        live(mpc::floatParam("position", "Position", 0.0f, 100.0f, 0.0f, "", 1));
        live(mpc::boolParam ("grab",     "Grab",     false));
        addParam(mpc::choiceParam("mode",   "Mode",   {"Keys", "Slice"}, 0));
        addParam(mpc::choiceParam("slices", "Slices", {"4", "8", "16"}, 2));
        live(mpc::intParam ("firstpad", "First Pad", 0, 127, 36));
        live(mpc::boolParam("learn",    "Learn",     false));
        live(mpc::intParam ("pad",      "Pad",       0, 16, 0));
        live(mpc::boolParam("prev",     "Previous",  false));
        live(mpc::boolParam("next",     "Next",      false));
        live(mpc::boolParam("listup",   "List Up",   false));
        live(mpc::boolParam("listdown", "List Down", false));
        live(mpc::intParam ("row",      "Row",       0, kRows, 0));
        auto many = [&](const char* id, const char* name, int count, int max) {
            for (int i = 1; i <= count; ++i)
                live(mpc::intParam((id + std::to_string(i)).c_str(), (name + std::to_string(i)).c_str(), 0, max, 0));
        };
        many("title", "Title ", kRows, 1);
        many("wave",  "Wave ",  kBars, kBarLevels * 3 - 1);
        live(mpc::intParam ("clear",    "Clear",     0, 3, 0));

        scanFolder();
        link_.onStatus    = [this] { refresh(kStatus); refresh(kNow); listDirty_ = true; };
        link_.onRemote    = [this](bool playing, float percent) {
            remotePlay_ = playing; remotePos_ = percent;
            show(kPlay, playing ? 1.0f : 0.0f); show(kPosition, percent);
        };
        link_.onSaved     = [this](const std::string& f) { addFile(f); };
        link_.onGrabEnded = [this] { show(kGrab, 0.0f); };
        link_.start(folder_);
        worker_ = std::thread([this] {
            while (!quit_.load())
            {
                loadIfNeeded();
                pressButtons();
                if (listDirty_.exchange(false)) for (int i = 0; i < kRows; ++i) refresh(kTitle + i);
                if (waveDirty_.exchange(false)) drawWave();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    }

    ~Ripper() override
    {
        link_.stop();
        quit_ = true;
        worker_.join();
        delete pending_.load();
        delete retired_.load();
        delete current_;
    }

    void prepare(double sampleRate, int) override
    {
        sampleRate_ = (float)sampleRate;
        loadIfNeeded();   // so the first note after loading a project already has its sample
    }

    void reset() override
    {
        for (Voice& v : voices_) v = Voice();
        alloc_.reset();
        gain_ = dbToGain(get(kVolume));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const bool swapping = swapSample();
        const float targetGain = dbToGain(get(kVolume));

        const int pad = padHit_.exchange(0);   // tapped on the screen
        if (pad > 0 && pad <= sliceCount() && !swapping) startNote(getInt(kFirstPad) + pad - 1, 110);

        if (getBool(kLink)) link_.mixInto(ctx.outputs[0], ctx.outputs[1], ctx.numFrames);

        int frame = 0, m = 0;
        while (frame < ctx.numFrames)
        {
            while (m < ctx.numMidiEvents && ctx.midi[m].sampleOffset <= frame) handleMidi(ctx.midi[m++], swapping);
            const int stop = m < ctx.numMidiEvents ? mpc::clamp(ctx.midi[m].sampleOffset, frame + 1, ctx.numFrames)
                                                   : ctx.numFrames;
            render(ctx.outputs[0], ctx.outputs[1], frame, stop, targetGain);
            frame = stop;
        }
    }

    // May run on the audio thread: atomics only. Values that merely echo the browser are not commands.
    void parameterChanged(int index, float v) override
    {
        const bool on = v >= 0.5f;
        switch (index)
        {
            case kSample:   missing_ = false; break;   // the user picked something else
            case kLink:     link_.enable(on); break;
            case kOpen:     if (on) link_.open(getInt(kVideo) - 1); break;
            case kPlay:     if (on != remotePlay_) { remotePlay_ = on; link_.play(on); } break;
            case kPosition: if (std::fabs(v - remotePos_) > 0.01f) { remotePos_ = v; link_.seek(v); } break;
            case kVideo:    listDirty_ = true; break;
            case kStart: case kStartFine: case kEnd: case kEndFine: case kMode: case kSlices: waveDirty_ = true; break;
            case kPad:      if (v >= 0.5f) padHit_ = (int)std::lround(v); break;
            case kGrab:     if (grab_.exchange(on) != on) link_.grab(on); break;
            default: break;
        }
    }

    // Projects remember the file NAME, so adding files to the folder later does not change the sound.
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        const std::string name = missing_ ? missingName_ : fileName(getInt(kSample) - 1);
        out.insert(out.end(), name.begin(), name.end());
    }

    void loadExtraState(const uint8_t* data, size_t size) override
    {
        const std::string name(reinterpret_cast<const char*>(data), size);
        set(kGrab, 0.0f);   // never start recording because a project was loaded
        set(kClear, 0.0f);
        const int i = indexOf(name);
        if (i >= 0) set(kSample, (float)(i + 1));
        else { missingName_ = name; missing_ = true; }
        loadIfNeeded();   // not the audio thread: have the project's sample ready before the first note
    }

    bool formatValue(int index, float v, std::string& out) override
    {
        if (index == kSample)
        {
            const int i = (int)std::lround(v) - 1;
            const std::string f = fileName(i);
            if (missing_)              out = "File missing";
            else if (fileCount() == 0) out = "No samples";
            else if (f.empty())        out = "No sample loaded";
            else if (i == unreadable_) out = "Can't read";
            else                       out = shorten(f.substr(0, f.size() - 4));
            return true;
        }
        if (index == kStatus)
        {
            switch (link_.status())
            {
                case YouTubeLink::Off:        out = "Off"; break;
                case YouTubeLink::Waiting:    out = "Code " + link_.code(); break;
                case YouTubeLink::Connected:  out = "Connected"; break;
                case YouTubeLink::PortBusy:   out = "Port in use"; break;
                default:                      out = "Can't save"; break;
            }
            return true;
        }
        if (index == kNow || index == kVideo)
        {
            out = shorten(link_.title(index == kNow ? 0 : (int)std::lround(v)));
            if (out.empty()) out = index == kNow ? "Nothing playing" : "-";
            return true;
        }
        if (index >= kTitle && index < kTitle + kRows)
        {
            out = shorten(link_.title(getInt(kVideo) + index - kTitle));
            return true;
        }
        if (index == kFirstPad)
        {
            static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
            const int n = (int)std::lround(v);
            out = std::string("Slice 1 = ") + names[n % 12] + std::to_string(n / 12 - 2);   // the MPC calls note 60 C3
            return true;
        }
        if (index == kPosition)
        {
            const int all = (int)link_.duration(), sec = (int)(v * 0.01f * link_.duration());
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d:%02d / %d:%02d", sec / 60, sec % 60, all / 60, all % 60);
            out = buf;
            return true;
        }
        if (index == kStart || index == kEnd)
        {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", (double)(v * 0.01f * seconds_.load()));
            out = buf;
            return true;
        }
        return false;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Ripper";
        info.vendor       = "embymatthews";
        info.uniqueId     = MPC_FOURCC('E', '3', 'm', '9');   // must match plugin.json "uid"
        info.version      = 1210;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        return info;
    }

    static float dbToGain(float dB) { return std::pow(10.0f, dB / 20.0f); }

    static std::string shorten(std::string s)
    {
        if (s.size() <= kNameChars) return s;
        size_t cut = kNameChars;
        while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) --cut;   // keep UTF-8 letters whole
        s.resize(cut);
        return s;
    }

    // Move a control on the MPC's screen to match what happened elsewhere.
    void show(int index, float v) { if (get(index) != v) { set(index, v); notifyHostParameterChanged(index); } }
    // The MPC re-reads a text when its value moves, so the read-only controls flip between 0 and 1.
    void refresh(int index) { show(index, getBool(index) ? 0.0f : 1.0f); }

    // Screen buttons (worker thread): act once, stay lit for a moment, then spring back.
    void pressButtons()
    {
        const int learned = learned_.exchange(-1);
        if (learned >= 0) { show(kFirstPad, (float)learned); show(kLearn, 0.0f); }
        const int clear = getInt(kClear);
        if (clear >= 2) { clearSample(clear == 3); show(kClear, 0.0f); }
        for (int b : {(int)kOpen, (int)kPad, (int)kPrev, (int)kNext, (int)kListUp, (int)kListDown, (int)kRow})
        {
            const int v = getInt(b);
            int& held = buttonTicks_[b - kOpen];
            if (v == 0) { held = 0; continue; }
            if (held == 0)
            {
                const int sample = getInt(kSample), top = getInt(kVideo);
                const int count = fileCount();
                if (b == kPrev && sample > 1 && count > 0) show(kSample, (float)std::min(sample - 1, count));
                if (b == kNext && sample != count && count > 0) show(kSample, sample < count ? (float)(sample + 1) : 1.0f);
                if (b == kListUp) show(kVideo, (float)std::max(1, top - kRows));
                if (b == kListDown && !link_.title(top + kRows).empty()) show(kVideo, (float)std::min(YouTubeLink::kMaxTitles, top + kRows));
                if (b == kRow && !link_.title(top + v - 1).empty()) { link_.open(top + v - 2); show(kVideo, 1.0f); }
            }
            if (++held > 6) { held = 0; show(b, 0.0f); }   // about 0.12 s
        }
    }

    void clearSample(bool deleteFile)
    {
        const int i = getInt(kSample) - 1;
        const std::string name = missing_ ? std::string() : fileName(i);
        if (deleteFile)
        {
            if (name.empty() || std::remove((folder_ + "/" + name).c_str()) != 0) return;
            std::lock_guard<std::mutex> loading(loadMutex_);
            {
                std::lock_guard<std::mutex> lock(filesMutex_);
                files_.erase(files_.begin() + i);
            }
            loadedKey_ = kKeyNotLoaded;   // the same slot now holds another file
        }
        missing_ = false;
        // Deleted: move on to the next sample (or the new last one). Unloaded: the last slot, which is empty.
        show(kSample, deleteFile ? (float)std::max(1, std::min(i + 1, fileCount())) : (float)kMaxFiles);
        for (int p : {(int)kStart, (int)kStartFine, (int)kEndFine}) show(p, 0.0f);
        show(kEnd, 100.0f);
    }

    struct Region { double start, end; };   // sample frames
    Region region(double frames, double rate) const
    {
        return {mpc::clamp(get(kStart) * 0.01 * frames + get(kStartFine) * 0.001 * rate, 0.0, frames),
                mpc::clamp(get(kEnd)   * 0.01 * frames + get(kEndFine)   * 0.001 * rate, 0.0, frames)};
    }
    int sliceCount() const { return 4 << getInt(kSlices); }

    // The waveform is 64 pictures, each following a parameter (worker thread).
    void drawWave()
    {
        std::lock_guard<std::mutex> lock(waveMutex_);
        const Region reg = region(waveFrames_, waveRate_);
        for (int i = 0; i < kBars; ++i)
        {
            const double at = (i + 0.5) / kBars * waveFrames_;
            int tint = 2;
            if (at >= reg.start && at < reg.end)
                tint = getInt(kMode) == 1 ? (int)((at - reg.start) / (reg.end - reg.start) * sliceCount()) & 1 : 0;
            show(kWave + i, (float)(std::min(kBarLevels - 1, (int)(peaks_[i] * kBarLevels)) + kBarLevels * tint));
        }
    }

    void measure(const dsp::WavData& w)
    {
        std::lock_guard<std::mutex> lock(waveMutex_);
        const size_t n = w.numFrames();
        waveFrames_ = (double)n; waveRate_ = w.sampleRate;
        float top = 1e-4f;
        for (int b = 0; b < kBars; ++b)
        {
            peaks_[b] = 0.0f;
            for (size_t i = n * (size_t)b / kBars; i < n * (size_t)(b + 1) / kBars; ++i) peaks_[b] = std::fmax(peaks_[b], std::fabs(w.channels[0][i]));
            top = std::fmax(top, peaks_[b]);
        }
        for (float& p : peaks_) p /= top;   // quiet samples still fill the picture
        waveDirty_ = true;
    }

    // ----- files (never on the audio thread) ---------------------------------------------------------------

    // shortcut: the folder is read once, when the plugin loads; add a rescan if reloading gets annoying.
    void scanFolder()
    {
        // <drive>/VST2 Plugins/<plugin folder>  ->  <drive>/Ripper Samples
        folder_ = mpc::detail::parentOf(mpc::detail::parentOf(mpc::pluginFolder())) + "/Ripper Samples";
        if (DIR* d = opendir(folder_.c_str()))
        {
            while (const dirent* e = readdir(d)) if (isWavName(e->d_name)) files_.push_back(e->d_name);
            closedir(d);
        }
        std::sort(files_.begin(), files_.end());
        if (files_.size() > (size_t)kMaxFiles) files_.resize((size_t)kMaxFiles);
    }

    int fileCount() const { std::lock_guard<std::mutex> lock(filesMutex_); return (int)files_.size(); }
    std::string fileName(int i) const
    {
        std::lock_guard<std::mutex> lock(filesMutex_);
        return i >= 0 && i < (int)files_.size() ? files_[(size_t)i] : std::string();
    }
    int indexOf(const std::string& name) const
    {
        std::lock_guard<std::mutex> lock(filesMutex_);
        const auto it = std::find(files_.begin(), files_.end(), name);
        return it == files_.end() ? -1 : (int)(it - files_.begin());
    }

    // A new grab goes at the END of the list, so the numbers of the other samples do not move; then select it.
    void addFile(const std::string& name)
    {
        int n;
        {
            std::lock_guard<std::mutex> lock(filesMutex_);
            if (files_.size() >= (size_t)kMaxFiles) return;   // saved, and listed only once there is room
            files_.push_back(name);
            n = (int)files_.size();
        }
        show(kSample, (float)n);
    }

    int wantedKey() const
    {
        if (missing_) return kKeyNothing;
        const int count = fileCount(), i = getInt(kSample) - 1;
        return count == 0 ? kKeyTone : i < count ? i : kKeyNothing;
    }

    void loadIfNeeded()
    {
        std::lock_guard<std::mutex> lock(loadMutex_);   // worker and UI thread only
        delete retired_.exchange(nullptr);
        const int key = wantedKey();
        if (key == loadedKey_) return;
        loadedKey_ = key;

        std::unique_ptr<Sample> s;
        bool ok = true;
        try   // running out of memory here must not take the MPC down
        {
            s.reset(new Sample());
            if (key == kKeyTone) makeTone(s->wav);
            else if (key >= 0) ok = readWav(folder_ + "/" + fileName(key), s->wav);
        }
        catch (const std::bad_alloc&) { ok = false; s.reset(); }
        unreadable_ = ok ? -1 : key;
        if (!s) s.reset(new (std::nothrow) Sample());
        if (!s) return;
        measure(s->wav);
        seconds_ = (float)(s->wav.numFrames() / s->wav.sampleRate);
        delete pending_.exchange(s.release());
    }

    static bool readWav(const std::string& path, dsp::WavData& out)
    {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (f == nullptr) return false;
        std::unique_ptr<std::FILE, int (*)(std::FILE*)> closer(f, &std::fclose);
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (size <= 0) return false;
        std::vector<uint8_t> bytes(std::min((size_t)size, kMaxFileBytes));
        bytes.resize(std::fread(bytes.data(), 1, bytes.size(), f));
        return dsp::parseWav(bytes, out);   // accepts a file cut short
    }

    // Heard when the sample folder is missing or empty, so "no files" is not mistaken for "broken".
    static void makeTone(dsp::WavData& w)
    {
        w.sampleRate = 44100.0;
        w.channels.assign(1, std::vector<float>(44100));
        for (size_t i = 0; i < 44100; ++i)
        {
            const float t = (float)i / 44100.0f;
            w.channels[0][i] = 0.6f * std::sin(6.2831853f * 261.63f * t) * std::exp(-5.0f * t);
        }
    }

    // ----- audio thread -------------------------------------------------------------------------------------

    // Returns true while old voices are still fading out before a swap.
    bool swapSample()
    {
        if (pending_.load() == nullptr || retired_.load() != nullptr) return false;
        bool sounding = false;
        for (Voice& v : voices_) if (v.active) { v.releasing = true; sounding = true; }
        if (sounding) return true;
        Sample* next = pending_.exchange(nullptr);
        if (next != nullptr) { retired_ = current_; current_ = next; }
        return false;
    }

    void handleMidi(const mpc::MidiEvent& e, bool swapping)
    {
        auto release = [this](int v) { if (!voices_[v].oneShot) voices_[v].releasing = true; };
        if (e.isNoteOn() && getBool(kLearn)) learned_ = e.note();
        if (e.isNoteOn()) { if (!swapping) startNote(e.note(), e.velocity()); }
        else if (e.isNoteOff()) { const int v = alloc_.noteOff(e.note()); if (v >= 0) release(v); }
        else if (e.isController() && e.controller() == 64) alloc_.setSustain(e.controllerValue() >= 64, release);
        else if (e.isPitchBend()) alloc_.setPitchBend(e.pitchBend());
        else if (e.isAllNotesOff()) { alloc_.allNotesOff(release); for (Voice& v : voices_) v.releasing = true; }
    }

    void startNote(int note, int velocity)
    {
        if (current_ == nullptr || current_->wav.numFrames() == 0) return;
        const double frames = (double)current_->wav.numFrames(), rate = current_->wav.sampleRate;
        Region reg = region(frames, rate);
        if (reg.end <= reg.start) return;
        const bool slicing = getInt(kMode) == 1;
        if (slicing)
        {
            // Notes repeat every `count`, so every pad plays something in every bank.
            const int count = sliceCount(), i = (((note - (learned_ >= 0 ? learned_.load() : getInt(kFirstPad))) % count) + count) % count;
            const double len = (reg.end - reg.start) / count;
            reg = {reg.start + i * len, reg.start + (i + 1) * len};
            for (Voice& v : voices_) v.releasing = true;   // one slice at a time, like a chopped break
        }

        // shortcut: a stolen voice restarts at once and can click; add a crossfade if 8 voices prove too few.
        Voice& v = voices_[alloc_.noteOn(note, velocity)];
        v = Voice();
        v.pos = reg.start;
        v.end = reg.end;
        v.oneShot = slicing;
        v.baseInc = (float)(rate / sampleRate_) * std::pow(2.0f, (float)((slicing ? 0 : note - kRootNote) + getInt(kTranspose)) / 12.0f);
        v.gain = (float)velocity / 127.0f;
        v.active = true;
    }

    void render(float* outL, float* outR, int from, int to, float targetGain)
    {
        for (int n = 0; n < kNumVoices; ++n)
        {
            Voice& v = voices_[n];
            if (!v.active) continue;
            const std::vector<float>& left = current_->wav.channels[0];
            const std::vector<float>& right = current_->wav.channels[current_->wav.numChannels() > 1 ? 1 : 0];
            const bool stereo = &left != &right;
            const float inc = v.baseInc * alloc_.bendRatio();
            const float attack = 1.0f / (0.001f * sampleRate_), releaseStep = 1.0f / (0.010f * sampleRate_);
            const float endFade = 1.0f / (inc * 0.002f * sampleRate_);   // last 2 ms before End
            for (int i = from; i < to; ++i)
            {
                v.env = v.releasing ? v.env - releaseStep : std::fmin(1.0f, v.env + attack);
                if (v.pos >= v.end || v.env <= 0.0f) { v.active = false; alloc_.voiceFinished(n); break; }
                const float g = v.gain * v.env * std::fmin(1.0f, (float)(v.end - v.pos) * endFade);
                const float l = readAt(left, v.pos);
                outL[i] += g * l;
                outR[i] += g * (stereo ? readAt(right, v.pos) : l);
                v.pos += inc;
            }
        }
        for (int i = from; i < to; ++i)
        {
            gain_ += 0.002f * (targetGain - gain_);   // no zipper noise when Volume moves
            outL[i] *= gain_;
            outR[i] *= gain_;
        }
    }

    std::string              folder_;                 // fixed after the constructor
    mutable std::mutex       filesMutex_;             // never taken on the audio thread, nor held while calling the host
    std::vector<std::string> files_;
    std::string              missingName_;            // UI thread only
    std::atomic<bool>        missing_{false};
    std::atomic<int>         unreadable_{-1};
    std::atomic<float>       seconds_{0.0f};

    std::mutex           loadMutex_;
    int                  loadedKey_ = kKeyNotLoaded;  // guarded by loadMutex_
    std::atomic<Sample*> pending_{nullptr}, retired_{nullptr};
    Sample*              current_ = nullptr;          // audio thread only

    mpc::dsp::VoiceAllocator<kNumVoices> alloc_;
    Voice voices_[kNumVoices];
    float sampleRate_ = 44100.0f;
    float gain_ = 0.5f;

    std::atomic<bool>  listDirty_{false}, waveDirty_{false};
    std::atomic<int>   padHit_{0}, learned_{-1};
    int                buttonTicks_[kRow - kOpen + 1] = {};   // worker thread only
    std::mutex         waveMutex_;                            // peaks: prepare() and the worker
    float              peaks_[kBars] = {};
    double             waveFrames_ = 0.0, waveRate_ = 44100.0;

    std::atomic<bool>  remotePlay_{false}, grab_{false};
    std::atomic<float> remotePos_{0.0f};
    YouTubeLink        link_;

    std::atomic<bool> quit_{false};
    std::thread       worker_;
};

MPC_PLUGIN_ENTRY(Ripper)
