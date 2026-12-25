// a fault found by reading the player controller (12-22): after a change of output that failed (the other
// device was in use), the next Play on that device must start clean there (channels reset, volume 100...), as any first
// Play on another output does. Usage: midibn-review-controller-tests <folder it may
// write its small song in>
#include "midibn/app/player_controller.h"
#include "midibn/null_output.h"
#include "win32_platform.h"
#include "win32_timing.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;

namespace {
int g_failures = 0;
void check(bool ok, const char* text) { if (!ok) { ++g_failures; std::printf("FAIL %s\n", text); } }

class TwoDevices : public platform::NullMidiOutput {   // one output object for all WinMM devices, as in the player
public:
    platform::OutputStatus open(uint32_t id) override
    {
        if (id == 1 && busy) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The device is in use.");
        device = static_cast<int>(id);
        return platform::OutputStatus::success();
    }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        std::lock_guard<std::mutex> lock(m);
        if ((packed & 0xFFF0) == 0x79B0 && device == 1) ++controller_resets_on_b;
        if (device == 1) ++sent_on_b;
        if (packed == 0x643C90) ++notes;
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return true; }
    int resets() { std::lock_guard<std::mutex> lock(m); return controller_resets_on_b; }
    int sent() { std::lock_guard<std::mutex> lock(m); return sent_on_b; }
    std::atomic<bool> busy{ false };
    std::atomic<int> notes{ 0 };
    std::atomic<int> device{ -1 };
private:
    std::mutex m;
    int controller_resets_on_b = 0, sent_on_b = 0;
};

bool write_song(const std::string& path)   // volume 20 on all 16 channels, then a note every half second
{
    std::vector<uint8_t> t;
    for (int ch = 0; ch < 16; ++ch) { const uint8_t e[] = { 0, static_cast<uint8_t>(0xB0 | ch), 7, 20 }; t.insert(t.end(), e, e + 4); }
    for (int i = 0; i < 200; ++i) { const uint8_t e[] = { 0, 0x90, 60, 100, 96, 0x80, 60, 0 }; t.insert(t.end(), e, e + 8); }
    const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
    t.insert(t.end(), end, end + 4);
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    for (int shift = 24; shift >= 0; shift -= 8) file.push_back(static_cast<uint8_t>(t.size() >> shift));
    file.insert(file.end(), t.begin(), t.end());
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
    return std::fclose(f) == 0 && ok;
}

void run(const std::string& path, bool failFirst)
{
    win32::Win32FileSystem files;
    std::shared_ptr<TwoDevices> winmm = std::make_shared<TwoDevices>();
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] {
        std::vector<platform::OutputDeviceInfo> d(2);
        d[0].device_id = 0; d[0].name = "Device A";
        d[1].device_id = 1; d[1].name = "Device B";
        return d;
    };
    env.create_winmm = [winmm] { return std::shared_ptr<platform::MidiOutput>(winmm); };
    env.pointer_size = static_cast<int>(sizeof(void*));
    app::PlayerController c(env);
    c.open_file(path);
    for (int i = 0; i < 3000 && !c.has_song(); ++i) { c.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    if (!c.has_song()) { std::printf("ERROR the song did not load: %s\n", path.c_str()); std::exit(2); }
    c.select_output(1);
    c.play_clicked();
    check(c.engine().state() == engine::PlaybackState::Playing, "playing on A");
    for (int i = 0; i < 2000 && winmm->notes == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(winmm->notes > 0, "A plays notes: its own clean start is all sent");
    winmm->busy = failFirst;
    c.select_output(2);   // B while playing
    if (failFirst) {
        check(c.engine().state() != engine::PlaybackState::Playing, "B is in use: playback stopped");
        winmm->busy = false;   // the other program closed it
        for (int i = 0; i < 600 && c.engine().has_live_worker(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        c.play_clicked();
    }
    check(c.engine().state() == engine::PlaybackState::Playing && winmm->device == 1, "playing on B");
    for (int i = 0; i < 1000 && winmm->resets() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::printf("%s: %d controller resets on B, %d messages\n", failFirst ? "after a failed change" : "change of output", winmm->resets(), winmm->sent());
    check(winmm->resets() > 0, failFirst ? "after a failed change of output, Play on B starts clean" : "a change of output starts clean");
    c.stop_clicked();
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) { std::printf("ERROR usage: midibn-review-controller-tests <folder it may write in>\n"); return 2; }
    const std::string path = std::string(argv[1]) + "\\revcore-controller-song.mid";
    if (!write_song(path)) { std::printf("ERROR cannot write %s\n", path.c_str()); return 2; }
    run(path, false);
    run(path, true);
    std::remove(path.c_str());
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? 0 : 1;
}
