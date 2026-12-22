// Runs Ripper in real time like an MPC would, driven by lines on stdin: "set <param> <value>", "text <param>",
// "get <param>", "hz" (pitch and level of the last 0.5 s of output), "note <0|1>". Used by link_test.mjs.
#include "../src/Ripper.cpp"
#include <iostream>
int main()
{
    Ripper r;
    r.internalSetSampleRate(44100); r.internalSetBlockSize(128); r.internalResume();
    std::mutex m; std::vector<float> out; std::atomic<int> note{-1}; std::atomic<bool> quit{false};
    std::thread audio([&] {
        auto next = std::chrono::steady_clock::now();
        while (!quit)
        {
            float a[128] = {}, b[128] = {}; float* o[2] = {a, b};
            mpc::MidiEvent e; const int n = note.exchange(-1);
            e.data[0] = n == 1 ? 0x90 : 0x80; e.data[1] = 60; e.data[2] = 127; e.size = 3;
            mpc::ProcessContext c; c.outputs = o; c.numOutputs = 2; c.numFrames = 128; c.midi = &e; c.numMidiEvents = n >= 0;
            r.process(c);
            { std::lock_guard<std::mutex> l(m); out.insert(out.end(), a, a + 128); if (out.size() > 44100) out.erase(out.begin(), out.end() - 22050); }
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(2902494));
        }
    });
    std::string cmd; int i; float v;
    while (std::cin >> cmd)
    {
        if (cmd == "set") { std::cin >> i >> v; r.set(i, v); std::cout << "ok" << std::endl; }
        if (cmd == "get") { std::cin >> i; std::cout << r.get(i) << std::endl; }
        if (cmd == "text") { std::cin >> i; std::string s; r.formatValue(i, r.get(i), s); std::cout << s << std::endl; }
        if (cmd == "note") { std::cin >> i; note = i; std::cout << "ok" << std::endl; }
        if (cmd == "hz")
        {
            std::lock_guard<std::mutex> l(m); int n = 0; float p = 0;
            for (size_t k = out.size() - 22050; k + 1 < out.size(); ++k) { n += out[k] < 0 && out[k + 1] >= 0; p = std::fmax(p, std::fabs(out[k])); }
            std::cout << n * 2 << " " << p << std::endl;
        }
    }
    quit = true; audio.join();
}
