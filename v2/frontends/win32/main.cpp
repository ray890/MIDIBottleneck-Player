// MIDIBottleneck Player v2 - Windows frontend (plain Win32).
//
// Command line: [file.mid] plus test-only switches (a normal launch ignores them):
//   --auto-close-ms N                  close through a posted WM_CLOSE after N ms  (the safety limit)
//   --close-when-done [MS]             close MS ms (default 2500) after Playback becomes Completed and the built-in synth has played what it still had waiting; the report says which of the two closed the run
//   --midiout-match TEXT               test: play (like --play) on the first MIDI Out device whose name contains TEXT (case-insensitive); none: skip, close; 98: device list in midiout-timing.txt
//   --open FILE                        load FILE at start
//   --start-ms N                       with --play (or --play-builtin-synth): seek to song time N ms after the load, then play from there (measure the densest part)
//   --play                             after loading, start playback on output None (never opens a device)
//   --play-kdmapi                      like --play, but allowed while KDMAPI is ticked (settings file kdmapi=1); plays through the KDMAPI driver
//   --rate N                           with --play: Rate model index (0 None ... 7 Output rate gate)
//   --scale P  --width W               Application scale 50..200, initial client width
//   --no-pixel-font                    test pictures: the 50 % Application scale without its pixel font (comparison only)
//   --borderless 0|1|2|3|4|5           start borderless (0 classic strip, modern size; 1 integrated header; 2 auto-hide
//                                      overlay; 3 retro title bar; 4 bevelled strip; 5 classic strip, system title-bar size)
//   --overlay-shown                    test pictures: keep the Auto-hide overlay's buttons shown
//   --classic-caption                  test: size the borderless strips as on a system without visual styles
//   --screenshot FILE [--screenshot-delay-ms N]   write the window to a BMP, then close
//   --report FILE                      write UI-thread and process CPU use at exit (and the live-update timing)
//   --midiout-match TEXT               with --play: play to the first MIDI Out device whose name contains TEXT (no match = refused)
//   --thread-report FILE [--thread-report-delay-ms N]   write the per-thread table (priority, start module) N ms (default 4000) after playback starts
//   --affinity HEX                     test: run on these logical processors only (bit mask), e.g. 1 or 3
//   --force-one-core   test: the system menu offers "Let other programs run while playback is behind" as on a one-physical-core PC
//   --paint-priority-low  test: the window thread runs at Below Normal only while it paints
//   --paint-cache         test: paint keeps its double-buffer bitmap and solid brushes between paints
//   --spare-tsc           test, default off, needs --spare-count: the counter thread also reads the processor's cycle counter (RDTSC; only after CPUID says it exists, else "not available") at the same points, and the report gets a histogram of stretch lengths in both clocks
//   --burn-percent N      test, default off (also --burn-percent=N): a Normal-priority thread keeps the processor busy N % of the time (1..95), so the spare-time counter can be compared with a known load; report lines burn_*
//   --spare-count         test, default off: a lowest-priority thread counts its loops; the report gets spare_loops_per_s (more = less processor used; works on 95/98, where process_cpu_ms is 0)
//   --few-cpu normal|yield=MS|nap=MS|normal,yield=MS   test, default off: with at most 2 usable logical processors, v2 threads at Normal priority and/or the playback loop yields every MS ms while behind
//   --settings FILE                    keep the remembered settings in FILE instead of the user's own settings file
//   --no-settings                      start from the defaults and save nothing (every automated launch uses this; a launch with
//                                      --selftest, --screenshot, --popup-shot, --thread-report, --report or --auto-close-ms
//                                      does the same on its own unless --settings names a file)
//   --refresh-ms N                   use the old Windows timer at N ms for the live updates (comparison only)
//   --pace auto|display|timer          live-update pacing (default auto: monitor refresh via DwmFlush, else timer)
//   --pace-hz N / --pace-max-hz N      timer-mode rate (default 60) / cap of the display mode
//   --adaptive-display off             never lower the display cost (default: on)
//   --display-tier N                   hold adaptive tier N, no adapting (cost measurements)
//   --display-cost-us N[,S]            pretend each update costs N us (+ S us for all the statistics): busy-waits
//   --display-budget-pct P             another budget (share of the interface thread); --display-pretend-behind MS
//   --native-window-monitor-fixture / --native-process-monitor-fixture   release-monitor proofs
#include "main_window.h"
#include "stay_in_back.h"   //
#include "win32_timing.h"
#ifdef MIDIBN_WIN98_BUILD
#include "w98_midiout_timing.h"   // --midiout-log
#include "sonivox_synth.h"   // SynthSettings::speed_cpu_class
#endif
#include "display_pacer.h"   // --pacer-priority-low
#include "settings_file.h"
#include "synth_page.h"   // the test option --status-line-test
#include "win_audio_sink.h"   // the test option --sound-gaps-test
#include "sink_reopener.h"   // the test option --sound-lost-test
#include "midibn/engine/engine_catchup.h"   // the test option --engine-catchup
#include "midibn/engine/wait_stats.h"   // the engine's wait timing, on only with --spare-count
#include "midibn/null_output.h"   // the test switch MIDIBN_TEST_NONE_COST_NS
#include "channels_window.h"
#include "ui_common.h"

#include <shellapi.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#if defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__))
#include <cpuid.h>   // --spare-tsc (test only)
#elif defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#include <intrin.h>
#endif

extern "C" int midibn_fm_lag_trace;        // main_window.cpp (test switch --fm-lag-trace)
extern "C" int midibn_fm_sound_priority;   // waveout_sink.cpp / wasapi_sink.cpp (test switch; moved out of the 9x-only block, the x64/x86/XP builds failed on its use below)
#ifdef MIDIBN_WIN98_BUILD
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);
extern "C" const int midibn_sonivox_lean_build;   // sonivox_midi_stream.c: 1 in "MIDIBottleneck Player 9x lean"
extern "C" int w98_cpu_nofpu();                    // w98_clock.cpp: 1 = no maths chip (386 without 387, 486SX), 0 = has one
extern "C" int w98_cpu_family();              // w98_clock.cpp: 0 = no CPUID (most 486s), 3 = 386, 4 = 486, 5 = Pentium, ...
#endif
namespace {
std::string g_test_switches;   // 98 trial 13: the optional priority test switches that are on (written to midibn9x-boot.txt)

#ifdef MIDIBN_WIN98_BUILD
// Trial 14 ("I prefer not relying on flags"): RUN-7 asks the player which voice limit suits this processor.
// Writes a two-line batch file (set VOICES=..., set CPUNAME=...) and a line in midibn9x-boot.txt; the player then exits.
// 486 or lower (no CPUID, or family 4) -> 4 voices; Pentium or later -> 32 voices (the user's own test settings, 4:45 AM 11-27).
}  // namespace
// platform/win9x/w98_sonivox_bench.cpp
int w98_bench_sonivox(const std::wstring& midi, const std::wstring& out_path, const std::string& machine, const std::wstring& voices_list,
                      int budget_s, double max_song_s);
namespace {
int write_test_voices(const std::wstring& path)
{
    const int family = w98_cpu_family();
    const int voices = family >= 5 ? 32 : 4;
    const char* name = family == 0 ? "486 (no CPUID instruction)" : family == 3 ? "386 (no AC flag)" : family == 4 ? "486 (family 4)"
                     : family == 5 ? "Pentium (family 5)" : "Pentium Pro or later (family 6 or higher)";
    char text[260];
    // CPU386=1 on a 386, where only "MIDIBottleneck Player 9x 386.exe" can run (RUN-ALL then takes its 386 path).
    // NOFPU=1 on a PC without a maths chip (386 without 387, 486SX); the FM checks and the FM test then do not run
    // normally (RUN-ALL tries fmtime once as its very last step). MB_FORCE_NOFPU / MB_FORCE_386 = test overrides for a dry run.
    int nofpu = w98_cpu_nofpu();
    int is386 = family == 3;
    {
        char tmp[8];
        if (GetEnvironmentVariableA("MB_FORCE_NOFPU", tmp, sizeof tmp)) nofpu = 1;
        if (GetEnvironmentVariableA("MB_FORCE_386", tmp, sizeof tmp)) { is386 = 1; nofpu = 1; }
    }
    wsprintfA(text, "set VOICES=%d\r\nset CPUNAME=%s\r\nset CPU386=%s\r\nset NOFPU=%s\r\n", voices, name, is386 ? "1" : "", nofpu ? "1" : "");
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 2;
    DWORD written = 0;
    WriteFile(f, text, static_cast<DWORD>(lstrlenA(text)), &written, nullptr);
    CloseHandle(f);
    char line[200];
    wsprintfA(line, "RUN-7 voice limit chosen automatically: %d voices (processor: %s)\r\n", voices, name);
    w98_log_file("boot.txt", line, false);
    return 0;
}
#endif


const wchar_t kFixtureClass[] = L"MIDIBottleneckV2DetectorFixture";

LRESULT CALLBACK fixture_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_TIMER) {
        KillTimer(window, 1);
        PostMessageW(window, WM_CLOSE, 0, 0);
        return 0;
    }
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// Test-only switch: shows a window with a fixed, identifiable title for the release monitor.
int run_window_fixture(HINSTANCE instance, int show, int closeMs)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = fixture_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kFixtureClass;
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(0, kFixtureClass, L"Deliberately identifiable detector proof window", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
        CW_USEDEFAULT, 520, 330, nullptr, nullptr, instance, nullptr);
    ShowWindow(window, show);
    UpdateWindow(window);
    SetTimer(window, 1, static_cast<UINT>(closeMs > 0 ? closeMs : 2000), nullptr);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

// Test-only switch: starts a short-lived copy of this program and waits for it.
int run_process_monitor_fixture()
{
    wchar_t self[MAX_PATH];
    DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return 2;
    std::wstring commandLine = L"\"" + std::wstring(self) + L"\" --auto-close-ms 700";
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info = {};
    if (!CreateProcessW(self, &commandLine[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info)) return 3;
    WaitForSingleObject(info.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return static_cast<int>(code);
}

double filetime_ms(const FILETIME& t)
{
    ULARGE_INTEGER v;
    v.LowPart = t.dwLowDateTime;
    v.HighPart = t.dwHighDateTime;
    return v.QuadPart / 10000.0;
}

// test (--spare-count, default off): a "spare time" counter for Windows 95/98, where GetProcessTimes gives nothing. A thread at the
// lowest priority (THREAD_PRIORITY_IDLE) adds up batches of 1000 empty loops; it only runs when no other thread of any process wants the processor,
// so the loops per second it reaches are the spare processor time (fewer loops = more processor used by the player). It shares no lock with the
// engine: only this thread writes g_spareBatches, and the report reads it once at exit. Calibrate against a run with no playback (matrix id 43).
volatile unsigned long g_spareBatches = 0;
volatile long g_spareStop = 0;
DWORD g_spareStartTick = 0;
// (test only, same switch): the thread also reads the clock once every 64th batch, so each 64-batch stretch is timed (QueryPerformanceCounter
// ticks). g_spareGroups stretches, g_spareGroupTicks their total, g_spareFastest the shortest (0xFFFFFFFF = none yet). Each is written by this thread only
// (32-bit values, so a read at exit is never torn). The fastest stretch is the counter's speed when nothing interrupts it; total - groups x fastest is the
// time lost to interruptions. The clock reads cost two per 64,000 loops.
volatile unsigned long g_spareGroups = 0;
volatile unsigned long g_spareGroupTicks = 0;
volatile unsigned long g_spareFastest = 0xFFFFFFFFul;
// (test only, --spare-tsc, default off, needs --spare-count): at the same point (every 64th batch) the thread also reads the processor's cycle
// counter (RDTSC) right after the clock read, and stores each stretch's two lengths (clock ticks, cycles) in a table, so the report can show a histogram of
// stretch lengths in both clocks. RDTSC is used only where CPUID says it exists (a 386 and most 486s have no CPUID: "not available"). Off: one flag test per stretch.
volatile long g_spareHistOn = 0;      // --spare-tsc given (set before the thread starts)
volatile long g_spareHaveTsc = 0;     // the CPU has CPUID and its TSC bit (set before the thread starts)
const unsigned long kSpareCap = 131072ul;   // stretches stored (about 170 s at 1.3 ms); more are only counted
unsigned long* g_spareQ = nullptr;    // clock ticks of stretch k
unsigned long* g_spareT = nullptr;    // processor cycles of stretch k (0 without TSC)
volatile unsigned long g_spareN = 0, g_spareOverflow = 0, g_spareCallCycles = 0, g_spareCallMax = 0;   // written by the counter thread only
bool spare_tsc_present(const char** why)
{
#if defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__))
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid_max(0, nullptr) < 1) { *why = "this processor has no CPUID instruction"; return false; }   // __get_cpuid_max tests the CPUID flag itself first
    __get_cpuid(1, &a, &b, &c, &d);
    if (!(d & (1u << 4))) { *why = "CPUID says no time-stamp counter"; return false; }
    return true;
#elif defined(_MSC_VER) && defined(_M_X64)
    int r[4]; __cpuid(r, 1);
    if (!(r[3] & (1 << 4))) { *why = "CPUID says no time-stamp counter"; return false; }
    return true;
#else
    *why = "not an x86 build"; return false;
#endif
}
inline unsigned long long spare_rdtsc()
{
#if defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__))
    unsigned lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
#elif defined(_MSC_VER) && defined(_M_X64)
    return __rdtsc();
#else
    return 0;
#endif
}
DWORD WINAPI spare_counter_thread(LPVOID)
{
    volatile unsigned long sink = 0;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    long long previous = q.QuadPart;
    const bool tscOn = g_spareHistOn != 0, haveTsc = g_spareHaveTsc != 0;
    unsigned long long previousTsc = haveTsc ? spare_rdtsc() : 0;
    unsigned batchInGroup = 0;
    while (!g_spareStop) {
        for (int i = 0; i < 1000; ++i) sink = sink + 1;
        g_spareBatches = g_spareBatches + 1;
        if (++batchInGroup == 64) {
            batchInGroup = 0;
            unsigned long long c0 = 0, c1 = 0;
            if (tscOn && haveTsc) c0 = spare_rdtsc();
            QueryPerformanceCounter(&q);
            if (tscOn && haveTsc) c1 = spare_rdtsc();
            const unsigned long d = (unsigned long)(q.QuadPart - previous);
            previous = q.QuadPart;
            g_spareGroups = g_spareGroups + 1;
            g_spareGroupTicks = g_spareGroupTicks + d;
            if (d < g_spareFastest) g_spareFastest = d;
            if (tscOn) {
                unsigned long dt = 0, call = 0;
                if (haveTsc) {
                    const unsigned long long x = c1 - previousTsc, y = c1 - c0;
                    dt = x > 0xFFFFFFFFull ? 0xFFFFFFFFul : (unsigned long)x;
                    call = y > 0xFFFFFFFFull ? 0xFFFFFFFFul : (unsigned long)y;
                    previousTsc = c1;
                    g_spareCallCycles = g_spareCallCycles + call;   // total cycles spent inside the clock call (32-bit: about 24,000 stretches x a few thousand cycles)
                    if (call > g_spareCallMax) g_spareCallMax = call;
                }
                const unsigned long k = g_spareN;
                if (k < kSpareCap && g_spareQ) { g_spareQ[k] = d; g_spareT[k] = dt; g_spareN = k + 1; }
                else g_spareOverflow = g_spareOverflow + 1;
            }
        }
    }
    return 0;
}
// (test only, --burn-percent N, default off): a known load. A Normal-priority thread keeps the processor busy N % of the wall time: in 1 ms
// slices it spins while its busy time so far is under N % of the time since it started, and Sleep(1)s otherwise, so the average is N % whatever the
// sleep granularity (95/98 sleeps in steps of up to 55 ms unless something asked for 1 ms timer steps; the burst then catches up). The report says what it really burned.
int g_burnPercent = 0;
volatile long g_burnStop = 0;
volatile unsigned long g_burnBusyUs = 0;   // written by the burn thread only
DWORD g_burnStartTick = 0;
DWORD WINAPI burn_thread(LPVOID)
{
    LARGE_INTEGER f, s, t;
    QueryPerformanceFrequency(&f);
    const long long slice = f.QuadPart > 1000 ? f.QuadPart / 1000 : 1;
    QueryPerformanceCounter(&s);
    const long long start = s.QuadPart;
    long long busy = 0;
    volatile unsigned long sink = 0;
    while (!g_burnStop) {
        QueryPerformanceCounter(&t);
        if (busy * 100 < (t.QuadPart - start) * g_burnPercent) {
            const long long begin = t.QuadPart;
            do { for (int i = 0; i < 100; ++i) sink = sink + 1; QueryPerformanceCounter(&t); } while (t.QuadPart - begin < slice && !g_burnStop);
            busy += t.QuadPart - begin;
            g_burnBusyUs = (unsigned long)(busy * 1000000.0 / f.QuadPart);
        } else Sleep(1);
    }
    return 0;
}
bool start_burn_thread(int percent)
{
    g_burnPercent = percent;
    DWORD id = 0;
    HANDLE h = CreateThread(nullptr, 0, burn_thread, nullptr, 0, &id);
    if (!h) return false;
    g_burnStartTick = GetTickCount();
    CloseHandle(h);
    return true;
}
std::string burn_report_text()
{
    g_burnStop = 1;
    const unsigned long ms = GetTickCount() - g_burnStartTick, busyUs = g_burnBusyUs;
    char text[200];
    std::snprintf(text, sizeof(text), "burn_percent_requested=%d\nburn_busy_ms=%.1f\nburn_elapsed_ms=%lu\nburn_percent_actual=%.1f\n", g_burnPercent, busyUs / 1000.0, ms, ms ? busyUs / 10.0 / ms : 0.0);
    return text;
}
const char* g_spareTscWhy = "";
std::string spare_tsc_report_text(unsigned long wallMs, double qpcHz);   // below
bool start_spare_counter()
{
    DWORD id = 0;
    if (g_spareHistOn) {   // (--spare-tsc): the stretch table and the processor check, before the thread exists
        g_spareQ = static_cast<unsigned long*>(std::calloc(kSpareCap, sizeof(unsigned long)));
        g_spareT = static_cast<unsigned long*>(std::calloc(kSpareCap, sizeof(unsigned long)));
        if (!g_spareQ || !g_spareT) { std::free(g_spareQ); std::free(g_spareT); g_spareQ = g_spareT = nullptr; g_spareHistOn = 0; }
        else g_spareHaveTsc = spare_tsc_present(&g_spareTscWhy) ? 1 : 0;
    }
    HANDLE h = CreateThread(nullptr, 0, spare_counter_thread, nullptr, CREATE_SUSPENDED, &id);
    if (!h) return false;
    SetThreadPriority(h, THREAD_PRIORITY_IDLE);   // before it first runs
    g_spareStartTick = GetTickCount();
    midibn::engine::g_wait_stats.on.store(true, std::memory_order_relaxed);   // test: the engine times its waits too
    ResumeThread(h);
    CloseHandle(h);
    return true;
}
std::string spare_report_text()
{
    g_spareStop = 1;
    const unsigned long batches = g_spareBatches;
    const unsigned long ms = GetTickCount() - g_spareStartTick;
    char text[160];
    std::snprintf(text, sizeof(text), "spare_batches_of_1000_loops=%lu\nspare_ms=%lu\nspare_loops_per_s=%.0f\n", batches, ms, ms ? batches * 1000.0 * 1000.0 / ms : 0.0);
    std::string result = text;
    // (test only): the extra lines, written only with --spare-count (this function is only called then).
    LARGE_INTEGER f;
    f.QuadPart = 0;
    QueryPerformanceFrequency(&f);
    const double hz = f.QuadPart > 0 ? (double)f.QuadPart : 1.0;
    const double tickUs = 1000000.0 / hz;
    const unsigned long groups = g_spareGroups, groupTicks = g_spareGroupTicks, fastest = g_spareFastest;
    const bool haveGroups = groups > 0 && fastest != 0xFFFFFFFFul && fastest > 0;
    char more[640];
    std::snprintf(more, sizeof(more),
        "spare_timed_groups_of_64=%lu\nspare_timed_ms=%.3f\nspare_fastest_group_us=%.2f\nspare_fastest_loops_per_s=%.0f\nspare_interrupt_lost_ms=%.3f\n",
        groups, groupTicks * tickUs / 1000.0, haveGroups ? fastest * tickUs : 0.0, haveGroups ? 64000.0 * hz / fastest : 0.0,
        haveGroups ? ((double)groupTicks - (double)groups * fastest) * tickUs / 1000.0 : 0.0);
    result += more;
    const midibn::engine::WaitStats& w = midibn::engine::g_wait_stats;
    const double n = (double)w.timer_waits.load();
    std::snprintf(more, sizeof(more),
        "engine_wait_count=%lld\nengine_timer_wait_count=%lld\nengine_spin_count=%lld\nengine_spin_ms_total=%.3f\nengine_spin_us_max=%.1f\n"
        "engine_wake_err_us_total=%.1f\nengine_wake_err_us_avg=%.2f\nengine_wake_early_us_max=%.1f\nengine_wake_late_us_max=%.1f\n",
        (long long)w.waits.load(), (long long)w.timer_waits.load(), (long long)w.spins.load(), w.spin_total.load() * tickUs / 1000.0,
        w.spin_max.load() * tickUs, w.wake_err.load() * tickUs, n > 0 ? w.wake_err.load() * tickUs / n : 0.0,
        w.early_max.load() * tickUs, w.late_max.load() * tickUs);
    result += more;
    if (g_spareHistOn) result += spare_tsc_report_text(ms, hz);   // only with --spare-tsc
    return result;
}

// (test only): the second-clock lines and the stretch-length histogram. Edges in microseconds; bucket i holds stretches shorter than edge i
// (the last bucket: at least the last edge). Each clock's lengths are put in microseconds: the clock's ticks by the clock's frequency, the cycle counter's
// cycles by its rate, which is not known in advance and is taken as (all cycles of the timed stretches) / (the run's length on the tick clock, GetTickCount).
std::string spare_tsc_report_text(unsigned long wallMs, double qpcHz)
{
    std::string r;
    char b[400];
    const unsigned long n = g_spareN, over = g_spareOverflow;
    const bool have = g_spareHaveTsc != 0;
    std::snprintf(b, sizeof(b), "spare_tsc=%s%s\nspare_tsc_stretches_stored=%lu\nspare_tsc_stretches_not_stored=%lu\n", have ? "available" : "not available: ", have ? "" : g_spareTscWhy, n, over);
    r += b;
    static const double edges[6] = { 400.0, 800.0, 1200.0, 1400.0, 2000.0, 10000.0 };
    r += "spare_hist_edges_us=400,800,1200,1400,2000,10000 (buckets: below 400, 400-800, 800-1200, 1200-1400, 1400-2000, 2000-10000, 10000 or more)\n";
    if (n == 0) return r;
    double sumQ = 0, sumT = 0, minQ = 1e300, minT = 1e300;
    for (unsigned long k = 0; k < n; ++k) {
        sumQ += g_spareQ[k]; sumT += g_spareT[k];
        if (g_spareQ[k] < minQ) minQ = g_spareQ[k];
        if (g_spareT[k] && g_spareT[k] < minT) minT = g_spareT[k];
    }
    const double qUs = 1000000.0 / qpcHz;                              // microseconds per clock tick
    const double tscHzQ = (have && sumQ > 0) ? sumT / (sumQ / qpcHz) : 0.0;   // the same, from the clock under test (compare: a wrong clock shows here)
    // from the tick clock only when every stretch was stored (else the stored part is shorter than the run: the clock under test's rate is used and the line says so)
    const bool tickBasis = over == 0;
    const double tscHz = !have ? 0.0 : (tickBasis ? (wallMs ? sumT * 1000.0 / wallMs : 0.0) : tscHzQ);   // cycles per second
    r += std::string("spare_tsc_rate_basis=") + (tickBasis ? "tick clock" : "performance counter (stretch table was full)") + "\n";
    const double tUs = tscHz > 0 ? 1000000.0 / tscHz : 0.0;
    unsigned long hq[7] = { 0 }, ht[7] = { 0 }, shortQ = 0, longQ = 0;
    for (unsigned long k = 0; k < n; ++k) {
        const double uq = g_spareQ[k] * qUs, ut = g_spareT[k] * tUs;
        int i = 0; while (i < 6 && uq >= edges[i]) ++i; ++hq[i];
        if (have && tUs > 0) {
            i = 0; while (i < 6 && ut >= edges[i]) ++i; ++ht[i];
            if (uq < 0.8 * ut) ++shortQ; else if (uq > 1.25 * ut) ++longQ;
        }
    }
    std::snprintf(b, sizeof(b), "spare_hist_clock_us=%lu,%lu,%lu,%lu,%lu,%lu,%lu\n", hq[0], hq[1], hq[2], hq[3], hq[4], hq[5], hq[6]);
    r += b;
    std::snprintf(b, sizeof(b), "spare_stretch_clock_min_us=%.2f\nspare_stretch_clock_avg_us=%.2f\n", minQ * qUs, sumQ * qUs / n);
    r += b;
    if (have && tUs > 0) {
        std::snprintf(b, sizeof(b), "spare_hist_cycles_us=%lu,%lu,%lu,%lu,%lu,%lu,%lu\n", ht[0], ht[1], ht[2], ht[3], ht[4], ht[5], ht[6]);
        r += b;
        std::snprintf(b, sizeof(b),
            "spare_tsc_hz_from_tick_clock=%.0f\nspare_tsc_hz_from_perf_counter=%.0f\nspare_stretch_cycles_min=%.0f\nspare_stretch_cycles_avg=%.0f\nspare_stretch_cycles_min_us=%.2f\nspare_stretch_cycles_avg_us=%.2f\n"
            "spare_stretches_clock_under_0_8_of_cycles=%lu\nspare_stretches_clock_over_1_25_of_cycles=%lu\nspare_clock_call_cycles_avg=%.0f\nspare_clock_call_cycles_max=%lu\n",
            tickBasis ? tscHz : 0.0, tscHzQ, minT, sumT / n, minT * tUs, sumT * tUs / n, shortQ, longQ, (double)g_spareCallCycles / n, (unsigned long)g_spareCallMax);
        r += b;
    }
    return r;
}

void write_report(const std::wstring& path, DWORD startTick, const std::string& notes)
{
    FILETIME creation, exit, kernel, user, pkernel, puser;
    GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user);
    GetProcessTimes(GetCurrentProcess(), &creation, &exit, &pkernel, &puser);
    char head[160];
    int headLength = std::snprintf(head, sizeof(head), "wall_ms=%lu\nui_thread_cpu_ms=%.1f\nprocess_cpu_ms=%.1f\n",
        static_cast<unsigned long>(GetTickCount() - startTick), filetime_ms(kernel) + filetime_ms(user), filetime_ms(pkernel) + filetime_ms(puser));
    const std::string text = std::string(head, static_cast<size_t>(headLength)) + notes;
    const int length = static_cast<int>(text.size());
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(file, text.data(), static_cast<DWORD>(length), &written, nullptr);
    CloseHandle(file);
}

// a song typed by its bare name can begin with "--"; it is a song then, not an unknown option (it was passed over without a word).
bool names_a_song(const std::wstring& argument)
{
    const size_t dot = argument.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    const wchar_t* ending = argument.c_str() + dot;
    return _wcsicmp(ending, L".mid") == 0 || _wcsicmp(ending, L".midi") == 0 || _wcsicmp(ending, L".rmi") == 0 || _wcsicmp(ending, L".kar") == 0 || _wcsicmp(ending, L".zip") == 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    // Start-up timing for --report (DD-055): raw performance-counter readings, comparable with a reading the
    // launching script takes just before it starts the process (the counter is system-wide).
    LARGE_INTEGER entryCounter = {}, createdCounter = {}, idleCounter = {};
    QueryPerformanceCounter(&entryCounter);
    midibn::ui::startup_mark("entry");
    midibn::ui::TestOptions options;
    bool windowFixture = false;
    bool spareCount = false;
    int burnPercent = 0;   // test (--burn-percent), 0 = off
    std::wstring reportFile;
    int argc = 0;
    LPWSTR* const argvFromWindows = CommandLineToArgvW(GetCommandLineW(), &argc);
    LPWSTR* argv = argvFromWindows;
    // Tests (Windows 98 trial 13, RUN-7): "@FILE" stands for the arguments written in FILE, one per line (blank lines and lines
    // starting with # skipped, spaces at both ends removed). Windows 95/98's batch files cut command lines at 127 characters.
    std::vector<std::wstring> expandedArgs;
    std::vector<LPWSTR> expandedPtrs;
    for (int i = 0; argv && i < argc; ++i) {
        if (i > 0 && argv[i][0] == L'@' && argv[i][1]) {
            if (FILE* f = _wfopen(argv[i] + 1, L"rb")) {
                char line[1024];
                while (std::fgets(line, sizeof line, f)) {
                    std::string s(line);
                    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
                    size_t b = s.find_first_not_of(" \t");
                    if (b == std::string::npos || s[b] == '#') continue;
                    s = s.substr(b);
                    const int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
                    std::wstring w(n > 0 ? static_cast<size_t>(n) : 1u, L'\0');
                    if (n > 0) MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], n);
                    w.resize(wcslen(w.c_str()));
                    expandedArgs.push_back(w);
                }
                std::fclose(f);
                continue;
            }
        }
        expandedArgs.push_back(argv[i]);
    }
    for (std::wstring& a : expandedArgs) expandedPtrs.push_back(&a[0]);
    if (argv) { argc = static_cast<int>(expandedPtrs.size()); argv = expandedPtrs.data(); }
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring argument = argv[i];
        bool hasValue = i + 1 < argc;
        if (argument == L"--auto-close-ms" && hasValue) options.auto_close_ms = _wtoi(argv[++i]);
        else if (argument == L"--timer-mode" && hasValue) {   // Timer mode for this run (not saved)
            const std::wstring w = argv[++i];
            midibn::app::TimerMode mode;
            if (midibn::app::timer_mode_from_word(std::string(w.begin(), w.end()), mode)) options.timer_mode = static_cast<int>(mode);
        }
        else if (argument == L"--close-when-done") {   // optional MS (default 2500) after Playback becomes Completed
            options.close_when_done_ms = 2500;
            if (hasValue && argv[i + 1][0] >= L'0' && argv[i + 1][0] <= L'9') options.close_when_done_ms = _wtoi(argv[++i]);
            if (options.close_when_done_ms < 1) options.close_when_done_ms = 1;
        }
        else if (argument == L"--fm-lag-trace") { midibn_fm_lag_trace = 1; g_test_switches += " fm-lag-trace"; }   // test: the lag over time in --report (main_window.cpp)
        else if (argument == L"--fm-sound-priority" && hasValue) { midibn_fm_sound_priority = _wtoi(argv[++i]); g_test_switches += " fm-sound-priority=" + std::to_string(midibn_fm_sound_priority); }   // test: the built-in synths' sound thread priority (-2..2, 15 = time critical); default HIGHEST
        else if (argument == L"--open" && hasValue) options.open_file = argv[++i];
        else if (argument == L"--play") options.play = true;
        else if (argument == L"--play-sonivox") { options.play = true; options.play_sonivox = true; }   // 98 trial 13 (RUN-7): play on the built-in synth
        else if (argument == L"--play-kdmapi") { options.play = true; options.play_kdmapi = true; }   // play with the KDMAPI tick from the settings file (never a fallback)
        else if (argument == L"--start-ms" && hasValue) options.start_ms = _wtoi(argv[++i]);   // with --play, begin at this song time
        else if (argument == L"--no-pixel-font") midibn::ui::set_pixel_font_disabled(true);   // test pictures: 50 % without the pixel font
        else if (argument == L"--play-builtin-synth" && hasValue) { options.play = true; options.play_builtin_synth = argv[++i]; }
        else if (argument == L"--midiout-match" && hasValue) { options.play = true; options.midiout_match = argv[++i]; g_test_switches += " midiout-match"; }   // test (Trial 20): play on the first MIDI Out device whose name contains TEXT (case-insensitive)
        else if (argument == L"--force-large-warning") options.force_large_warning = true;
        else if (argument == L"--force-large-warning-32") { options.force_large_warning = true; options.force_large_risk = true; }
        else if (argument == L"--rate" && hasValue) options.select_rate = _wtoi(argv[++i]);
        else if (argument == L"--scale" && hasValue) options.scale_percent = _wtoi(argv[++i]);
        else if (argument == L"--width" && hasValue) options.client_width = _wtoi(argv[++i]);
        else if (argument == L"--work-width" && hasValue) options.sim_work_width = _wtoi(argv[++i]);
        else if (argument == L"--show-hit-rects") options.show_menu_hit = true;
        else if (argument == L"--hit-rects-old") options.old_caption_band = true;
        else if (argument == L"--position" && hasValue) {
            std::wstring xy = argv[++i];
            size_t comma = xy.find(L',');
            if (comma != std::wstring::npos) {
                options.has_position = true;
                options.position_x = _wtoi(xy.substr(0, comma).c_str());
                options.position_y = _wtoi(xy.substr(comma + 1).c_str());
            }
        }
        else if (argument == L"--refresh-ms" && hasValue) options.refresh_ms = _wtoi(argv[++i]);
        else if (argument == L"--pace" && hasValue) {
            std::wstring mode = argv[++i];
            options.pace_mode = mode == L"display" ? 1 : mode == L"timer" ? 2 : 0;
        }
        else if (argument == L"--pace-max-hz" && hasValue) options.pace_max_hz = _wtoi(argv[++i]);
        else if (argument == L"--pace-hz" && hasValue) options.pace_hz = _wtoi(argv[++i]);
        else if (argument == L"--adaptive-display" && hasValue) options.adaptive_display = std::wstring(argv[++i]) != L"off";
        else if (argument == L"--display-tier" && hasValue) options.display_fixed_tier = _wtoi(argv[++i]);
        else if (argument == L"--display-cost-us" && hasValue) {
            std::wstring spec = argv[++i];
            options.display_cost_us = _wtoi(spec.c_str());
            size_t comma = spec.find(L',');
            if (comma != std::wstring::npos) options.display_stats_cost_us = _wtoi(spec.c_str() + comma + 1);
        }
        else if (argument == L"--display-budget-pct" && hasValue) options.display_budget_permille = static_cast<int>(_wtof(argv[++i]) * 10.0);
        else if (argument == L"--display-pretend-behind" && hasValue) {
            std::wstring spec = argv[++i];
            options.display_behind_after_ms = _wtoi(spec.c_str());
            size_t comma = spec.find(L',');
            if (comma != std::wstring::npos) options.display_behind_until_ms = _wtoi(spec.c_str() + comma + 1);
        }
        else if (argument == L"--display-cost-for-ms" && hasValue) options.display_cost_for_ms = _wtoi(argv[++i]);
        else if (argument == L"--display-paint-all") options.display_paint_all = true;
        else if (argument == L"--popup-shot" && hasValue) options.popup_file = argv[++i];
        else if (argument == L"--borderless" && hasValue) options.borderless_style = _wtoi(argv[++i]);
        else if (argument == L"--sysmenu-shot" && hasValue) options.sysmenu_shot_file = argv[++i];   // pictures
        else if (argument == L"--sysmenu-shot-maximized") options.sysmenu_shot_maximized = true;
        else if (argument == L"--sysmenu-shot-keys" && hasValue) options.sysmenu_shot_keys = argv[++i];
        else if (argument == L"--overlay-shown") options.overlay_shown = true;   // test pictures: Auto-hide overlay buttons shown
        else if (argument == L"--channels-shot" && hasValue) options.channels_shot_file = argv[++i];
        else if (argument == L"--screenshot" && hasValue) options.screenshot_file = argv[++i];
        else if (argument == L"--stats-sample") options.stats_sample = 1;   // test pictures
        else if (argument == L"--stats-sample-wide") options.stats_sample = 2;   // the same, with wide figures (a song over 100 minutes)
        else if (argument == L"--window-shot" && i + 2 < argc) { options.shot_kind = argv[i + 1]; options.channels_shot_file = argv[i + 2]; i += 2; }   // pictures: analysis, routing, paced, about, speed
        else if (argument == L"--sonivox-shot" && hasValue) { options.channels_shot_file = argv[++i]; options.shot_sonivox = true; }   // pictures
        else if (argument == L"--sonivox-hold") options.shot_sonivox_hold = true;   // test: the Sonivox window stays open after its picture
        else if (argument == L"--sonivox-shot-scroll" && hasValue) options.shot_sonivox_scroll = _wtoi(argv[++i]);   // the Sonivox picture scrolled down this many pixels
        else if (argument == L"--screenshot-delay-ms" && hasValue) options.screenshot_delay_ms = _wtoi(argv[++i]);
        else if (argument == L"--report" && hasValue) reportFile = argv[++i];
        else if (argument == L"--thread-report" && hasValue) options.thread_report_file = argv[++i];
        else if (argument == L"--thread-report-delay-ms" && hasValue) options.thread_report_delay_ms = _wtoi(argv[++i]);
        else if (argument == L"--affinity" && hasValue) {
            DWORD_PTR mask = static_cast<DWORD_PTR>(wcstoull(argv[++i], nullptr, 16));
            if (mask != 0) SetProcessAffinityMask(GetCurrentProcess(), mask);
        }
        else if (argument == L"--direct-check" && hasValue) {   // test: stand-in for the Direct WinMM check (usable | own-driver); default: the real check
            std::wstring mode = argv[++i];
            options.direct_check_standin = mode == L"own-driver" ? 1 : mode == L"usable" ? 2 : mode == L"own-driver-late" ? 3 : 0;
        }
        else if (argument == L"--open-timing" && hasValue) midibn::win32::SynthUi::set_open_timing(argv[++i]);   // test: synth window opening steps to FILE
        else if (argument == L"--no-window-labels") midibn::win32::SynthUi::set_separate_labels();   // test
        else if (argument == L"--test-screen-reader" && hasValue) { const std::wstring v = argv[++i]; midibn::win32::SynthUi::set_screen_reader_test(v == L"late" ? 2 : v == L"on" ? 1 : 0); }   // test
        else if (argument == L"--test-screen-reader-on") midibn::win32::SynthUi::set_screen_reader_test(1);   // test: one word, for the 9x batch files
        else if (argument == L"--test-no-oleacc") midibn::win32::SynthUi::set_no_oleacc_test();   // test
        else if (argument == L"--classic-look") {   // test: this process only, no visual styles (as Windows 98/2000 or the classic theme); no system setting
            if (HMODULE ux = LoadLibraryW(L"uxtheme.dll")) {
                typedef void (WINAPI* SetPropsFn)(DWORD);
                if (SetPropsFn set_props = reinterpret_cast<SetPropsFn>(GetProcAddress(ux, "SetThemeAppProperties"))) set_props(0);
            }
        }
        else if (argument == L"--sonivox-in-use") midibn::win32::SynthUi::force_sonivox_in_use();   // test (pictures): not greyed, no sound played
        else if (argument == L"--open-no-animation")midibn::win32::SynthUi::set_open_no_animation();   // test: the same without Windows' open animation
        else if (argument == L"--status-line-test" && hasValue) {   // test (pictures): busy | slow | gaps | lost added to the synth page's figures
            std::wstring mode = argv[++i];
            midibn::win32::SynthUi::set_status_test(mode == L"busy" ? 1 : mode == L"slow" ? 2 : mode == L"gaps" ? 3 : mode == L"lost" ? 4 : 0);
        }
        else if (argument == L"--sound-lost-test" && hasValue) {   // test (pictures): a synth's sound output counts as lost for the first N ms
            static midibn::synths::SinkReopener stand_in;   // never started: only its "lost" report is used
            const int ms = _wtoi(argv[++i]);
            stand_in.note_lost(true);
            std::thread([ms] { Sleep(static_cast<DWORD>(ms)); stand_in.note_lost(false); }).detach();
        }
#ifdef MIDIBN_HAVE_WASAPI_SINK
        else if (argument == L"--sound-gaps-test" && hasValue) midibn::synths::WasapiSink::set_gap_every_ms_for_tests(_wtoi(argv[++i]));   // test: a made-up sound gap every N ms
#endif
        else if (argument == L"--engine-catchup" && hasValue) {   // test: Wait mode's "evenly later" catch-up, PCT[,MAX_MS] (default max 1000 ms); 0 = off
            const std::wstring spec = argv[++i];
            const size_t comma = spec.find(L',');
            const int pct = _wtoi(spec.c_str()), maxMs = comma != std::wstring::npos ? _wtoi(spec.c_str() + comma + 1) : 1000;
            midibn::engine::set_test_engine_catchup(pct, maxMs);
            if (pct > 0 && maxMs > 0) g_test_switches += " engine-catchup=" + std::to_string(pct) + "%," + std::to_string(maxMs) + "ms";
        }
        else if (argument == L"--spare-count") { spareCount = true; g_test_switches += " spare-count"; }   // test, default off: the idle-priority spare-time counter (see spare_counter_thread)
        else if (argument == L"--spare-tsc") { g_spareHistOn = 1; g_test_switches += " spare-tsc"; }   // test, default off, used with --spare-count
        else if (argument.compare(0, 15, L"--burn-percent=") == 0 || (argument == L"--burn-percent" && hasValue)) {   // test, default off: a known load
            const int p = argument.compare(0, 15, L"--burn-percent=") == 0 ? _wtoi(argument.c_str() + 15) : _wtoi(argv[++i]);
            burnPercent = p < 0 ? 0 : p > 95 ? 95 : p;
            if (burnPercent > 0) g_test_switches += " burn-percent=" + std::to_string(burnPercent);
        }
        else if (argument == L"--one-clock-read") {   // test, default off: an immediate burst reuses the song clock's reading instead of reading the clock again (not with Output-paced on)
            midibn::engine::set_test_one_clock_read(true);
            g_test_switches += " one-clock-read";
        }
#ifdef MIDIBN_WIN98_BUILD
        else if (argument == L"--write-test-voices" && hasValue) {   // trial 14 RUN-7: voice limit from the processor, then exit
            const std::wstring path = argv[++i];
            if (argvFromWindows) LocalFree(argvFromWindows);
            return write_test_voices(path);
        }
        else if (argument == L"--bench-sonivox" && i + 2 < argc) {   // Sonivox render benchmark FILE.MID OUT.TXT [voices list] [budget s] [song s], then exit
            const std::wstring song = argv[i + 1], out = argv[i + 2];
            const std::wstring list = i + 3 < argc ? argv[i + 3] : L"";
            const int budget = i + 4 < argc ? _wtoi(argv[i + 4]) : 600;
            const double song_s = i + 5 < argc ? _wtof(argv[i + 5]) : 0.0;
            const int family = w98_cpu_family();
            const std::string cpu = family == 0 ? "486 (no CPUID instruction)" : family == 3 ? "386 (no AC flag)" : family == 4 ? "486 (family 4)"
                                  : family == 5 ? "Pentium (family 5)" : "Pentium Pro or later (family 6 or higher)";
            const int rc = w98_bench_sonivox(song, out, cpu, list, budget > 0 ? budget : 600, song_s);
            if (argvFromWindows) LocalFree(argvFromWindows);
            return rc;
        }
#endif
        else if (argument == L"--pacer-priority-low") { midibn::ui::set_test_pacer_priority_low(true); g_test_switches += " pacer-priority-low"; }   // 98 trial 13 test: the redraw pacer thread below Normal priority
        else if (argument == L"--ui-priority-low") { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); g_test_switches += " ui-priority-low"; }   // 98 trial 13 test: the window (UI) thread below Normal priority
        else if (argument == L"--force-one-core") midibn::win32::set_force_one_physical_core(true);   // test: act as a one-core PC (shows the yield menu item)
        else if (argument == L"--paint-priority-low") { midibn::ui::set_paint_priority_low(true); g_test_switches += " paint-priority-low"; }   // test: Below Normal only while painting
        else if (argument == L"--paint-cache") { midibn::ui::set_paint_cache(true); g_test_switches += " paint-cache"; }                  // test: keep paint bitmap and brushes
#ifdef MIDIBN_WIN98_BUILD
        else if (argument == L"--midiout-log") {
            w98midiout::enable(&midibn::win32::few_cpu_slice_milliseconds, &midibn::win32::behind_yield_count);
            w98midiout::set_header_readers(&midibn::win32::few_cpu_yield_milliseconds_reported, &midibn::engine::test_engine_catchup_percent,
                                           &midibn::engine::test_engine_catchup_max_ms);   // the header shows both settings
            g_test_switches += " midiout-log";
        }   // test (Trial 20): midiout-timing.txt
#endif
        else if (argument == L"--few-cpu-slice" && hasValue) {   // test (Trial 20): the yield keeps Above Normal and naps 1 ms per MS behind
            const int sliceMs = _wtoi(argv[++i]);
            midibn::win32::set_few_cpu_slice(sliceMs);
            if (sliceMs >= 0) g_test_switches += " few-cpu-slice=" + std::to_string(sliceMs);
        }
        else if (argument == L"--classic-caption") midibn::ui::set_caption_visual_styles_override(0);   // test: strips as on a classic-theme system
        else if (argument == L"--few-cpu" && hasValue) {
            std::wstring spec = argv[++i];
            if (spec.find(L"normal") != std::wstring::npos) options.few_cpu_normal = 1;
            size_t y = spec.find(L"yield=");
            if (y != std::wstring::npos) options.few_cpu_yield_ms = _wtoi(spec.c_str() + y + 6);
            size_t nap = spec.find(L"nap=");
            if (nap != std::wstring::npos) { options.few_cpu_yield_ms = _wtoi(spec.c_str() + nap + 4); midibn::win32::set_few_cpu_nap(true); }
        }
        else if (argument == L"--settings" && hasValue) options.settings_path = argv[++i];
        else if (argument == L"--synth-settings" && hasValue) {   // tests (98 trial 13 RUN-7): the synth settings file, made absolute
            wchar_t full[MAX_PATH * 2] = {};
            const DWORD n = GetFullPathNameW(argv[++i], MAX_PATH * 2, full, nullptr);
            midibn::win32::SynthUi::set_settings_file_for_tests(n > 0 && n < MAX_PATH * 2 ? std::wstring(full) : std::wstring(argv[i]));
        }
        else if (argument == L"--synth-set" && hasValue) {   // tests (98 trial 13 RUN-7): one synth setting, "key=value" or "key value" (ASCII)
            auto ascii = [](const wchar_t* w) { std::string s; for (; *w; ++w) s += static_cast<char>(*w < 128 ? *w : '?'); return s; };
            std::string kv = ascii(argv[++i]);
            const size_t eq = kv.find('=');
            if (eq != std::string::npos && eq > 0) midibn::win32::SynthUi::add_setting_for_tests(kv.substr(0, eq), kv.substr(eq + 1));
            else if (eq == std::string::npos && i + 1 < argc) midibn::win32::SynthUi::add_setting_for_tests(kv, ascii(argv[++i]));
        }
        else if (argument == L"--no-settings") options.no_settings = true;
        else if (argument == L"--settings-change") options.settings_change = true;
        else if (argument == L"--settings-appdata" && hasValue) { midibn::win32::set_appdata_override_for_tests(argv[++i]); options.settings_default = true; }
        else if (argument == L"--selftest" && hasValue) { options.selftest = true; options.result_file = argv[++i]; }
        else if (argument == L"--selftest-marks" && hasValue) { options.selftest_marks = argv[++i]; }   // P21-386FRZ
        else if (argument == L"--stay-in-back") midibn::back::set_stay_in_back(true);   // a test tool's start that must never take the keyboard (stay_in_back.h)
        else if (argument == L"--native-window-monitor-fixture") windowFixture = true;
        else if (argument == L"--native-process-monitor-fixture") {
            LocalFree(argvFromWindows);
            return run_process_monitor_fixture();
        }
        else if (options.open_file.empty() && (argument.compare(0, 2, L"--") != 0 || names_a_song(argument))) options.open_file = argument;
    }
    if (argvFromWindows) LocalFree(argvFromWindows);
    // the screen-copy modes (--screenshot, --channels-shot, --window-shot, --sonivox-shot) open windows and dialogs only to
    // photograph them, so they stay in the back like the self-test (stay_in_back.h; project decision of 12-10: test launches were "stealing
    // focus from my typing every time"). The menu pictures (--popup-shot, --sysmenu-shot) are not included: an open menu needs the
    // foreground, so those run on the hidden desktop.
    if (!options.screenshot_file.empty() || !options.channels_shot_file.empty()) midibn::back::set_stay_in_back(true);
    options.record_refresh = !reportFile.empty();
    {   // test switch, default off: a processor cost per message on output None (null_output.h)
        wchar_t cost[16] = {};
        if (GetEnvironmentVariableW(L"MIDIBN_TEST_NONE_COST_NS", cost, 16) > 0 && _wtoi(cost) > 0)
            midibn::platform::NoneMidiOutput::test_cost_ns() = _wtoi(cost);
    }
    midibn::win32::set_few_cpu_policy(options.few_cpu_normal != 0, options.few_cpu_yield_ms);   // default off

#ifdef MIDIBN_WIN98_BUILD
    {   // project decision): the processor
        // class picks the automatic "Mono (faster)" / "16,000 Hz (faster, duller)" defaults before any setting is read. A decision made on
        // the user's behalf from Trial 20 section 4: 386 both on, 486 16,000 Hz on, Pentium and later both off. MB_FORCE_386 = test override.
        const int family = w98_cpu_family();
        char tmp[8];
        const bool is386 = family == 3 || GetEnvironmentVariableA("MB_FORCE_386", tmp, sizeof tmp) != 0;
        midibn::android::SynthSettings::speed_cpu_class().store(is386 ? 3 : (family == 0 || family == 4) ? 4 : 5);
    }
    {
        const std::string line = std::string("test switches on:") + (g_test_switches.empty() ? " none" : g_test_switches)
            + (midibn_sonivox_lean_build == 2 ? "; Sonivox: lean 2 (per-voice filter off; silent blocks and steady volume skipped in the final mix)"
               : midibn_sonivox_lean_build ? "; Sonivox: lean (per-voice filter off)" : "; Sonivox: standard")
            + "; processor class " + std::to_string(midibn::android::SynthSettings::speed_cpu_class().load()) + " (P21-SVLITE automatic speed defaults)\r\n";
        w98_log_file("boot.txt", line.c_str(), false);
    }
#endif
    if (windowFixture) return run_window_fixture(instance, show, options.auto_close_ms);
    midibn::ui::prefetch_output_devices();   // DD-057: the device list is built while the window is created

    DWORD startTick = GetTickCount();
    if (spareCount && !start_spare_counter()) spareCount = false;   // test (no thread: no figure in the report)
    if (burnPercent > 0 && !start_burn_thread(burnPercent)) burnPercent = 0;   // test (no thread: no burn_ lines in the report)
    midibn::ui::MainWindow::register_class(instance);
    midibn::ui::startup_mark("classes");
    midibn::ui::MainWindow window;
    midibn::ui::startup_mark("object");
    if (options.selftest) {
        // the self-test plays a fixture, so it needs --open FILE; without one it used to wait forever.
        if (options.open_file.empty() && options.settings_path.empty() && !options.settings_default) {
            const char* msg = "--selftest needs a MIDI file to play: add --open FILE (nothing was run).\r\n";
            std::fputs(msg, stderr);
            if (!options.result_file.empty()) {
                if (FILE* f = _wfopen(options.result_file.c_str(), L"wb")) { std::fputs(msg, f); std::fclose(f); }
            }
            return 2;
        }
        midibn::ui::TestOptions quiet = options;
        quiet.auto_close_ms = 0;
        midibn::back::set_stay_in_back(true);   // the self-test never takes the keyboard from the person at the PC (stay_in_back.h)
        if (!window.create(instance, SW_SHOWNOACTIVATE, quiet)) return 1;
        int code = window.run_selftest();
        DestroyWindow(window.hwnd());
        return code;
    }
    if (!window.create(instance, show, options)) return 1;
    if (!reportFile.empty()) QueryPerformanceCounter(&createdCounter);

    MSG message;
    double busy[3] = { 0, 0, 0 };
    long count[3] = { 0, 0, 0 };
    DWORD lastTimerTick = GetTickCount();
    for (;;) {
        // First idle: the window is shown and painted and the message queue is empty (only with --report).
        if (!reportFile.empty() && idleCounter.QuadPart == 0 && !PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE))
            QueryPerformanceCounter(&idleCounter);
        // Windows hands out WM_TIMER only when the queue holds no posted message and no paint request. When the
        // drawing is slower than the display pacer (the overloaded 386: every update takes longer than a pacer tick), a pacer message
        // is always waiting, so no timer of this thread (the safety close, the "Sound output stopped" line, popups) ever fires.
        // A request limited to WM_TIMER is answered from the timers alone, so one that has been due for 50 ms or more is served here.
        // Nothing changes while the PC keeps up: the normal timers arrive through GetMessage and reset the 50 ms count.
        bool haveTimer = false;
        if (GetTickCount() - lastTimerTick >= 50) haveTimer = PeekMessageW(&message, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE) != 0;
        // PeekMessage hands out WM_QUIT whatever the filter (documented), so a quit taken here ends the loop like GetMessage's 0
        // (seen 12-15 on the 9x VMs: the window closed but the player never reached its report and exit).
        // the 9x player's code layout matters on the 386 VM. The first form of this check moved every later function
        // 16 bytes and put an instruction in fm_rows across a 4 KB page boundary; the 386 VM then crashed at start with an access
        // violation at exactly that instruction (midibn9x-crash.txt 12-15). This one-test form was meant to keep the layout unchanged but
        // did not (later code moved 32 bytes; that fm_rows instruction now lies inside one page). The layout hazard itself is still open.
        if (haveTimer ? message.message == WM_QUIT : GetMessageW(&message, nullptr, 0, 0) <= 0) break;
        if (message.message == WM_TIMER) lastTimerTick = GetTickCount();
        if (window.pre_translate(&message)) continue;
        LARGE_INTEGER t0 = {}, t1;
        QueryPerformanceCounter(&t0);
        if (!window.hwnd() || !IsDialogMessageW(window.hwnd(), &message)) {
            midibn::ui::PaintPriorityScope lowered(message.message == WM_PAINT);   // (test switch --paint-priority-low)
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        QueryPerformanceCounter(&t1);
        window.note_dispatch(message, t1.QuadPart - t0.QuadPart);   // adaptive display rate: painting is metered
        if (!reportFile.empty()) {
            int slot = message.message == WM_TIMER ? 0 : message.message == WM_PAINT ? 1 : 2;
            busy[slot] += static_cast<double>(t1.QuadPart - t0.QuadPart);
            ++count[slot];
        }
    }
    if (!reportFile.empty()) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        char extra[640];
        int used = std::snprintf(extra, sizeof(extra), "timer_ms=%.1f (%ld)\npaint_ms=%.1f (%ld)\nother_ms=%.1f (%ld)\n", busy[0] * 1000.0 / f.QuadPart,
            count[0], busy[1] * 1000.0 / f.QuadPart, count[1], busy[2] * 1000.0 / f.QuadPart, count[2]);
        // Start-up (DD-055): counter readings at entry to wWinMain, after the window was created and shown, and at the
        // first idle moment, with the counter frequency; the derived milliseconds are entry -> created and entry -> idle.
        std::snprintf(extra + used, sizeof(extra) - static_cast<size_t>(used),
            "qpc_frequency=%lld\nqpc_entry=%lld\nqpc_created=%lld\nqpc_idle=%lld\nstartup_create_ms=%.2f\nstartup_idle_ms=%.2f\n",
            f.QuadPart, entryCounter.QuadPart, createdCounter.QuadPart, idleCounter.QuadPart,
            (createdCounter.QuadPart - entryCounter.QuadPart) * 1000.0 / f.QuadPart,
            idleCounter.QuadPart ? (idleCounter.QuadPart - entryCounter.QuadPart) * 1000.0 / f.QuadPart : -1.0);
        write_report(reportFile, startTick, window.run_report() + extra + (spareCount ? spare_report_text() : std::string()) + (burnPercent > 0 ? burn_report_text() : std::string()) + midibn::ui::startup_marks_text());
    }
    midibn::win32::SynthUi::finish_synth_jobs();   // a sound bank still loading when the window closed is saved as chosen
    midibn::ui::paint_cache_release();   // free the paint cache ourselves, never left to Windows 95's exit clean-up
    if (!window.open_failure().empty()) return 1;   // an automated run whose --open file did not open fails
    return static_cast<int>(message.wParam);
}
