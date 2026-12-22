// Drives Ripper directly against a mock MPC drive. From the SDK folder:
//   g++ -std=c++17 -g -O1 -fsanitize=address,undefined -Iframework plugins/Ripper/tests/test_ripper.cpp -o /tmp/t && /tmp/t
// Use -fsanitize=thread for the sample hand-over between threads.
#include "../src/Ripper.cpp"

#include <filesystem>
#include <fstream>
#include <functional>

namespace fs = std::filesystem;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void writeWav(const fs::path& p, std::function<double(double)> hz, double seconds, int sr = 44100, int ch = 2)
{
    std::vector<int16_t> d;
    const int n = (int)(seconds * sr);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < ch; ++c) d.push_back((int16_t)(16000 * std::sin(2 * M_PI * hz((double)i / sr) * i / sr)));
    const uint32_t bytes = (uint32_t)d.size() * 2;
    std::ofstream f(p, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((char*)&v, 4); };
    auto u16 = [&](int x) { uint16_t v = (uint16_t)x; f.write((char*)&v, 2); };
    f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u16(1); u16(ch); u32((uint32_t)sr); u32((uint32_t)(sr * ch * 2)); u16(ch * 2); u16(16);
    f << "data"; u32(bytes); f.write((char*)d.data(), bytes);
}

static void waitForLoader() { std::this_thread::sleep_for(std::chrono::milliseconds(400)); }

struct Rig
{
    Ripper r;
    Rig() { r.internalSetSampleRate(44100); r.internalSetBlockSize(128); r.internalResume(); }
    void block(std::vector<float>& out, int status = 0, int note = 60)
    {
        float l[128] = {}, rr[128] = {};
        float* outs[2] = {l, rr};
        mpc::MidiEvent e;
        e.data[0] = (uint8_t)status; e.data[1] = (uint8_t)note; e.data[2] = 127; e.size = 3;
        mpc::ProcessContext c;
        c.outputs = outs; c.numOutputs = 2; c.numFrames = 128; c.midi = &e; c.numMidiEvents = status ? 1 : 0;
        r.process(c);
        out.insert(out.end(), l, l + 128);
    }
    // One note held for `held` seconds, 1.5 s rendered.
    std::vector<float> play(int note = 60, double held = 1.4)
    {
        r.reset();
        std::vector<float> out;
        block(out);
        out.clear();
        const int offAt = (int)(held * 44100 / 128);
        for (int b = 0; b < 517; ++b) block(out, b == 0 ? 0x90 : b == offAt ? 0x80 : 0, note);
        return out;
    }
    std::vector<float> with(int param, float v) { r.set(param, v); waitForLoader(); return play(); }
    std::string text(int p) { std::string s; r.formatValue(p, r.get(p), s); return s; }
};

static double hz(const std::vector<float>& x, double a, double b)
{
    int n = 0;
    for (size_t i = (size_t)(a * 44100); i < (size_t)(b * 44100); ++i) n += x[i] < 0 && x[i + 1] >= 0;
    return n / (b - a);
}
static float peak(const std::vector<float>& x, double a = 0, double b = 1.49)
{
    float m = 0;
    for (size_t i = (size_t)(a * 44100); i < (size_t)(b * 44100); ++i) m = std::fmax(m, std::fabs(x[i]));
    return m;
}
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

int main()
{
    const fs::path drive = fs::temp_directory_path() / ("ripper-test-" + std::to_string(::getpid()));
    const fs::path plug = drive / "VST2 Plugins/embymatthews - VST - Ripper", s = drive / "Ripper Samples";
    fs::create_directories(plug);
    ::setenv("MPC_PLUGIN_FOLDER", plug.c_str(), 1);

    { Rig g; CHECK(near(hz(g.play(), .05, .45), 262, 5)); CHECK(g.text(kSample) == "No samples"); }

    fs::create_directories(s);
    writeWav(s / "a.wav", [](double) { return 440.; }, 1);
    writeWav(s / "b two halves with a long name.WAV", [](double t) { return t < .5 ? 500. : 1000.; }, 1, 22050, 1);
    std::ofstream(s / "c corrupt.wav") << "RIFF....WAVEjunk";
    std::ofstream(s / "._a.wav") << "x";
    std::ofstream(s / "notes.txt") << "x";

    std::vector<uint8_t> saved;
    {
        Rig g;
        auto x = g.play();
        CHECK(near(hz(x, .1, .9), 440, 5)); CHECK(peak(x, .1, .9) > .2f); CHECK(peak(x, 1.02) < 1e-4f);
        CHECK(near(hz(g.play(72), .05, .45), 880, 8));
        CHECK(peak(g.play(60, .3), .35) < 1e-4f);
        CHECK(near(hz(g.with(kTranspose, -12), .1, .9), 220, 5));
        g.r.set(kTranspose, 0);

        x = g.with(kSample, 2);
        CHECK(near(hz(x, .05, .45), 500, 8)); CHECK(near(hz(x, .55, .95), 1000, 10));
        CHECK(g.text(kSample) == "b two halves with a long name"); CHECK(g.text(kEnd) == "1.00");
        g.r.saveExtraState(saved);
        x = g.with(kStart, 50);
        CHECK(near(hz(x, .05, .45), 1000, 10)); CHECK(peak(x, .52) < 1e-4f);
        g.r.set(kStart, 0);
        CHECK(peak(g.with(kEnd, 50), .52) < 1e-4f);
        CHECK(peak(g.with(kEndFine, -250), .27) < 1e-4f);
        g.r.set(kEndFine, 0); g.r.set(kStart, 80);
        CHECK(peak(g.with(kEnd, 20)) == 0);
        g.r.set(kStart, 0); g.r.set(kEnd, 100);

        CHECK(peak(g.with(kSample, 3)) == 0); CHECK(g.text(kSample) == "Can't read");
        CHECK(peak(g.with(kSample, 9)) == 0); CHECK(g.text(kSample) == "No sample loaded");
    }

    // A project finds its sample by name, at once, after files are added; and never plays a different one instead.
    writeWav(s / "a0.wav", [](double) { return 100.; }, .1);
    {
        Rig g;
        g.r.loadExtraState(saved.data(), saved.size());
        CHECK(g.r.getInt(kSample) == 3); CHECK(near(hz(g.play(), .05, .45), 500, 8));
        fs::remove(s / "b two halves with a long name.WAV");
    }
    {
        Rig g;
        g.r.loadExtraState(saved.data(), saved.size());
        CHECK(peak(g.play()) == 0); CHECK(g.text(kSample) == "File missing");
        std::vector<uint8_t> again; g.r.saveExtraState(again); CHECK(again == saved);
        CHECK(near(hz(g.with(kSample, 1), .1, .9), 440, 5));
    }

    // Slicing: 8 steps of 100 ms at 300, 400 .. 1000 Hz.
    writeWav(s / "0 steps.wav", [](double t) { return 300. + 100 * std::floor(t * 10); }, .8);
    {
        Rig g; g.r.set(kMode, 1); g.r.set(kSlices, 1); waitForLoader();
        for (int i = 0; i < 8; ++i)
        {
            const auto x = g.play(36 + i, .01);   // released at once: a slice plays to its end anyway
            CHECK(near(hz(x, .02, .08), 300 + 100 * i, 20)); CHECK(peak(x, .11) < 1e-4f);
        }
        CHECK(near(hz(g.play(36 + 8), .02, .08), 300, 20)); CHECK(near(hz(g.play(35), .02, .08), 1000, 20));   // wraps
        // The waveform alternates per slice and greys out what is trimmed.
        auto tint = [&](int bar) { return g.r.getInt(kWave + bar) / kBarLevels; };
        CHECK(tint(0) == 0 && tint(8) == 1 && tint(16) == 0 && tint(63) == 1); CHECK(g.r.getInt(kWave) % kBarLevels > 20);
        g.r.set(kStart, 50); waitForLoader(); CHECK(tint(0) == 2 && tint(31) == 2 && tint(32) == 0);
        CHECK(near(hz(g.play(36), .01, .045), 700, 40));
        g.r.set(kStart, 0);
        // Learn: the pad that is hit becomes slice 1 at once.
        g.r.set(kLearn, 1); CHECK(near(hz(g.play(51), .02, .08), 300, 20)); waitForLoader();
        CHECK(g.r.getInt(kFirstPad) == 51 && !g.r.getBool(kLearn)); CHECK(g.text(kFirstPad) == "Slice 1 = D#2");
        // Tapping a pad on the screen plays it once and springs back.
        std::vector<float> x; g.r.reset(); g.r.set(kPad, 3); for (int b = 0; b < 517; ++b) g.block(x);
        CHECK(near(hz(x, .02, .08), 500, 20)); CHECK(peak(x, .11) < 1e-4f); waitForLoader(); CHECK(g.r.getInt(kPad) == 0);
        // All-notes-off stops a slice; the buttons step through the samples and stop at the ends.
        x.clear(); g.block(x, 0x90, 51); g.block(x, 0xB0, 123); x.clear(); for (int b = 0; b < 517; ++b) g.block(x); CHECK(peak(x, .02) < 1e-4f);
        g.r.set(kPrev, 1); waitForLoader(); CHECK(g.r.getInt(kSample) == 1 && !g.r.getBool(kPrev));
        g.r.set(kNext, 1); waitForLoader(); CHECK(g.r.getInt(kSample) == 2);
    }
    fs::remove(s / "0 steps.wav");

    // CLEAR: asking does nothing; unload keeps the file; delete erases only that one and moves on.
    {
        const fs::path other = drive / "keep";
        fs::create_directories(other); fs::copy(s, other);   // put back afterwards
        Rig g; const auto count = [&] { return std::distance(fs::directory_iterator(s), fs::directory_iterator()); };
        const auto before = count(); const std::string first = g.text(kSample);
        g.r.set(kSample, 2); g.r.set(kStart, 20); g.r.set(kEnd, 70); waitForLoader(); const std::string second = g.text(kSample);
        g.r.set(kClear, 1); waitForLoader(); CHECK(g.r.getInt(kClear) == 1 && g.text(kSample) == second && count() == before);
        g.r.set(kClear, 2); waitForLoader();
        CHECK(g.r.getInt(kClear) == 0 && g.text(kSample) == "No sample loaded" && count() == before);
        CHECK(peak(g.play()) == 0); CHECK(g.r.get(kStart) == 0 && g.r.get(kEnd) == 100);
        g.r.set(kClear, 3); waitForLoader(); CHECK(count() == before);   // nothing loaded: nothing to delete
        g.r.set(kNext, 1); waitForLoader(); CHECK(g.text(kSample) == first);   // the arrows find the way back
        g.r.set(kClear, 3); waitForLoader();
        CHECK(!fs::exists(s / (first + ".wav")) && count() == before - 1 && g.text(kSample) == second && peak(g.play()) > .05f);
        for (int i = 0; i < 5; ++i) { g.r.set(kClear, 3); waitForLoader(); }
        CHECK(g.text(kSample) == "No samples"); CHECK(near(hz(g.play(), .05, .45), 262, 5));   // empty folder: the tone
        fs::remove_all(s); fs::rename(other, s);
    }

    writeWav(s / "long.wav", [](double) { return 300.; }, 170);   // 30 MB: only the first part loads
    { Rig g; g.r.set(kSample, 4); std::this_thread::sleep_for(std::chrono::seconds(5));
      CHECK(near(hz(g.play(), .1, .9), 300, 5)); CHECK(g.text(kEnd) == "142.66"); }

    // Turning the Sample knob while notes play: clean hand-over, no jumps.
    {
        Rig g; std::vector<float> out;
        for (int b = 0; b < 1500; ++b)
        {
            if (b % 50 == 0) g.r.set(kSample, (float)(1 + b / 50 % 3));
            g.block(out, b % 7 == 0 ? 0x90 : b % 7 == 5 ? 0x80 : 0, 60);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        float jump = 0; for (size_t i = 1; i < out.size(); ++i) jump = std::fmax(jump, std::fabs(out[i] - out[i - 1]));
        CHECK(peak(out, 0, 4) > .1f); CHECK(jump < .1f);
    }
    fs::remove_all(drive);
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
