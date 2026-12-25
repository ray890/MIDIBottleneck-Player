// Stop, a jump and closing while a dense song plays through a real synth, with the player's own controller and outputs.
// The song is ours and soft, with a chord held from its start, so a reset that did not work leaves sound, which Windows' level meter shows. The synth is used where it is; nothing of it is changed.
//   real_synth_stop_trial kdmapi <provider dll>  | winmm <part of the device's name>   limit|direct|none   <times>   <folder for the song>
// limit = as the player does it (the reset on a helper thread); direct = the reset called on the sending thread, as before;
// none = no reset and no release at all: sound must then be left (the case that must fail).
// Exit: 0 pass, 1 fail, 2 could not run.
#include "midibn/app/player_controller.h"
#include "kdmapi_midi_output.h"
#include "midi_driver_discovery.h"
#include "win32_platform.h"
#include "win32_timing.h"
#include "winmm_midi_output.h"
#include <windows.h>
#include <mmsystem.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>
using namespace midibn;
using namespace midibn::win32;

// The two private fields the "direct" form needs (an explicit instantiation may name them).
template <class Tag, typename Tag::type M> struct Open { friend typename Tag::type field(Tag) { return M; } };
struct NativeField { typedef KdmApiNative* KdmApiMidiOutput::* type; friend type field(NativeField); };
struct HandleField { typedef void* WinMmMidiOutput::* type; friend type field(HandleField); };
template struct Open<NativeField, &KdmApiMidiOutput::native_>;
template struct Open<HandleField, &WinMmMidiOutput::handle_>;

static bool g_direct = false, g_none = false;
static std::mutex g_mutex;
static std::vector<double> g_resets;
static LONG g_failed = 0;
static double ms_now() { LARGE_INTEGER n, f; QueryPerformanceCounter(&n); QueryPerformanceFrequency(&f); return n.QuadPart * 1000.0 / f.QuadPart; }
static platform::OutputStatus timed(const std::function<platform::OutputStatus()>& reset)
{
    const double t = ms_now();
    platform::OutputStatus s = reset();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_resets.push_back(ms_now() - t);
    if (!s.ok()) ++g_failed;
    return s;
}
struct TrialKdmApi : KdmApiMidiOutput {
    explicit TrialKdmApi(std::unique_ptr<KdmApiNative> n) : KdmApiMidiOutput(std::move(n)) {}
    platform::OutputStatus reset() override
    {
        return timed([this] {
            if (g_none) return platform::OutputStatus::success();
            if (!g_direct || !is_open()) return KdmApiMidiOutput::reset();
            (this->*field(NativeField()))->reset_stream();
            return platform::OutputStatus::success();
        });
    }
    platform::OutputStatus panic() override { return g_none ? platform::OutputStatus::success() : KdmApiMidiOutput::panic(); }
};
struct TrialWinMm : WinMmMidiOutput {
    platform::OutputStatus reset() override
    {
        return timed([this] {
            if (g_none) return platform::OutputStatus::success();
            if (!g_direct || !is_open()) return WinMmMidiOutput::reset();
            midiOutReset(static_cast<HMIDIOUT>(this->*field(HandleField())));
            return platform::OutputStatus::success();
        });
    }
    platform::OutputStatus panic() override { return g_none ? platform::OutputStatus::success() : WinMmMidiOutput::panic(); }
};

// How loud this program is right now (Windows' own level meter of our sound; nothing is recorded or changed), in millionths; -1: no sound
// of ours on any output yet.
static long level()
{
    static IMMDeviceEnumerator* all = nullptr;
    if (!all) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) return -1; }
    long loudest = -1;
    IMMDeviceCollection* list = nullptr;
    UINT count = 0;
    if (FAILED(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list))) return -1;
    list->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* device = nullptr; IAudioSessionManager2* manager = nullptr; IAudioSessionEnumerator* sessions = nullptr;
        int n = 0;
        if (SUCCEEDED(list->Item(i, &device)) && SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&manager)))
            && SUCCEEDED(manager->GetSessionEnumerator(&sessions))) sessions->GetCount(&n);
        for (int k = 0; k < n; ++k) {
            IAudioSessionControl* control = nullptr; IAudioSessionControl2* control2 = nullptr; IAudioMeterInformation* meter = nullptr;
            DWORD pid = 0; float peak = 0;
            if (SUCCEEDED(sessions->GetSession(k, &control)) && SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&control2)))
                && SUCCEEDED(control2->GetProcessId(&pid)) && pid == GetCurrentProcessId() && SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&meter)))
                && SUCCEEDED(meter->GetPeakValue(&peak))) loudest = std::max(loudest, static_cast<long>(peak * 1000000));
            if (meter) meter->Release();
            if (control2) control2->Release();
            if (control) control->Release();
        }
        if (sessions) sessions->Release();
        if (manager) manager->Release();
        if (device) device->Release();
    }
    list->Release();
    return loudest;
}

static void number(std::vector<unsigned char>& t, uint32_t v)
{
    unsigned char b[5]; int n = 0;
    do { b[n++] = v & 0x7F; v >>= 7; } while (v);
    while (n-- > 0) t.push_back(static_cast<unsigned char>(b[n] | (n ? 0x80 : 0)));
}
static bool write_song(const std::string& path)   // 60 s, 1600 notes a second, 1 s each; 960 ticks a second
{
    std::vector<unsigned char> t;
    const auto put = [&t](uint32_t delta, int a, int b, int c) { number(t, delta); t.push_back((unsigned char)a); t.push_back((unsigned char)b); t.push_back((unsigned char)c); };
    for (int ch = 0; ch < 16; ++ch) { put(0, 0xB0 | ch, 7, 30); put(0, 0xB0 | ch, 0x0B, 100); }
    number(t, 0); t.push_back(0xC0); t.push_back(16);   // an organ: it sounds as long as it is held
    for (int k = 60; k < 68; ++k) put(0, 0x90, k, 64);
    const int steps = 6000, late = 100;   // a step is 10 ms: 16 notes on, and the 16 of a second ago off
    for (int s = 0; s < steps + late; ++s)
        for (int ch = 0; ch < 16; ++ch) {
            const uint32_t delta = ch ? 0 : (s % 5 < 3 ? 10 : 9);
            if (s >= late) put(delta, 0x80 | ch, 50 + (s - late) % 60, 0);
            if (s < steps) put(s >= late ? 0 : delta, 0x90 | ch, 50 + s % 60, 64);
        }
    number(t, 0); t.push_back(0xFF); t.push_back(0x2F); t.push_back(0);
    const uint32_t n = static_cast<uint32_t>(t.size());
    const unsigned char head[] = { 'M','T','h','d',0,0,0,6,0,0,0,1,0x01,0xE0, 'M','T','r','k', (unsigned char)(n >> 24), (unsigned char)(n >> 16), (unsigned char)(n >> 8), (unsigned char)n };
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
    const bool ok = std::fwrite(head, 1, sizeof head, f) == sizeof head && std::fwrite(t.data(), 1, n, f) == n;
    return std::fclose(f) == 0 && ok;
}

int main(int argc, char** argv)
{
    const std::string kind = argc > 1 ? argv[1] : "", which = argc > 2 ? argv[2] : "", form = argc > 3 ? argv[3] : "";
    const int times = argc > 4 ? std::atoi(argv[4]) : 0;
    const std::string folder = argc > 5 ? argv[5] : "";
    if ((kind != "kdmapi" && kind != "winmm") || which.empty() || (form != "limit" && form != "direct" && form != "none") || times < 1 || folder.empty()) {
        std::printf("ERROR usage: real_synth_stop_trial kdmapi|winmm <dll or device> limit|direct|none <times> <folder>\n"); return 2; }
    g_direct = form == "direct";
    g_none = form == "none";
    const std::string song = folder + "/real_synth_stop.mid";
    if (!write_song(song)) { std::printf("ERROR cannot write %s\n", song.c_str()); return 2; }
    std::vector<platform::OutputDeviceInfo> devices;
    if (kind == "winmm") {
        for (const platform::OutputDeviceInfo& d : WinMmMidiOutput::enumerate_devices()) if (d.name.find(which) != std::string::npos) { devices.push_back(d); break; }
        if (devices.empty()) { std::printf("ERROR no MIDI device named %s\n", which.c_str()); return 2; }
        std::printf("device: %s\n", devices[0].name.c_str());
    } else { devices.resize(1); devices[0].device_id = 0; devices[0].name = "not used"; }
    long playing = 0, hanging = 0, longest_left = 0;
    int failures = 0, noVoices = 0;
    std::vector<double> stops, closes;
    for (int round = 0; round < times && failures == 0; ++round) {
        Win32FileSystem files;
        app::PlayerEnvironment env;
        env.services = std::make_shared<Win32EngineServices>();
        env.files = &files;
        env.list_devices = [&] { return devices; };
        std::shared_ptr<platform::MidiOutput> output;
        if (kind == "kdmapi") {
            platform::OutputStatus status;
            std::unique_ptr<DynamicKdmApiNative> native = DynamicKdmApiNative::load(utf8_to_wide(which), status);
            if (!native) { std::printf("ERROR %s\n", status.message.c_str()); return 2; }
            output = std::make_shared<TrialKdmApi>(std::unique_ptr<KdmApiNative>(std::move(native)));
        } else output = std::make_shared<TrialWinMm>();
        env.create_winmm = [&] { return kind == "winmm" ? output : std::shared_ptr<platform::MidiOutput>(std::make_shared<WinMmMidiOutput>()); };
        env.create_kdmapi = [&] { return output; };
        env.pointer_size = static_cast<int>(sizeof(void*));
        env.wake_ui = [] {};
        app::PlayerController c(env);
        const auto pump = [&](int ms, const std::function<bool()>& until) {
            const double end = ms_now() + ms;
            while (ms_now() < end) { c.pump(); if (until()) return true; Sleep(2); }
            return false;
        };
        const auto told = [&](const char* where) {
            for (const app::UiMessage& m : c.take_messages()) { ++failures; std::printf("round %d, %s, told: %s: %s\n", round + 1, where, m.title.c_str(), m.text.substr(0, 400).c_str()); }
        };
        // no note left: the sound is gone 5 s after the reset at the latest (a release takes a moment)
        const auto quiet = [&](const char* where) {
            if (level() < 0) return;
            const double t = ms_now();
            if (!pump(5000, [] { return level() < 100; })) { ++hanging; ++failures; std::printf("round %d, %s: level %ld left after 5 s\n", round + 1, where, level()); }
            longest_left = std::max(longest_left, static_cast<long>(ms_now() - t));
        };
        const auto play = [&]() {
            c.play_clicked();
            const bool ok = pump(60000, [&] { return c.engine().state() == engine::PlaybackState::Playing; });
            if (!ok) { ++failures; std::printf("round %d: the song did not start\n", round + 1); return; }
            pump(400, [] { return false; });
            pump(5000, [] { return level() >= 100; });   // a synth just started may still load its sounds
            const long v = level();
            if (v < 100) ++noVoices;
            playing = std::max(playing, v);
        };
        c.open_file(song);
        if (!pump(20000, [&] { return c.has_song(); })) { std::printf("ERROR the song was not loaded\n"); return 2; }
        c.select_output(1);
        if (kind == "kdmapi") c.set_kdmapi(true);
        play(); told("play");
        for (int target = 1; target <= 1 && !failures; ++target) {
            c.seek_to(((round * 7) % 50) * 1000000LL);
            pump(500, [] { return false; });
            told("jump");
        }
        double t = ms_now();
        c.stop_clicked();
        pump(30000, [&] { return !c.engine().has_live_worker() && c.engine().final_reset_running_milliseconds() == 0; });
        stops.push_back(ms_now() - t);
        told("stop"); quiet("stop");
        if (failures) break;
        play(); told("second play");
        t = ms_now();
        const bool closed = c.shutdown();
        closes.push_back(ms_now() - t);
        if (!closed) { ++failures; std::printf("round %d: closing was refused\n", round + 1); }
        told("close"); quiet("close");
        if (WinMmMidiOutput::driver_close_stuck()) { ++failures; std::printf("round %d: the driver was given up\n", round + 1); }
    }
    const auto line = [](const char* what, std::vector<double> v) {
        if (v.empty()) return;
        std::sort(v.begin(), v.end());
        std::printf("%s: %u times, median %.1f ms, longest %.1f ms\n", what, static_cast<unsigned>(v.size()), v[v.size() / 2], v.back());
    };
    std::printf("%s %s, %s, %d-bit\n", kind.c_str(), which.c_str(), form.c_str(), static_cast<int>(sizeof(void*) * 8));
    line("reset", g_resets); line("Stop until silent", stops); line("closing", closes);
    std::printf("level while playing: up to %ld; plays with no sound: %d; sound left: %ld times; longest until none: %ld ms\n", playing, noVoices, hanging, longest_left);
    std::printf("%s\n", failures == 0 && g_failed == 0 && noVoices == 0 ? "PASS" : "FAIL");
    std::fflush(stdout);
    if (WinMmMidiOutput::driver_close_stuck()) TerminateProcess(GetCurrentProcess(), 1);
    return failures == 0 && g_failed == 0 && noVoices == 0 ? 0 : 1;
}
