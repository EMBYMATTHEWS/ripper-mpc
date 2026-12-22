// YouTubeLink - receives YouTube audio and video titles from the Ripper Link Chrome extension over the local network,
// and tells it what to do (play, seek, open). The network thread is the only one that touches sockets or files.
//
// Protocol: HTTP POST to port 7474, header "X-Ripper-Code: <6 digits>" (shown on the MPC). One request per connection.
//   /audio  body: 16-bit little-endian stereo PCM at 44.1 kHz
//   /info   body: "<playing 0|1> <position s> <duration s>\n<current title>\n<listed title>\n..."
//   reply   "<playSeq> <play> <seekSeq> <seek %> <openSeq> <open index>"; a changed Seq means "do this now"
// The custom header also keeps ordinary web pages out: browsers must ask permission to send it, and we never grant it.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class YouTubeLink
{
public:
    static constexpr int kPort = 7474;
    static constexpr int kMaxTitles = 50;
    static constexpr uint32_t kRate = 44100;
    enum Status { Off, Waiting, Connected, PortBusy, CannotSave };

    // Callbacks, all called on the network thread.
    std::function<void()> onStatus;                              // status or titles changed
    std::function<void(bool playing, float percent)> onRemote;   // what the browser is doing
    std::function<void(const std::string& file)> onSaved;        // a grab was written to the folder
    std::function<void()> onGrabEnded;                           // the grab stopped by itself (time limit)

    void start(const std::string& folder)
    {
        folder_ = folder;
        loadCode();
        thread_ = std::thread([this] { run(); });
    }
    void stop() { quit_ = true; if (thread_.joinable()) thread_.join(); }

    // ----- controls: safe from any thread, audio thread included -----
    void enable(bool on) { enabled_ = on; }
    void play(bool on)       { play_ = on;     ++playSeq_; holdRemote(); }
    void seek(float percent) { seek_ = percent; ++seekSeq_; holdRemote(); }
    void open(int index)     { open_ = index;  ++openSeq_; }
    // Grabs what the player HEARS: positions are taken from the playback side of the buffer, not the network side.
    void grab(bool on) { (on ? grabStart_ : grabStop_) = readPos_.load(); grabbing_ = on; }

    // ----- audio thread -----
    void mixInto(float* l, float* r, int n)
    {
        uint32_t pos = readPos_.load(std::memory_order_relaxed);
        const uint32_t avail = writePos_.load(std::memory_order_acquire) - pos;
        if (!playing_ && avail < kPrebuffer) return;
        playing_ = true;
        if (avail > kRate) pos += avail - kPrebuffer;   // fell behind (clock drift, network burst): catch up
        for (int i = 0; i < n; ++i, ++pos)
        {
            if (pos == writePos_.load(std::memory_order_acquire)) { playing_ = false; break; }   // ran dry: refill first
            const uint32_t f = ring_[pos % kRing].load(std::memory_order_relaxed);
            l[i] += (float)(int16_t)(f & 0xFFFF) / 32768.0f;
            r[i] += (float)(int16_t)(f >> 16) / 32768.0f;
        }
        readPos_.store(pos, std::memory_order_release);
    }

    // ----- UI thread -----
    int status() const { return status_; }
    const std::string& code() const { return code_; }
    float duration() const { return duration_; }
    std::string title(int i)   // 0 = now playing, 1.. = the list
    {
        std::lock_guard<std::mutex> lock(titleMutex_);
        return i >= 0 && i < (int)titles_.size() ? titles_[(size_t)i] : std::string();
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr uint32_t kRing = 1u << 18;            // about 6 s
    static constexpr uint32_t kPrebuffer = kRate * 3 / 10;  // rides out Wi-Fi hiccups
    static constexpr size_t   kMaxGrabFrames = kRate * 60;  // 60 s, about 10 MB
    static constexpr size_t   kMaxBody = 512 * 1024;

    static int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
    void holdRemote() { holdUntil_ = nowMs() + 1500; }   // let the browser act before believing its old state
    void setStatus(int s) { if (status_.exchange(s) != s && onStatus) onStatus(); }

    void loadCode()   // kept in the sample folder so the browser only has to be paired once
    {
        const std::string path = folder_ + "/.ripper-code";
        char buf[7] = {};
        if (std::FILE* f = std::fopen(path.c_str(), "r")) { if (std::fread(buf, 1, 6, f) != 6) buf[0] = 0; std::fclose(f); }
        if (std::strspn(buf, "0123456789") != 6)
        {
            uint32_t v = 0;
            std::FILE* rnd = std::fopen("/dev/urandom", "rb");
            const bool ok = rnd != nullptr && std::fread(&v, sizeof(v), 1, rnd) == 1;
            if (rnd) std::fclose(rnd);
            if (!ok) return;   // no code: every request is refused
            std::snprintf(buf, sizeof(buf), "%06u", (unsigned)(v % 1000000u));
            ::mkdir(folder_.c_str(), 0755);
            if (std::FILE* f = std::fopen(path.c_str(), "w")) { std::fwrite(buf, 1, 6, f); std::fclose(f); }
        }
        code_ = buf;
    }

    void run()
    {
        int server = -1;
        while (!quit_)
        {
            try
            {
                if (enabled_ && server < 0) { server = listenOn(); if (server < 0) { setStatus(PortBusy); sleepMs(1000); continue; } setStatus(Waiting); }
                if (!enabled_ && server >= 0) { ::close(server); server = -1; }
                if (!enabled_) setStatus(Off);

                pollfd p{server, POLLIN, 0};
                if (server < 0) sleepMs(30);
                else if (::poll(&p, 1, 30) > 0)
                {
                    const int c = ::accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
                    if (c >= 0) { serve(c); ::close(c); }
                }
                if (status_ == Connected && nowMs() - lastHeard_ > 4000) setStatus(Waiting);
                record();
            }
            catch (const std::bad_alloc&) { take_ = {}; taking_ = false; sleepMs(100); }
        }
        if (server >= 0) ::close(server);
    }

    static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

    static int listenOn()
    {
        const int s = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (s < 0) return -1;
        const int one = 1;
        ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET; a.sin_port = htons(kPort); a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && ::listen(s, 8) == 0) return s;
        ::close(s);
        return -1;
    }

    void serve(int c)
    {
        const timeval tv{1, 0};
        ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        const int64_t deadline = nowMs() + 3000;   // a slow sender cannot hold the thread
        std::string req;
        char buf[16384];
        size_t head = std::string::npos;
        while (head == std::string::npos)
        {
            const ssize_t n = ::recv(c, buf, sizeof(buf), 0);
            if (n <= 0 || nowMs() > deadline) return;
            req.append(buf, (size_t)n);
            head = req.find("\r\n\r\n");
            if (head == std::string::npos && req.size() > 16384) return;
        }
        std::string headers = req.substr(0, head + 2);
        for (char& ch : headers) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        if (code_.empty() || headerValue(headers, "x-ripper-code") != code_)
        {
            sleepMs(500);   // makes guessing the code hopeless
            reply(c, "403 Forbidden", "wrong code");
            return;
        }
        const size_t len = (size_t)std::strtoul(headerValue(headers, "content-length").c_str(), nullptr, 10);
        if (len > kMaxBody) { reply(c, "413 Too Large", ""); return; }
        std::string body = req.substr(head + 4);
        while (body.size() < len)
        {
            const ssize_t n = ::recv(c, buf, sizeof(buf), 0);
            if (n <= 0 || nowMs() > deadline) return;
            body.append(buf, (size_t)n);
        }
        body.resize(len);

        if (headers.compare(0, 12, "post /audio ") == 0) takeAudio(body);
        else if (headers.compare(0, 11, "post /info ") == 0) takeInfo(body);
        else { reply(c, "404 Not Found", ""); return; }
        lastHeard_ = nowMs();
        if (status_ != CannotSave) setStatus(Connected);

        char out[128];
        std::snprintf(out, sizeof(out), "%u %d %u %.3f %u %d", playSeq_.load(), play_.load() ? 1 : 0, seekSeq_.load(),
                      (double)seek_.load(), openSeq_.load(), open_.load());
        reply(c, "200 OK", out);
    }

    static std::string headerValue(const std::string& h, const char* name)
    {
        const std::string key = std::string("\r\n") + name + ":";
        size_t a = h.find(key);
        if (a == std::string::npos) return {};
        a = h.find_first_not_of(' ', a + key.size());
        return a == std::string::npos ? std::string() : h.substr(a, h.find("\r\n", a) - a);
    }

    static void reply(int c, const char* status, const std::string& body)
    {
        const std::string r = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: "
                            + std::to_string(body.size()) + "\r\n\r\n" + body;
        (void)!::send(c, r.data(), r.size(), MSG_NOSIGNAL);   // without MSG_NOSIGNAL a dropped connection kills the MPC app
    }

    void takeAudio(const std::string& b)
    {
        uint32_t w = writePos_.load(std::memory_order_relaxed);
        const uint8_t* d = reinterpret_cast<const uint8_t*>(b.data());
        for (size_t i = 0; i + 4 <= b.size(); i += 4, ++w)
            ring_[w % kRing].store((uint32_t)d[i] | ((uint32_t)d[i + 1] << 8) | ((uint32_t)d[i + 2] << 16) | ((uint32_t)d[i + 3] << 24),
                                   std::memory_order_relaxed);
        writePos_.store(w, std::memory_order_release);
    }

    void takeInfo(const std::string& b)
    {
        std::vector<std::string> lines;
        for (size_t p = 0; p < b.size() && lines.size() < (size_t)kMaxTitles + 2;)
        {
            const size_t e = std::min(b.find('\n', p), b.size());
            lines.push_back(b.substr(p, e - p));
            p = e + 1;
        }
        int playing = 0; float pos = 0, dur = 0;
        if (lines.empty() || std::sscanf(lines[0].c_str(), "%d %f %f", &playing, &pos, &dur) != 3) return;
        lines.erase(lines.begin());
        duration_ = dur > 0 && dur < 1e6f ? dur : 0.0f;
        bool changed;
        { std::lock_guard<std::mutex> lock(titleMutex_); changed = titles_ != lines; titles_.swap(lines); }
        if (changed && onStatus) onStatus();
        if (nowMs() > holdUntil_ && onRemote) onRemote(playing != 0, duration_ > 0 ? std::fmin(100.0f, std::fmax(0.0f, pos / duration_ * 100.0f)) : 0.0f);
    }

    // ----- grabbing (network thread) -----
    void record()
    {
        const bool want = grabbing_;
        if (want && !taking_) { taking_ = true; take_.clear(); takePos_ = grabStart_; }
        if (!taking_) return;
        const uint32_t end = want ? writePos_.load() : grabStop_.load();
        for (; (int32_t)(end - takePos_) > 0 && take_.size() < kMaxGrabFrames; ++takePos_) take_.push_back(ring_[takePos_ % kRing]);
        if (want && take_.size() < kMaxGrabFrames) return;

        taking_ = false;
        if (!want) { const int32_t extra = (int32_t)(takePos_ - end); if (extra > 0) take_.resize(take_.size() - std::min(take_.size(), (size_t)extra)); }
        grabbing_ = false;
        if (want && onGrabEnded) onGrabEnded();
        if (take_.size() > kRate / 50) save();   // under 20 ms is an accident, or nothing was playing
        take_ = {};
    }

    void save()
    {
        std::string base;
        for (char ch : title(0))
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ((ch == ' ' || ch == '-') && !base.empty()))
                if (base.size() < 40) base += ch;
        if (base.empty()) base = "Grab";
        std::string name;
        struct stat st;
        int n = 1;
        do { char num[16]; std::snprintf(num, sizeof(num), "%02d ", n++); name = num + base + ".wav"; }   // number first: it stays visible on the MPC
        while (::stat((folder_ + "/" + name).c_str(), &st) == 0 && n < 10000);

        const uint32_t bytes = (uint32_t)take_.size() * 4;
        uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a'};
        auto put = [&](int at, uint32_t v) { for (int i = 0; i < 4; ++i) h[at + i] = (uint8_t)(v >> (8 * i)); };
        put(4, 36 + bytes); put(24, kRate); put(28, kRate * 4); put(40, bytes);

        const std::string tmp = folder_ + "/.grab.tmp";   // renamed when complete, so a full disk leaves no broken WAV
        bool ok = false;
        if (std::FILE* f = std::fopen(tmp.c_str(), "wb"))
        {
            ok = std::fwrite(h, 1, 44, f) == 44 && std::fwrite(take_.data(), 4, take_.size(), f) == take_.size();   // MPCs are little-endian
            ok = std::fclose(f) == 0 && ok;
            ok = ok && std::rename(tmp.c_str(), (folder_ + "/" + name).c_str()) == 0;
            if (!ok) std::remove(tmp.c_str());
        }
        if (!ok) { setStatus(CannotSave); return; }
        if (status_ == CannotSave) setStatus(Connected);
        if (onSaved) onSaved(name);
    }

    std::string folder_, code_;   // fixed after start()
    std::thread thread_;
    std::atomic<bool> quit_{false}, enabled_{false};
    std::atomic<int>  status_{Off};
    std::atomic<float> duration_{0.0f};
    std::mutex titleMutex_;
    std::vector<std::string> titles_;

    std::atomic<uint32_t> playSeq_{0}, seekSeq_{0}, openSeq_{0};
    std::atomic<bool>  play_{false};
    std::atomic<float> seek_{0.0f};
    std::atomic<int>   open_{0};
    std::atomic<int64_t> holdUntil_{0};
    int64_t lastHeard_ = 0;

    std::vector<std::atomic<uint32_t>> ring_ = std::vector<std::atomic<uint32_t>>(kRing);   // one stereo frame each
    std::atomic<uint32_t> writePos_{0}, readPos_{0};
    bool playing_ = false;   // audio thread only

    std::atomic<bool> grabbing_{false};
    std::atomic<uint32_t> grabStart_{0}, grabStop_{0};
    bool taking_ = false;    // the rest: network thread only
    uint32_t takePos_ = 0;
    std::vector<uint32_t> take_;
};
