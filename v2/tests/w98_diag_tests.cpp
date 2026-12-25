// the 95/98 player's own records and measurements must not themselves end the program, tried on a modern PC:
//  1. the record of thrown exceptions (platform/win9x/w98_throw_log.cpp) looks for the callers among the numbers on the stack. A number
//     can by chance point into a part of the program file that Windows may throw away after loading (Microsoft's PE format:
//     IMAGE_SCN_MEM_DISCARDABLE, as .reloc has it); reading there would crash. Here such a part is made unreadable by hand.
//  2. the wake measurement (--bench-wake, w98_wake_bench.cpp): each text must fit in its place. No sound device is opened.
//   g++ -std=c++17 -O1 -static -Wl,--wrap=__cxa_throw w98_diag_tests.cpp -lwinmm
// Exit 0 pass, 1 a check failed, 2 ERROR.
#include <windows.h>
#include <mmsystem.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int g_failed = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); std::fflush(stdout); if (!ok) ++g_failed; }

static std::string g_log;
extern "C" void w98_log_file(const char*, const char* text, bool) { g_log += text; }
extern "C" int w98_clock_summary(char* out, int) { out[0] = 0; return 0; }
extern "C" int w98_cpu_family() { return 6; }
#include "../platform/win9x/w98_throw_log.cpp"

static int g_texts = 0, g_too_long = 0;
template <size_t N> static int fits(char (&out)[N], const char* format, ...)
{
    char all[2000];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(all, sizeof all, format, args);
    va_end(args);
    ++g_texts;
    if (n < 0 || static_cast<size_t>(n) >= N) { ++g_too_long; std::printf("     %d characters and the end mark in %u bytes\n", n, static_cast<unsigned>(N)); }
    lstrcpynA(out, all, static_cast<int>(N));
    return n;
}
static MMRESULT no_device(HWAVEOUT*, UINT, const WAVEFORMATEX*, DWORD_PTR, DWORD_PTR, DWORD) { return MMSYSERR_NODRIVER; }
#define sprintf fits
#define waveOutOpen no_device
#include "../platform/win9x/w98_wake_bench.cpp"
#undef sprintf
#undef waveOutOpen

__attribute__((section(".gone"), used)) volatile unsigned char g_gone[8192] = { 1 };

static LONG WINAPI crashed(EXCEPTION_POINTERS* info)
{
    std::printf("FAIL the record of an exception crashed (code %08lX)\n", info->ExceptionRecord->ExceptionCode);
    std::fflush(stdout);
    ExitProcess(1);
}
__attribute__((noinline)) static void thrower(volatile DWORD* numbers)
{
    numbers[1] = reinterpret_cast<DWORD>(&g_gone[4096]);
    throw 7;
}

int main()
{
    DWORD low = 0, high = 0, old = 0, base = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr));
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(const_cast<unsigned char*>(g_gone), &m, sizeof m) || m.AllocationBase != reinterpret_cast<void*>(base)
        || !VirtualProtect(const_cast<unsigned char*>(g_gone), sizeof g_gone, PAGE_NOACCESS, &old)) { std::puts("ERROR: no unreadable part"); return 2; }
    image_range(low, high);
    check(low > base && high > low && reinterpret_cast<DWORD>(&thrower) >= low && reinterpret_cast<DWORD>(&thrower) < high, "the program's own code is searched");

    g_out = std::fopen("NUL", "w");
    if (!g_out) { std::puts("ERROR: no output"); return 2; }
    g_hz = 1000000.0;
    for (int ms : { 10, 20, 40 }) wave_test(ms, false);
    wave_test(20, true);
    check(g_texts >= 8 && g_too_long == 0, "every text of the wake measurement fits");

    SetUnhandledExceptionFilter(crashed);
    volatile DWORD numbers[4] = {};
    bool caught = false;
    try { thrower(numbers); } catch (int v) { caught = v == 7; }
    check(caught, "the exception arrives where it is caught");
    const size_t list = g_log.find("callers on the stack: ");
    check(list != std::string::npos && g_log.size() > list + 30, "its record names the callers");
    std::printf("RESULT: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
