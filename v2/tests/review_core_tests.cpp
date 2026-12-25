// tests of faults found by reading the engine again (12-22). Real threads and the real clock; outputs that
// only record. Nothing here depends on how fast the PC is: a blocked send waits until the engine itself releases it.
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "win32_timing.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace midibn;
using engine::EngineError;
using engine::PlaybackEngine;
using engine::PlaybackState;
using engine::ProcessingMode;

namespace {

int g_checks = 0, g_failures = 0;
void check(bool ok, const std::string& text)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", text.c_str()); }
}
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
bool wait_for(const std::function<bool()>& condition, int ms = 15000)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        sleep_ms(1);
    }
    return true;
}

class MemorySource : public platform::ByteSource {
public:
    explicit MemorySource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset >= size()) return 0;
        const size_t n = std::min(count, bytes_.size() - static_cast<size_t>(offset));
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }
private:
    std::vector<uint8_t> bytes_;
};

struct TrackEvent { uint32_t tick; std::vector<uint8_t> bytes; };
void put_vlq(std::vector<uint8_t>& out, uint32_t value)
{
    uint8_t b[5]; int n = 0;
    b[n++] = static_cast<uint8_t>(value & 0x7F);
    while ((value >>= 7) != 0) b[n++] = static_cast<uint8_t>(0x80 | (value & 0x7F));
    while (n > 0) out.push_back(b[--n]);
}
struct Loaded { std::shared_ptr<Song> song; std::shared_ptr<engine::PlaybackSong> playback; };
Loaded load(const std::vector<TrackEvent>& events)   // 96 ticks per quarter note, 120 per minute
{
    std::vector<uint8_t> track;
    uint32_t last = 0;
    for (const TrackEvent& e : events) {
        put_vlq(track, e.tick - last);
        last = e.tick;
        track.insert(track.end(), e.bytes.begin(), e.bytes.end());
    }
    const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
    track.insert(track.end(), end, end + 4);
    std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k' };
    for (int shift = 24; shift >= 0; shift -= 8) file.push_back(static_cast<uint8_t>(track.size() >> shift));
    file.insert(file.end(), track.begin(), track.end());
    Loaded result;
    result.song = std::make_shared<Song>();
    MemorySource source(file);
    LoadError error;
    check(load_song(source, LoadOptions(), *result.song, error), "fixture song loads");
    result.playback = engine::make_playback_song(*result.song, "memory.mid", result.song);
    return result;
}

// Records every short message. Send number block_at waits, as a slow MIDI port does, until the engine releases the sender.
class GateOutput : public platform::NullMidiOutput {
public:
    platform::OutputStatus send_short(uint32_t packed) override
    {
        std::unique_lock<std::mutex> lock(m_);
        sent_.push_back(packed);
        if (block_at_ != 0 && sent_.size() == block_at_) {
            block_at_ = 0;
            released_ = false;
            blocked_ = true;
            cv_.wait_for(lock, std::chrono::seconds(10), [this] { return released_; });
            blocked_ = false;
        }
        return platform::OutputStatus::success();
    }
    bool try_send_short(uint32_t packed, platform::OutputStatus& status) override { status = send_short(packed); return status.ok(); }
    void release_blocked_sender() override { { std::lock_guard<std::mutex> lock(m_); released_ = true; } cv_.notify_all(); }

    void block_after(size_t more) { std::lock_guard<std::mutex> lock(m_); block_at_ = sent_.size() + more; }
    bool blocked() { std::lock_guard<std::mutex> lock(m_); return blocked_; }
    void clear() { std::lock_guard<std::mutex> lock(m_); sent_.clear(); }
    std::vector<uint32_t> sent() { std::lock_guard<std::mutex> lock(m_); return sent_; }
    int count(uint32_t packed, uint32_t mask = 0xFFFFFF)
    {
        int n = 0;
        for (uint32_t s : sent()) if ((s & mask) == packed) ++n;
        return n;
    }
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<uint32_t> sent_;
    size_t block_at_ = 0;
    bool blocked_ = false, released_ = false;
};

struct Rig {
    std::shared_ptr<platform::EngineServices> services = std::make_shared<win32::Win32EngineServices>();
    std::shared_ptr<GateOutput> out = std::make_shared<GateOutput>();
    PlaybackEngine engine{ services };
    ~Rig() { engine.stop(); engine.unload(); }
};

Loaded state_song()   // sets volume 20 and a program on every channel
{
    std::vector<TrackEvent> e;
    for (int ch = 0; ch < 16; ++ch) {
        e.push_back({ 0, { static_cast<uint8_t>(0xB0 | ch), 7, 20 } });
        e.push_back({ 0, { static_cast<uint8_t>(0xC0 | ch), 40 } });
    }
    e.push_back({ 96000, { 0x90, 60, 100 } });
    return load(e);
}
Loaded plain_song()   // notes on channel 1 only, a second apart: the clean start is what puts the other channels right
{
    std::vector<TrackEvent> e;
    for (uint32_t i = 0; i < 400; ++i) {
        e.push_back({ i * 192, { 0x90, 60, 100 } });
        e.push_back({ i * 192 + 96, { 0x80, 60, 0 } });
    }
    return load(e);
}

// A song set volume 20 on all 16 channels; the next song on the same output starts clean (volume 100 for every channel it
// does not set). The start's messages are interrupted at the 5th by `interrupt`. Every channel must still get them.
void clean_start_case(const std::string& name, bool preserve, const std::function<void(Rig&, const Loaded&)>& interrupt)
{
    Rig r;
    r.engine.set_preserve_playback_queue_on_pause_seek(preserve);
    const Loaded first = state_song(), second = plain_song();
    check(r.engine.start(first.playback, r.out, ProcessingMode::Queue).ok(), name + ": the first song starts");
    check(wait_for([&] { return r.out->sent().size() >= 32; }), name + ": the first song's volumes are sent");
    r.engine.stop();
    r.engine.unload();
    r.out->clear();
    r.engine.request_clean_start(false, true);
    r.out->block_after(5);
    check(r.engine.start(second.playback, r.out, ProcessingMode::Queue).ok(), name + ": the second song starts");
    check(wait_for([&] { return r.out->blocked(); }), name + ": the clean start is under way");
    interrupt(r, second);
    check(wait_for([&] { return r.out->count(0x643C90) > 0; }), name + ": the second song plays its notes");
    int channels = 0;
    for (uint32_t ch = 0; ch < 16; ++ch) if (r.out->count(0x6407B0u | ch) > 0) ++channels;
    check(channels == 16, name + ": volume 100 reached " + std::to_string(channels) + " of 16 channels");
}

void test_interrupted_clean_start()
{
    clean_start_case("clean start, not interrupted", false, [](Rig& r, const Loaded&) { r.out->release_blocked_sender(); });
    for (int preserve = 0; preserve < 2; ++preserve) {
        const std::string tag = preserve ? " (Preserve on)" : "";
        clean_start_case("clean start, then Seek" + tag, preserve != 0,
            [](Rig& r, const Loaded&) { check(r.engine.seek(1900000).ok(), "seek ok"); r.out->release_blocked_sender(); });
        clean_start_case("clean start, then Pause and Play" + tag, preserve != 0,
            [](Rig& r, const Loaded&) { check(r.engine.pause().ok(), "pause ok"); r.engine.resume(); });
        clean_start_case("clean start, then Stop and Play" + tag, preserve != 0, [](Rig& r, const Loaded& song) {
            check(r.engine.stop().ok(), "stop ok");
            check(r.engine.start(song.playback, r.out, ProcessingMode::Queue).ok(), "start again ok");
        });
        clean_start_case("clean start, then a setting that restarts" + tag, preserve != 0, [](Rig& r, const Loaded& song) {
            check(r.engine.stop_for_restart().ok(), "stop for restart ok");
            check(r.engine.start(song.playback, r.out, ProcessingMode::Drop, 0, false, false).ok(), "restart ok");
        });
    }
}

// Preserve on: the song has just ended, its worker is on its way out (held there by the test hook), and the engine still
// says Playing. Pause must not wait out its limit and report a stuck output; Seek must not be lost.
void test_command_while_the_worker_leaves()
{
    const Loaded song = load({ { 0, { 0x90, 60, 100 } }, { 24, { 0x80, 60, 0 } } });
    for (int pass = 0; pass < 2; ++pass) {
        Rig r;
        r.engine.set_preserve_playback_queue_on_pause_seek(true);
        engine::EngineCore::set_test_exit_release_delay_ms(300);
        check(r.engine.start(song.playback, r.out, ProcessingMode::Queue).ok(), "short song starts");
        check(wait_for([&] { return r.engine.worker_past_exit_point(); }), "the worker is on its way out");
        check(r.engine.state() == PlaybackState::Playing, "the engine still says Playing (the case under test)");
        sleep_ms(30);
        engine::EngineCore::set_test_exit_release_delay_ms(0);
        if (pass == 0) {
            const EngineError error = r.engine.pause();
            check(error.ok(), "Pause as the song ends: no error (got: " + error.message + ")");
        }
        else {
            check(r.engine.seek(0).ok(), "Seek as the song ends: no error");
            check(wait_for([&] { return r.out->count(0x643C90) == 2; }, 3000), "Seek to the start as the song ends plays the song again");
        }
    }
}

} // namespace

int main()
{
    test_interrupted_clean_start();
    test_command_while_the_worker_leaves();
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
