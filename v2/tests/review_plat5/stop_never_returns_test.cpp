// Stop when a synth's own reset never returns: does the program answer, and can its window be closed (shutdown() true)?
// The player's controller with the real output classes over a made-up synth; no driver, no window, no sound.
//   stop_never_returns_test kdmapi|winmm|direct|session hang|still|ok|jump|slow <folder for the test song>      (hang takes up to 40 s)
// session = KDMAPI with SVMS's timed session (what hangs is its end); jump = the reset of a jump hangs; hang and jump then
// press Play; still = hang with nobody pressing anything: what the player says by itself; slow = a reset of 4 s with a second Stop and a Play meanwhile: nothing may reach the synth before the reset is over.
// Exit: 0 pass, 1 fail, 2 could not run.
#include "midibn/app/player_controller.h"
#include "kdmapi_midi_output.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include "winmm_direct_output.h"
#include "winmm_midi_output.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>

// (GetTickCount64 is not in Windows XP; this program is part of the XP build too)
static ULONGLONG ms_now() { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return static_cast<ULONGLONG>(c.QuadPart / (f.QuadPart / 1000.0)); }
using namespace midibn;
using namespace midibn::win32;

static HANDLE g_let_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);   // never set: a hung reset stays so until the program ends
static volatile LONG g_hang = 0, g_notes = 0, g_hanging = 0;
static volatile LONG g_slow = 0, g_in_reset = 0, g_sent_inside = 0;
static bool g_session = false;
static void synth_reset() { if (g_session) return; if (g_slow) { InterlockedExchange(&g_in_reset, 1); Sleep(4000); InterlockedExchange(&g_in_reset, 0); return; } if (g_hang) { InterlockedIncrement(&g_hanging); WaitForSingleObject(g_let_go, INFINITE); } }
static void synth_session_end() { if (g_hang) { InterlockedIncrement(&g_hanging); WaitForSingleObject(g_let_go, INFINITE); } }
static void synth_short(uint32_t m) { if (g_in_reset) InterlockedIncrement(&g_sent_inside); if ((m & 0xF0) == 0x90) InterlockedIncrement(&g_notes); }

struct MadeUpKdmApi : KdmApiNative {
    bool is_available() override { return true; }
    bool initialize_stream() override { return true; }
    bool terminate_stream() override { return true; }
    void reset_stream() override { synth_reset(); }
    void send_short(uint32_t m) override { synth_short(m); }
    uint32_t prepare_long(void*, uint32_t) override { return 0; }
    uint32_t send_long(void*, uint32_t) override { return 0; }
    uint32_t unprepare_long(void*, uint32_t) override { return 0; }
    std::string version() const override { return "1"; }
    std::string provider_path() const override { return std::string(); }
    bool supports_long_messages() const override { return true; }
    std::string long_message_status() const override { return "made up"; }
    bool open_timed_session() override { return g_session; }
    void close_timed_session() override { synth_session_end(); }
    bool send_short_at(uint32_t m, uint64_t) override { synth_short(m); return true; }
    bool timed_clock(uint64_t& now, uint64_t& frequency) override
    { LARGE_INTEGER v; QueryPerformanceCounter(&v); now = v.QuadPart; QueryPerformanceFrequency(&v); frequency = v.QuadPart; return g_session; }
};
static uint32_t __stdcall made_up_driver(uint32_t, uint32_t message, uintptr_t instance, uintptr_t p1, uintptr_t)
{
    if (message == drv::kModOpen && instance) *reinterpret_cast<uintptr_t*>(instance) = 1;
    if (message == drv::kModData) synth_short(static_cast<uint32_t>(p1));
    if (message == drv::kModReset) synth_reset();
    return 0;
}
static std::shared_ptr<platform::MidiOutput> make_output(const std::string& kind, bool healthy = false)   // healthy: another device, never opened yet, whose reset returns
{
    if (kind == "kdmapi") return std::make_shared<KdmApiMidiOutput>(std::unique_ptr<KdmApiNative>(new MadeUpKdmApi));
    if (kind == "direct") return std::make_shared<WinMmDirectOutput>([](uint32_t) {
        DirectResolution r; r.ok = true; r.mod_message = &made_up_driver; r.device_name = "Made up"; r.driver_file = "madeup.dll"; return r; });
    WinMmMidiOutput::Api api;
    api.short_msg = [](void*, uint32_t m) { synth_short(m); return 0u; };
    api.prepare_header = api.long_msg = api.unprepare_header = [](void*, void*, uint32_t) { return 0u; };
    api.reset = [healthy](void*) { if (!healthy) synth_reset(); return 0u; };
    api.error_text = [](uint32_t) { return std::wstring(L"made up"); };
    // Its open never reaches a real device: it stays "open"; once given up it answers as the real one does.
    struct MadeUpWinMm : WinMmMidiOutput {
        bool unopened;
        MadeUpWinMm(const Api& a, bool healthy) : WinMmMidiOutput(a), unopened(healthy) {}
        platform::OutputStatus open(uint32_t id) override
        {
            if (is_open() && !(unopened && driver_close_stuck())) { unopened = false; return platform::OutputStatus::success(); }
            if (driver_close_stuck()) return WinMmMidiOutput().open(id);   // refused before any device is asked
            return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "made up: opened twice");
        }
    };
    return std::make_shared<MadeUpWinMm>(api, healthy);
}
static bool write_song(const std::string& path)   // ten minutes, a note every half second
{
    std::string t;
    for (int i = 0; i < 1200; ++i) t += std::string("\0\x90\x3C\x64\x60\x80\x3C\0", 8);
    t += std::string("\0\xFF\x2F\0", 4);
    std::string f("MThd\0\0\0\6\0\0\0\1\0\x60MTrk\0\0", 20);
    f += static_cast<char>(t.size() >> 8); f += static_cast<char>(t.size() & 0xFF); f += t;
    FILE* out = nullptr;
    if (fopen_s(&out, path.c_str(), "wb") != 0 || !out) return false;
    const bool ok = std::fwrite(f.data(), 1, f.size(), out) == f.size();
    return std::fclose(out) == 0 && ok;
}
static void finish(int code) { std::fflush(stdout); TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code)); }   // a hung call may be left behind

int main(int argc, char** argv)
{
    std::string kind = argc > 1 ? argv[1] : "";
    if (kind == "session") { g_session = true; kind = "kdmapi"; }
    const std::string mode = argc > 2 ? argv[2] : "", folder = argc > 3 ? argv[3] : "";
    if ((kind != "kdmapi" && kind != "winmm" && kind != "direct") || (mode != "hang" && mode != "ok" && mode != "jump" && mode != "slow" && mode != "still" && mode != "change") || folder.empty()) {
        std::printf("ERROR usage: stop_never_returns_test kdmapi|winmm|direct|session hang|still|ok|jump|slow|change <folder>\n"); return 2; }
    const std::string song = folder + "/stop_never_returns.mid";
    if (!write_song(song)) { std::printf("ERROR cannot write %s\n", song.c_str()); return 2; }
    Win32FileSystem files;
    app::PlayerEnvironment env;
    env.services = std::make_shared<Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { std::vector<platform::OutputDeviceInfo> d(2); d[0].device_id = 0; d[0].name = "Made up"; d[1].device_id = 1; d[1].name = "Healthy"; return d; };
    std::shared_ptr<platform::MidiOutput> output = make_output(kind), other = make_output("winmm", mode == "change");
    env.create_winmm = [&] { return kind == "kdmapi" ? other : output; };   // (Direct WinMM stands in the same place: its own class counts here)
    env.create_kdmapi = [&] { return output; };
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    app::PlayerController c(env);
    const auto pump = [&](int ms, const std::function<bool()>& until) {
        const ULONGLONG end = ms_now() + static_cast<ULONGLONG>(ms);
        while (ms_now() < end) { c.pump(); if (until()) return true; Sleep(5); }
        return false;
    };
    c.open_file(song);
    pump(10000, [&] { return c.has_song(); });
    c.select_output(1);
    if (kind == "kdmapi") c.set_kdmapi(true);
    c.play_clicked();
    if (!pump(10000, [] { return g_notes > 0; })) {
        std::printf("ERROR the song did not start\n");
        for (const app::UiMessage& m : c.take_messages()) std::printf("  told: %s: %s\n", m.title.c_str(), m.text.substr(0, 200).c_str());
        finish(2);
    }
    int messages = 0;
    const auto told = [&] { for (const app::UiMessage& m : c.take_messages()) if (++messages) std::printf("  told: %s: %s\n", m.title.c_str(), m.text.substr(0, 700).c_str()); };
    const bool hangs = mode == "hang" || mode == "jump" || mode == "still" || mode == "change";
    bool good = true;
    InterlockedExchange(&g_hang, hangs ? 1 : 0);
    InterlockedExchange(&g_slow, mode == "slow" ? 1 : 0);
    ULONGLONG t = ms_now();
    if (mode == "jump" || mode == "change") c.seek_to(300000000); else c.stop_clicked();
    std::printf("%s%s, %s: %s came back after %llu ms\n", kind.c_str(), g_session ? " with a session" : "", mode.c_str(), (mode == "jump" || mode == "change") ? "the jump" : "Stop", ms_now() - t);
    if (mode == "change") {   // Stop twice and another device while the jump's reset hangs
        pump(300, [] { return false; });
        for (int i = 1; i <= 2; ++i) { t = ms_now(); c.stop_clicked(); std::printf("Stop %d came back after %llu ms\n", i, ms_now() - t); told(); }
        t = ms_now();
        if (kind == "kdmapi") c.set_kdmapi(false);
        c.select_output(2);
        std::printf("the other device was chosen after %llu ms\n", ms_now() - t); told();
    }
    if (mode == "slow") {
        const LONG before = g_notes;
        t = ms_now();
        c.stop_clicked();
        std::printf("a second Stop came back after %llu ms\n", ms_now() - t);
        c.play_clicked();
        const bool plays = pump(10000, [&] { return g_notes > before; });
        std::printf("Play: %s after %llu ms; %ld messages sent into the running reset\n", plays ? "the first note" : "NO NOTE", ms_now() - t, g_sent_inside);
        good = plays && g_sent_inside == 0;
        InterlockedExchange(&g_slow, 0);
    }
    if (mode == "still") { pump(17000, [] { return false; }); std::printf("after 17 s, nothing pressed:\n"); told();
        if (kind != "direct" && messages != 1) { good = false; std::printf("told %d times, not once\n", messages); } }
    if (hangs && !g_session && mode != "still") {   // the player is used on: Play while the reset still hangs, and again after it was given up
        pump(500, [] { return false; });
        c.play_clicked();
        pump(13500, [] { return false; });
        std::printf("after 14 s:\n"); told();
        c.play_clicked();
        pump(1500, [] { return false; });
        std::printf("after Play:\n"); told();
        const LONG before = g_notes;
        c.play_clicked();
        pump(1500, [] { return false; });
        std::printf("after Play again: %ld notes\n", g_notes - before); told();
    }
    if (hangs && !g_session && !pump(5000, [] { return g_hanging > 0; })) { std::printf("ERROR the reset was never asked for\n"); finish(2); }
    pump(2000, [] { return false; });
    t = ms_now();
    const bool closes = c.shutdown();
    std::printf("closing the program: %s after %llu ms\n", closes ? "done" : "REFUSED, the window stays open", ms_now() - t);
    told();
    if (g_session && hangs && g_hanging == 0) { std::printf("ERROR the session was never ended\n"); finish(2); }
    std::printf("%s\n", closes && good ? "PASS" : "FAIL");
    finish(closes && good ? 0 : 1);
}
