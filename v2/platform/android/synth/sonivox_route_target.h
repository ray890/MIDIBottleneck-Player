// The built-in synthesizer as a route target (same interface as the Java and AMidi targets, route_output.h), so the shared
// BatchingOutput (encoding, bursts, SysEx assembly, reset, panic) applies unchanged.
#pragma once

#include "audio_sink.h"
#include "auto_buffer_watch.h"
#include "route_output.h"
#include "sonivox_synth.h"

#include <atomic>
#include <functional>
#include <memory>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <string>

namespace midibn {
namespace android {

// Name shown in the output list.
extern const char* const kSonivoxDeviceName;

// whether a sound gap the sink reported now goes under "slow block": a slow block since the last look
// (slow > slow_prev_look), or, for a sink that reports gaps up to delay_ms late (OpenSL ES), the slow-block count last grew within
// delay_ms before now (last_slow_ms: the watchdog's clock, -1 = not since the start). Otherwise the output ran dry.
inline bool gap_from_slow_block(uint64_t slow, uint64_t slow_prev_look, int delay_ms, int64_t now_ms, int64_t last_slow_ms)
{
    if (slow > slow_prev_look) return true;
    return delay_ms > 0 && last_slow_ms >= 0 && now_ms - last_slow_ms <= delay_ms;
}

class SonivoxRouteTarget : public RouteTarget {
public:
    // Chooses the sink at every open from the settings ("Sound output"); `resolved` receives kSoundAAudio or kSoundOpenSles.
    typedef std::function<std::unique_ptr<AudioSink>(int choice, int* resolved)> SinkFactory;

    // A fixed sink (tests pass a fake one). ring_bytes: capacity of the send ring (default 64 KiB; tests use small rings).
    explicit SonivoxRouteTarget(std::unique_ptr<AudioSink> sink, size_t ring_bytes = 65536);
    // The sink follows the settings: "Sound output" picks it and "Sound buffer" sets its length, at every open and when
    // apply_output_settings() sees a change.
    explicit SonivoxRouteTarget(SinkFactory factory, size_t ring_bytes = 65536);
    ~SonivoxRouteTarget() override;

    const char* name() const override { return "Built-in synthesizer (Sonivox)"; }
    std::vector<platform::OutputDeviceInfo> devices() const override;
    bool open(uint32_t device_id, std::string& error) override;
    void close() override;
    bool is_open() const override { return open_; }
    // Queues the bytes for the audio thread; never blocks, never fails. A full ring drops the write and counts it.
    bool write(const uint8_t* data, size_t length, std::string& error) override;
    // the kept messages too. they were never played, so each counts once under "Refused, other".
    // during an in-place restart (apply_output_settings) only this side is emptied; the restart empties the synth.
    void discard_pending() override
    {
        SendScope scope(*this);
        synth_.count_kept_thrown_away(held_lengths_.size());
        clear_held();
        auto_buffer_.jump();
        if (scope.inside()) synth_.discard_pending();
    }
    AutoBufferWatch& auto_buffer() { return auto_buffer_; }   // "Automatic" beside Sound buffer
    void release_sender() override { auto_buffer_.jump(); synth_.release_waiting_senders(); }   //
    void resume_sender() override { synth_.resume_waiting_senders(); }
    std::string describe() const override;

    SonivoxSynth& synth() { return synth_; }
    AudioConfig audio_config() const;
    // Audio queued ahead of the speaker by this player (buffers x buffer length), in milliseconds.
    double queue_latency_ms() const;
    // One line: latency and counters, for the self-test screen and the logs.
    std::string status_text() const;

    // The audio output is running with another "Sound output" or "Sound buffer" than the settings now say: stop it and start it
    // again. The synthesizer itself keeps running, so notes that sound go on and no note is left stuck (the audio pauses for the
    // moment the output needs, the MIDI waits in the ring). True when nothing was to do or the new output runs; false with a plain
    // sentence in `error` when the new output could not be started (no sound until the next open).
    bool apply_output_settings(std::string& error);

    // What the audio output really is now (any thread).
    struct OutputInfo {
        int kind = 0;                 // kSoundAAudio, kSoundOpenSles, or 0 for a fixed (test) sink
        const char* name = "";
        int requested = 0;            // the "Sound output" setting that was used (0 Automatic, 1 AAudio, 2 OpenSL ES)
        int buffer_scale = 1;
        int session_id = 0;           // 0 = none
        int callback_frames = 0, queue_frames = 0;
        long long underruns = -1;
        uint64_t gaps_slow = 0, gaps_dry = 0;   // sound gaps by reason (see gaps_slow_)
        int last_gap_reason = 0;                // 0 none yet, 1 slow block, 2 too little prepared, 3 output ran dry
        std::string problem;        // why the last start of the sound output failed; empty again once one worked
        std::string note;             // e.g. "AAudio could not be started (...), so OpenSL ES is used."; empty = nothing to say
        //
        int queue_ms = 0;             // the AAudio queue asked for in ms (0 = the normal queue)
        int delay_buffers = 1;        // the fixed delay of file playback in use, in audio buffers (0 = none: untimed)
        int delay_frames = 0;         // the same in frames of 22,050 Hz (0 = none)
        bool native_rate = false;     // the output was asked to run at the phone's own rate (converted from 22,050 Hz)
        int stream_rate = 0;          // what the system stream really runs at (0 = unknown)
        bool low_latency = false;     // the system granted its low-latency mode
        bool wants_native = false;    // the phone's own rate was asked for (AAudio), and the synth's rate: what native_rate is worked out from
        int synth_rate = 0;
        int presentation_latency_us = -1;   // measured: frame handed over -> leaves the speaker (-1 = cannot be measured)
        //
        int output_mode = 0;          // the "Mode" setting that was used (0 default of the output, 1 with effects, 2 no effects)
        bool effects = true;          // effects were asked for (the setting resolved for the output, or the debug variant)
        int effects_granted = -1;     // what the system says: 1 effects can apply, 0 skipped, -1 not known
        int direct_lane = -1;         // AAudio: 1 direct (mmap) lane in use, 0 not, -1 not known
        bool lost = false;            // the system ended the sound output (or no audio block was made for the stall time) and it is not back yet
    };
    OutputInfo output_info() const;
    // (audit). True while the sound output is lost: the sink says the system ended its stream and it is reopening it,
    // or the audio thread has made no block for stall_ms() while the output is open. A stalled output that the sink does not know
    // about is stopped and started again, at most once per stall time (OpenSL ES has no error callback). Any thread; cheap.
    bool output_lost();   // reads a flag only
    // How long the audio thread may make no block before the output counts as lost (default 2,000 ms; tests shorten it).
    void set_stall_ms(int ms) { stall_ms_.store(ms); }
    int stall_ms() const { return stall_ms_.load(); }
    int watchdog_restarts() const { return wd_restarts_.load(); }   // tests
    uint64_t gaps_slow() const { return gaps_slow_.load(std::memory_order_relaxed); }   // "Why the sound gapped": slow block
    uint64_t gaps_dry() const { return gaps_dry_.load(std::memory_order_relaxed); }     // output ran dry
    int last_gap_reason() const { return last_gap_reason_.load(std::memory_order_relaxed); }
    void set_watchdog_period_ms(int ms) { wd_period_ms_.store(ms); }

public:
    // as FmRouteTarget::set_defer_start_wait: true = the next open() leaves the wait for the sound output's start-up to
    // the first message sent after it (a live output change, whose open the UI thread waits for).
    void set_defer_start_wait(bool on) { defer_start_wait_.store(on, std::memory_order_relaxed); }
private:
    std::atomic<bool> defer_start_wait_{false}, start_wait_owed_{false};
    void wait_until_playing();                    // (see the .cpp)
    bool start_sink_locked(std::string& error);   // sink_mutex_ held
    void after_render(int64_t callback_us);      // render thread: the MIDI In latency probe

    SonivoxSynth synth_;
    SinkFactory factory_;
    std::unique_ptr<AudioSink> sink_;
    void auto_buffer_tick();
    AutoBufferWatch& auto_buffer_ = sonivox_auto_buffer();
    mutable std::mutex sink_mutex_;     // sink_ and its start/stop
    mutable std::mutex info_mutex_;     // leaf lock for config_ and info_
    AudioConfig config_;                // guarded by info_mutex_
    OutputInfo info_;                   // guarded by info_mutex_
    std::atomic<bool> open_{false};
    std::atomic<bool> lost_{false};                // the last answer of output_lost()
    // (thread-safety review): the sending thread's calls inside the target now (write, discard_pending), and whether
    // apply_output_settings is restarting the synth in place. The restart waits until none is inside, because init() and
    // reset_message_split() empty the rings, the event buffer and the split-message state that the sending thread writes into;
    // a call that arrives meanwhile does nothing (counted as written while the synth was not running).
    std::atomic<int> senders_{0};
    std::atomic<bool> restarting_{false};
    struct SendScope {
        explicit SendScope(SonivoxRouteTarget& t) : t_(t), inside_(true)
        {
            t_.senders_.fetch_add(1);
            if (t_.restarting_.load()) { t_.senders_.fetch_sub(1); inside_ = false; }
        }
        ~SendScope() { if (inside_) t_.senders_.fetch_sub(1); }
        bool inside() const { return inside_; }
        SendScope(const SendScope&) = delete;
        SendScope& operator=(const SendScope&) = delete;
        SonivoxRouteTarget& t_;
        bool inside_;
    };
    std::atomic<int> stall_ms_{2000};
    std::atomic<uint64_t> wd_blocks_{0};           // the watchdog: blocks rendered at the last look, and when the count last changed
    std::atomic<int64_t> wd_progress_ms_{0};
    std::atomic<bool> awaiting_blocks_{false};     // the output was restarted by the watchdog and has made no block yet
    std::atomic<int> wd_period_ms_{25};            // how often the watchdog helper thread looks (tests may shorten it)
    std::atomic<int> wd_restarts_{0};              // how many times the watchdog restarted a stalled output
    // "Why the sound gapped" (the watchdog thread writes, any thread reads): sound gaps (the output's under-runs) by reason.
    // The sound is made inside the output's own callback (nothing is prepared ahead), so two reasons exist here: a block that took
    // longer to make than it lasts (slow) since the last look (or, for a sink that reports gaps late, within its underrun_delay_ms()
    // before now: OpenSL ES), else the output ran dry. last: 0 none yet, 1 slow, 2 too little prepared
    // (never set here), 3 output ran dry.
    std::atomic<uint64_t> gaps_slow_{0}, gaps_dry_{0};
    std::atomic<int> last_gap_reason_{0};
    long long gap_prev_underruns_ = 0;             // the watchdog thread only
    uint64_t gap_prev_slow_ = 0;
    uint64_t gap_prev_slow_seen_ = 0;              // (watchdog thread only): the slow-block count when it last grew,
    int64_t gap_last_slow_ms_ = -1;                // and when (-1 = not since the start): for a sink that reports gaps late
    std::atomic<uint32_t> sink_generation_{0};     // +1 at every start_sink_locked (a new sink counts from 0)
    uint32_t gap_prev_generation_ = 0;             // the watchdog thread only: the sink generation of the last look
    void poll_gaps();                              // the watchdog thread: attributes new output under-runs to a reason
    std::mutex wd_mutex_;
    std::condition_variable wd_cv_;
    std::atomic<bool> wd_stop_{false};             // written under wd_mutex_; the watchdog also reads it while it holds sink_mutex_ instead
    std::thread wd_thread_;                        // the watchdog: decides "lost" and restarts a stalled sink, off every other thread
    void watchdog_loop();
    void start_watchdog();
    void stop_watchdog();
    static bool probe_thunk(void* self);
    bool manage_delay_ = false;         // the fixed delay follows set_sonivox_event_delay_buffers (real route; tests opt in)
    // (audit O18-1): one write may carry a whole burst of messages (up to 1,000 bytes) or a piece of a long System Exclusive
    // message. write() hands the synth one MIDI message at a time, so the event buffer and the internal queue count, keep and drop
    // messages, not bursts. A System Exclusive message cut into pieces is collected here and handed over whole (index 0 file
    // playback, 1 live MIDI In; the sending thread only).
    // Running status is written out: every message handed over carries its own status byte, so a message dropped in front of it
    // can never make its data bytes mean something else. A short message cut between two writes is completed from the next one.
    std::vector<uint8_t> sysex_[2];
    bool in_sysex_[2] = {false, false};
    uint8_t running_[2] = {0, 0};          // the channel status in force (0 = none: cancelled by a system message)
    uint8_t part_[2][3] = {{0, 0, 0}, {0, 0, 0}};
    uint8_t part_n_[2] = {0, 0}, part_need_[2] = {0, 0};
    void reset_message_split();            // at open: nothing half-read is carried into a new session
    // short file messages of one write are collected here and handed to the event buffer in runs (one clock reading and
    // one publish per run instead of per message; every message is still decided on its own, in order). A System Exclusive piece
    // first hands over the run before it, so the order is the one the bytes had. Sending thread only.
    static const size_t kRunMax = 256;
    uint8_t run_bytes_[kRunMax * 3];
    output::SynthEventBuffer::BatchMessage run_msgs_[kRunMax];
    size_t run_n_ = 0;
    void flush_run();
    void push_one(const uint8_t* data, size_t length, bool live);
    void push_messages(const uint8_t* data, size_t length, bool live);
    // Wait means nothing is lost. A file message refused because Stop or Pause released the wait (the player already
    // counts it as sent: it was in BatchingOutput's write), and every file message after it, is kept here in order and handed over
    // first at the next file write (after a Wait restart or a Pause, the next worker's first one). A reset (discard_pending) and a
    // new open drop them, as they drop everything still queued. Sending thread only (under BatchingOutput's lock).
    std::vector<uint8_t> held_bytes_;
    std::vector<uint32_t> held_lengths_;
    void hold(const uint8_t* data, size_t length);
    void push_held();
    // (Not counted here: at a new open the counters start afresh, so a previous session's leftovers belong to no figure shown now.)
    void clear_held() { held_bytes_.clear(); held_lengths_.clear(); }
    size_t sysex_whole_limit(bool live) const;      // a System Exclusive message up to this size is handed over whole

public:
    // True (the real route, made with a SinkFactory): every start of the audio output sets the synth's timed events
    // and fixed delay from set_sonivox_event_delay_buffers() and the buffer length in use. False (default for a fixed sink, the
    // tests): the synth's own timing settings are left as the test set them. Set while closed.
    void set_manage_event_delay(bool on) { manage_delay_ = on; }
    // the longest System Exclusive message handed to the synth whole (longer ones go in pieces of this size; it is also
    // never more than half the internal queue's byte ring, so it always fits once the queue has drained).
    static const size_t kSysExWholeMax = 32768;
};

// The target for the real device: Sonivox into the audio output the settings choose. Null off Android (tests pass their own sink to the constructor).
std::unique_ptr<RouteTarget> make_sonivox_route_target(bool defer_start_wait = false);   // see set_defer_start_wait

// Status of the synth route that is open right now (any thread); empty text when none is open.
std::string sonivox_route_status_text();

// Level meter counters of the synth route that is open right now; false when none is open.
bool sonivox_route_stats(SynthStats& out);

// Stop: a player thread waiting for room in the built-in synth's event buffer (Wait mode) returns at once. Any thread; no-op when no synth route is open.
void sonivox_route_release_waiting_senders();

// applies the wanted internal queue size (global_synth_settings().queue_messages) to the open synth if that is safe now (its
// internal queue is empty). True when it is in force or no synth is open (it is applied at the next open). Not on the audio thread.
bool sonivox_route_apply_queue_size();

// Everything the synth statistics section shows, from the synth route that is open right now; false when none is open.
struct SynthRouteInfo {
    SynthStats stats;
    size_t ring_capacity = 0, ring_pending = 0;   // bytes
    int sample_rate = 0, channels = 0, frames_per_buffer = 0, buffer_count = 0;
    double queue_ms = 0;
    uint32_t library_version = 0;
    int max_voices = 0;
    SonivoxRouteTarget::OutputInfo output;
};
bool sonivox_route_info(SynthRouteInfo& out);

// The tap on CLIP: returns the statistics as they are (the volume change that follows resets them); false when no synth is open.
bool sonivox_route_take_clip(SynthStats& before);
// the synth volume changed in any way: every meter statistic starts again (SonivoxSynth::reset_meter); false when no synth is open.
bool sonivox_route_volume_changed();
// the player's statistics reset: the open synth's two worst-call figures start again (SonivoxSynth::restart_worst_render);
// false when no synth is open.
bool sonivox_route_restart_worst_render();

// apply_output_settings() of the synth route that is open right now (nothing to do, and true, when none is open).
bool sonivox_route_apply_output_settings(std::string& error);

// The audio session id of the open synth route (0 when none or unknown).
int sonivox_route_session_id();

// why nothing can be heard after a failed restart of the sound output, for the Sonivox page: 0 = nothing to say (the sound works,
// or the synth is not open), 1 = the output is tried again by itself, 2 = the synth ended and must be opened again. `why`: the reason.
int sonivox_route_output_problem(std::string& why);

// ---- MIDI In latency ----------------------------------------------------------------------------------
// The fixed delay that file playback's MIDI gets in the built-in synth, in audio buffers ("Sound buffer" length): 1 (default)
// = one buffer, the smallest that keeps every note at its exact place; 2 to 4 = more margin for a phone with irregular audio
// callbacks; 0 = none (each chunk plays at the start of the next buffer: notes may be up to one buffer uneven). Live MIDI In
// never waits for it. Takes effect at the next start of the audio output (apply_output_settings restarts it when it differs).
static const int kEventDelayBuffersMax = 4;
void set_sonivox_event_delay_buffers(int buffers);
int sonivox_event_delay_buffers();

// the AAudio queue in milliseconds while playing live (0 = the normal queue of the sound buffer in use). AAudio only.
// Takes effect at the next start of the audio output (apply_output_settings restarts it when it differs).
static const int kLiveQueueMsMax = 64;
void set_sonivox_live_queue_ms(int ms);
int sonivox_live_queue_ms();

// Rate of the audio output stream: 0 = automatic (the choice the measurements made, see stream_rate_automatic_native()),
// 1 = the phone's own rate (converted from 22,050 Hz in the player), 2 = 22,050 Hz (Android converts it). AAudio only.
// A debug build can override it with the file <app files folder>/latencylog containing "rate=native" or "rate=22050".
void set_sonivox_stream_rate_mode(int mode);
bool stream_rate_automatic_native();

// Set once by the player (player_jni.cpp): tells whether the calling thread is sending live MIDI In right now
// (midibn::app::live_send_active). Such writes are applied at the next audio block instead of a fixed delay later.
void set_sonivox_live_send_query(bool (*query)());

// The MIDI In latency probe. player_jni.cpp calls this when input bytes arrive in native code (before the live engine);
// the probe follows the first note-on of a key press through the engine's write and the audio callback that plays it.
void sonivox_probe_input(const uint8_t* data, size_t length);
// Measured MIDI In latency of the open synth route (from the bytes' arrival in native code to the moment the audio output
// says the buffer with the note leaves the speaker). False when nothing was measured (no note yet, or the output cannot
// measure its own delay, as OpenSL ES). last/average/best/worst in microseconds over the notes measured since the open.
struct MidiInLatency {
    int notes = 0;
    int last_us = 0, average_us = 0, best_us = 0, worst_us = 0;
    int to_engine_out_us = 0, to_block_us = 0, block_to_speaker_us = 0;   // the stages of the last note
};
bool sonivox_route_midi_in_latency(MidiInLatency& out);

} // namespace android
} // namespace midibn
