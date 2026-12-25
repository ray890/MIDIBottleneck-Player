// midibn-sv-bankload-ui (loading SGM "causes the MIDIBottleneck Player UI to hang"): measurement only.
// Stands in for the Sonivox window's thread: it reads the synth's live figures (live(), as every refresh of the window does) in a
// loop while a bank loads, and prints the longest gap between two readings, which is how long the window would have stood still.
//   default        the bank loads as the window now loads it (begin_bank_load: a thread of its own)
//   --same-thread  the bank loads on the reading thread itself, as the window loaded it before an earlier change (the must-fail case)
// Last line: "RESULT OK ..." (loaded, longest gap under 100 ms), "RESULT FAIL <reason>" (it ran: the bank did not load or the gap
// was 100 ms or more), "RESULT ERROR <reason>" (could not run: no file argument, the file is missing).
// Usage: midibn-sv-bankload-ui <bank.sf2|.dls> [--same-thread]
#include "sonivox_win_output.h"

#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

using midibn::synths::SonivoxWinOutput;

// how long the system itself held this program up, so that a gap of a busy PC is told from one of the program
struct HeldUp {
    std::atomic<double> worst{0};
    std::atomic<bool> stop{false};
    std::thread t{[this] {
        auto before = std::chrono::steady_clock::now();
        while (!stop) {
            Sleep(2);
            const auto now = std::chrono::steady_clock::now();
            const double over = std::chrono::duration<double, std::milli>(now - before).count() - 16.0;
            if (over > worst) worst = over;
            before = now;
        }
    }};
    ~HeldUp() { stop = true; t.join(); }
};

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("RESULT ERROR usage: midibn-sv-bankload-ui <bank.sf2|.dls> [--same-thread]\n"); return 2; }
    const bool same_thread = argc >= 3 && std::string(argv[2]) == "--same-thread";
    if (argc >= 3 && !same_thread) { std::printf("RESULT ERROR unknown option: %s\n", argv[2]); return 2; }   // a misspelt --same-thread ran the other way
    const int n = MultiByteToWideChar(CP_ACP, 0, argv[1], -1, nullptr, 0);
    std::wstring path(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, &path[0], n);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) { std::printf("RESULT ERROR the file is missing: %s\n", argv[1]); return 2; }

    SonivoxWinOutput out;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    LARGE_INTEGER freq, t0, last, now;
    QueryPerformanceFrequency(&freq);
    auto ms = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) { return 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(freq.QuadPart); };
    QueryPerformanceCounter(&t0);
    last = t0;
    double longest = 0;
    HeldUp held;
    unsigned long readings = 0;
    bool ok = false;
    std::string error;
    bool started = false;
    if (!same_thread) {
        started = out.begin_bank_load(SonivoxWinOutput::kDlsFile, path, [done] { SetEvent(done); });
        if (!started) { std::printf("RESULT FAIL begin_bank_load refused to start\n"); return 1; }
    }
    for (;;) {
        if (same_thread && readings == 1) { ok = out.select_dls_file(path, error); SetEvent(done); }
        const SonivoxWinOutput::Live l = out.live();
        (void)l;
        ++readings;
        QueryPerformanceCounter(&now);
        if (ms(last, now) > longest) longest = ms(last, now);
        last = now;
        if (WaitForSingleObject(done, 0) == WAIT_OBJECT_0) break;
        if (ms(t0, now) > 120000.0) { std::printf("RESULT ERROR the load did not end within 120 s\n"); return 2; }
        Sleep(1);
    }
    const double total = ms(t0, now);
    if (!same_thread) {
        const SonivoxWinOutput::BankLoadResult r = out.bank_load_result();
        ok = r.ok;
        error = r.error;
    }
    const std::string name = out.bank_name();
    std::printf("way: %s; load %.0f ms; %lu readings of live(); longest gap between readings %.1f ms; bank in use: %s\n",
                same_thread ? "on the reading thread (before)" : "own thread (now)", total, readings, longest, name.c_str());
    CloseHandle(done);
    if (!ok) { std::printf("RESULT FAIL the bank did not load: %s\n", error.c_str()); return 1; }
    if (longest >= 100.0 && held.worst >= longest / 2) { std::printf("RESULT ERROR the PC held the whole program up for %.0f ms: the gap is not judged\n", held.worst.load()); return 2; }
    if (longest >= 100.0) { std::printf("RESULT FAIL the reading thread stood still for %.0f ms\n", longest); return 1; }
    std::printf("RESULT OK load_ms=%.0f longest_gap_ms=%.1f readings=%lu\n", total, longest, readings);
    return 0;
}
