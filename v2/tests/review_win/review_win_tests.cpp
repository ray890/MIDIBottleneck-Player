// Tests of faults found in the review of the Windows parts, each written before its fix. No sound, no window, no MIDI device:
// the synth app's side is its own ring code (RingHost) with a stand-in for the synth, on a private name for this run, and the MIDI driver
// DLL (mbsynthdrv.dll beside this program) is loaded by its path and called the way winmm calls it, pointed at the same private name.
//   review_win_tests [part of a test's name]      exit 0 = pass, 1 = fail, 2 = could not run
#define MBSYNTH_CORE_PIN_MODULE
#include "bridge_core.h"
#include "ring_host.h"

#include "winmm_midi_input.h"

#include <mmddk.h>

#include <algorithm>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0, g_checks = 0, g_errors = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

struct Sink : Delivery {   // the stand-in for the synth: records what it gets; `open` false = it has no room (the ring then fills)
    std::mutex m;
    std::vector<std::vector<uint8_t>> got;
    std::atomic<bool> open{ true };
    bool can_take(size_t) override { return open.load(); }
    bool deliver(const uint8_t* b, size_t n, uint64_t) override { std::lock_guard<std::mutex> g(m); got.emplace_back(b, b + n); return true; }
    size_t count() { std::lock_guard<std::mutex> g(m); return got.size(); }
    size_t times(std::vector<uint8_t> what) { std::lock_guard<std::mutex> g(m); size_t n = 0; for (auto& e : got) if (e == what) ++n; return n; }
    bool sounding(uint8_t ch, uint8_t key)
    {
        std::lock_guard<std::mutex> g(m);
        bool on = false;
        for (auto& e : got) {
            if (e.size() != 3 || (e[0] & 15) != ch || e[1] != key) continue;
            if ((e[0] & 0xF0) == 0x90 && e[2]) on = true;
            else if ((e[0] & 0xF0) == 0x80 || (e[0] & 0xF0) == 0x90) on = false;
        }
        return on;
    }
};

template <class F> bool wait_for(F f, int ms = 3000)
{
    const DWORD t0 = GetTickCount();
    while (!f()) { if (GetTickCount() - t0 > static_cast<DWORD>(ms)) return false; Sleep(2); }
    return true;
}

std::wstring make_prefix(const wchar_t* tag)
{
    wchar_t p[96];
    _snwprintf_s(p, 96, _TRUNCATE, L"Local\\MBReviewWin-%lu-%s", GetCurrentProcessId(), tag);
    return p;
}

// A program stops its song (midiOutReset, ResetKDMAPIStream) at a moment when its ring is completely full, then sends nothing more.
// Its notes must be released once the synth has room again.
void reset_at_full_ring(uint32_t policy, uint32_t rule)
{
    const std::wstring prefix = make_prefix(L"reset");
    static std::wstring keep;
    keep = prefix;
    g_prefix = keep.c_str();
    g_conn = nullptr;   // a new program, as far as the sending code is concerned (the earlier one stays allocated: it is a test)
    Sink sink;
    RingHost host(prefix.c_str());
    std::string err;
    if (!host.create(L"C:\\none", err)) { std::printf("ERROR: %s\n", err.c_str()); ++g_errors; return; }
    host.start(&sink);
    CHECK(core_open());
    Control* c = conn()->control();
    c->policy = policy; c->waitMs = 5; c->dropRule = rule;
    send_short(0x00643C90, false);                     // the note that is sounding when the program stops
    CHECK(wait_for([&] { return sink.sounding(0, 60); }));
    sink.open = false;                                 // the synth is behind: the ring fills up
    Sleep(30);
    for (uint32_t i = 0; i < kRingEntries + 100; ++i) send_short(0x0000A0u | ((i & 127) << 8), false);   // key pressure: may use the whole ring
    CHECK(conn()->producer.used() == kRingEntries);
    send_reset();
    sink.open = true;                                  // the synth catches up; the program sends nothing more
    CHECK(wait_for([&] { return !sink.sounding(0, 60); }));
    CHECK(core_close());
    wait_flusher(2000);
    host.stop();
}
void test_reset_full_drop() { reset_at_full_ring(kDrop, kRuleProtect); }
void test_reset_full_events() { reset_at_full_ring(kDrop, kRuleNewestEvents); }
void test_reset_full_wait() { reset_at_full_ring(kWait, kRuleProtect); }

// ---- the MIDI driver DLL -------------------------------------------------------------------------------------------------------------
typedef DWORD (WINAPI* ModMessageFn)(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
typedef BOOL (WINAPI* UseTestPrefixFn)(const wchar_t*);

HMODULE load_driver()
{
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* cut = wcsrchr(path, L'\\');
    if (!cut) return nullptr;
    wcscpy_s(cut + 1, MAX_PATH - (cut + 1 - path), L"mbsynthdrv.dll");
    return LoadLibraryW(path);
}

// midiOutShortMsg: "the status byte can be omitted from messages after the first one in the series" (Microsoft's description of dwMsg).
void test_driver_running_status()
{
    HMODULE dll = load_driver();
    ModMessageFn mod = dll ? reinterpret_cast<ModMessageFn>(reinterpret_cast<void*>(GetProcAddress(dll, "modMessage"))) : nullptr;
    UseTestPrefixFn use = dll ? reinterpret_cast<UseTestPrefixFn>(reinterpret_cast<void*>(GetProcAddress(dll, "MBSynthDrv_UseTestPrefix"))) : nullptr;
    const std::wstring prefix = make_prefix(L"run");
    Sink sink;
    RingHost host(prefix.c_str());
    std::string err;
    if (!mod || !use || !use(prefix.c_str()) || !host.create(L"C:\\none", err)) { std::printf("ERROR: no driver DLL or no ring (%s)\n", err.c_str()); ++g_errors; return; }
    host.start(&sink);
    MIDIOPENDESC desc = {};
    DWORD_PTR a = 0, b = 0;
    CHECK(mod(0, MODM_OPEN, reinterpret_cast<DWORD_PTR>(&a), reinterpret_cast<DWORD_PTR>(&desc), CALLBACK_NULL) == MMSYSERR_NOERROR);
    CHECK(mod(0, MODM_OPEN, reinterpret_cast<DWORD_PTR>(&b), reinterpret_cast<DWORD_PTR>(&desc), CALLBACK_NULL) == MMSYSERR_NOERROR);
    CHECK(mod(0, MODM_DATA, a, 0x00643C90, 0) == MMSYSERR_NOERROR);   // note on, key 60
    CHECK(mod(0, MODM_DATA, b, 0x000007C5, 0) == MMSYSERR_NOERROR);   // the other open device: its own series, not mixed with the first
    CHECK(mod(0, MODM_DATA, a, 0x0000643E, 0) == MMSYSERR_NOERROR);   // key 62 without the status byte
    CHECK(mod(0, MODM_DATA, a, 0x000000F8, 0) == MMSYSERR_NOERROR);   // a clock message does not end the series
    CHECK(mod(0, MODM_DATA, a, 0x0000003C, 0) == MMSYSERR_NOERROR);   // key 60 off (velocity 0)
    CHECK(mod(0, MODM_DATA, b, 0x00000009, 0) == MMSYSERR_NOERROR);   // program change, the second device's series
    wait_for([&] { return sink.count() >= 6; }, 500);
    CHECK(sink.times({ 0x90, 62, 100 }) == 1);
    CHECK(sink.sounding(0, 62));
    CHECK(!sink.sounding(0, 60));
    CHECK(sink.times({ 0xC5, 9 }) == 1);
    CHECK(sink.count() == 6);
    CHECK(mod(0, MODM_CLOSE, a, 0, 0) == MMSYSERR_NOERROR);
    CHECK(mod(0, MODM_CLOSE, b, 0, 0) == MMSYSERR_NOERROR);
    host.stop();
}

#include "review_win_more.h"

struct Test { const char* name; void (*fn)(); };
const Test kTests[] = {
    { "reset_full_drop", test_reset_full_drop },
    { "reset_full_events", test_reset_full_events },
    { "reset_full_wait", test_reset_full_wait },
    { "driver_running_status", test_driver_running_status },
    { "long_program_name", test_long_program_name },
    { "input_buffers_after_errors", test_input_buffers_after_errors },
    { "input_close_during_message", test_input_close_during_message },
};

} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && !std::strcmp(argv[1], "--child-connect")) return child_connect(std::wstring(argv[2], argv[2] + std::strlen(argv[2])).c_str());
    int ran = 0;
    for (const Test& t : kTests) {
        if (argc > 1 && !std::strstr(t.name, argv[1])) continue;
        const int before = g_failures + g_errors;
        t.fn();
        ++ran;
        std::printf("%s %s\n", g_failures + g_errors == before ? "ok  " : "BAD ", t.name);
        std::fflush(stdout);
    }
    if (!ran || g_errors) { std::printf("NOT RUN or ERROR (%d tests ran, %d errors)\n", ran, g_errors); return 2; }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
