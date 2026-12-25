// P21-386HANG3: the cost of the FM engine self-tests the player runs on its window thread after the FM window closes
// (fm_settings_selftest.inc: carry, rate, mode keep, automatic voices, flood, perf, live), as on the 386 (lighter 16).
// Prints each test's host time, the frames it rendered and the messages it gave, and a 386 estimate from the FM386 bench of the
// Windows 95 386 VM (t23s, 12-13: one 32-frame block with 4 voices 5,044 us = 158 us a frame; now_frames 101.55 us a message).
// The voices limit is the one in force at that point of the self-test (100: the FM window step's reloaded settings).
// Arguments: [voices] [lighter] [silent 0|1] (silent: the FM sound is not made in carry, flood and perf, as on a slow processor).
// Exit 1 when a test fails.
#include "fm_win_output.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
int main(int argc, char** argv)
{
    const int voices = argc > 1 ? std::atoi(argv[1]) : 100;
    const unsigned lighter = argc > 2 ? static_cast<unsigned>(std::atoi(argv[2])) : 16u;
    const bool silent = argc > 3 && std::atoi(argv[3]) != 0;
    if (voices < 1 || lighter < 1 || lighter > 1000) { std::printf("NOT RUN: usage: [voices, 1 or more] [lighter, 1 to 1000] [silent 0|1]\n"); return 2; }   //
    midibn::synths::FmWinOutput fm;
    fm.set_voice_limit(voices);
    struct T { const char* name; std::function<std::string()> run; };
    const T tests[] = {
        { "carry", [&] { return fm.test_carry(lighter > 1 ? 6u : 1u); } },
        { "rate", [&] { return fm.test_rate(); } },
        { "mode_keep", [&] { return fm.test_mode_keep(); } },
        { "auto_voices", [&] { return fm.test_auto_voices(); } },
        { "op_limit", [&] { return fm.test_op_limit(); } },
        { "flood", [&] { return fm.test_flood(lighter); } },
        { "perf", [&] { return fm.test_perf(lighter); } },
        { "live", [&] { return fm.test_live(); } },
    };
    int bad = 0;
    double total386 = 0;
    for (const T& t : tests) {
        fm.set_test_silent(silent && (std::string(t.name) == "carry" || std::string(t.name) == "flood" || std::string(t.name) == "perf"));
        const uint64_t f0 = fm.test_frames_done(), d0 = fm.test_delivers_done();
        const auto a = std::chrono::steady_clock::now();
        const std::string r = t.run();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
        const uint64_t frames = fm.test_frames_done() - f0, msgs = fm.test_delivers_done() - d0;
        const double est = (static_cast<double>(frames) * 158.0 + static_cast<double>(msgs) * 101.55) / 1e6;   // seconds, a floor
        total386 += est;
        std::printf("%-12s %s host %8.1f ms, frames %10llu, messages %9llu, 386 floor %7.1f s\n", t.name, r.empty() ? "PASS" : "FAIL",
                    ms, static_cast<unsigned long long>(frames), static_cast<unsigned long long>(msgs), est);
        if (!r.empty()) { std::printf("  %s\n", r.c_str()); ++bad; }
    }
    std::printf("voices %d, lighter %u: 386 floor total %.1f s\n", voices, lighter, total386);
    return bad ? 1 : 0;
}
