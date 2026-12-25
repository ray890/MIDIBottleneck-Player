// Windows 9x programs: "--bench-wake <result file>" (blueprint item W1). Measures how precisely Windows
// (or the emulator under it) wakes a waiting thread, and writes plain text, one block per item, in microseconds (median, 95th
// percentile, maximum, count). It answers: is the 62.5 ms sound-thread wake of Windows 98 Windows itself or the emulator, what
// is the smallest useful FM buffer, and can a thread model that waits on events work on 9x.
// Needs no sound card (a missing wave device is written as "no wave device" and the run carries on). Changes nothing on the PC
// (timeBeginPeriod is undone at the end). About 25 seconds. Everything Windows 95 might lack is looked up with GetProcAddress.
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" int w98_clock_summary(char* out, int size);   // w98_clock.cpp
extern "C" int w98_cpu_family();                          // w98_clock.cpp

namespace {

const int kMax = 60000;          // samples kept per item
long long g_s[kMax];
volatile LONG g_n = 0;
FILE* g_out = nullptr;
double g_hz = 0;                  // counter ticks per second (QPC, through the program's own shim)

long long qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
long long to_us(long long ticks) { return static_cast<long long>(static_cast<double>(ticks) * 1000000.0 / g_hz); }

int cmp(const void* a, const void* b)
{
    long long x = *static_cast<const long long*>(a), y = *static_cast<const long long*>(b);
    return x < y ? -1 : (x > y ? 1 : 0);
}

void add(long long us) { LONG i = InterlockedIncrement(const_cast<LONG*>(&g_n)) - 1; if (i < kMax) g_s[i] = us; }
void reset() { g_n = 0; }

// One block: median / 95th percentile / maximum / count over the samples collected (all in microseconds, or "unit").
void report(const char* title, const char* what, const char* unit = "us")
{
    long n = g_n; if (n > kMax) n = kMax;
    fprintf(g_out, "[%s]\n%s\n", title, what);
    if (n < 1) { fprintf(g_out, "count=0 (no samples)\n\n"); fflush(g_out); return; }
    qsort(g_s, static_cast<size_t>(n), sizeof(long long), cmp);
    fprintf(g_out, "median_%s=%lld\np95_%s=%lld\nmax_%s=%lld\nmin_%s=%lld\ncount=%ld\n\n", unit, g_s[n / 2], unit,
            g_s[(n * 95) / 100 >= n ? n - 1 : (n * 95) / 100], unit, g_s[n - 1], unit, g_s[0], n);
    fflush(g_out);
    printf("%s: median %lld p95 %lld max %lld (%s, n=%ld)\n", title, g_s[n / 2], g_s[(n * 95) / 100 >= n ? n - 1 : (n * 95) / 100], g_s[n - 1], unit, n);
}

// ---- clocks: the step each clock moves in (spin until the value changes, 60 times, at most 1.5 s each)
void clock_steps()
{
    reset();
    {   // QPC: the smallest step between two different readings (5000 pairs)
        long long prev = qpc();
        for (int i = 0; i < 5000; ++i) { long long t = qpc(); if (t != prev) { add(to_us(t - prev)); prev = t; } }
    }
    fprintf(g_out, "qpc_frequency_hz=%.0f\n", g_hz);
    report("clock QPC step", "QueryPerformanceCounter (the program's own shim): size of each distinct step between spinning reads.");
    reset();
    {   // timeGetTime step
        DWORD prev = timeGetTime(); long long p = qpc(); long long end = p + static_cast<long long>(g_hz * 1.5);
        while (qpc() < end && g_n < 60) { DWORD t = timeGetTime(); if (t != prev) { long long q = qpc(); add(to_us(q - p)); p = q; prev = t; } }
    }
    report("clock timeGetTime step", "timeGetTime with timeBeginPeriod(1) active: real time between changes of the value (skip the first).");
    reset();
    {   // GetTickCount step
        DWORD prev = GetTickCount(); long long p = qpc(); long long end = p + static_cast<long long>(g_hz * 1.5);
        while (qpc() < end && g_n < 60) { DWORD t = GetTickCount(); if (t != prev) { long long q = qpc(); add(to_us(q - p)); p = q; prev = t; } }
    }
    report("clock GetTickCount step", "GetTickCount: real time between changes of the value (55 ms or about 1 ms).");
}

// ---- Sleep: how long it really takes
void sleep_test(const char* title, const char* what, DWORD ms, double seconds)
{
    reset();
    long long end = qpc() + static_cast<long long>(g_hz * seconds);
    while (qpc() < end && g_n < kMax) { long long a = qpc(); Sleep(ms); add(to_us(qpc() - a)); }
    report(title, what);
}

// ---- event wake: a second thread sets an event every 5 ms (stamping the time first); the main thread measures set -> wake
volatile long long g_stamp = 0;
HANDLE g_ev = nullptr;
volatile LONG g_stop = 0;
DWORD WINAPI setter(void*)
{
    while (!g_stop) { Sleep(5); g_stamp = qpc(); SetEvent(g_ev); }
    return 0;
}
void event_wake()
{
    reset();
    g_ev = CreateEventA(nullptr, FALSE, FALSE, nullptr); g_stop = 0;
    DWORD id; HANDLE th = CreateThread(nullptr, 0, setter, nullptr, 0, &id);
    long long end = qpc() + static_cast<long long>(g_hz * 2.0);
    while (qpc() < end) {
        if (WaitForSingleObject(g_ev, 200) == WAIT_OBJECT_0) { long long d = qpc() - g_stamp; add(to_us(d < 0 ? 0 : d)); }
    }
    g_stop = 1; if (th) { WaitForSingleObject(th, 1000); CloseHandle(th); } CloseHandle(g_ev);
    report("event wake latency", "A second thread stamps the time and calls SetEvent every 5 ms (Sleep(5)); this is stamp -> WaitForSingleObject returns.");
    // the interval between wakes too (should be about 5 ms plus the Sleep granularity)
}
void event_wake_interval()
{
    reset();
    g_ev = CreateEventA(nullptr, FALSE, FALSE, nullptr); g_stop = 0;
    DWORD id; HANDLE th = CreateThread(nullptr, 0, setter, nullptr, 0, &id);
    long long end = qpc() + static_cast<long long>(g_hz * 2.0), last = 0;
    while (qpc() < end) {
        if (WaitForSingleObject(g_ev, 200) == WAIT_OBJECT_0) { long long n = qpc(); if (last) add(to_us(n - last)); last = n; }
    }
    g_stop = 1; if (th) { WaitForSingleObject(th, 1000); CloseHandle(th); } CloseHandle(g_ev);
    report("event wake interval", "Time between two wake-ups of the same event (the setter asks for 5 ms: Sleep(5)); shows the real granularity of the setter's Sleep and the wake.");
}
void wait_timeout()
{
    reset();
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    long long end = qpc() + static_cast<long long>(g_hz * 2.0);
    while (qpc() < end && g_n < kMax) { long long a = qpc(); WaitForSingleObject(ev, 10); add(to_us(qpc() - a)); }
    CloseHandle(ev);
    report("WaitForSingleObject timeout 10 ms", "WaitForSingleObject(never-set event, 10 ms): how long the timeout really lasts (asked: 10000 us).");
}

// ---- multimedia timer, 10 ms periodic, callback intervals
long long g_last_mt = 0;
void CALLBACK mm_tick(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR)
{
    long long n = qpc(); if (g_last_mt) add(to_us(n - g_last_mt)); g_last_mt = n;
}
void mm_timer()
{
    reset(); g_last_mt = 0;
    MMRESULT id = timeSetEvent(10, 1, reinterpret_cast<LPTIMECALLBACK>(mm_tick), 0, TIME_PERIODIC);
    if (!id) { fprintf(g_out, "[multimedia timer 10 ms]\ntimeSetEvent failed\n\n"); return; }
    Sleep(2000);
    timeKillEvent(id); Sleep(30);
    report("multimedia timer 10 ms", "timeSetEvent(10 ms, resolution 1 ms, periodic): interval between callbacks (asked: 10000 us).");
}

// ---- waveOut, silence, 22,050 Hz 16-bit stereo, the player's pattern (4 buffers, resubmitted when done)
long long g_wlast = 0;
HANDLE g_wev = nullptr;
void CALLBACK wave_func(HWAVEOUT, UINT msg, DWORD_PTR, DWORD_PTR, DWORD_PTR)
{
    if (msg == WOM_DONE) { long long n = qpc(); if (g_wlast) add(to_us(n - g_wlast)); g_wlast = n; SetEvent(g_wev); }
}
void wave_test(int bufMs, bool useFunction)
{
    char title[96], what[400];   // (the text below has 273 characters: with 256 bytes it wrote past the end)
    sprintf(title, "waveOut %s callback, %d ms buffers", useFunction ? "function" : "event", bufMs);
    sprintf(what, "waveOut 22050 Hz 16-bit stereo, 4 buffers of %d ms (the player's pattern; its default 40 ms ahead = 10 ms buffers, 80 ms = 20 ms), silence. "
                  "Interval between completed-buffer notifications (%d ms = %d us if each buffer is announced alone); then buffers finished per wake.",
            bufMs, bufMs, bufMs * 1000);
    reset(); g_wlast = 0;
    WAVEFORMATEX f; memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = 22050; f.wBitsPerSample = 16; f.nBlockAlign = 4; f.nAvgBytesPerSec = 88200;
    g_wev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT h = nullptr;
    MMRESULT r = useFunction ? waveOutOpen(&h, WAVE_MAPPER, &f, reinterpret_cast<DWORD_PTR>(wave_func), 0, CALLBACK_FUNCTION)
                             : waveOutOpen(&h, WAVE_MAPPER, &f, reinterpret_cast<DWORD_PTR>(g_wev), 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) {
        fprintf(g_out, "[%s]\nno wave device (waveOutOpen returned %u)\n\n", title, static_cast<unsigned>(r)); fflush(g_out);
        printf("%s: no wave device (%u)\n", title, static_cast<unsigned>(r)); CloseHandle(g_wev); return;
    }
    const int kB = 4; WAVEHDR hdr[kB]; static char data[kB][22050 * 4 / 10 * 2];   // up to 200 ms each
    int frames = 22050 * bufMs / 1000; bool ok = true;
    for (int i = 0; i < kB; ++i) {
        memset(&hdr[i], 0, sizeof hdr[i]); memset(data[i], 0, sizeof data[i]);
        hdr[i].lpData = data[i]; hdr[i].dwBufferLength = frames * 4;
        if (waveOutPrepareHeader(h, &hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) ok = false;
    }
    static long long perWake[kMax]; long pw = 0; long long wakeIv[1]; (void)wakeIv;
    if (ok) {
        for (int i = 0; i < kB; ++i) waveOutWrite(h, &hdr[i], sizeof(WAVEHDR));
        long long end = qpc() + static_cast<long long>(g_hz * 2.0), lastWake = 0;
        static long long wakeGaps[kMax]; long wg = 0;
        while (qpc() < end) {
            if (WaitForSingleObject(g_wev, 300) != WAIT_OBJECT_0) continue;
            long long now = qpc(); if (lastWake && wg < kMax) wakeGaps[wg++] = to_us(now - lastWake); lastWake = now;
            int done = 0;
            for (int i = 0; i < kB; ++i)
                if (hdr[i].dwFlags & WHDR_DONE) { ++done; hdr[i].dwFlags &= ~WHDR_DONE; waveOutWrite(h, &hdr[i], sizeof(WAVEHDR)); }
            if (done && pw < kMax) perWake[pw++] = done;
            if (!useFunction && g_n < kMax && lastWake) { /* event style: intervals between wakes are the samples */ }
        }
        if (!useFunction) { reset(); for (long i = 0; i < wg; ++i) add(wakeGaps[i]); }
    }
    waveOutReset(h);
    for (int i = 0; i < kB; ++i) waveOutUnprepareHeader(h, &hdr[i], sizeof(WAVEHDR));
    waveOutClose(h); CloseHandle(g_wev);
    report(title, what);
    reset(); for (long i = 0; i < pw; ++i) add(perWake[i]);
    char t2[128]; sprintf(t2, "%s: buffers finished per wake", title);
    report(t2, "How many of the 4 buffers had finished each time the thread woke (1 = announced one by one; more = a burst, the 62.5 ms symptom).", "buffers");
}

}  // namespace

extern "C" int w98_bench_wake(const char* resultPath)
{
    g_out = fopen(resultPath, "w");
    if (!g_out) return 2;
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); g_hz = fq.QuadPart > 0 ? static_cast<double>(fq.QuadPart) : 1000000.0;
    fprintf(g_out, "MIDIBottleneck wake probe (--bench-wake), all times in microseconds unless a unit is shown\n");
    OSVERSIONINFOA v; memset(&v, 0, sizeof v); v.dwOSVersionInfoSize = sizeof v;
    if (GetVersionExA(&v)) fprintf(g_out, "windows=%lu.%lu build %lu platform %lu %s\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber & 0xFFFF, v.dwPlatformId, v.szCSDVersion);
    SYSTEM_INFO si; GetSystemInfo(&si);
    fprintf(g_out, "processors=%lu processor_level=%u cpu_family=%d\n", si.dwNumberOfProcessors, static_cast<unsigned>(si.wProcessorLevel), w98_cpu_family());
    char info[1024]; info[0] = 0; w98_clock_summary(info, sizeof info); info[sizeof info - 1] = 0;
    fprintf(g_out, "clock_summary: %s\n\n", info);
    fflush(g_out);
    printf("wake probe: about 25 seconds, please wait\n");

    clock_steps();
    sleep_test("Sleep(1) default timer period", "Sleep(1) before timeBeginPeriod (Windows default tick, 10-55 ms on 9x).", 1, 1.5);
    timeBeginPeriod(1);
    fprintf(g_out, "timeBeginPeriod(1) is now active\n\n");
    sleep_test("Sleep(1) after timeBeginPeriod(1)", "Sleep(1): real duration (asked: 1000 us).", 1, 2.0);
    sleep_test("Sleep(0) after timeBeginPeriod(1)", "Sleep(0): real duration (a yield; should be a few us).", 0, 2.0);
    sleep_test("Sleep(1) again after Sleep(0)", "Sleep(1) a second time (checks the first is not an artefact).", 1, 1.5);
    event_wake();
    event_wake_interval();
    wait_timeout();
    mm_timer();
    wave_test(10, false);
    wave_test(20, false);
    wave_test(40, false);
    wave_test(20, true);
    timeEndPeriod(1);
    fprintf(g_out, "wake-probe-finished=1\n");
    fclose(g_out);
    return 0;
}
