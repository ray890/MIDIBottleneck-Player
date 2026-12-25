// "Built-in synth (FM)" on Android: the FM-1 firmware's synthesizer (v2/third_party/fm-engine, public sound sets only) as a route
// target, like SonivoxRouteTarget (same RouteTarget interface, so the shared BatchingOutput in front does the encoding, bursts, reset and
// panic). The platform-neutral part (settings rows, message list with exact timing, late skipping, voice limit with its refusal, live
// rate change, load meter) is FmCore (v2/synths/fm-common/fm_core.{h,cpp}), shared with Windows and Linux; this class is the Android
// shell: the sound output (AudioSink: AAudio, or OpenSL ES), the clock, the watchdog and the statistics. The engine renders at the
// sound stream's own rate (project decision: 48,000 Hz by default; the engine takes any rate), so there is no resampler.
// One engine per process (static state in the engine): fm_route_instance() is the one FmRouteTarget; FM and Sonivox may both be built
// in, and each opens its own output, only one at a time is played by the player.
// project decision of 12-05; (11:14 PM) public banks only.
#pragma once

#include "audio_sink.h"
#include "auto_buffer_watch.h"
#include "route_output.h"
#include "fm_core.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace android {

extern const char* const kFmDeviceName;   // "Built-in synth (FM)"

class FmRouteTarget : public RouteTarget, public synths::FmCore {
public:
    typedef std::function<std::unique_ptr<AudioSink>(int choice, int* resolved)> SinkFactory;
    explicit FmRouteTarget(SinkFactory factory);
    ~FmRouteTarget() override;

    // RouteTarget
    const char* name() const override { return "Built-in synthesizer (FM)"; }   // like Sonivox: the route's name differs from its device name
    std::vector<platform::OutputDeviceInfo> devices() const override;
    bool open(uint32_t device_id, std::string& error) override;
    void close() override;
    bool is_open() const override { return open_.load(); }
    bool write(const uint8_t* data, size_t length, std::string& error) override;
    void discard_pending() override;
    void release_sender() override { auto_buffer_.jump(); released_.store(true); }   // Stop and Pause
    AutoBufferWatch& auto_buffer() { return auto_buffer_; }   // "Automatic" beside Sound buffer
    void resume_sender() override { released_.store(false); }
    std::string describe() const override;

    // ---- what the JNI layer and the statistics read (any thread)
    uint64_t messages_in() const { return in_.load(std::memory_order_relaxed); }
    uint64_t messages_dropped() const { return dropped_.load(std::memory_order_relaxed); }
    uint64_t refused_other() const { return refused_other_.load(std::memory_order_relaxed); }
    uint32_t settings_revision() const { return revision_.load(std::memory_order_relaxed); }   // +1 at every setting change (the app saves)
    struct VoiceInfo { int in_force, refused_at; uint64_t refused, restored; unsigned engine_max, pool; };
    VoiceInfo voice_info() const;
    std::vector<std::string> statistics() const;   // the statistics lines (as the Windows window shows them)
    struct OutputInfo {
        int kind = 0;                 // kSoundAAudio, kSoundOpenSles, or 0 for a fixed (test) sink
        const char* name = "";
        int stream_rate = 0, callback_frames = 0, queue_frames = 0;
        long long underruns = -1;
        bool low_latency = false;
        std::string note;
    };
    OutputInfo output_info() const;
    uint64_t blocks() const { return blocks_.load(std::memory_order_relaxed); }
    uint64_t slow_blocks() const { return slow_.load(std::memory_order_relaxed); }   // a callback that took longer to make than its sound lasts
    uint64_t gaps_slow() const { return gaps_slow_.load(std::memory_order_relaxed); }
    uint64_t gaps_dry() const { return gaps_dry_.load(std::memory_order_relaxed); }
    int last_gap_reason() const { return last_gap_reason_.load(std::memory_order_relaxed); }   // 0 none yet, 1 slow block, 3 output ran dry
    bool output_lost() const { return open_.load() && lost_.load(std::memory_order_relaxed); }
    void set_stall_ms(int ms) { stall_ms_.store(ms); }
    void set_watchdog_period_ms(int ms) { wd_period_ms_.store(ms); }
    int watchdog_restarts() const { return wd_restarts_.load(); }
    void reset_counters();   // the player's statistics reset

    // FmCore's hooks (protected there; public here only for the tests' fake clocks, never called from outside)
protected:
    double now_frames() const override;
    bool load_ticks(int64_t& t) const override;
    int64_t load_ticks_per_s() const override { return 1000000000; }
    uint32_t thread_tag() const override;
    void sleep_ms(unsigned ms) override;
    bool start_sink(std::string& error, std::string& detail) override;
    void stop_sink() override;
    double sink_queued_frames() override;
    void note_sink_lost(bool lost) override { lost_.store(lost, std::memory_order_relaxed); }
    const char* reopen_sentence() const override { return "It is tried again about once a second; the sound comes back by itself."; }
    void add_dropped(uint64_t n) override { dropped_.fetch_add(n, std::memory_order_relaxed); }
    uint64_t dropped_count() const override { return dropped_.load(std::memory_order_relaxed); }
    void reset_output_counters() override { in_ = 0; dropped_ = 0; refused_other_ = 0; }
    void settings_changed() override { revision_.fetch_add(1, std::memory_order_relaxed); }
    void refused_on_release() override { refused_other_.fetch_add(1, std::memory_order_relaxed); }
    void reset_input() override { reset_split(); }
    void close_output() override { close(); }
public:
    // true = the next open() does not wait for the sound output's start-up itself; the first message sent after it
    // waits instead (on the sender's thread). For a live output change, whose open runs while the UI thread waits for it.
    void set_defer_start_wait(bool on) { defer_start_wait_.store(on, std::memory_order_relaxed); }
protected:

private:
    friend struct FmRouteTestAccess;
    std::atomic<bool> defer_start_wait_{false}, start_wait_owed_{false};
    bool start_sink_locked(std::string& error, std::string& detail);   // sink_mutex_ held
    void wait_until_playing();   // open() waits for the sound output's start-up (see the .cpp)
    void watchdog_loop();
    void poll_gaps();
    void auto_buffer_tick();
    AutoBufferWatch auto_buffer_;
    void start_watchdog();
    void stop_watchdog();
    void reset_split();
    void push_one(const uint8_t* data, size_t length);
    void push_messages(const uint8_t* data, size_t length, bool live);
    void hold(const uint8_t* data, size_t length);
    void push_held();
    // (project decision of 12-10; as FmWinOutput and the Linux FM output): the
    // file messages of one write are collected (group_bytes_, group_lengths_) and listed in one step (FmCore::fm_deliver_group: one
    // due-time reading, one lock) while none of them could have to wait (fm_group_ready) and no kept message is ahead of them;
    // otherwise one by one through push_one, as before. Live messages keep their own path.
    void flush_group();
    std::vector<uint8_t> group_bytes_;
    std::vector<uint32_t> group_lengths_;
    bool test_no_group_ = false;   // self-test only: every message through push_one (the old path), to compare the two

    SinkFactory factory_;
    std::unique_ptr<AudioSink> sink_;
    mutable std::mutex sink_mutex_;        // sink_ and its start/stop
    mutable std::mutex info_mutex_;        // leaf lock for info_
    OutputInfo info_;
    std::atomic<uint64_t> in_{0}, dropped_{0}, refused_other_{0}, blocks_{0}, slow_{0};
    std::atomic<uint32_t> revision_{0};
    std::atomic<bool> lost_{false};
    std::atomic<int> stall_ms_{2000};
    std::atomic<int> wd_period_ms_{25};
    std::atomic<int> wd_restarts_{0};
    void release_after_gap(int64_t now_ns);
    int64_t last_block_ns_ = 0;    // sound thread: when the last block was asked for
    uint64_t skipped_seen_ = 0;    // sound thread: late_skipped_ at that block
    std::atomic<uint64_t> gaps_slow_{0}, gaps_dry_{0};
    std::atomic<int> last_gap_reason_{0};
    std::atomic<uint32_t> sink_generation_{0};
    std::atomic<long long> underrun_base_{0};   // the output's own count of gaps at the last reset of the statistics
    uint64_t wd_blocks_ = 0;               // watchdog thread: blocks at the last look, and when the count last changed
    int64_t wd_progress_ms_ = 0;
    bool awaiting_blocks_ = false;
    long long gap_prev_underruns_ = 0;
    uint64_t gap_prev_slow_ = 0, gap_prev_slow_seen_ = 0;
    int64_t gap_last_slow_ms_ = -1;
    uint32_t gap_prev_generation_ = 0;
    unsigned wd_tick_ = 0;
    std::mutex wd_mutex_;
    std::condition_variable wd_cv_;
    std::atomic<bool> wd_stop_{false};   // written under wd_mutex_; the watchdog also reads it while it holds sink_mutex_ instead
    std::thread wd_thread_;
    // the sending thread's message split (index 0 file playback, 1 live MIDI In), as SonivoxRouteTarget's
    std::vector<uint8_t> sysex_[2];
    bool in_sysex_[2] = {false, false};
    bool sysex_over_[2] = {false, false};   // a System Exclusive message longer than one engine message holds (65,535): dropped to its end
    uint8_t running_[2] = {0, 0};
    uint8_t part_[2][3] = {{0, 0, 0}, {0, 0, 0}};
    uint8_t part_n_[2] = {0, 0}, part_need_[2] = {0, 0};
    // Wait: a file message refused because Stop or Pause released the wait is kept (and every one after it) and goes first at the next
    // file write; a reset and a new open drop them (SonivoxRouteTarget)
    std::vector<uint8_t> held_bytes_;
    std::vector<uint32_t> held_lengths_;
};

// The one FM target of the process (never destroyed; the engine is one per process). Settings can be changed while it is closed.
FmRouteTarget& fm_route_instance();
// A RouteTarget for BatchingOutput that forwards to fm_route_instance(); null off Android.
std::unique_ptr<RouteTarget> make_fm_route_target();
// The open FM target, or null (any thread; the pointer is the instance above, valid for the life of the process).
FmRouteTarget* fm_route_open_target();

} // namespace android
} // namespace midibn
