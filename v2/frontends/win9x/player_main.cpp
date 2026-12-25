// MIDIBottleneck Player 9x (stage B, step B2): the entry point of the real main window on Windows 98.
// Windows 98 starts an ANSI program at WinMain; the shared front end's wWinMain (frontends/win32/main.cpp, compiled unchanged
// with -DwWinMain=midibn_shared_wWinMain) is called from here with the wide command line (GetCommandLineW works on 98).
#include <windows.h>
#include <cstdlib>
#include <cstring>

extern "C" int WINAPI midibn_shared_wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show);  // C linkage: mingw declares wWinMain extern "C"
extern "C" void w98_breadcrumb(const char* line, bool first);  // platform/win9x/w98_crash_log.cpp (installs itself)
extern "C" int w98_bench_atomics(const char* resultPath, int thousands);  // platform/win9x/w386_bench.cpp (trial 15)
extern "C" int w98_bench_wake(const char* resultPath);  // platform/win9x/w98_wake_bench.cpp

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR, int show) {
    w98_breadcrumb("2 WinMain reached (Player 9x)", false);
    // Test switch: --bench-atomics <result file> [count in thousands]; no window, exit code 0 = checks passed.
    for (int i = 1; i < __argc; ++i)
        if (std::strcmp(__argv[i], "--bench-atomics") == 0 && i + 1 < __argc)
            return w98_bench_atomics(__argv[i + 1], i + 2 < __argc ? std::atoi(__argv[i + 2]) : 0);
    // Test switch (item W1): --bench-wake <result file>; no window, about 25 seconds, needs no sound card.
    for (int i = 1; i < __argc; ++i)
        if (std::strcmp(__argv[i], "--bench-wake") == 0 && i + 1 < __argc)
            return w98_bench_wake(__argv[i + 1]);
    return midibn_shared_wWinMain(instance, previous, GetCommandLineW(), show);
}
