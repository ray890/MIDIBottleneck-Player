// what the player does when a MIDI driver still holds a long message, a device came back while nothing played, or a
// device says "busy". Every device here is made up: no real MIDI device is asked for or opened.
//   driver_gives_back_test [group]     exit 0 = pass, 1 = fail, 2 = could not run (no such group)
#include "fake_winmm.h"
#include "winmm_direct_output.h"
#include "winmm_midi_input.h"
#include "winmm_midi_output.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <thread>
#include <type_traits>

using namespace midibn;
using namespace midibn::win32;

// Memory the made-up driver holds: a delete of such a block is counted, and the block kept, so the test itself stays sound.
static void* g_held[64];
static int g_heldCount = 0, g_freedWhileHeld = 0;
static void hold(void* p) { if (g_heldCount < 64) g_held[g_heldCount++] = p; }
static void let_go(void* p) { for (int i = 0; i < g_heldCount; ++i) if (g_held[i] == p) { g_held[i] = g_held[--g_heldCount]; return; } }
static bool is_held(void* p) { for (int i = 0; i < g_heldCount; ++i) if (g_held[i] == p) return true; return false; }
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { if (p && is_held(p)) { ++g_freedWhileHeld; return; } std::free(p); }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

// ---- the made-up Windows MIDI output
struct Fake {
    int opens = 0, closes = 0, refusedCloses = 0, shorts = 0, busy = 0;
    uintptr_t live = 0;               // the handle that works; an older one is dead
    MIDIHDR* queued = nullptr;        // the long message the driver holds
    bool keepAfterReset = false;      // a reset does not give it back at once
    int giveBackAfterAsks = -1;       // given back after this many questions (-1: never)
    uint32_t last = 0;
    int refuseFirst = 0;              // this many short messages are refused (a USB device plugged in a moment ago)
    int slowCloses = 0;               // this many closes take three seconds
};
static Fake f;
static void give_back() { if (!f.queued) return; let_go(f.queued); let_go(f.queued->lpData); f.queued->dwFlags |= MHDR_DONE; f.queued = nullptr; }
MMRESULT WINAPI fake_midiOutOpen(LPHMIDIOUT h, UINT, DWORD_PTR, DWORD_PTR, DWORD) { ++f.opens; f.live += 16; *h = reinterpret_cast<HMIDIOUT>(f.live); return 0; }
MMRESULT WINAPI fake_midiOutClose(HMIDIOUT) { if (f.slowCloses > 0) { --f.slowCloses; Sleep(3000); } if (f.queued) { ++f.refusedCloses; return MIDIERR_STILLPLAYING; } ++f.closes; return 0; }
MMRESULT WINAPI fake_midiOutReset(HMIDIOUT) { if (!f.keepAfterReset) give_back(); return 0; }
MMRESULT WINAPI fake_midiOutShortMsg(HMIDIOUT h, DWORD m)
{
    if (reinterpret_cast<uintptr_t>(h) != f.live) return MMSYSERR_NODRIVER;
    if (f.refuseFirst > 0) { --f.refuseFirst; return MMSYSERR_ERROR; }
    if (f.busy > 0) { --f.busy; return MIDIERR_NOTREADY; }
    ++f.shorts; f.last = m; return 0;
}
MMRESULT WINAPI fake_midiOutLongMsg(HMIDIOUT, LPMIDIHDR m, UINT) { if (f.busy > 0) { --f.busy; return MIDIERR_NOTREADY; } f.queued = m; hold(m); hold(m->lpData); return 0; }
MMRESULT WINAPI fake_midiOutPrepareHeader(HMIDIOUT, LPMIDIHDR, UINT) { return 0; }
MMRESULT WINAPI fake_midiOutUnprepareHeader(HMIDIOUT, LPMIDIHDR m, UINT)
{
    if (m != f.queued) return 0;
    if (f.giveBackAfterAsks == 0) { give_back(); return 0; }
    if (f.giveBackAfterAsks > 0) --f.giveBackAfterAsks;
    return MIDIERR_STILLPLAYING;
}
UINT WINAPI fake_midiOutGetNumDevs(void) { return 1; }
MMRESULT WINAPI fake_midiOutGetDevCapsW(UINT_PTR, LPMIDIOUTCAPSW c, UINT) { std::memset(c, 0, sizeof *c); wcscpy_s(c->szPname, L"Made-up device"); return 0; }

static const uint8_t kSysex[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
static platform::OutputStatus send_sysex(platform::MidiOutput& out)
{
    output::SystemExclusiveEvent e; e.status = 0xF0; e.data = kSysex; e.length = sizeof kSysex;
    return out.send_long(e);
}
static void fresh() { f = Fake(); g_heldCount = 0; g_freedWhileHeld = 0; }

static void test_held()
{
    fresh();
    {
        WinMmMidiOutput out;
        check(out.open(0).ok() && send_sysex(out).ok() && f.queued, "held: the device holds a long message");
        f.keepAfterReset = true;
        out.reset();
        check(g_freedWhileHeld == 0, "held: Stop frees no memory the driver still holds");
        give_back();
        check(out.try_send_short(0x90, *new platform::OutputStatus) && out.outstanding_long_messages() == 0, "held: given back later, the memory is freed then");
        out.close();
        check(f.closes == 1, "held: the device closes");
    }
    fresh();
    {
        WinMmMidiOutput out;
        out.open(0); send_sysex(out); f.keepAfterReset = true; f.giveBackAfterAsks = 5;
        out.close();
        check(g_freedWhileHeld == 0 && f.closes == 1 && f.refusedCloses == 0, "held: closing waits a moment, so the device does not stay in use");
    }
    fresh();
    {
        WinMmMidiOutput out;
        out.open(0); send_sysex(out); f.keepAfterReset = true;
        const ULONGLONG t = GetTickCount64();
        out.close();
        check(g_freedWhileHeld == 0, "held: a driver that never lets go keeps valid memory");
        check(GetTickCount64() - t < 5000, "held: closing ends all the same");
    }
}

static void test_came_back()
{
    fresh();
    WinMmMidiOutput out;
    platform::OutputStatus status;
    out.open(0); out.try_send_short(0x90, status); out.reset(); out.panic();
    check(out.open(0).ok() && f.opens == 1 && out.kept_open_count() == 1, "came back: a healthy device stays open for the next Play");
    f.live += 16;                     // unplugged and plugged in again: the old handle is dead, number and name are the same
    check(out.open(0).ok() && out.try_send_short(0x643C90, status), "came back: the first Play after that sounds");
    check(f.opens == 2, "came back: the device was opened again");
    const int before = f.shorts;      // something was sent since the last reset (MIDI In): no question, a held pedal stays down
    check(out.open(0).ok() && f.shorts == before && f.last == 0x643C90, "came back: nothing is sent while the device is in use");
}

static void test_busy()
{
    fresh();
    WinMmMidiOutput out;
    platform::OutputStatus status;
    out.open(0);
    f.busy = 3;
    check(out.try_send_short(0x643C90, status) && f.last == 0x643C90, "busy: a note is sent when the device is ready again");
    out.begin_send_batch();
    platform::MidiOutput::DirectShortCall call;
    check(out.direct_short_call(call), "busy: the engine's own call is offered");
    f.busy = 3;
    uint32_t answer = call.function(call.first, call.second, call.third, 0x003C90, 0);
    check(answer == MIDIERR_NOTREADY && out.finish_direct_short_call(0x003C90, answer, status) && f.last == 0x003C90, "busy: the same for the engine's own call");
    out.end_send_batch();
    f.busy = 3;
    check(send_sysex(out).ok() && f.queued, "busy: a long message is sent when the device is ready again");
    out.reset();
    f.busy = 3;
    check(out.panic().ok(), "busy: Stop still releases the notes");
    f.busy = 1 << 30;
    const ULONGLONG t = GetTickCount64();
    check(!out.try_send_short(0x643C90, status) && status.native_code == MIDIERR_NOTREADY, "busy: a device that stays busy is reported");
    check(GetTickCount64() - t < 1900, "busy: within the engine's two seconds at Stop");
    f.busy = 0;
}

// ---- Direct WinMM
static bool g_modHasUnprepare = false;
static int g_modCloses = 0;
static uint32_t __stdcall fake_mod(uint32_t, uint32_t message, uintptr_t instance, uintptr_t p1, uintptr_t)
{
    MIDIHDR* h = reinterpret_cast<MIDIHDR*>(p1);
    if (message == drv::kModOpen) { *reinterpret_cast<uintptr_t*>(instance) = 1; return 0; }
    if (message == drv::kModPrepare) return 8;
    if (message == drv::kModLongData) { h->dwFlags |= MHDR_INQUEUE; f.queued = h; hold(h); hold(h->lpData); return 0; }
    if (message == drv::kModUnprepare) return g_modHasUnprepare ? (h == f.queued ? MIDIERR_STILLPLAYING : 0u) : 8u;
    if (message == drv::kModClose) { ++g_modCloses; return f.queued ? MIDIERR_STILLPLAYING : 0u; }
    return 0;
}
static void test_direct()
{
    for (int kind = 0; kind < 2; ++kind) {
        fresh(); g_modHasUnprepare = kind == 1; g_modCloses = 0;
        WinMmDirectOutput out([](uint32_t) { DirectResolution r; r.ok = true; r.mod_message = &fake_mod; r.device_name = "Made-up"; r.driver_file = "made-up.dll"; return r; });
        platform::OutputStatus status;
        check(out.open(0).ok() && send_sysex(out).ok() && f.queued, "direct: the driver holds a long message");
        out.reset();
        check(g_freedWhileHeld == 0, "direct: Stop frees no memory the driver still holds");
        give_back();
        check(out.try_send_short(0x90, status) && out.outstanding_long_messages() == 0, "direct: given back later, the memory is freed then");
        send_sysex(out);
        check(out.close().ok() && g_freedWhileHeld == 0 && g_modCloses == 1, "direct: a driver that never lets go keeps valid memory, and closing ends");
    }
}

// Direct WinMM: a device that came back while nothing played, and a device number that now means another device
static uintptr_t g_modLive = 0;
static int g_modOpens = 0, g_modShorts = 0;
static uint32_t g_modLast = 0, g_modLastDevice = 0;
static bool g_modBusy = false;
static std::atomic<bool> g_modStuck{ false }, g_modInside{ false };   // a short message does not come back
static uint32_t __stdcall fake_mod_replug(uint32_t device, uint32_t message, uintptr_t instance, uintptr_t p1, uintptr_t)
{
    if (message == drv::kModOpen) { ++g_modOpens; g_modLive += 16; *reinterpret_cast<uintptr_t*>(instance) = g_modLive; return 0; }
    if (instance != g_modLive) return MMSYSERR_NODRIVER;
    if (message == drv::kModData && g_modStuck) { g_modInside = true; for (int i = 0; i < 3000 && g_modStuck; ++i) Sleep(1); return 0; }
    if (message == drv::kModData) { if (g_modBusy) return MIDIERR_NOTREADY; ++g_modShorts; g_modLast = static_cast<uint32_t>(p1); g_modLastDevice = device; }
    return 0;
}
static const char* g_nameNow = "Synth A";
static DirectResolution resolve_by_name(uint32_t)
{
    DirectResolution r; r.ok = true; r.mod_message = &fake_mod_replug; r.device_name = g_nameNow; r.driver_file = "made-up.dll";
    r.local_index = g_nameNow[6] == 'A' ? 0u : 1u; return r;
}
typedef std::function<std::string(uint32_t)> NameNow;
template <class T> static T* make_direct(std::true_type) { return new T(&resolve_by_name, typename T::ErrorText(), NameNow([](uint32_t) { return std::string(g_nameNow); })); }
template <class T> static T* make_direct(std::false_type) { return new T(&resolve_by_name); }   // earlier code: never asks for the name
static void test_direct_came_back()
{
    fresh(); g_modOpens = g_modShorts = 0; g_nameNow = "Synth A";
    std::unique_ptr<WinMmDirectOutput> out(make_direct<WinMmDirectOutput>(std::is_constructible<WinMmDirectOutput,
        WinMmDirectOutput::Resolver, WinMmDirectOutput::ErrorText, NameNow>()));
    platform::OutputStatus status;
    out->open(0); out->try_send_short(0x90, status); out->reset(); out->panic();
    check(out->open(0).ok() && g_modOpens == 1 && out->kept_open_count() == 1, "direct came back: a healthy device stays open for the next Play");
    g_modLive += 16;                  // unplugged and plugged in again
    check(out->open(0).ok() && out->try_send_short(0x643C90, status), "direct came back: the first Play after that sounds");
    check(g_modOpens == 2, "direct came back: the device was opened again");
    int before = g_modShorts;
    check(out->open(0).ok() && g_modShorts == before && g_modLast == 0x643C90, "direct came back: nothing is sent while the device is in use");
    out->reset(); out->begin_send_batch(); out->end_send_batch(); before = g_modShorts;
    check(out->open(0).ok() && g_modShorts == before, "direct came back: the engine's own calls count as use");
    out->reset(); g_modBusy = true;
    before = g_modOpens;
    check(out->open(0).ok() && g_modOpens == before, "direct came back: a busy device is not a dead one");
    g_modBusy = false;
    out->reset(); g_modStuck = true; g_modInside = false;
    std::thread stuck([&] { platform::OutputStatus s; out->try_send_short(0x90, s); });
    for (int i = 0; i < 2000 && !g_modInside; ++i) Sleep(1);
    const ULONGLONG t = GetTickCount64();
    check(g_modInside && out->open(0).ok() && GetTickCount64() - t < 1000, "direct came back: a driver another thread is stuck in is not asked");
    g_modStuck = false; stuck.join();
    g_nameNow = "Synth B";            // another device was unplugged: the same number is a different device now
    check(out->open(0).ok() && out->try_send_short(0x643C90, status) && g_modLastDevice == 1, "direct number moved: the chosen device plays, not the one from before");
}

// The first message after opening is refused, so the device is closed and opened once more; that close hangs. Last: it marks the process.
static void test_close_hangs()
{
    fresh();
    WinMmMidiOutput out;
    f.refuseFirst = 1;
    check(out.open(0).ok() && f.opens == 2 && f.closes == 1, "second open: a refused first message closes and opens once more");
    out.close();
    fresh();
    out.set_close_wait_milliseconds(300);
    f.refuseFirst = 1; f.slowCloses = 1;
    const ULONGLONG t = GetTickCount64();
    const platform::OutputStatus status = out.open(0);
    check(GetTickCount64() - t < 2000, "second open: a close that hangs is given up");
    check(!status.ok() && !out.is_open() && f.opens == 1 && WinMmMidiOutput::driver_close_stuck(), "second open: it is reported, and the device is not opened on top of it");
}

// ---- MIDI In
static void test_input()
{
    fresh();
    static uint32_t closeAnswer; closeAnswer = MMSYSERR_NODRIVER;
    WinMmMidiInput::Api api;
    api.open = [](void** h, uint32_t, void*, void*) -> uint32_t { *h = reinterpret_cast<void*>(static_cast<uintptr_t>(16)); return 0; };
    api.prepare_header = [](void*, void*, uint32_t) -> uint32_t { return 0; };
    api.add_buffer = [](void*, void* h, uint32_t) -> uint32_t { hold(h); return 0; };   // the header is the first field of the buffer object
    api.unprepare_header = [](void*, void* h, uint32_t) -> uint32_t { return is_held(h) ? MIDIERR_STILLPLAYING : 0u; };
    api.start = [](void*) -> uint32_t { return 0; };
    api.stop = api.start; api.reset = api.start;
    api.close = [](void*) -> uint32_t { return closeAnswer; };
    api.error_text = [](uint32_t) { return std::wstring(L"made up"); };
    WinMmMidiInput in(api);
    check(in.open(0, nullptr, 0).ok(), "input: opens");
    in.close();
    check(g_freedWhileHeld == 0, "input: an unplugged device whose driver still holds buffers keeps valid memory");
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const struct { const char* name; void (*run)(); } groups[] = { { "held", test_held }, { "came-back", test_came_back }, { "busy", test_busy }, { "direct", test_direct }, { "input", test_input },
        { "direct-came-back", test_direct_came_back }, { "close-hangs", test_close_hangs } };
    int ran = 0;
    for (const auto& g : groups) if (argc < 2 || std::string(argv[1]) == g.name) { g.run(); ++ran; }
    if (ran == 0) { std::printf("ERROR no such group\n"); return 2; }
    std::printf("driver_gives_back_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
