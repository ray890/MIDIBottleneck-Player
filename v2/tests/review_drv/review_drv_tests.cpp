// Tests of faults found in the review of the MIDI device driver and the KDMAPI bridge, each written before its repair. No
// sound, no window, no MIDI device: the synth app's side is its own ring code (RingHost) with a stand-in for the synth, on a private name
// for this run; the driver DLL beside this program is loaded by its path and called the way winmm calls it, on the same private name.
#include "ring_host.h"
#include <mmsystem.h>
#include <mmddk.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace mbsynth;

int g_failures = 0, g_checks = 0, g_errors = 0, g_skipped = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

typedef DWORD (APIENTRY* ModFn)(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
typedef BOOL (WINAPI* UsePrefixFn)(const wchar_t*);
ModFn g_mod = nullptr;
std::wstring g_prefix, g_dllPath, g_other;

struct Sink : Delivery {   // the stand-in for the synth; `open` false = no room (the ring then fills)
    std::mutex m;
    std::vector<std::vector<uint8_t>> got;
    std::atomic<bool> open{ true };
    std::atomic<bool> hang{ false };   // the app hangs inside its own round: no sign of life
    bool can_take(size_t) override { while (hang.load()) Sleep(1); return open.load(); }
    bool deliver(const uint8_t* b, size_t n, uint64_t) override { std::lock_guard<std::mutex> g(m); got.emplace_back(b, b + n); return true; }
    size_t count() { std::lock_guard<std::mutex> g(m); return got.size(); }
    int where(const std::vector<uint8_t>& what)   // the first place of a message, -1 = never came
    {
        std::lock_guard<std::mutex> g(m);
        for (size_t i = 0; i < got.size(); ++i) if (got[i] == what) return static_cast<int>(i);
        return -1;
    }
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

struct App {   // a stand-in synth app
    Sink sink;
    RingHost host;
    App() : host(g_prefix.c_str())
    {
        std::string err;
        if (!host.create(L"C:\\none", err)) { std::printf("ERROR: no ring (%s)\n", err.c_str()); ++g_errors; return; }
        host.start(&sink);
    }
    ~App() { host.stop(); host.destroy(); }
};

DWORD_PTR open_dev()
{
    static MIDIOPENDESC desc = {};
    DWORD_PTR o = 0;
    CHECK(g_mod(0, MODM_OPEN, reinterpret_cast<DWORD_PTR>(&o), reinterpret_cast<DWORD_PTR>(&desc), CALLBACK_NULL) == MMSYSERR_NOERROR);
    return o;
}
void close_dev(DWORD_PTR o) { CHECK(g_mod(0, MODM_CLOSE, o, 0, 0) == MMSYSERR_NOERROR); }
DWORD send(DWORD_PTR o, uint32_t m) { return g_mod(0, MODM_DATA, o, m, 0); }
DWORD send_long(DWORD_PTR o, std::vector<uint8_t> b)
{
    MIDIHDR h = {};
    h.lpData = reinterpret_cast<LPSTR>(b.data());
    h.dwBufferLength = static_cast<DWORD>(b.size());
    h.dwFlags = MHDR_PREPARED;
    return g_mod(0, MODM_LONGDATA, o, reinterpret_cast<DWORD_PTR>(&h), sizeof h);
}

void set_up_a_song(DWORD_PTR o)
{
    send(o, 0x00000AB2 | (0x03u << 16));   // channel 3: pan 3 (B2 0A 03)
    send(o, 0x000113B2 & 0x00FF00FFu);     // B2 00 01: bank 1
    send(o, 0x000030C2);                   // C2 30: strings
    send(o, 0x000065B2); send(o, 0x000064B2); send(o, 0x000C06B2);   // bend range 12
    send(o, 0x005040E2);                   // bend
    send(o, 0x000019C0);                   // C0 19: guitar
}
void check_song_state(Sink& s, int note)
{
    CHECK(note >= 0);
    const std::vector<std::vector<uint8_t>> want = { { 0xB2, 10, 3 }, { 0xB2, 0, 1 }, { 0xC2, 0x30 }, { 0xB2, 6, 12 }, { 0xE2, 0x40, 0x50 }, { 0xC0, 0x19 } };
    for (auto& w : want) CHECK(s.where(w) >= 0 && s.where(w) < note);
    CHECK(s.where({ 0xB2, 0, 1 }) < s.where({ 0xC2, 0x30 }));   // the bank before its program
}

// A program opens the device and sets its instruments while the synth app is still starting; then the song plays.
void test_instruments_sent_before_the_app_is_up()
{
    const DWORD_PTR o = open_dev();
    set_up_a_song(o);
    App app;
    CHECK(wait_for([&] { send(o, 0x00643C92); return app.sink.where({ 0x92, 60, 100 }) >= 0; }));
    check_song_state(app.sink, app.sink.where({ 0x92, 60, 100 }));
    close_dev(o);
}

// The synth app ends in the middle of a song (closed, updated, crashed) and a new one comes up; the program keeps playing.
void test_instruments_after_the_app_restarted()
{
    DWORD_PTR o;
    {
        App first;
        o = open_dev();
        set_up_a_song(o);
        send(o, 0x007F40B5);   // sustain down on channel 6 ...
        send(o, 0x000040B5);   // ... and up again: the last value counts
        send(o, 0x00643C92);
        CHECK(wait_for([&] { return first.sink.where({ 0x92, 60, 100 }) >= 0; }));
    }
    send(o, 0x00643D92);   // nobody there
    App second;
    CHECK(wait_for([&] { send(o, 0x00643E92); return second.sink.where({ 0x92, 62, 100 }) >= 0; }));
    check_song_state(second.sink, second.sink.where({ 0x92, 62, 100 }));
    CHECK(second.sink.where({ 0xB5, 64, 127 }) < 0);
    close_dev(o);
}

// A new song in the same program starts clean: nothing of the earlier one is sent again; the same after a General MIDI reset.
void test_a_new_open_starts_clean()
{
    App app;
    DWORD_PTR o = open_dev();
    set_up_a_song(o);
    close_dev(o);
    CHECK(wait_for([&] { return app.host.slots_in_use() == 0; }));
    const size_t before = app.sink.count();
    o = open_dev();
    send(o, 0x00643C92);
    CHECK(wait_for([&] { return app.sink.where({ 0x92, 60, 100 }) >= 0; }));
    CHECK(app.sink.count() == before + 1);
    close_dev(o);
}
void test_a_gm_reset_forgets()
{
    DWORD_PTR o;
    {
        App first;
        o = open_dev();
        set_up_a_song(o);
        send_long(o, { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 });
        CHECK(wait_for([&] { return first.sink.where({ 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }) >= 0; }));
    }
    App second;
    CHECK(wait_for([&] { send(o, 0x00643E92); return second.sink.where({ 0x92, 62, 100 }) >= 0; }));
    CHECK(second.sink.where({ 0x92, 62, 100 }) == 0);
    close_dev(o);
}

// Two opens in one program: closing one ends its notes and its pedal, not the other's.
void test_closing_one_of_two_opens()
{
    App app;
    const DWORD_PTR a = open_dev();
    send(a, 0x00643C90);   // before the second open: key 60 is a's
    const DWORD_PTR b = open_dev();
    send(a, 0x00643D90); send(b, 0x00643E90);
    send(a, 0x00644090); send(b, 0x00644090);   // key 64: both
    send(a, 0x007F40B0); send(b, 0x007F40B1);   // the pedal: a on channel 1, b on channel 2
    CHECK(wait_for([&] { return app.sink.where({ 0xB1, 64, 127 }) >= 0; }));   // everything has arrived
    close_dev(a);
    CHECK(wait_for([&] { return app.sink.where({ 0xB0, 64, 0 }) >= 0; }, 500));
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60) && !app.sink.sounding(0, 61); }, 500));
    CHECK(app.sink.sounding(0, 62));
    CHECK(app.sink.sounding(0, 64));
    CHECK(app.sink.where({ 0xB1, 64, 0 }) < 0);
    close_dev(b);
    CHECK(wait_for([&] { return !app.sink.sounding(0, 62) && !app.sink.sounding(0, 64); }, 500));
}

// The program stops its song with a full ring and sends nothing more; the synth has no room for 11 seconds (its sound device is away).
void test_stop_while_the_synth_has_no_room_for_long()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleProtect);
    const DWORD_PTR o = open_dev();
    send(o, 0x00643C90);
    CHECK(wait_for([&] { return app.sink.sounding(0, 60); }));
    app.sink.open = false;
    for (int i = 0; i < 70000; ++i) send(o, 0x000107B0 | ((i & 0x7F) << 16));   // full, the reserve too
    g_mod(0, MODM_RESET, o, 0, 0);
    Sleep(11000);
    app.sink.open = true;
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }));
    CHECK(app.host.totals().resets >= 1);
    close_dev(o);
}

// midiOutLongMsg with channel messages in it (allowed by Windows): the synth app must know its notes, or a reset cannot end them.
void test_channel_messages_in_a_long_message()
{
    App app;
    const DWORD_PTR o = open_dev();
    CHECK(send_long(o, { 0x90, 60, 100, 64, 100, 0xC1, 5, 0xB0, 7, 80, 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return app.sink.where({ 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 }) >= 0; }, 500));
    CHECK(app.sink.sounding(0, 60) && app.sink.sounding(0, 64));
    CHECK(app.sink.where({ 0xC1, 5 }) >= 0 && app.sink.where({ 0xB0, 7, 80 }) >= 0);
    g_mod(0, MODM_RESET, o, 0, 0);
    CHECK(wait_for([&] { return app.host.totals().resets == 1; }));
    CHECK(app.sink.where({ 0x80, 60, 0 }) >= 0 && app.sink.where({ 0x80, 64, 0 }) >= 0);
    // System Exclusive in parts of odd sizes arrives byte for byte, joined to one message at its end (F7)
    size_t before = app.sink.count();
    std::vector<uint8_t> all;
    for (int len : { 1, 15, 16, 17, 31, 33, 32000 }) {
        std::vector<uint8_t> part(len, static_cast<uint8_t>(len & 0x7F));
        if (all.empty()) part[0] = 0xF0;
        if (len == 32000) part.back() = 0xF7;
        CHECK(send_long(o, part) == MMSYSERR_NOERROR);
        all.insert(all.end(), part.begin(), part.end());
    }
    CHECK(send_long(o, std::vector<uint8_t>(32769, 1)) == MMSYSERR_INVALPARAM);   // too long: said so, nothing half sent
    CHECK(wait_for([&] { return app.sink.count() >= before + 1; }));
    { std::lock_guard<std::mutex> g(app.sink.m); CHECK(app.sink.got.size() == before + 1 && app.sink.got.back() == all); }
    // the largest buffer arrives whole; parts that are longer together than a whole message may be are thrown away, and the next one plays
    std::vector<uint8_t> whole(32768, 5), first(32768, 6);
    whole[0] = first[0] = 0xF0; whole.back() = 0xF7;
    before = app.sink.count();
    CHECK(send_long(o, first) == MMSYSERR_NOERROR);
    CHECK(send_long(o, { 7, 0xF7 }) == MMSYSERR_NOERROR);
    CHECK(send_long(o, whole) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return app.sink.count() >= before + 1; }));
    { std::lock_guard<std::mutex> g(app.sink.m); CHECK(app.sink.got.size() == before + 1 && app.sink.got.back() == whole); }
    close_dev(o);
}

// Many threads open, play and close the device at once; then everything is given back and nothing sounds.
void test_many_threads()
{
    App app;
    std::vector<std::thread> t;
    std::atomic<int> bad{ 0 };
    for (int n = 0; n < 12; ++n)
        t.emplace_back([n, &bad] {
            MIDIOPENDESC desc = {};
            for (int i = 0; i < 60; ++i) {
                DWORD_PTR o = 0;
                if (g_mod(0, MODM_OPEN, reinterpret_cast<DWORD_PTR>(&o), reinterpret_cast<DWORD_PTR>(&desc), CALLBACK_NULL)) ++bad;
                for (uint32_t k = 0; k < 20; ++k) if (send(o, 0x00640090u | n | ((40 + k) << 8))) ++bad;
                if (g_mod(0, MODM_CLOSE, o, 0, 0)) ++bad;
            }
        });
    for (auto& x : t) x.join();
    CHECK(bad == 0);
    CHECK(wait_for([&] { return app.host.slots_in_use() == 0; }));
    int stuck = 0;
    for (uint8_t c = 0; c < 12; ++c) for (uint8_t k = 40; k < 60; ++k) if (app.sink.sounding(c, k)) ++stuck;
    CHECK(stuck == 0);
}

void test_open_inside_dllmain()
{
    App app;
    char text[32];
    _snprintf_s(text, sizeof text, _TRUNCATE, "%llx", static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(g_mod)));
    SetEnvironmentVariableA("MBREVDRV_MOD", text);
    const DWORD t0 = GetTickCount();
    HMODULE m = LoadLibraryW((g_dllPath.substr(0, g_dllPath.find_last_of(L'\\')) + L"\\review_drv_loader.dll").c_str());
    const DWORD took = GetTickCount() - t0;
    CHECK(m != nullptr);
    CHECK(took < 4000);
    CHECK(wait_for([&] { return app.sink.where({ 0x9F, 77, 100 }) >= 0 && !app.sink.sounding(15, 77); }));
    if (m) FreeLibrary(m);
}

// A program of the other bit size plays at the same time (only with --other).
void test_both_bit_sizes()
{
    if (g_other.empty()) { ++g_skipped; std::printf("     NOT RUN: no --other program given\n"); return; }
    App app;
    const DWORD_PTR o = open_dev();
    std::wstring cmd = L"\"" + g_other + L"\" --child " + g_prefix;
    STARTUPINFOW si = {}; si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { ++g_errors; std::printf("ERROR: cannot start the other program\n"); return; }
    uint32_t bits = 0;
    for (uint32_t i = 0; i < 20000; ++i) {
        send(o, 0x00000AB0 | ((i & 0x7F) << 16));
        if (!(i & 255)) { Sleep(1); for (auto& c : app.host.clients()) if (c.pid == pi.dwProcessId) bits = c.bits; }
    }
    CHECK(WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0);
    DWORD code = 99;
    GetExitCodeProcess(pi.hProcess, &code);
    CHECK(code == 0);
    CHECK(bits == 0 || bits == 96 - sizeof(void*) * 8);
    CHECK(wait_for([&] { return app.sink.count() >= 40000; }));
    size_t mine = 0, theirs = 0; bool order = true;
    { std::lock_guard<std::mutex> g(app.sink.m); for (auto& e : app.sink.got) { size_t& n = e[0] == 0xB0 ? mine : theirs; if (e[2] != (n & 0x7F)) order = false; ++n; } }
    CHECK(mine == 20000 && theirs == 20000 && order);
    close_dev(o);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
}

bool load()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    g_dllPath = p;
    g_dllPath = g_dllPath.substr(0, g_dllPath.find_last_of(L'\\')) + L"\\mbsynthdrv.dll";
    HMODULE m = LoadLibraryW(g_dllPath.c_str());
    if (!m) return false;
    g_mod = reinterpret_cast<ModFn>(reinterpret_cast<void*>(GetProcAddress(m, "modMessage")));
    UsePrefixFn use = reinterpret_cast<UsePrefixFn>(reinterpret_cast<void*>(GetProcAddress(m, "MBSynthDrv_UseTestPrefix")));
    return g_mod && use && use(g_prefix.c_str());
}

int child()
{
    const DWORD_PTR o = open_dev();
    for (uint32_t i = 0; i < 20000; ++i) { send(o, 0x00000AB1 | ((i & 0x7F) << 16)); if (!(i & 255)) Sleep(1); }
    close_dev(o);
    return g_failures;
}

// The app shows no sign of life for 3 seconds while the program's stop (or note-offs) waits for room in a full ring, then
// goes on; the program sends nothing more. `flusher` tells whether the driver's helper thread has ended meanwhile (P3-6 asks for that).
typedef BOOL (WINAPI* StatsFn)(void*, LONG*, LONG*);
bool helper_ended()
{
    HMODULE m = GetModuleHandleW(L"mbsynthdrv.dll");
    StatsFn f = m ? reinterpret_cast<StatsFn>(reinterpret_cast<void*>(GetProcAddress(m, "MBSynthDrv_GetStats"))) : nullptr;
    uint32_t s[32] = { 80 };   // MBSynthDrvStats: 8 + 9 * 8 bytes
    LONG opens = 0, runs = 1;
    if (!f || !f(s, &opens, &runs)) { std::printf("ERROR: no statistics\n"); ++g_errors; return false; }
    return runs == 0;
}
void fill_ring(DWORD_PTR o) { for (int i = 0; i < 70000; ++i) send(o, 0x000107B0 | ((i & 0x7F) << 16)); }

void test_stop_before_the_app_hangs_and_goes_on()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleProtect);
    const DWORD_PTR o = open_dev();
    send(o, 0x00643C90);
    CHECK(wait_for([&] { return app.sink.sounding(0, 60); }));
    app.sink.open = false;
    fill_ring(o);
    app.sink.hang = true;
    g_mod(0, MODM_RESET, o, 0, 0);
    CHECK(wait_for([&] { return helper_ended(); }, 4000));
    app.sink.open = true;
    app.sink.hang = false;
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }));
    CHECK(app.host.totals().resets == 1);
    send(o, 0x00643C90);   // what comes now is played after it and is not ended by it
    CHECK(wait_for([&] { return app.sink.sounding(0, 60); }));
    Sleep(200);
    CHECK(app.sink.sounding(0, 60));
    close_dev(o);
}

void test_note_offs_and_state_before_the_app_hangs_and_goes_on()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleProtect);
    const DWORD_PTR o = open_dev();
    for (uint32_t k = 40; k < 80; ++k) send(o, 0x00640091 | (k << 8));
    send(o, 0x007F40B1);   // channel 1: pedal down
    CHECK(wait_for([&] { return app.sink.count() == 41; }));
    app.sink.open = false;
    fill_ring(o);
    app.sink.hang = true;
    for (uint32_t k = 40; k < 80; ++k) send(o, 0x00000081 | (k << 8));
    send(o, 0x000040B1);   // pedal up
    send(o, 0x000020B1 | (0x05u << 16)); send(o, 0x000022C1); send(o, 0x005040E1);
    CHECK(wait_for([&] { return helper_ended(); }, 4000));
    app.sink.open = true;
    app.sink.hang = false;
    CHECK(wait_for([&] { return app.sink.where({ 0xE1, 0x40, 0x50 }) >= 0; }));
    for (uint8_t k = 40; k < 80; ++k) CHECK(!app.sink.sounding(1, k));
    CHECK(app.sink.where({ 0xB1, 64, 0 }) > 0);
    CHECK(app.sink.where({ 0xB1, 32, 5 }) > 0 && app.sink.where({ 0xB1, 32, 5 }) < app.sink.where({ 0xC1, 0x22 }));   // the bank before its program
    close_dev(o);
}

// The app goes on but still has no room when the program sends again: the program takes back what it had left, nothing comes twice or late.
void test_the_program_takes_back_what_it_left()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleProtect);
    const DWORD_PTR o = open_dev();
    send(o, 0x00643C90);
    CHECK(wait_for([&] { return app.sink.sounding(0, 60); }));
    app.sink.open = false;
    fill_ring(o);
    app.sink.hang = true;
    send(o, 0x00003C80);
    send(o, 0x000040B0 | (0x10u << 16));
    CHECK(wait_for([&] { return helper_ended(); }, 4000));
    app.sink.hang = false;
    Sleep(300);
    CHECK(app.sink.sounding(0, 60));
    send(o, 0x000040B0 | (0x20u << 16));   // a newer value of a waiting controller
    app.sink.open = true;
    CHECK(wait_for([&] { return app.sink.where({ 0xB0, 64, 0x20 }) >= 0; }));
    CHECK(!app.sink.sounding(0, 60));
    CHECK(app.sink.where({ 0xB0, 64, 0x10 }) < 0);
    int offs = 0;
    { std::lock_guard<std::mutex> g(app.sink.m); for (auto& e : app.sink.got) offs += e == std::vector<uint8_t>{ 0x80, 60, 0 }; }
    CHECK(offs == 1);
    close_dev(o);
}

// A program ends its sending thread by force while a message of it waits for room (Wait holds the call, and with it the
// driver's lock): the next messages of its other threads are sent, not lost one by one after a second each.
DWORD_PTR g_killOpen = 0;
DWORD WINAPI kill_me(LPVOID) { for (int i = 0; i < 200000; ++i) send(g_killOpen, 0x000107B0); return 0; }
void end_a_sender_by_force(bool mainSendsFirst)
{
    App app;
    app.host.set_policy(kWait, 5000, kRuleProtect);
    const DWORD_PTR o = g_killOpen = open_dev();
    if (mainSendsFirst) send(o, 0x00000AB0);   // this thread is then the one on the driver's fast path, the other takes the lock
    app.sink.open = false;
    HANDLE t = CreateThread(nullptr, 0, kill_me, nullptr, 0, nullptr);
    CHECK(wait_for([&] { auto v = app.host.clients(); return !v.empty() && v[0].queued == kRingEntries; }));
    Sleep(200);   // now it is held inside one call
    TerminateThread(t, 0);
    CHECK(WaitForSingleObject(t, 2000) == WAIT_OBJECT_0);
    CloseHandle(t);
    app.sink.open = true;
    CHECK(wait_for([&] { auto v = app.host.clients(); return !v.empty() && v[0].queued == 0; }));
    const DWORD t0 = GetTickCount();
    for (uint32_t k = 60; k < 65; ++k) send(o, 0x00640092 | (k << 8));
    const DWORD took = GetTickCount() - t0;
    for (uint8_t k = 60; k < 65; ++k) CHECK(wait_for([&] { return app.sink.sounding(2, k); }, 500));
    std::printf("     five messages took %lu ms\n", took);
    close_dev(o);
}
void test_a_sender_ended_inside_the_lock() { end_a_sender_by_force(true); }
void test_a_sender_ended_on_the_fast_path() { end_a_sender_by_force(false); }

// Windows loads the driver for a program and lets it go again: nothing of it stays behind.
void test_load_and_unload_leaves_nothing()
{
    App app;
    const std::wstring copy = g_dllPath.substr(0, g_dllPath.size() - 4) + L"-copy.dll";
    if (!CopyFileW(g_dllPath.c_str(), copy.c_str(), FALSE)) { std::printf("ERROR: no copy of the driver\n"); ++g_errors; return; }
    typedef LRESULT (WINAPI* ProcFn)(DWORD_PTR, HDRVR, UINT, LPARAM, LPARAM);
    DWORD first = 0, last = 0;
    for (int i = 0; i < 40; ++i) {
        HMODULE m = LoadLibraryW(copy.c_str());
        ModFn mod = m ? reinterpret_cast<ModFn>(reinterpret_cast<void*>(GetProcAddress(m, "modMessage"))) : nullptr;
        ProcFn proc = m ? reinterpret_cast<ProcFn>(reinterpret_cast<void*>(GetProcAddress(m, "DriverProc"))) : nullptr;
        UsePrefixFn use = m ? reinterpret_cast<UsePrefixFn>(reinterpret_cast<void*>(GetProcAddress(m, "MBSynthDrv_UseTestPrefix"))) : nullptr;
        if (!mod || !proc || !use || !use(g_prefix.c_str())) { std::printf("ERROR: the copy does not load\n"); ++g_errors; return; }
        std::swap(mod, g_mod);
        const DWORD_PTR o = open_dev();
        send(o, 0x00000AB0);
        close_dev(o);
        std::swap(mod, g_mod);
        proc(1, nullptr, DRV_FREE, 0, 0);
        FreeLibrary(m);
        Sleep(20);   // the app closes its handle of this program within a round
        GetProcessHandleCount(GetCurrentProcess(), i == 4 ? &first : &last);
    }
    std::printf("     handles after 5 loads: %lu, after 40: %lu\n", first, last);
    CHECK(last < first + 10);
    DeleteFileW(copy.c_str());
}

// Two opens in one program: a stop (midiOutReset), an "all notes off" or notes in a long message of one leave the other's alone,
// and nothing of an open is left sounding when it closes.
void test_shared_reset_of_one_of_two_opens()
{
    App app;
    const DWORD_PTR a = open_dev(), b = open_dev();
    send(a, 0x00643C90); send(b, 0x00643E90); send(b, 0x00644090); send(a, 0x00644090);   // a: 60, 64; b: 62, 64
    send(a, 0x007F40B0); send(b, 0x007F40B1);
    CHECK(wait_for([&] { return app.sink.where({ 0xB1, 64, 127 }) >= 0; }));
    g_mod(0, MODM_RESET, b, 0, 0);
    CHECK(wait_for([&] { return !app.sink.sounding(0, 62) && app.sink.where({ 0xB1, 64, 0 }) >= 0; }, 500));
    CHECK(app.sink.sounding(0, 60) && app.sink.sounding(0, 64));
    CHECK(app.sink.where({ 0xB0, 64, 0 }) < 0);
    send(a, 0x00643E90);   // 62 is a's now: b's stop has forgotten it, so a's end lets it go
    CHECK(wait_for([&] { return app.sink.sounding(0, 62); }));
    close_dev(a);
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60) && !app.sink.sounding(0, 62) && !app.sink.sounding(0, 64); }, 500));
    send(b, 0x00644192);   // the only open now: its stop is the whole program's again
    CHECK(wait_for([&] { return app.sink.sounding(2, 65); }));
    g_mod(0, MODM_RESET, b, 0, 0);
    CHECK(wait_for([&] { return app.host.totals().resets == 1 && !app.sink.sounding(2, 65); }));
    close_dev(b);
}
void test_shared_all_notes_off_and_long_notes()
{
    App app;
    const DWORD_PTR a = open_dev(), b = open_dev();
    send(b, 0x00643C90); send(b, 0x00007BB0);   // b plays 60 and says "all notes off"
    send(a, 0x00643C90);
    CHECK(send_long(b, { 0x91, 70, 100, 72, 100 }) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return app.sink.sounding(1, 72); }));
    close_dev(a);
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }, 500));
    const DWORD_PTR a2 = open_dev();
    CHECK(send_long(b, { 0x91, 74, 100 }) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return app.sink.sounding(1, 74); }));
    close_dev(b);
    CHECK(wait_for([&] { return !app.sink.sounding(1, 70) && !app.sink.sounding(1, 72) && !app.sink.sounding(1, 74); }, 500));
    close_dev(a2);
}
// With "drop the newest events" the driver keeps no record of notes: the stop of the open that played before the second one came still ends them.
void test_shared_reset_without_a_record()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleNewestEvents);
    const DWORD_PTR a = open_dev();
    send(a, 0x00643C90);
    CHECK(wait_for([&] { return app.sink.sounding(0, 60); }));
    const DWORD_PTR b = open_dev();
    g_mod(0, MODM_RESET, a, 0, 0);
    CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }, 500));
    close_dev(b); close_dev(a);
}
// No record of the first open's notes: its stop or its close ends them, and the other open's notes go on.
void test_shared_without_a_record_the_other_plays_on()
{
    for (int close = 0; close < 2; ++close) {
        App app;
        app.host.set_policy(kDrop, 20, kRuleNewestEvents);
        const DWORD_PTR a = open_dev();
        send(a, 0x00643C90);
        const DWORD_PTR b = open_dev();
        send(b, 0x00643E90);
        CHECK(wait_for([&] { return app.sink.sounding(0, 60) && app.sink.sounding(0, 62); }));
        if (close) close_dev(a); else g_mod(0, MODM_RESET, a, 0, 0);
        CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }, 500));
        Sleep(50);
        CHECK(app.sink.sounding(0, 62));
        close_dev(b);
        CHECK(wait_for([&] { return !app.sink.sounding(0, 62); }, 500));
        if (!close) close_dev(a);
    }
}
// The choice "When full" changes from dropping events to keeping notes whole: before the second open (when = 0, 1: a message in
// between or not) or while both are open (2). The second open's stop or close ends its notes, the first's go on.
void test_shared_after_the_choice_changed()
{
    for (int when = 0; when < 3; ++when) for (int close = 0; close < 2; ++close) {
        App app;
        app.host.set_policy(kDrop, 20, kRuleNewestEvents);
        const auto change = [&] { app.host.set_policy(kDrop, 20, kRuleProtect); Sleep(30); };
        const DWORD_PTR a = open_dev();
        send(a, 0x00643C90);
        if (when < 2) change();
        if (when == 1) send(a, 0x000507B0);
        const DWORD_PTR b = open_dev();
        send(b, 0x00643E90);
        CHECK(wait_for([&] { return app.sink.sounding(0, 62); }));
        if (when == 2) change();
        send(b, 0x00643F90);
        CHECK(wait_for([&] { return app.sink.sounding(0, 63); }));
        if (close) close_dev(b); else g_mod(0, MODM_RESET, b, 0, 0);
        const bool ended = wait_for([&] { return !app.sink.sounding(0, 62) && !app.sink.sounding(0, 63); }, 500);
        if (!ended) std::printf("     when %d, close %d: the other open's notes stay on\n", when, close);
        CHECK(ended);
        CHECK(app.sink.sounding(0, 60));
        close_dev(a);
        CHECK(wait_for([&] { return !app.sink.sounding(0, 60); }, 500));
        if (!close) close_dev(b);
    }
}
// A choice that drops events, and the synth is far behind: the stop of one open is not dropped with them (one open: send_reset).
void test_shared_stop_with_a_full_ring()
{
    App app;
    app.host.set_policy(kDrop, 20, kRuleNewestEvents);
    const DWORD_PTR a = open_dev(), b = open_dev();
    send(a, 0x00643C90); send(b, 0x00643E90); send(b, 0x007F40B1);
    CHECK(wait_for([&] { return app.sink.sounding(0, 60) && app.sink.sounding(0, 62) && app.sink.where({ 0xB1, 64, 127 }) >= 0; }));
    app.sink.open = false;
    fill_ring(a);
    g_mod(0, MODM_RESET, b, 0, 0);
    app.sink.open = true;
    CHECK(wait_for([&] { return !app.sink.sounding(0, 62) && app.sink.where({ 0xB1, 64, 0 }) >= 0; }, 2000));
    CHECK(app.sink.sounding(0, 60));
    close_dev(b); close_dev(a);
}
// "Answer not ready" and a synth without room: a long buffer of which nothing went out is refused whole, one that begins with
// a note too, and comes once when it is sent again. When its beginning went out, the rest is counted as lost and the buffer is done.
void test_long_buffer_answer_not_ready()
{
    App app;
    app.host.set_policy(kBusy, 20, kRuleProtect);
    const DWORD_PTR o = open_dev();
    std::vector<uint8_t> big(16000, 1);
    big.front() = 0xF0; big.back() = 0xF7;
    const std::vector<uint8_t> note = { 0x93, 60, 100 };
    std::vector<uint8_t> notesFirst = note;
    notesFirst.insert(notesFirst.end(), { 0xF0, 0x41, 2, 0xF7 });
    const auto count = [&](const std::vector<uint8_t>& what) { std::lock_guard<std::mutex> g(app.sink.m); int n = 0; for (auto& e : app.sink.got) n += e == what; return n; };
    const auto queued = [&] { auto v = app.host.clients(); return v.empty() ? 0u : static_cast<unsigned>(v[0].queued); };
    app.sink.open = false;
    fill_ring(o);
    CHECK(wait_for([&] { return queued() == kRingEntries; }));
    CHECK(send_long(o, big) == MIDIERR_NOTREADY);
    CHECK(send_long(o, notesFirst) == MIDIERR_NOTREADY);
    app.sink.open = true;
    CHECK(wait_for([&] { return queued() == 0; }));
    Sleep(50);
    CHECK(count(big) == 0 && count(note) == 0);
    CHECK(send_long(o, big) == MMSYSERR_NOERROR && send_long(o, notesFirst) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return count(big) == 1 && count(note) == 1 && count({ 0xF0, 0x41, 2, 0xF7 }) == 1; }));
    // room for the beginning only
    app.sink.open = false;
    for (int i = 0; i < 65000; ++i) send(o, 0x000107B0 | ((i & 0x7F) << 16));
    CHECK(wait_for([&] { return queued() >= 64000; }) && queued() <= 65000);
    std::vector<uint8_t> mixed = { 0xB5, 7, 99 };
    mixed.insert(mixed.end(), big.begin(), big.end());
    mixed.insert(mixed.end(), { 0xC5, 9 });
    MIDIHDR h = {};
    h.lpData = reinterpret_cast<LPSTR>(mixed.data()); h.dwBufferLength = static_cast<DWORD>(mixed.size()); h.dwFlags = MHDR_PREPARED;
    const uint64_t lost = app.host.totals().lostInPrograms;
    CHECK(g_mod(0, MODM_LONGDATA, o, reinterpret_cast<DWORD_PTR>(&h), sizeof h) == MMSYSERR_NOERROR && (h.dwFlags & MHDR_DONE));
    app.sink.open = true;
    CHECK(wait_for([&] { return count({ 0xC5, 9 }) == 1; }));
    CHECK(count({ 0xB5, 7, 99 }) == 1 && count(big) == 1);
    CHECK(app.host.totals().lostInPrograms == lost + 1);
    close_dev(o);
}
// One long buffer with a reset and then notes: the notes are known too, so the program's stop ends them.
void test_long_notes_after_system_exclusive()
{
    App app;
    const DWORD_PTR o = open_dev();
    const std::vector<uint8_t> gm = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    std::vector<uint8_t> all = gm;
    for (uint8_t v : { 0xC1, 5, 0x91, 60, 100, 64, 100, 0xF8, 67, 100, 0xF0, 0x41, 1, 0xF7, 0x92, 50, 90 }) all.push_back(static_cast<uint8_t>(v));
    CHECK(send_long(o, all) == MMSYSERR_NOERROR);
    CHECK(wait_for([&] { return app.sink.sounding(2, 50); }, 500));
    CHECK(app.sink.where(gm) == 0 && app.sink.where({ 0xC1, 5 }) > 0 && app.sink.where({ 0xF0, 0x41, 1, 0xF7 }) > 0);
    CHECK(app.sink.sounding(1, 60) && app.sink.sounding(1, 64) && app.sink.sounding(1, 67));
    g_mod(0, MODM_RESET, o, 0, 0);
    CHECK(wait_for([&] { return app.host.totals().resets == 1 && !app.sink.sounding(1, 60) && !app.sink.sounding(1, 67) && !app.sink.sounding(2, 50); }, 500));
    close_dev(o);
}

// A thread frozen inside a call holds the lock; a long message of another thread is given up after about a second. The program
// is told it is done, so the buffer must say so too: a program that waits for MHDR_DONE would wait for ever.
void test_long_message_given_up_is_done()
{
    App app;
    app.host.set_policy(kWait, 5000, kRuleProtect);
    const DWORD_PTR o = g_killOpen = open_dev();
    send(o, 0x00000AB0);
    app.sink.open = false;
    HANDLE t = CreateThread(nullptr, 0, kill_me, nullptr, 0, nullptr);
    CHECK(wait_for([&] { auto v = app.host.clients(); return !v.empty() && v[0].queued == kRingEntries; }));
    Sleep(200);
    SuspendThread(t);
    uint8_t gm[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    MIDIHDR h = {};
    h.lpData = reinterpret_cast<LPSTR>(gm); h.dwBufferLength = sizeof gm; h.dwFlags = MHDR_PREPARED;
    const DWORD r = g_mod(0, MODM_LONGDATA, o, reinterpret_cast<DWORD_PTR>(&h), sizeof h);
    CHECK(r != MMSYSERR_NOERROR || (h.dwFlags & MHDR_DONE));
    ResumeThread(t);
    app.sink.open = true;
    CHECK(WaitForSingleObject(t, 20000) == WAIT_OBJECT_0);
    CloseHandle(t);
    close_dev(o);
}

// The synth app started for a program serves every program: it must not keep the program's folder in use (a USB stick could not be
// taken out), nor its compatibility mode, low priority or single processor. The bridge starts this program as "the app"; it notes what it got.
std::wstring own_path() { wchar_t p[MAX_PATH] = {}; GetModuleFileNameW(nullptr, p, MAX_PATH); return p; }
std::wstring own_folder() { const std::wstring p = own_path(); return p.substr(0, p.find_last_of(L'\\')); }
bool write_text(const std::wstring& path, const std::string& text)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const BOOL ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
    CloseHandle(f);
    return ok && n == text.size();
}
std::string utf8(const std::wstring& w) { char b[2048] = {}; WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, b, sizeof b - 1, nullptr, nullptr); return b; }
int as_the_app()   // what the started program got: folder, compatibility mode, priority, all processors, an ordinary variable
{
    Sleep(300);   // the starter may set the processors just after the start
    wchar_t dir[MAX_PATH] = {}, layer[64] = L"none", other[64] = L"none";
    GetCurrentDirectoryW(MAX_PATH, dir);
    GetEnvironmentVariableW(L"__COMPAT_LAYER", layer, 64);
    GetEnvironmentVariableW(L"MB_REVIEW_DRV", other, 64);
    DWORD_PTR mine = 0, all = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &mine, &all);
    write_text(own_folder() + L"\\started.tmp", utf8(dir) + "|" + utf8(layer) + "|" + (GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS ? "normal" : "low") +
        "|" + (mine == all ? "all" : "some") + "|" + utf8(other));
    MoveFileExW((own_folder() + L"\\started.tmp").c_str(), (own_folder() + L"\\started.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    return 0;
}
void test_start_gives_the_app_nothing_of_the_program()
{
    const std::wstring dir = own_folder(), note = dir + L"\\started.txt";
    DeleteFileW(note.c_str());
    if (HANDLE real = OpenFileMappingW(FILE_MAP_READ, FALSE, (std::wstring(kDefaultPrefix) + L"-control").c_str())) {
        CloseHandle(real); ++g_skipped; std::printf("     NOT TESTED: a Synth app runs on this PC\n"); return;
    }
    write_text(dir + L"\\MBSynthBridge.ini", "app=" + utf8(own_path()) + "\n");
    write_text(dir + L"\\MIDIBottleneckSynth.ini", "start_when_asked=1\n");
    HMODULE m = LoadLibraryW((dir + (sizeof(void*) == 8 ? L"\\MBSynthBridge64.dll" : L"\\MBSynthBridge32.dll")).c_str());
    BOOL (WINAPI* ask)() = m ? reinterpret_cast<BOOL (WINAPI*)()>(reinterpret_cast<void*>(GetProcAddress(m, "IsKDMAPIAvailable"))) : nullptr;
    if (!ask) { std::printf("ERROR: the bridge does not load\n"); ++g_errors; return; }
    wchar_t before[MAX_PATH] = {}, temp[MAX_PATH] = {};
    GetCurrentDirectoryW(MAX_PATH, before); GetTempPathW(MAX_PATH, temp);
    DWORD_PTR mine = 0, all = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &mine, &all);
    SetCurrentDirectoryW(temp);
    SetEnvironmentVariableW(L"__COMPAT_LAYER", L"WIN7RTM"); SetEnvironmentVariableW(L"MB_REVIEW_DRV", L"kept");
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    SetProcessAffinityMask(GetCurrentProcess(), all & (~all + 1));
    ask();   // waits up to 3 seconds for the app, which never comes: this program only leaves its note
    SetProcessAffinityMask(GetCurrentProcess(), mine);
    SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
    SetEnvironmentVariableW(L"__COMPAT_LAYER", nullptr); SetEnvironmentVariableW(L"MB_REVIEW_DRV", nullptr);
    SetCurrentDirectoryW(before);
    std::string got;
    if (!wait_for([&] { return GetFileAttributesW(note.c_str()) != INVALID_FILE_ATTRIBUTES; }, 30000)) { std::printf("ERROR: nothing was started\n"); ++g_errors; return; }
    HANDLE f = CreateFileW(note.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    char b[2048] = {}; DWORD n = 0;
    if (f != INVALID_HANDLE_VALUE) { ReadFile(f, b, sizeof b - 1, &n, nullptr); CloseHandle(f); }
    std::printf("     got %s\n", b);
    CHECK(std::string(b) == utf8(dir) + "|none|normal|all|kept");
    FreeLibrary(m);
    DeleteFileW(note.c_str()); DeleteFileW((dir + L"\\MBSynthBridge.ini").c_str()); DeleteFileW((dir + L"\\MIDIBottleneckSynth.ini").c_str());
}

struct Test { const char* name; void (*fn)(); };
const Test kTests[] = {
    { "instruments_sent_before_the_app_is_up", test_instruments_sent_before_the_app_is_up },
    { "instruments_after_the_app_restarted", test_instruments_after_the_app_restarted },
    { "a_new_open_starts_clean", test_a_new_open_starts_clean },
    { "a_gm_reset_forgets", test_a_gm_reset_forgets },
    { "closing_one_of_two_opens", test_closing_one_of_two_opens },
    { "stop_while_the_synth_has_no_room_for_long", test_stop_while_the_synth_has_no_room_for_long },
    { "hang_stop_before_the_app_hangs_and_goes_on", test_stop_before_the_app_hangs_and_goes_on },
    { "hang_note_offs_and_state_before_the_app_hangs_and_goes_on", test_note_offs_and_state_before_the_app_hangs_and_goes_on },
    { "hang_the_program_takes_back_what_it_left", test_the_program_takes_back_what_it_left },
    { "dead_sender_ended_inside_the_lock", test_a_sender_ended_inside_the_lock },
    { "dead_sender_ended_on_the_fast_path", test_a_sender_ended_on_the_fast_path },
    { "load_and_unload_leaves_nothing", test_load_and_unload_leaves_nothing },
    { "channel_messages_in_a_long_message", test_channel_messages_in_a_long_message },
    { "shared_reset_of_one_of_two_opens", test_shared_reset_of_one_of_two_opens },
    { "shared_all_notes_off_and_long_notes", test_shared_all_notes_off_and_long_notes },
    { "shared_reset_without_a_record", test_shared_reset_without_a_record },
    { "shared_without_a_record_the_other_plays_on", test_shared_without_a_record_the_other_plays_on },
    { "shared_after_the_choice_changed", test_shared_after_the_choice_changed },
    { "shared_stop_with_a_full_ring", test_shared_stop_with_a_full_ring },
    { "long_buffer_answer_not_ready", test_long_buffer_answer_not_ready },
    { "long_notes_after_system_exclusive", test_long_notes_after_system_exclusive },
    { "long_message_given_up_is_done", test_long_message_given_up_is_done },
    { "start_gives_the_app_nothing_of_the_program", test_start_gives_the_app_nothing_of_the_program },
    { "many_threads", test_many_threads },
    { "open_inside_dllmain", test_open_inside_dllmain },
    { "both_bit_sizes", test_both_bit_sizes },
};
} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::string only;
    bool isChild = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--started-by-bridge") return as_the_app();
        if (a == L"--child" && i + 1 < argc) { isChild = true; g_prefix = argv[++i]; }
        else if (a == L"--other" && i + 1 < argc) g_other = argv[++i];
        else for (wchar_t c : a) only += static_cast<char>(c);
    }
    if (!isChild) g_prefix = L"Local\\MBReviewDrv-" + std::to_wstring(GetCurrentProcessId());
    if (!load()) { std::printf("NOT RUN: mbsynthdrv.dll is not beside this program\n"); return 2; }
    if (isChild) return child();
    int ran = 0;
    for (const Test& t : kTests) {
        if (!only.empty() && !std::strstr(t.name, only.c_str())) continue;
        const int before = g_failures + g_errors;
        t.fn();
        ++ran;
        std::printf("%s %s\n", g_failures + g_errors == before ? "ok  " : "BAD ", t.name);
        std::fflush(stdout);
    }
    if (!ran || g_errors) { std::printf("NOT RUN or ERROR (%d tests ran, %d errors)\n", ran, g_errors); return 2; }
    std::printf("%d checks, %d failures, %d tests not run\n", g_checks, g_failures, g_skipped);
    return g_failures ? 1 : 0;
}
