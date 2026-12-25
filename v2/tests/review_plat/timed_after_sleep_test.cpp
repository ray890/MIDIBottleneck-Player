// a timed synth (KDMAPI with time stamps) still gets a note's own time after the PC slept. The player's clock leaves the
// sleep out, the synth's clock does not. Needs patches-1222/SLEEPSONG-kdmapi.patch. The synth and the sleep are made up (fake_sleep.h).
// Run: timed_after_sleep_test.exe     exit 0 = pass, 1 = fail, 2 = could not run
#include "kdmapi_midi_output.h"
#include "win32_timing.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

using namespace midibn;

static std::atomic<int64_t> g_ahead{ 0 };
BOOL WINAPI fake_QueryPerformanceCounter(LARGE_INTEGER* value)
{
    if (!QueryPerformanceCounter(value)) return FALSE;
    value->QuadPart += g_ahead.load();
    return TRUE;
}
FARPROC WINAPI fake_GetProcAddress(HMODULE module, LPCSTR name) { return GetProcAddress(module, name); }
DWORD WINAPI fake_WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD ms) { return WaitForMultipleObjects(count, handles, all, ms); }

struct TimedSynth : win32::KdmApiNative {
    uint64_t now = 0, frequency = 0, stamp = 0;
    bool is_available() override { return true; }
    bool initialize_stream() override { return true; }
    bool terminate_stream() override { return true; }
    void reset_stream() override {}
    void send_short(uint32_t) override {}
    uint32_t prepare_long(void*, uint32_t) override { return 0; }
    uint32_t send_long(void*, uint32_t) override { return 0; }
    uint32_t unprepare_long(void*, uint32_t) override { return 0; }
    std::string version() const override { return "made up"; }
    std::string provider_path() const override { return std::string(); }
    bool supports_long_messages() const override { return true; }
    std::string long_message_status() const override { return std::string(); }
    bool open_timed_session() override { return true; }
    bool send_short_at(uint32_t, uint64_t at) override { stamp = at; return true; }
    bool timed_clock(uint64_t& n, uint64_t& f) override { n = now; f = frequency; return true; }
    void read() { LARGE_INTEGER c; fake_QueryPerformanceCounter(&c); now = static_cast<uint64_t>(c.QuadPart); }
};

int main()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    TimedSynth synth;
    synth.frequency = static_cast<uint64_t>(f.QuadPart);
    synth.read();
    win32::KdmApiMidiOutput out(&synth);
    if (!out.open(0).ok() || !out.takes_due_times()) { std::printf("COULD NOT RUN: the made-up synth did not open timed\n"); return 2; }
    int failed = 0;
    for (int slept = 0; slept < 2; ++slept) {
        if (slept) g_ahead += 3600 * f.QuadPart;
        const int64_t played = win32::awake_counter_now();
        Sleep(5);
        synth.read();
        const int64_t before = win32::slept_ticks();
        const int64_t due = static_cast<int64_t>(synth.now) - before - f.QuadPart / 1000;   // 1 ms ago on the player's clock
        platform::OutputStatus failure;
        out.try_send_short_due(0x90, due, failure);
        const double late = static_cast<double>(static_cast<int64_t>(synth.now - synth.stamp)) * 1000 / static_cast<double>(f.QuadPart);
        const bool ok = played != 0 && late > 0.999 && late < 1.001 && (slept == 1) == (before > 0);
        std::printf("%s %s the sleep: a note due 1 ms ago is stamped %.3f ms ago\n", ok ? "ok  " : "FAIL", slept ? "after" : "before", late);
        failed += !ok;
    }
    out.close();
    std::printf("%s\n", failed ? "FAIL" : "PASS");
    return failed ? 1 : 0;
}
