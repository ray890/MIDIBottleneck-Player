// Windows 98 SE fork only (trial 9): a performance counter that cannot run backwards or leap ahead, and a clock probe.
//
// Why: the same Windows 98 disk image behaves differently in PCem and 86Box (trial 8: on 86Box the screen stopped updating and the
// player crashed; on PCem it worked). Everything the player times (playback, the screen pacing thread, the built-in synth's note
// times through std::chrono::steady_clock) reads QueryPerformanceCounter, which Windows 98 builds from the emulated timer chip.
// A counter that steps backwards even once can turn a wait into a near-endless one (the screen pacer computes its next deadline
// from it) and turn a duration negative. So every QueryPerformanceCounter/QueryPerformanceFrequency call of the program (ours and
// the libraries') comes here (the import-table symbols are defined below, as in w98_kernel32_stubs.cpp):
//  * the frequency is checked once (10 kHz .. 10 GHz and two reads that move forwards); if it fails, the counter is replaced by
//    timeGetTime(), reported as 1,000,000 ticks per second (1 ms steps while playback holds timeBeginPeriod(1));
//  * the value handed out never goes backwards (a backward step returns the previous value) and never leaps further ahead than
//    the system tick count moved plus 250 ms (an emulator hiccup cannot push every deadline into the far future);
//  * the steps it had to correct are counted and written to the clock record and the crash record.
// At start a background thread writes midibn9x-clock.txt (midibn9x-tests-clock.txt for the test programs): the processor (CPUID
// name and feature flags), the counter frequency, the counter against timeGetTime and GetTickCount (and the processor's time stamp
// counter when it has one) over one second, backward steps and the largest steps seen, and how long Sleep(1) really takes.
#include <windows.h>
#include <mmsystem.h>
#include <winver.h>

extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);   // w98_crash_log.cpp
extern "C" int w98_clock_summary(char* out, int size);

namespace {

typedef BOOL(WINAPI* QueryFn)(LARGE_INTEGER*);

QueryFn g_real_counter = nullptr;
QueryFn g_real_frequency = nullptr;
volatile LONG g_state = 0;   // 0 not set up, 1 being set up, 2 ready
LONGLONG g_frequency = 0;    // what the program is told
LONGLONG g_real_hz = 0;      // what Windows said (0 = failed)
bool g_fallback = false;     // true = timeGetTime based
CRITICAL_SECTION g_lock;
LONGLONG g_last_raw = 0, g_last_out = 0;
DWORD g_last_tick = 0;
DWORD g_tgt_high = 0, g_tgt_last = 0;   // timeGetTime extended to 64 bits
// corrections made while the program ran
LONG g_back_steps = 0;
LONGLONG g_back_largest = 0;
LONG g_leaps = 0;
LONGLONG g_leap_largest = 0;

LONGLONG read_raw()
{
    if (g_fallback) {
        const DWORD t = timeGetTime();
        if (t < g_tgt_last) ++g_tgt_high;
        g_tgt_last = t;
        return ((static_cast<LONGLONG>(g_tgt_high) << 32) | t) * 1000;
    }
    LARGE_INTEGER v;
    v.QuadPart = 0;
    g_real_counter(&v);
    return v.QuadPart;
}

void set_up()
{
    if (InterlockedCompareExchange(&g_state, 1, 0) != 0) {
        while (g_state != 2) Sleep(0);
        return;
    }
    InitializeCriticalSection(&g_lock);
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    g_real_counter = reinterpret_cast<QueryFn>(GetProcAddress(kernel, "QueryPerformanceCounter"));
    g_real_frequency = reinterpret_cast<QueryFn>(GetProcAddress(kernel, "QueryPerformanceFrequency"));
    LARGE_INTEGER f, a, b;
    f.QuadPart = a.QuadPart = b.QuadPart = 0;
    bool ok = g_real_counter && g_real_frequency && g_real_frequency(&f) && f.QuadPart > 0;
    g_real_hz = ok ? f.QuadPart : 0;
    ok = ok && f.QuadPart >= 10000 && f.QuadPart <= 10000000000LL && g_real_counter(&a) && g_real_counter(&b) && b.QuadPart >= a.QuadPart;
    if (!ok) {
        g_fallback = true;
        // (project decision of 12-17): no timeBeginPeriod(1) for the program's life here any more. read_raw works at any timer period
        // (timeGetTime extended to 64 bits); the 1 ms steps that playback needs come from the playback waiter, which in the 9x
        // build holds the 1 ms period while it times playback whenever this fallback is on (it sees the 1,000,000 frequency;
        // Win32Waiter's constructor, MIDIBN_WIN98_BUILD) and gives it back when paused or stopped. The screen pacer holds it too while it runs. When idle the counter moves in the system's tick steps.
        g_tgt_last = timeGetTime();
        g_frequency = 1000000;
    } else g_frequency = f.QuadPart;
    g_last_raw = g_last_out = read_raw();
    g_last_tick = GetTickCount();
    InterlockedExchange(&g_state, 2);
}

BOOL WINAPI s_QueryPerformanceFrequency(LARGE_INTEGER* out)
{
    if (g_state != 2) set_up();
    out->QuadPart = g_frequency;
    return TRUE;
}

BOOL WINAPI s_QueryPerformanceCounter(LARGE_INTEGER* out)
{
    if (g_state != 2) set_up();
    EnterCriticalSection(&g_lock);   // read inside the lock, so a backward step is the counter's own and not a thread switch
    const LONGLONG raw = read_raw();
    const DWORD tick = GetTickCount();
    LONGLONG step = raw - g_last_raw;
    if (step < 0) {
        ++g_back_steps;
        if (-step > g_back_largest) g_back_largest = -step;
        step = 0;
    } else {
        // (TRACE-3 change 7): the 64-bit division (a library call here) only when a leap is clamped. With
        // step >= 0 and product >= 0, step > floor(product / 1000) exactly when 1000 x step > product (1000 x step is
        // a multiple of 1000), so the test is the former one for every value; a step too large to multiply by 1000
        // takes the former division.
        const LONGLONG product = (static_cast<LONGLONG>(static_cast<DWORD>(tick - g_last_tick)) + 250) * g_frequency;
        const bool leap = step > 0x7FFFFFFFFFFFFFFFLL / 1000 ? step > product / 1000 : step * 1000 > product;
        if (leap) {
            const LONGLONG allowed = product / 1000;
            ++g_leaps;
            if (step - allowed > g_leap_largest) g_leap_largest = step - allowed;
            step = allowed;
        }
    }
    g_last_raw = raw;
    g_last_tick = tick;
    g_last_out += step;
    out->QuadPart = g_last_out;
    LeaveCriticalSection(&g_lock);
    return TRUE;
}

LONGLONG to_us(LONGLONG ticks, LONGLONG hz) { return hz > 0 ? ticks * 1000000 / hz : 0; }

bool has_cpuid()
{
    DWORD before = 0, after = 0;
    __asm__ volatile("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %1\n\tpushl %1\n\tpopfl\n\tpushfl\n\tpopl %1\n\tpushl %0\n\tpopfl"
                     : "=&r"(before), "=&r"(after));
    return ((before ^ after) & 0x200000) != 0;
}

// the AC flag (EFLAGS bit 18) can be changed on every 486 and later, never on a 386.
bool has_ac_flag()
{
    DWORD before = 0, after = 0;
    __asm__ volatile("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x40000, %1\n\tpushl %1\n\tpopfl\n\tpushfl\n\tpopl %1\n\tpushl %0\n\tpopfl"
                     : "=&r"(before), "=&r"(after));
    return ((before ^ after) & 0x40000) != 0;
}

void cpuid(DWORD leaf, DWORD r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

LONGLONG rdtsc()
{
    DWORD lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<LONGLONG>(hi) << 32) | lo;
}

// Trial 10: which Windows and C runtime this is, and whether they start a thread when the caller gives no variable for the thread
// number (trial 9 on 86Box: every std::thread failed with error 11). The real functions are looked up directly, bypassing the
// replacements in w98_kernel32_stubs.cpp.
DWORD WINAPI probe_quiet_thread(void*) { return 0; }
unsigned __stdcall probe_quiet_thread_crt(void*) { return 0; }

void file_version(const char* module, char* out)
{
    lstrcpyA(out, "unknown");
    HMODULE ver = LoadLibraryA("version.dll");
    HMODULE mod = GetModuleHandleA(module);
    char path[MAX_PATH];
    if (!ver || !mod || !GetModuleFileNameA(mod, path, MAX_PATH)) return;
    typedef DWORD(WINAPI * SizeFn)(LPCSTR, LPDWORD);
    typedef BOOL(WINAPI * InfoFn)(LPCSTR, DWORD, DWORD, LPVOID);
    typedef BOOL(WINAPI * QueryFn)(LPCVOID, LPCSTR, LPVOID*, PUINT);
    SizeFn size = reinterpret_cast<SizeFn>(GetProcAddress(ver, "GetFileVersionInfoSizeA"));
    InfoFn info = reinterpret_cast<InfoFn>(GetProcAddress(ver, "GetFileVersionInfoA"));
    QueryFn query = reinterpret_cast<QueryFn>(GetProcAddress(ver, "VerQueryValueA"));
    if (!size || !info || !query) return;
    DWORD handle = 0;
    const DWORD n = size(path, &handle);
    if (n == 0 || n > 65536) return;
    void* block = HeapAlloc(GetProcessHeap(), 0, n);
    if (!block) return;
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT len = 0;
    if (info(path, 0, n, block) && query(block, "\\", reinterpret_cast<LPVOID*>(&fixed), &len) && fixed)
        wsprintfA(out, "%lu.%lu.%lu.%lu (%s)", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS),
                  LOWORD(fixed->dwFileVersionLS), path);
    HeapFree(GetProcessHeap(), 0, block);
}

char* probe_system(char* c)
{
    OSVERSIONINFOA v;
    ZeroMemory(&v, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (GetVersionExA(&v))
        c += wsprintfA(c, "Windows: version %lu.%lu, build %lu, \"%s\" (Windows 98 = 4.10 build 1998, 98 SE = 4.10 build 2222 \" A \")\r\n",
                       v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber & 0xFFFF, v.szCSDVersion);
    char ver[MAX_PATH + 40];
    // the 9x programs now use CRTDLL.DLL (every Windows 95 has it); MSVCRT.DLL stays listed because other programs
    // install it (Internet Explorer 4 and later), and the line shows whether this Windows has it.
    file_version("crtdll.dll", ver);
    c += wsprintfA(c, "C runtime crtdll.dll: %s\r\n", ver);
    file_version("msvcrt.dll", ver);
    c += wsprintfA(c, "C runtime msvcrt.dll: %s\r\n", ver);
    file_version("kernel32.dll", ver);
    c += wsprintfA(c, "kernel32.dll: %s\r\n", ver);
    typedef HANDLE(WINAPI * CreateFn)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
    typedef uintptr_t(__cdecl * BeginFn)(void*, unsigned, unsigned(__stdcall*)(void*), void*, unsigned, unsigned*);
    CreateFn create = reinterpret_cast<CreateFn>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateThread"));
    HMODULE crt = GetModuleHandleA("msvcrt.dll");
    BeginFn begin = crt ? reinterpret_cast<BeginFn>(GetProcAddress(crt, "_beginthreadex")) : nullptr;
    const char* r[4];
    DWORD e[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 4; ++i) {
        DWORD id = 0;
        unsigned uid = 0;
        HANDLE h = nullptr;
        SetLastError(0);
        if (i < 2 && create) h = create(nullptr, 0, probe_quiet_thread, nullptr, 0, i == 0 ? &id : nullptr);
        if (i >= 2 && begin) h = reinterpret_cast<HANDLE>(begin(nullptr, 0, probe_quiet_thread_crt, nullptr, 0, i == 2 ? &uid : nullptr));
        e[i] = h ? 0 : GetLastError();
        r[i] = h ? "starts" : "REFUSED";
        if (i >= 2 && !begin) r[i] = "not tried (msvcrt.dll absent or not loaded; the CRTDLL builds never use it)";   //
        if (h) { WaitForSingleObject(h, 2000); CloseHandle(h); }
    }
    c += wsprintfA(c, "Thread start: CreateThread with a thread-number variable %s (error %lu), without %s (error %lu); "
                      "_beginthreadex with %s (error %lu), without %s (error %lu)\r\n", r[0], e[0], r[1], e[1], r[2], e[2], r[3], e[3]);
    MEMORYSTATUS m;
    m.dwLength = sizeof m;
    GlobalMemoryStatus(&m);
    c += wsprintfA(c, "Memory: %lu MB installed, %lu MB free\r\n", static_cast<DWORD>(m.dwTotalPhys >> 20), static_cast<DWORD>(m.dwAvailPhys >> 20));
    return c;
}

DWORD WINAPI probe_thread(void*)
{
    if (g_state != 2) set_up();
    char text[3600];
    char* c = text;
    c += wsprintfA(c, "MIDIBottleneck 9x clock probe (trial 11). Send this file back with the results.\r\n");
    c = probe_system(c);
    bool tsc = false;
    if (has_cpuid()) {
        DWORD r[4];
        cpuid(0, r);
        char vendor[13];
        CopyMemory(vendor, &r[1], 4); CopyMemory(vendor + 4, &r[3], 4); CopyMemory(vendor + 8, &r[2], 4); vendor[12] = 0;
        const DWORD maxLeaf = r[0];
        DWORD id[4] = { 0, 0, 0, 0 };
        if (maxLeaf >= 1) cpuid(1, id);
        tsc = (id[3] & 0x10) != 0;
        c += wsprintfA(c, "Processor: %s, family %lu, model %lu, stepping %lu; features EDX %08lX (time stamp counter %s, CMPXCHG8B %s, CMOV %s, MMX %s)\r\n",
                       vendor, (id[0] >> 8) & 15, (id[0] >> 4) & 15, id[0] & 15, id[3], tsc ? "yes" : "no", (id[3] & 0x100) ? "yes" : "no",
                       (id[3] & 0x8000) ? "yes" : "no", (id[3] & 0x800000) ? "yes" : "no");
        cpuid(0x80000000u, r);
        if (r[0] >= 0x80000004u) {
            char brand[49];
            for (DWORD i = 0; i < 3; ++i) { DWORD b[4]; cpuid(0x80000002u + i, b); CopyMemory(brand + 16 * i, b, 16); }
            brand[48] = 0;
            c += wsprintfA(c, "Processor name: %s\r\n", brand);
        }
    } else c += wsprintfA(c, "Processor: no CPUID instruction (a 486 or older)\r\n");
    c += wsprintfA(c, "Performance counter: Windows says %lu ticks per second; the program uses %s\r\n", static_cast<DWORD>(g_real_hz),
                   g_fallback ? "timeGetTime instead (the counter failed its check)" : "it (checked: frequency in range, moves forwards)");

    // One second: the raw counter read in bursts (backward steps, smallest and largest step), Sleep(1) between bursts.
    const bool period = timeBeginPeriod(1) == TIMERR_NOERROR;
    const DWORD t0 = timeGetTime(), k0 = GetTickCount();
    LONGLONG q0 = 0, prev = 0, smallest = 0, largest = 0, backLargest = 0;
    LONG back = 0, reads = 0, sleeps = 0;
    DWORD sleepLongest = 0, tgtStep = 0xFFFFFFFFu, tgtPrev = t0;
    LONGLONG c0 = tsc ? rdtsc() : 0;
    LARGE_INTEGER v;
    if (!g_fallback) { g_real_counter(&v); q0 = prev = v.QuadPart; }
    DWORD now = t0;
    while ((now = timeGetTime()) - t0 < 1000) {
        if (now != tgtPrev && now - tgtPrev < tgtStep) tgtStep = now - tgtPrev;
        tgtPrev = now;
        for (int i = 0; i < 200 && !g_fallback; ++i) {
            g_real_counter(&v);
            ++reads;
            const LONGLONG d = v.QuadPart - prev;
            if (d < 0) { ++back; if (-d > backLargest) backLargest = -d; }
            else if (d > 0) { if (smallest == 0 || d < smallest) smallest = d; if (d > largest) largest = d; }
            prev = v.QuadPart;
        }
        const DWORD s0 = timeGetTime();
        Sleep(1);
        const DWORD slept = timeGetTime() - s0;
        if (slept > sleepLongest) sleepLongest = slept;
        ++sleeps;
    }
    const DWORD t1 = timeGetTime(), k1 = GetTickCount();
    const LONGLONG c1 = tsc ? rdtsc() : 0;
    if (!g_fallback) g_real_counter(&v);
    if (period) timeEndPeriod(1);
    const DWORD tgtMs = t1 - t0, tickMs = k1 - k0;
    if (!g_fallback) {
        const LONGLONG qUs = to_us(v.QuadPart - q0, g_real_hz);
        c += wsprintfA(c, "Over %lu ms of timeGetTime: the counter moved %lu us (%ld us per second %s), GetTickCount moved %lu ms\r\n",
                       tgtMs, static_cast<DWORD>(qUs), static_cast<LONG>(tgtMs ? (qUs - static_cast<LONGLONG>(tgtMs) * 1000) * 1000 / tgtMs : 0),
                       qUs >= static_cast<LONGLONG>(tgtMs) * 1000 ? "fast" : "slow", tickMs);
        c += wsprintfA(c, "Counter reads: %ld; backward steps %ld (largest %lu us); smallest step %lu us, largest step %lu us\r\n", reads, back,
                       static_cast<DWORD>(to_us(backLargest, g_real_hz)), static_cast<DWORD>(to_us(smallest, g_real_hz)),
                       static_cast<DWORD>(to_us(largest, g_real_hz)));
    } else c += wsprintfA(c, "Over %lu ms of timeGetTime GetTickCount moved %lu ms\r\n", tgtMs, tickMs);
    if (tsc) c += wsprintfA(c, "Time stamp counter: %lu kHz measured against timeGetTime\r\n", static_cast<DWORD>(tgtMs ? (c1 - c0) / tgtMs : 0));
    c += wsprintfA(c, "timeGetTime smallest step %lu ms (with timeBeginPeriod(1)); Sleep(1) x %ld, longest %lu ms\r\n",
                   tgtStep == 0xFFFFFFFFu ? 0 : tgtStep, sleeps, sleepLongest);
    lstrcpyA(c, "\r\n");
    w98_log_file("clock.txt", text, true);
    return 0;
}

__attribute__((constructor)) void start_probe()
{
    DWORD id = 0;
    HANDLE h = CreateThread(nullptr, 0, probe_thread, nullptr, 0, &id);
    if (h) CloseHandle(h);
}

__attribute__((destructor)) void end_note()
{
    char text[400];
    const int n = w98_clock_summary(text, sizeof text);
    text[n] = 0;
    w98_log_file("clock.txt", text, false);
}

} // namespace

// Trial 14 (RUN-7 chooses the voice limit itself): the processor family from CPUID, or 0 when the processor has no CPUID
// instruction (most 486s). 3 = a 386 (no CPUID, no AC flag). 4 = 486, 5 = Pentium, 6 and up = Pentium Pro and later.
extern "C" int w98_cpu_family()
{
    if (!has_cpuid()) return has_ac_flag() ? 0 : 3;
    DWORD r[4] = {};
    cpuid(0, r);
    if (r[0] < 1) return 4;
    DWORD id[4] = {};
    cpuid(1, id);
    DWORD family = (id[0] >> 8) & 0xF;
    if (family == 0xF) family += (id[0] >> 20) & 0xFF;
    return static_cast<int>(family);
}

// 1 when this PC has no maths chip (386 without a 387, 486SX), 0 when it has one. Three steps:
//  1. CPUID says the FPU is on the chip (bit 0 of EDX): has one (every Pentium).
//  2. FNINIT, then FNSTSW with a preset word: a status word that is not 0 means nothing answered: no chip.
//  3. Windows 95 and 98 emulate the chip in software when there is none (a step then takes about 60 us instead of about 1 us, the
//     386 probe of 11-26): so 5,000 FPU steps are timed against 5,000 integer steps; more than 30 times as long = emulated = no chip.
extern "C" int w98_cpu_nofpu()
{
    if (has_cpuid()) {
        DWORD r[4] = {};
        cpuid(0, r);
        if (r[0] >= 1) {
            DWORD id[4] = {};
            cpuid(1, id);
            if (id[3] & 1u) return 0;
        }
    }
    unsigned short sw = 0xFFFF;
    __asm__ __volatile__("fninit\n\tfnstsw %0" : "=m"(sw) : : "memory");
    if (sw != 0) return 1;
    LARGE_INTEGER f = {}, a = {}, b = {}, c = {};
    if (!QueryPerformanceFrequency(&f) || f.QuadPart == 0) return 0;   // no clock to judge by: assume a chip
    volatile int sink = 0;
    QueryPerformanceCounter(&a);
    for (int i = 0; i < 5000; ++i) sink = sink + i;
    QueryPerformanceCounter(&b);
    volatile double x = 1.0;
    for (int i = 0; i < 5000; ++i) x = x * 1.0000001 + 0.5;
    QueryPerformanceCounter(&c);
    const LONGLONG intTicks = b.QuadPart - a.QuadPart + 1, fpTicks = c.QuadPart - b.QuadPart;
    return fpTicks > intTicks * 30 ? 1 : 0;
}

// "Clock during this run: ..." one or two lines for the clock and crash records. Returns the characters written (no terminator).
extern "C" int w98_clock_summary(char* out, int size)
{
    if (size < 300 || g_state != 2) return 0;
    return wsprintfA(out, "Clock during this run: %s, %lu ticks per second; corrected %ld backward steps (largest %lu us) and %ld leaps ahead "
                          "(largest %lu ms beyond the tick count)\r\n",
                     g_fallback ? "timeGetTime" : "performance counter", static_cast<DWORD>(g_frequency), g_back_steps,
                     static_cast<DWORD>(to_us(g_back_largest, g_frequency)), g_leaps, static_cast<DWORD>(to_us(g_leap_largest, g_frequency) / 1000));
}

#define W98_CLOCK_IMPORT(symbol, fn) extern "C" void* const w98_clock_import_##fn __asm__(symbol) = reinterpret_cast<void*>(&fn)
W98_CLOCK_IMPORT("__imp__QueryPerformanceCounter@4", s_QueryPerformanceCounter);
W98_CLOCK_IMPORT("__imp__QueryPerformanceFrequency@4", s_QueryPerformanceFrequency);
