// The playback engine (Milestone 5, Group D): the port of v1 PlaybackEngine.cs and
// PlaybackEngine.Ordered.cs (v1.0.44), with the improvements of the register
// (v2/docs/DIFFERENCES_FROM_V1.md); every other behaviour is v1's.
//
// Platform access goes only through platform::EngineServices (clock, the two
// wake events, the waiter, worker threads) and the platform::MidiOutput the
// caller passes to start(). Nothing blocks except the engine mutex and those
// objects. v1 `lock (_sync)` is one engine mutex (recursive, because v1's
// Monitor is re-entered on the same thread, e.g. SetChannelOverride sending
// under the lock); v1 Volatile/Interlocked fields are std::atomic.
//
// v1 throws .NET exceptions from its public members; each corresponding
// member here returns an EngineError carrying v1's exception type name and
// Message (ok() when v1 does not throw). The engine's events (v1
// PlaybackEnded, PlaybackFailed, ChannelControlFailed) are callbacks invoked
// on the thread v1 raises them on (the worker thread).
//
// Public member map, v1 PlaybackEngine -> v2 PlaybackEngine:
//   DefaultQueueLengthLimit, DefaultQueueAgeLimitMicroseconds,
//   DefaultDropBufferCapacity, DefaultIntervalPolyphonyLimit
//                                        -> kDefault... constants
//   PlaybackEnded / PlaybackFailed / ChannelControlFailed (events)
//                                        -> set_playback_ended_handler / set_playback_failed_handler /
//                                           set_channel_control_failed_handler
//   State                                -> state()
//   ProcessingMicroseconds {get; set}    -> processing_microseconds() / set_processing_microseconds()
//   ServiceDurationMode {get; set}       -> service_duration_mode() / set_service_duration_mode()
//   MidiBitrate {get; set}               -> midi_bitrate() / set_midi_bitrate()
//   EventsPerSecond {get; set}           -> events_per_second() / set_events_per_second()
//   SetServiceConfiguration(...)         -> set_service_configuration(...)
//   SimulateSlowdown {get; set}          -> simulate_slowdown() / set_simulate_slowdown()
//   ApplyQueueLimitWithoutSlowdown       -> apply_queue_limit_without_slowdown() / set_...()
//   ChaseMidiStateOnPlaySeek             -> chase_midi_state_on_play_seek() / set_...()
//   PreservePlaybackQueueOnPauseSeek     -> preserve_playback_queue_on_pause_seek() / set_...()
//   OutputPacedTimeline                  -> output_paced_timeline() / set_output_paced_timeline()
//   ScaleNoteIntervalByTraffic           -> scale_note_interval_by_traffic() / set_...()
//   IntervalPolyphonyLimitEnabled        -> interval_polyphony_limit_enabled() / set_...()
//   IntervalPolyphonyLimit               -> interval_polyphony_limit() / set_interval_polyphony_limit()
//   QueueLengthLimit                     -> queue_length_limit() / set_queue_length_limit()
//   QueueAgeLimitEnabled                 -> queue_age_limit_enabled() / set_queue_age_limit_enabled()
//   QueueAgeLimitMicroseconds            -> queue_age_limit_microseconds() / set_queue_age_limit_microseconds()
//   DropBufferCapacity                   -> drop_buffer_capacity() / set_drop_buffer_capacity()
//   OverflowPolicy                       -> overflow_policy() / set_overflow_policy()
//   Start(song, output, mode[, startMicroseconds[, startPaused]])
//                                        -> start(song, output, mode, startMicroseconds = 0, startPaused = false)
//   Seek(targetMicroseconds)             -> seek()
//   Pause() / Resume() / Stop()          -> pause() / resume() / stop()
//   WorkerStopTimeoutMilliseconds        -> worker_stop_timeout_milliseconds() / set_...()
//   HasLiveWorker                        -> has_live_worker()
//   Unload()                             -> unload()
//   HasAttachedSong / HasAttachedOutput  -> has_attached_song() / has_attached_output()
//   ResetStatistics()                    -> reset_statistics()
//   SetChannelMonitoring(enabled)        -> set_channel_monitoring()
//   ChaseStateForNewMonitor(completion)  -> chase_state_for_new_monitor()
//   GetChannelSnapshot()                 -> channel_snapshot()
//   GetChannelOverride(channel, attr)    -> channel_override()
//   SetChannelOverride(channel, attr, v) -> set_channel_override()
//   IsChannelEnabled(channel)            -> is_channel_enabled()
//   SetChannelEnabled(channel, enabled)  -> set_channel_enabled()
//   ChaseLatestSourceChannelAttribute(channel, attr[, completion])
//                                        -> chase_latest_source_channel_attribute()
//   SendExplicitChannelAttribute(channel, attr, value[, completion])
//                                        -> send_explicit_channel_attribute()
//   GetSnapshot()                        -> snapshot()
//   MicrosecondsToTicks / TicksToMicroseconds (static)
//                                        -> time().microseconds_to_ticks() / ticks_to_microseconds()
//   Dispose()                            -> dispose() (the destructor also disposes)
//   SetDropTrace, SetSourceDispatchTrace, SetGateBoundaryDispatchHookForTesting,
//   SetGateLogicalOutputTraceForTesting  -> not ported: v1 test/diagnostic hooks that MainForm never
//                                           sets; with them unset v1 takes exactly the paths ported here.
// Additions for the lock-step harness (no v1 equivalent, no behaviour):
//   wake_generation()                    -> v1 _wakeGeneration (the spike's release signal for yields)
//   set_send_observer()                  -> called on the sending thread right before every output send
//                                           with the event as v1 passes it to IMidiOutput.Send.
#pragma once

#include "midibn/engine/channel_state.h"
#include "midibn/engine/engine_types.h"
#include "midibn/engine/ordered_adapters.h"
#include "midibn/engine/shared_live_view.h"
#include "midibn/engine/snapshot_eligible_counter.h"
#include "midibn/midi_output.h"
#include "midibn/models/queue.h"
#include "midibn/platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace midibn {
namespace engine {

// v1 Action<Exception> completion: called with error.ok() on success.
using ChannelControlCompletion = std::function<void(const EngineError& error)>;

// The engine state and logic, shared between the owning PlaybackEngine and
// its worker threads (each worker body holds a shared_ptr to it), so a worker
// that v1 would abandon can never touch freed memory.
class EngineCore : public std::enable_shared_from_this<EngineCore> {
public:
    static constexpr int32_t kDefaultQueueLengthLimit = 2000;
    static constexpr int64_t kDefaultQueueAgeLimitMicroseconds = 1000000;
    static constexpr int32_t kDefaultDropBufferCapacity = kDefaultQueueLengthLimit;
    static constexpr int32_t kDefaultIntervalPolyphonyLimit = 128;
    // Largest number of messages the immediate send loop sends between clock readings (DD-092). 16 is the shipped
    // value; the setter exists only for measuring tools and tests (not a user setting, never called by the apps).
    // The value is clamped to 1..kSendGroupMaxLimit and read once per burst.
    static constexpr int32_t kDefaultSendGroupMax = 16;
    static constexpr int32_t kSendGroupMaxLimit = 64;
    static void set_test_send_group_max(int32_t value);
    // Tests only: the worker waits this long (0 = no wait, the default) after its final reset, before it
    // releases thread_ (stands for a busy PC holding it there). Clamped to 0..5000.
    static void set_test_exit_release_delay_ms(int32_t value);
    static void set_test_pause_restart_delay_ms(int32_t value);   // Pause between the old run and the new one
    static int32_t test_send_group_max();
    // test switch, off by default (not a user setting; set by the Windows players' --one-clock-read and by
    // tests): an immediate burst starts its stopwatch at the clock reading the worker took for the song clock just
    // before it, instead of reading the clock again. Never with the Output-paced timeline on (that burst reads as before).
    static void set_test_one_clock_read(bool on);
    static bool test_one_clock_read();
    // Tests only: how many immediate bursts started at the song clock's reading in this process.
    static int32_t test_one_clock_reads_reused();
    // Tests only: how many times the Output-paced timeline paced a whole send group in this process.
    static int64_t test_output_paced_group_slips();
    // Tests only: how many times the Output-paced timeline started a hold of the song clock (not nested).
    static int64_t test_output_paced_holds();

    explicit EngineCore(std::shared_ptr<platform::EngineServices> services);
    ~EngineCore();
    EngineCore(const EngineCore&) = delete;
    EngineCore& operator=(const EngineCore&) = delete;

    // ---- events
    void set_playback_ended_handler(std::function<void()> handler);
    // called (on the resetting thread) when the last running final reset has finished, so a front end that
    // waits for it (a Play pressed meanwhile, an output close) is woken; the stopped worker has left the engine by then.
    void set_final_reset_finished_handler(std::function<void()> handler);
    void set_playback_failed_handler(std::function<void(const EngineError&)> handler);
    void set_channel_control_failed_handler(std::function<void(int, ChannelAttribute, const EngineError&)> handler);
    // Like the handler above and called together with it, and also says whether the failed request was an
    // enable / disable (mute) request, whose `attribute` argument is only a placeholder (v1 reports it as
    // Bank MSB; the Channels window shows that failure on the Ch cell, DD-033).
    void set_channel_control_failure_detail_handler(std::function<void(int, ChannelAttribute, bool, const EngineError&)> handler);
    // Owner teardown (PlaybackEngine's destructor, after dispose()): detaches
    // every worker still running (v1 abandons it) and drops the handlers.
    void abandon_workers();

    // ---- settings
    PlaybackState state();
    int64_t processing_microseconds() const { return settings()->processing_microseconds; }
    void set_processing_microseconds(int64_t value);
    ServiceDurationMode service_duration_mode() const { return settings()->mode; }
    void set_service_duration_mode(ServiceDurationMode value);
    int64_t midi_bitrate() const { return settings()->midi_bitrate; }
    void set_midi_bitrate(int64_t value);
    int64_t events_per_second() const { return settings()->events_per_second; }
    void set_events_per_second(int64_t value);
    void set_service_configuration(ServiceDurationMode mode, int64_t processingMicroseconds, int64_t midiBitrate,
        int64_t eventsPerSecond);
    bool simulate_slowdown() const { return simulate_slowdown_.load() != 0; }
    void set_simulate_slowdown(bool value);
    bool apply_queue_limit_without_slowdown() const { return apply_queue_limit_without_slowdown_.load() != 0; }
    void set_apply_queue_limit_without_slowdown(bool value) { apply_queue_limit_without_slowdown_.store(value ? 1 : 0); }
    bool chase_midi_state_on_play_seek() const { return chase_midi_state_on_play_seek_.load() != 0; }
    void set_chase_midi_state_on_play_seek(bool value);
    // (DD-280): a device that has never seen the song's earlier events must get the right
    // instruments whatever the option above says. One-shot request for the NEXT start (consumed by it):
    //   newOutput: the device is a different one (or was reopened): the chase at the start position is sent even when
    //              the option is off, after a neutral baseline.
    //   newSong:   the device is kept open from an earlier song: the channels that song (and any earlier one) set are
    //              reset to a neutral baseline first, so its instruments cannot linger.
    // The baseline: all notes off and reset all controllers on each channel concerned, then bank 0 / program 0 /
    // volume 100 / pan 64 for what the chase does not supply and the song does not set before the channel's first note.
    // All of it is sent through the ordinary counted path, so the statistics show it. A start without a request is
    // exactly as before.
    void request_clean_start(bool newOutput, bool newSong);
    // after a stop, the first event the Wait (Queue) worker had not yet sent; -1 when not known (another
    // mode ran, or nothing ran). request_next_start_event_index() makes the next start() begin at that event (by place,
    // not by time) when it is earlier than the start time's own place; it is used once.
    int32_t resume_event_index() const { return resume_event_index_.load(std::memory_order_acquire); }
    void request_next_start_event_index(int32_t index) { next_start_event_index_.store(index); }
    // The output reports it is ready (the BASSMIDI companion has loaded its soundfont): send the neutral baseline and
    // the chase for the current position to the output now (Playing), when it is next resumed (Paused), or at the next
    // start (Stopped). Does nothing without a song.
    void rechase_output();
    bool preserve_playback_queue_on_pause_seek() const { return preserve_playback_queue_on_pause_seek_.load() != 0; }
    void set_preserve_playback_queue_on_pause_seek(bool value) { preserve_playback_queue_on_pause_seek_.store(value ? 1 : 0); }
    bool output_paced_timeline() const { return output_paced_timeline_.load() != 0; }
    void set_output_paced_timeline(bool value) { output_paced_timeline_.store(value ? 1 : 0); }
    // Output-paced timeline allowance in microseconds (0 = None: the song clock stops during every
    // send, as before). Above 0, a send stops the clock only while the message being sent is more than this late;
    // lateness up to the allowance passes unheard, only the excess makes the song slip (never won back).
    static constexpr int64_t kMaximumOutputPacedAllowanceMicroseconds = 1000000;
    int64_t output_paced_allowance_microseconds() const { return output_paced_allowance_us_.load(); }
    void set_output_paced_allowance_microseconds(int64_t value)
    {
        output_paced_allowance_us_.store(value < 0 ? 0 : value > kMaximumOutputPacedAllowanceMicroseconds
            ? kMaximumOutputPacedAllowanceMicroseconds : value);
    }
    // Few-processor yield option: the "behind" interval in microseconds (0 = off); may change while playing.
    void set_behind_yield_microseconds(int64_t microseconds);
    // (test switch --few-cpu-slice): how many sends pass between two "behind" checks (rounded up to a power of
    // two, 1..64; default 64). A slow device (hundreds of microseconds per message on a 386) makes 64 sends tens of ms.
    void set_behind_yield_check_every(int sends) { behind_check_mask_.store(behind_yield_check_mask(sends), std::memory_order_relaxed); }
    static uint32_t behind_yield_check_mask(int sends) { uint32_t p = 1; while (p < 64u && static_cast<int>(p) < sends) p <<= 1; return p - 1; }
    bool scale_note_interval_by_traffic() const { return scale_note_interval_by_traffic_.load() != 0; }
    void set_scale_note_interval_by_traffic(bool value) { scale_note_interval_by_traffic_.store(value ? 1 : 0); }
    bool interval_polyphony_limit_enabled() const { return interval_polyphony_limit_enabled_.load() != 0; }
    void set_interval_polyphony_limit_enabled(bool value) { interval_polyphony_limit_enabled_.store(value ? 1 : 0); }
    int32_t interval_polyphony_limit() const { return interval_polyphony_limit_.load(); }
    void set_interval_polyphony_limit(int32_t value);
    int32_t queue_length_limit() const { return queue_length_limit_.load(); }
    void set_queue_length_limit(int32_t value);
    bool queue_age_limit_enabled() const { return queue_age_limit_enabled_.load() != 0; }
    void set_queue_age_limit_enabled(bool value);
    int64_t queue_age_limit_microseconds() const { return queue_age_limit_microseconds_.load(); }
    void set_queue_age_limit_microseconds(int64_t value);
    int32_t drop_buffer_capacity() const { return queue_length_limit(); }
    void set_drop_buffer_capacity(int32_t value) { set_queue_length_limit(value); }
    OverflowPolicy overflow_policy() const { return static_cast<OverflowPolicy>(overflow_policy_.load()); }
    void set_overflow_policy(OverflowPolicy value) { overflow_policy_.store(static_cast<int32_t>(value)); }
    int32_t worker_stop_timeout_milliseconds() const { return worker_stop_timeout_milliseconds_.load(); }
    void set_worker_stop_timeout_milliseconds(int32_t value) { worker_stop_timeout_milliseconds_.store(value < 1 ? 1 : value); }

    // ---- transport
    // The core shares ownership of the song and the output.
    // `continuation` (DD-007): the caller is restarting where playback just was (a setting changed, the output
    // changed), so the events at exactly `startMicroseconds` have already been sent and are not sent again.
    // False for a start the person chose (from the beginning, or a position they picked): events at the start
    // position play.
    EngineError start(std::shared_ptr<const PlaybackSong> song, std::shared_ptr<platform::MidiOutput> output, ProcessingMode mode,
        int64_t startMicroseconds = 0, bool startPaused = false, bool continuation = false);
    EngineError seek(int64_t targetMicroseconds);
    // Tempo scale (DD-180), percent 10..400, 100 = off (exactly the unscaled engine). Positions given to
    // start/seek and reported in the snapshot stay in the song's own time; the events' times (and so the rates,
    // queue ages and lags the models see) are the scaled ones. While playing, the change re-anchors at the current
    // position: nothing jumps and no event is lost or repeated. Out-of-range values are clamped.
    void set_tempo_scale(int percent);
    // MIDI In: the attached source (a growing live source) has new events; wakes the worker so it looks again. Nothing
    // else about the engine changes; a song never calls this.
    void notify_source_grown() { signal_wake(); }
    // with "Live notes skip the song's queue" off, MIDI In shares this engine:
    // while a run of the classic (non-preserving) loops plays, `feed` takes the keys and the worker inserts them into
    // its event list (MergedLiveView), so they wait in the same queue, follow the same model and count in Statistics.
    // Null detaches. Takes effect at the next run (start, seek, pause/resume); a detach also closes the open run.
    void attach_shared_live(std::shared_ptr<SharedLiveFeed> feed);
    // Live messages lost because a run's merged view was full.
    // MIDI In: the clock reading at which the current run's transport time was 0 (a run that started at position 0).
    int64_t run_start_stamp() { std::lock_guard<std::recursive_mutex> lock(sync_); return run_start_stamp_; }
    int64_t clock_ticks_now() { return now_stamp(); }
    int tempo_scale() const { return tempo_scale_percent_.load(); }
    EngineError pause();
    void resume();
    EngineError stop();
    // the stop of a restart (stop, change a setting, continuation start). In Wait (Queue) mode the
    // output is neither reset nor silenced here: what it accepted but has not played yet (the built-in synth's own
    // backlog) stays, because the engine counted it as sent and the restart continues after it. The next start()
    // keeps it only when it continues the same song on the same output in Wait mode from the place this stop published
    // (resume_event_index); any other start, and any stop, pause, seek or unload, resets and silences the output as
    // stop() does. In the other modes this is stop().
    EngineError stop_for_restart();
    EngineError unload();
    EngineError dispose();
    bool has_live_worker();
    // the live worker has passed its exit point (it sends nothing more but its final reset) and has not yet
    // released itself; when true, the final_reset_finished handler is called once that release is done.
    bool worker_past_exit_point();
    bool has_attached_song();
    bool has_attached_output();

    // ---- statistics and channels
    PlaybackSnapshot snapshot();
    void reset_statistics();
    void set_channel_monitoring(bool enabled);
    bool chase_state_for_new_monitor(ChannelControlCompletion completion);
    std::shared_ptr<const ChannelPlaybackSnapshot> channel_snapshot() const;
    // v1 GetChannelOverride / IsChannelEnabled throw for a channel outside
    // 0..15 (IndexOutOfRange / ArgumentOutOfRange); these return
    // ChannelOverrideState::kAutoValue / false instead (precondition: 0..15).
    int32_t channel_override(int channel, ChannelAttribute attribute) const;
    EngineError set_channel_override(int channel, ChannelAttribute attribute, int32_t value);
    // A rule (scale, shift, keep between) for the values the song sends; it is heard at once: when
    // the song has already set the value, its latest value is sent again as the new rule makes it (with ChannelRule(),
    // which switches the rule off, as the song has it). Nothing is sent before the song sets the value, while a value is
    // forced, or on a channel that is off. No rule for a channel or value that cannot have one.
    ChannelRule channel_rule(int channel, ChannelAttribute attribute) const;
    EngineError set_channel_rule(int channel, ChannelAttribute attribute, const ChannelRule& rule);
    // The rule that changes the song's notes on a channel (velocity, key shift); heard from the next note start on.
    // Notes that sound keep their key until their release, also when the rule is changed or switched off.
    ChannelNoteRule channel_note_rule(int channel) const { return channel_overrides_.note_rule(channel); }
    EngineError set_channel_note_rule(int channel, const ChannelNoteRule& rule);
    bool is_channel_enabled(int channel) const;
    EngineError set_channel_enabled(int channel, bool enabled);
    EngineError chase_latest_source_channel_attribute(int channel, ChannelAttribute attribute,
        ChannelControlCompletion completion = ChannelControlCompletion());
    EngineError send_explicit_channel_attribute(int channel, ChannelAttribute attribute, int32_t value,
        ChannelControlCompletion completion = ChannelControlCompletion());

    // ---- time and harness support
    const TimeConversion& time() const { return time_; }
    int32_t wake_generation() const { return static_cast<int32_t>(wake_generation_.load()); }
    void set_send_observer(std::function<void(const models::EventView&)> observer) { send_observer_ = std::move(observer); }

private:
    enum class ChannelTransitionBoundary { Pause, Seek, Stop };
    enum class ChannelControlKind { SetEnabled, Chase, MonitorStateChase };

    struct PreservedSeekRequest {
        int32_t generation;
        int64_t target_microseconds;     // timeline time of the target
        int32_t target_event_index;
        int64_t target_song_microseconds = 0;   // the target in the song's own time
        int32_t resolved_percent = 100;  // the scale the target was placed for (resolve_preserved_seek_request)
    };

    struct ChannelControlRequest {
        ChannelControlKind kind = ChannelControlKind::SetEnabled;
        int channel = -1;
        ChannelAttribute attribute = ChannelAttribute::BankMsb;
        int32_t value = 0;
        std::shared_ptr<const PlaybackSong> expected_song;
        ChannelControlCompletion completion;
        std::atomic<int32_t> completed{ 0 };
        bool has_completion() const { return static_cast<bool>(completion); }
        void complete(const EngineError& error);
    };
    using ControlRequestPtr = std::shared_ptr<ChannelControlRequest>;

    // A captured exception being propagated (see capture()).
    template <typename Body> static bool capture(Body&& body, EngineError& error);
    static EngineError from_model(const models::ModelException& exception);
    [[noreturn]] static void raise(const char* type, const std::string& message);
    [[noreturn]] static void raise(const EngineError& error) { throw error; }
    static void check_output(const platform::OutputStatus& status);
    static EngineError output_error(const platform::OutputStatus& status);

    std::shared_ptr<const ServiceDurationSettings> settings() const { return std::atomic_load(&service_settings_); }
    void publish_settings(std::shared_ptr<const ServiceDurationSettings> next)
    {
        std::atomic_store(&service_settings_, next);
        settings_generation_.fetch_add(1);
    }
    // Changes with every publish_settings: lets the hot loop notice a new settings object with one atomic read
    // instead of loading the shared pointer for every event.
    uint32_t settings_generation() const { return settings_generation_.load(); }
    int64_t now_stamp() const { return clock_.now_ticks(); }
    // transport minus clock (both in clock ticks) while playing without a paced hold; false otherwise (send_timing_probe.h).
    bool send_due_offset(int64_t& offset);
    int64_t micros_to_ticks(int64_t us) const { return time_.microseconds_to_ticks(us); }
    int64_t ticks_to_micros(int64_t ticks) const { return time_.ticks_to_microseconds(ticks); }
    // micros_at reads the stored time alone; records[index] would decode the whole record first. Inline:
    // the burst reads two times per send group, and the out-of-line call showed in the 170M profile.
    int64_t event_micros(int32_t index) const { return events_.micros_at(index); }
    models::EventView event_at(int32_t index) const { return events_.at(index); }
    int32_t event_count() const { return events_.count(); }

    // transport (PlaybackEngine.cs)
    void start_impl(std::shared_ptr<const PlaybackSong> song, std::shared_ptr<platform::MidiOutput> output, ProcessingMode mode,
        int64_t startMicroseconds, bool startPaused, bool continuation);
    void seek_impl(int64_t targetMicroseconds);
    void pause_impl();
    // Returns true when the output's backlog was kept (the caller's start uses that, not its own guess).
    bool stop_worker_for_transition(const char* operation, ChannelTransitionBoundary channelBoundary,
        bool keepOutputBacklog = false);
    void unload_impl();
    void start_worker_locked();
    void reap_finished_threads_locked();

    // channel controls
    void submit_channel_control(const ControlRequestPtr& request);
    void apply_pending_channel_controls();
    std::vector<ControlRequestPtr> drain_channel_control_requests_locked();
    static void complete_retired_channel_controls(const std::vector<ControlRequestPtr>& requests,
        const EngineError& error);
    bool execute_channel_control(const ChannelControlRequest& request);   // false: a full output gave it back unsent at a Pause
    // what a full output gave back at a Pause that keeps the queue is sent when playing goes on.
    void send_unsent_silences();
    bool control_send_given_back();                                    //
    bool forced_value_can_go_out();                                    //
    bool channel_work_waits_locked();                                  //
    std::vector<ControlRequestPtr> drain_unreached_controls_locked();  
    // The two musical gates' ordinary loops forget a channel's notes when it was switched off, also when it is on again by then.
    bool gate_forgets_silenced_notes() const
    { return !worker_ordered_ && (mode_ == ProcessingMode::PerNoteIntervalGate || mode_ == ProcessingMode::DelayedNoteOff); }
    std::atomic<int32_t> unsent_silences_{ 0 };   // channels switched off whose silencing messages came back
    // forced values set while a final reset runs, for the end of that reset (under sync_).
    struct OverrideFailure { int channel; ChannelAttribute attribute; EngineError error; };
    std::array<int32_t, 16> overrides_after_reset_{};
    std::vector<OverrideFailure> send_overrides_after_reset_locked();
    void report_override_failures(const std::vector<OverrideFailure>& failures);   // under no lock

    // worker
    void playback_worker();
    bool has_preserved_seek_request();
    bool finish_ordered_run();   // see there
    void publish_resume_event_index(int32_t index);
    bool dispatch_protected_all_notes_off(bool keepRefusedOnRelease = false);
    void run_queue_mode(platform::Waiter& waiter);
    void run_drop_mode(platform::Waiter& waiter);
    void run_virtual_forward_drop_mode(platform::Waiter& waiter);
    void record_virtual_drop(int32_t eventIndex);
    void publish_virtual_queue(const models::ForwardDropQueue& queue);
    void run_per_note_interval_gate(platform::Waiter& waiter);
    void run_delayed_note_off(platform::Waiter& waiter);
    void run_note_attack_limit(platform::Waiter& waiter);
    void run_output_rate_limit(platform::Waiter& waiter);
    void run_output_rate_limit_body(platform::Waiter& waiter, models::OutputRateGate& gate);
    void add_musical_limit_exclusions(int64_t rejectedAttacks, int64_t suppressedReleases);
    void add_output_rate_exclusions(int64_t rejectedAttacks, int64_t suppressedReleases, int64_t rejectedOtherMessages);
    void add_gate_filtered(int64_t count);
    void advance_gate_effective_speed_frontier(int64_t sourceMicroseconds);
    void dispatch(int32_t eventIndex, int64_t actualTransportTicks);
    void dispatch(int32_t eventIndex, int64_t actualTransportTicks, int64_t& providerSendStart, int64_t& providerSendEnd);
    void dispatch_midi_event(const models::EventView& midiEvent);
    bool dispatch_unless_refused_on_release(int32_t eventIndex);
    struct SharedLiveRun;
    template <class Queue>   // (engine_ordered.cpp)
    bool dispatch_ordered_kept(const OutputWorkItem& item, Queue& queue, SharedLiveRun* sharedRun, int64_t& sendStarted, int64_t* dueStamp = nullptr);
    void count_dispatched(const models::EventView& midiEvent);
    void dispatch_midi_event(const models::EventView& midiEvent, int64_t& providerSendStart, int64_t& providerSendEnd);
    // no clock stamp (current_transport_ticks_and_stamp; the burst then reads the clock itself).
    static constexpr int64_t kNoClockStamp = INT64_MIN;
    // stampAtTransport: the clock stamp at which transportAtBatchStart was read, or kNoClockStamp (used only with the
    // test switch on).
    void dispatch_immediate_range(int32_t& nextIndex, int32_t endExclusive, int64_t transportAtBatchStart,
        const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, int64_t stampAtTransport = kNoClockStamp);

    class FilteredSourceEvents;
    void dispatch_immediate_filtered_range(int32_t& nextIndex, int32_t endExclusive, int64_t transportAtBatchStart,
        FilteredSourceEvents& filtered, int64_t& eligiblePending,
        const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, bool classifySourceAtDispatch = false,
        bool keepRefusedOnRelease = false, int64_t stampAtTransport = kNoClockStamp);
    // The loop behind both (register entry DD-065): `filtered` and `eligiblePending` are null for the unfiltered form.
    // `keepRefusedOnRelease` (Wait mode only): a send the output refused because Stop/Pause released its
    // waiting sender ends the burst with `nextIndex` back on that event, so it counts as not yet sent.
    void dispatch_immediate_burst(int32_t& nextIndex, int32_t endExclusive, int64_t transportAtBatchStart,
        FilteredSourceEvents* filtered, int64_t* eligiblePending,
        const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, bool classifySourceAtDispatch,
        bool keepRefusedOnRelease = false, int64_t stampAtTransport = kNoClockStamp);
    // the send just made was refused because Stop/Pause released the output's waiting sender. Asks the
    // output only while dispatch is suspended (the release always comes after that flag), so the hot path pays one load.
    bool last_send_refused_on_release();
    // `sent`: when not null (channel monitoring on), receives what the channel monitor records for this send (DD-092).
    // returns nothing; the burst reads the intended times of only the first and last send of each group
    // (event_micros), not of every send.
    void send_burst_event(int32_t eventIndex, bool direct, ChannelStateTracker::SentRecord* sent);
    // the first event in [from, limit) whose intended time is after `latestDue` (limit if none): the
    // linear scan's answer (DD-066), found by doubling steps and then halving (event times never decrease).
    int32_t find_due_end(int32_t from, int32_t limit, int64_t latestDue) const;
    // Filled by MidiOutput::try_send_short only when a send fails (so a send that works builds no status and no
    // string); used by the sending thread only, never read as a result unless the call returned false.
    platform::OutputStatus send_failure_;
    // the output's direct_short_entry() for the current send batch of an immediate burst, or null (sending thread only).
    platform::MidiOutput::DirectShortEntry burst_direct_entry_ = nullptr;
    // the output's direct_short_call() for the same batch (function null = none); only asked for when
    // burst_direct_entry_ is null (sending thread only).
    platform::MidiOutput::DirectShortCall burst_direct_call_;
    void ask_burst_direct_call();
    void send_by_direct_call(uint32_t packed);
    void begin_immediate_burst(int32_t nextSource, int32_t eventIndex);
    void end_immediate_burst_locked();
    void settle_immediate_burst_locked();
    void update_queue(int64_t queue, bool inService);
    void publish_structural_due_work(int32_t nextArrival, int64_t pending, int64_t oldestPendingDueMicroseconds,
        bool inService, int64_t inServiceDueMicroseconds, int64_t futureDueMicroseconds, int32_t futureDueCount);
    void publish_drop_queue(int32_t nextArrival, int32_t pending, bool inService);
    void publish_drop_queue(int32_t nextArrival, const models::PendingMidiQueue& pending, bool inService,
        int64_t logicalNowMicroseconds);
    bool queue_age_exceeded(const models::PendingMidiQueue& pending, int64_t logicalNowMicroseconds, int64_t limit);
    void measure_published_due_work(int32_t nextSource, int64_t admittedPending, int32_t admittedOldestEvent,
        int64_t admittedOldestDueMicroseconds, bool inService, int64_t inServiceDueMicroseconds,
        int64_t structuralDueMicroseconds, int32_t structuralDueCount, int64_t playbackTicks);
    int64_t published_in_service_due_microseconds();
    int64_t count_snapshot_eligible(int32_t startInclusive, int32_t endExclusive);
    void record_channel_drop(int32_t eventIndex);
    void publish_channel_state(bool force);
    // The same with a clock reading the caller already has (`nowStamp`, from now_stamp()).
    void publish_channel_state_at(int64_t nowStamp, bool force);
    void send_to_output(platform::MidiOutput& output, const models::EventView& midiEvent);
    // the same without the per-thread "is this a worker's run" read: only for sends known to run inside this
    // engine's own worker run (send_scheduled_event; see there).
    void send_to_output_in_worker_run(platform::MidiOutput& output, const models::EventView& midiEvent);
    // call before each send; does nothing unless the few-processor yield option is on (behind_yield_ticks_ != 0).
    // `output` is the output this thread is sending to; it hands over what it collected before the pause.
    void yield_if_behind(platform::MidiOutput* output) { if (behind_yield_on_.load(std::memory_order_relaxed) != 0) yield_if_behind_slow(output); }
    void yield_if_behind_slow(platform::MidiOutput* output);
    bool send_scheduled_event(const models::EventView& midiEvent, bool trackChannels);
    bool send_scheduled_event(const models::EventView& midiEvent, bool trackChannels, int64_t& providerSendStart,
        int64_t& providerSendEnd);
    void send_protected_event(const models::EventView& midiEvent) { send_protected_event(*output_, midiEvent); }
    void send_protected_event(platform::MidiOutput& output, const models::EventView& midiEvent);
    void send_rate_counted_essential_event(platform::MidiOutput& output, const models::EventView& midiEvent);
    void send_rate_counted_essential_event(const models::EventView& midiEvent)
    { send_rate_counted_essential_event(*output_, midiEvent); }
    void record_output_rate_dispatch(const models::EventView& midiEvent, int64_t dispatchTimestamp, bool protectedTraffic);
    void retire_drop_filtered_backlog(FilteredSourceEvents& filtered, models::PendingMidiQueue& pending,
        models::CompleteNoteTracker& completeNotes, int32_t& inService, int64_t& completionTicks, int64_t now,
        models::ServiceDurationClock& serviceClock, models::ServiceDurationClock& beforeCurrentService);
    bool has_active_source_filters() const;
    bool passes_source_filters_quickly(int32_t eventIndex) const;
    bool mark_source_filtered(int32_t eventIndex, FilteredSourceEvents& filtered);
    bool mark_new_source_filtered(int32_t eventIndex, FilteredSourceEvents& filtered);
    void admit_unlimited_range(int32_t startInclusive, int32_t endExclusive, FilteredSourceEvents& filtered,
        int64_t& eligiblePending);
    void retire_unlimited_filtered_backlog(int32_t nextProcess, int32_t nextArrival, FilteredSourceEvents& filtered,
        int64_t& eligiblePending, int32_t& inService, int64_t& completionTicks, int64_t& lastCompletionTicks,
        int64_t now, models::ServiceDurationClock& serviceClock, models::ServiceDurationClock& beforeCurrentService);
    int32_t take_next_eligible(int32_t& nextProcess, int32_t nextArrival, FilteredSourceEvents& filtered);
    void apply_pending_overrides();
    // DD-434): right after a song's "reset all controllers" was sent, the forced values it undid
    // on its channel are sent again (not song events: not counted as processed). `publish` false leaves the channel
    // monitor's publication to the caller (an immediate burst publishes when its group closes).
    void send_forced_after_song_reset(const models::EventView& songEvent, bool publish = true);
    void apply_pending_state_chase();
    void restore_unsent_clean_start();      // only once the worker that took it has left its loops
    void clean_start_sent();
    std::vector<models::EventView> baseline_messages(const PlaybackSong& song, uint16_t channelMask,
        int32_t eventIndexExclusive, const std::vector<models::EventView>& chase) const;
    void publish_channel_state_before_wait(int64_t targetTicks, int64_t nowTicks);
    void publish_unlimited_queue(int32_t nextProcess, int64_t eligiblePending, bool inService);
    void set_current_lag(int64_t lag);
    int64_t next_playback_service_microseconds(models::ServiceDurationClock& clock, const models::EventView& midiEvent);
    // (TRACE-3 change 4): `seenGeneration` is settings_generation() as last read by this loop, read
    // before `settings` was loaded; the shared settings object is loaded only when the counter moved.
    void update_service_clock(models::ServiceDurationClock& clock,
        std::shared_ptr<const ServiceDurationSettings>& settings, uint32_t& seenGeneration);
    bool wait_while_paused();
    struct SharedLiveRun {   // the worker's own sharing state for its run
        std::shared_ptr<SharedLiveFeed> feed;
        std::shared_ptr<MergedLiveView> view;
        SharedLiveFeed::Owner owner = 0;
        bool opened = false;
        bool ended = false;   // the loop's source is complete (a gate's tail): no more intake
        bool held = false;    // this worker holds the feed (end_shared_live_intake)
        bool ordered = false; // a playback-preserving loop (absorb_shared_live_ordered)
        int32_t closing_cursor = -1;   // the closing generation's source cursor at a preserved Seek
        std::vector<SharedLiveFeed::Item> buffer;
    };
    static thread_local SharedLiveRun* t_shared_live_run_;   // set by the worker thread for its run, else null
    static thread_local const EngineCore* t_worker_core_;    // the engine whose worker run sends on this thread
    // (TRACE-3 change 10): wait_while_paused with t_shared_live_run_ as the loop read it once at its start
    // (only the worker thread sets it, before and after the loops, so the loop's copy is the value a read would give).
    // `pausedSince` (when 0) gets the clock at which this call first saw the Pause: a Pause that lands after the
    // loop looked at the state itself still moves the loop's clock anchors.
    bool wait_while_paused(SharedLiveRun* sharedRun, int64_t* pausedSince = nullptr);
    // other files reach it only through these two (defined beside it), so no file but playback_engine.cpp needs
    // the thread_local wrapper with its weak init-function check (the 98 FM check hc.sh flags that guarded call to address 0)
    static SharedLiveRun* shared_live_run();
    static void set_shared_live_run(SharedLiveRun* run);
    // the waiter of the worker run on this thread (null elsewhere); wait_while_paused tells it the run is idle.
    // Kept in playback_engine.cpp for the same reason as the two above.
    static void set_worker_waiter(platform::Waiter* waiter);
    void absorb_shared_live(SharedLiveRun& run);
    void insert_shared_live(SharedLiveRun& run, int64_t timelineMicros);
    void absorb_shared_live_ordered(const PlaybackGeneration* tail);
    void note_shared_live_closing(const PlaybackGeneration* tail);
    void begin_shared_live_epoch();
    void end_shared_live_intake();
    // the song's index for a position of events_ (identical unless the merged view is in use).
    int32_t song_index_of(int32_t position) const;
    void prepare_shared_view_locked();
    bool worker_uses_ordered_loops(ProcessingMode mode) const;
    SharedLiveFeed::Owner hold_shared_live_run(std::shared_ptr<SharedLiveFeed>& feed);
    void finish_shared_live_run(const std::shared_ptr<SharedLiveFeed>& feed, SharedLiveFeed::Owner owner, bool workerStopped);
    void acknowledge_preserved_pause();
    void signal_wake();
    bool wait_microseconds(platform::Waiter& waiter, int64_t microseconds);
    void wait_until(platform::Waiter& waiter, int64_t targetTicks, int32_t iterationWakeGeneration);
    bool is_active();
    bool is_playing();
    bool should_retire_worker_at_dispatch_boundary();
    bool wait_out_preserved_pause();   // see there
    int64_t current_transport_ticks();
    // the same value with the same single clock reading, and in `stamp` that reading when the song clock
    // is simply running at it (Playing, no predecessor wait, no Output-paced hold, not on a group slip's floor),
    // otherwise kNoClockStamp.
    int64_t current_transport_ticks_and_stamp(int64_t& stamp);
    int64_t current_transport_ticks_locked();
    void freeze_transport_locked();
    // eventTicks: the intended transport time of the message being sent (kNoPacedEventTicks: unknown; the hold is
    // then literal whatever the allowance).
    static constexpr int64_t kNoPacedEventTicks = INT64_MIN;
    bool begin_output_paced_hold(int64_t eventTicks = kNoPacedEventTicks);
    void end_output_paced_hold(bool entered);
    void start_output_paced_service_hold(int64_t serviceTicks, bool& entered, int64_t& completionStamp,
        int64_t eventTicks = kNoPacedEventTicks);
    // The allowance in clock ticks (0 = None).
    int64_t output_paced_allowance_ticks() const
    {
        int64_t us = output_paced_allowance_us_.load(std::memory_order_relaxed);
        return us > 0 ? micros_to_ticks(us) : 0;
    }
    // An event's intended time for a hold, read only while an allowance is set (None reads nothing more than before).
    int64_t paced_event_ticks(int32_t eventIndex) const
    {
        return output_paced_allowance_us_.load(std::memory_order_relaxed) > 0 ? event_ticks(eventIndex) : kNoPacedEventTicks;
    }
    int64_t paced_event_ticks(const models::EventView& midiEvent) const
    {
        return output_paced_allowance_us_.load(std::memory_order_relaxed) > 0 ? micros_to_ticks(midiEvent.micros)
                                                                              : kNoPacedEventTicks;
    }
    // Ordered paths: how far to shift the source-clock anchors after a send that held the song for heldTicks;
    // dueStamp = the item's due clock stamp (kNoPacedEventTicks: unknown). None: heldTicks, as before.
    int64_t output_paced_slip_ticks(int64_t heldTicks, int64_t dueStamp);
    // (project decision of 12-10: the Output-paced timeline is "slower enabled than disabled, setting an allowance makes
    // it much furthermore slower, although I expected the performance of the alternative timeline mode to be identical
    // to the main timeline mode"): the burst loop's pacing for an output that sends fast, once per send group instead
    // of a hold around every message: the song clock is held back by `ticks` (what the group's sends took, less the
    // allowance's share) under one lock. Nothing happens unless the option is on, the song is playing and no hold runs.
    // With an allowance `lastEventTicks` is the intended time of the group's last message: the slip is then at most
    // the part by which the song clock, read under the lock, is beyond that time plus the allowance (the burst loop's
    // own lock-free estimate can only be too high, so it decides whether to come here at all).
    void apply_output_paced_group_slip(int64_t ticks, int64_t lastEventTicks = kNoPacedEventTicks);
    // the clock ticks until the song clock reads `targetTicks` (zero or less: it already does). While the
    // clock stands at a group slip's floor the real distance is the shifted clock's, so a wait sleeps for all of it
    // instead of waking early and spinning for the slip's length.
    int64_t ticks_until_transport(int64_t targetTicks);
    // The sending thread only: the last burst that sent something ended with the output taking its messages fast (a
    // send group of more than one message was allowed). The next burst's first message is then paced with its group
    // too, without a hold of its own; false at the start, so a slow output never loses a hold it had.
    bool burst_output_fast_ = false;
    int64_t event_ticks(int32_t eventIndex) const { return micros_to_ticks(event_micros(eventIndex)); }
    void reset_statistics_locked();
    static int64_t clamp_position(const PlaybackSong& song, int64_t microseconds);
    static int32_t find_first_event_at_or_after(const PlaybackSong& song, int64_t microseconds)
    { return song.events.lower_bound_by_time(microseconds); }
    // The first event strictly after `microseconds` (the events at that time have already been sent).
    static int32_t find_first_event_after(const PlaybackSong& song, int64_t microseconds)
    { return song.events.lower_bound_by_time(microseconds == models::kInt64Max ? microseconds : microseconds + 1); }
    int32_t find_first_event_after_transport(int32_t startIndex, int64_t transportTicks) const;
    std::vector<models::EventView> chase_messages(const PlaybackSong& song, int32_t eventIndexExclusive,
        int64_t micros) const;

    // ordered (PlaybackEngine.Ordered.cs)
    void run_ordered_unlimited_queue_mode(platform::Waiter& waiter);
    void run_ordered_finite_queue_mode(platform::Waiter& waiter);
    void run_ordered_virtual_forward_mode(platform::Waiter& waiter);
    void run_ordered_musical_gate_mode(platform::Waiter& waiter);
    void run_ordered_note_attack_mode(platform::Waiter& waiter);
    void admit_ordered_note_attack_due(OrderedNoteAttackAdapter& adapter, int64_t nowStamp);
    void append_ordered_note_attack_seeks(OrderedNoteAttackAdapter& adapter, int64_t nowStamp);
    void run_ordered_output_rate_mode(platform::Waiter& waiter);
    void run_ordered_output_rate_body(platform::Waiter& waiter, OrderedOutputRateAdapter& adapter);
    void admit_ordered_output_rate_due(OrderedOutputRateAdapter& adapter, int64_t nowStamp);
    void append_ordered_output_rate_seeks(OrderedOutputRateAdapter& adapter, int64_t nowStamp);
    void admit_ordered_gate_due(OrderedMusicalGateAdapter& adapter, int64_t nowStamp);
    void append_ordered_gate_seek_requests(OrderedMusicalGateAdapter& adapter, int64_t nowStamp);
    void publish_ordered_gate_pressure(OrderedMusicalGateAdapter& adapter, bool hasInService);
    bool has_pending_ordered_live_control_boundary();
    bool ordered_clean_start_pending();
    void apply_ordered_live_control_boundary();
    bool try_take_one_preserved_seek_request(PreservedSeekRequest& request);
    void publish_ordered_virtual_pressure(const OrderedVirtualForwardAdapter& adapter);
    void admit_ordered_finite_due(models::OrderedFiniteAdmissionCore& core, int64_t nowStamp);
    void append_ordered_finite_seek_requests(models::OrderedFiniteAdmissionCore& core, int64_t nowStamp);
    void repair_and_publish_ordered_finite_pressure(models::OrderedFiniteAdmissionCore& core, bool hasInService);
    models::OrderedFiniteCapturedDecision capture_ordered_finite_decision(const models::EventView& midiEvent);
    models::OrderedFiniteCapturedDecision preview_ordered_finite_decision(const models::EventView& midiEvent);
    void record_ordered_finite_drops(int32_t count);
    static int32_t ordered_finite_prefix_work(const models::OrderedFiniteAdmissionCore& core);
    void record_ordered_finite_item_dropped(const models::OutputWorkItem& item);
    void finish_ordered_finite_clear(const models::OrderedFiniteClearResult& cleared);
    void adopt_ordered_seek_target(const PreservedSeekRequest& request);
    void resolve_preserved_seek_request(PreservedSeekRequest& request);
    void admit_ordered_unlimited_due(OrderedUnlimitedQueueAdapter& adapter, int64_t nowStamp);
    void append_ordered_seek_requests(OrderedUnlimitedQueueAdapter& adapter, int64_t nowStamp);
    std::vector<models::EventView> capture_ordered_generation_prefix(int32_t targetEventIndex, int64_t targetMicroseconds);
    bool should_filter_ordered_source(int32_t sourceIndex, const models::EventView& midiEvent);
    bool dispatch_ordered_work_item(const models::OutputWorkItem& item, bool keepRefusedOnRelease = false);
    int32_t ordered_unlimited_resume_index(const OrderedUnlimitedQueueAdapter& adapter,
        const models::OutputWorkItem* inService) const;
    void publish_ordered_unlimited_pressure(const OrderedUnlimitedQueueAdapter& adapter, bool inService);
    void wait_until_stopwatch(platform::Waiter& waiter, int64_t targetStamp, int32_t wakeGeneration);
    models::CaptureDecision capture_decision();
    models::CaptureDecision preview_decision();

    static constexpr int32_t kMaximumPendingPreservedSeeks = 256;

    std::shared_ptr<platform::EngineServices> services_owner_;
    platform::EngineServices& services_;
    platform::Clock& clock_;
    // yield to other threads while behind (0 = off). Ticks of clock_; the stamp is the last wait or yield.
    std::atomic<int64_t> behind_yield_ticks_{ 0 };
    // 1 exactly when behind_yield_ticks_ is not 0 (written with it, by set_behind_yield_microseconds only).
    // The per-send checks read this instead: a 64-bit atomic load is a library call with LOCK CMPXCHG8B (or a spin lock on
    // a 486) in the Windows 9x build (w98_atomic64.cpp), a 32-bit one a plain read on every build.
    std::atomic<int32_t> behind_yield_on_{ 0 };
    std::atomic<int64_t> behind_last_stamp_{ 0 };
    std::atomic<uint32_t> behind_send_count_{ 0 };
    std::atomic<uint32_t> behind_check_mask_{ 63 };   // a check every (mask + 1) sends
    TimeConversion time_;
    mutable std::recursive_mutex sync_;
    std::unique_ptr<platform::WakeEvent> wake_;
    std::unique_ptr<platform::WakeEvent> pause_acknowledged_;
    std::atomic<uint32_t> wake_generation_{ 0 };
    std::shared_ptr<platform::Thread> thread_;           // v1 _thread
    std::vector<std::shared_ptr<platform::Thread>> threads_;  // every started worker not yet reaped
    const EventStore* payload_store_ = nullptr;          // SysEx payloads of the attached song
    const LivePayloadSource* live_payloads_ = nullptr;   // SysEx payloads of a live source (MIDI In), else null
    std::shared_ptr<const PlaybackSong> song_;
    models::EventSource events_;
    // the MIDI In hand-off and the merged view events_ reads while it is set (both under sync_).
    std::shared_ptr<SharedLiveFeed> shared_live_feed_;
    std::shared_ptr<MergedLiveView> shared_view_;
    std::atomic<uint64_t> shared_owner_counter_{ 0 };
    std::atomic<uint64_t> shared_current_owner_{ 0 };   // the run that may have the feed open (0: none)
    std::shared_ptr<SharedLiveFeed> shared_run_feed_;   // the feed and view of the last run that shared (under sync_)
    std::shared_ptr<MergedLiveView> shared_run_view_;
    int32_t shared_resume_position_ = -1;   // that run's Wait-mode resume place in its view (under sync_)
    models::TimeMap time_map_;                            // tempo scale: song time -> timeline (events_.map points here)
    std::atomic<int32_t> tempo_scale_percent_{ 100 };
    // Song time (the file's) and timeline time (the scaled one the models and the clock use); identical at 100 %.
    int64_t to_timeline_us(int64_t songUs) const { return time_map_.active() ? time_map_.to_timeline(songUs) : songUs; }
    int64_t to_song_us(int64_t timelineUs) const { return time_map_.active() ? time_map_.to_song(timelineUs) : timelineUs; }
    int64_t scaled_duration(int64_t songDuration) const { return to_timeline_us(songDuration); }
    int32_t first_event_at_or_after_timeline(int64_t timelineUs) const { return events_.lower_bound_by_time(timelineUs); }
    platform::MidiOutput* output_ = nullptr;
    std::shared_ptr<platform::MidiOutput> output_owner_;  // keeps output_ alive for an abandoned worker
    std::shared_ptr<platform::Thread> unstarted_;         // v1 _thread whose Start failed
    ProcessingMode mode_ = ProcessingMode::Queue;
    int32_t start_event_index_ = 0;
    PlaybackState state_ = PlaybackState::Stopped;
    std::shared_ptr<const ServiceDurationSettings> service_settings_;
    std::atomic<uint32_t> settings_generation_{ 0 };
    std::atomic<int32_t> queue_length_limit_{ kDefaultQueueLengthLimit };
    std::atomic<int32_t> queue_age_limit_enabled_{ 0 };
    std::atomic<int64_t> queue_age_limit_microseconds_{ kDefaultQueueAgeLimitMicroseconds };
    std::atomic<int32_t> simulate_slowdown_{ 1 };
    std::atomic<int32_t> apply_queue_limit_without_slowdown_{ 0 };
    std::atomic<int32_t> chase_midi_state_on_play_seek_{ 1 };
    std::atomic<int32_t> preserve_playback_queue_on_pause_seek_{ 0 };
    std::atomic<int32_t> output_paced_timeline_{ 0 };
    std::atomic<int64_t> output_paced_allowance_us_{ 0 };
    std::atomic<int32_t> scale_note_interval_by_traffic_{ 0 };
    std::atomic<int32_t> interval_polyphony_limit_enabled_{ 0 };
    std::atomic<int32_t> interval_polyphony_limit_{ kDefaultIntervalPolyphonyLimit };
    std::atomic<int32_t> pending_state_chase_event_index_{ -1 };
    // see request_clean_start(). The "next start" flags are consumed by start_impl into the "pending"
    // values, which the worker consumes. pending_baseline_mask_: -1 none, else the channels (bit mask).
    std::atomic<int32_t> next_start_new_output_{ 0 };
    // the Wait (Queue) worker publishes the first event not yet sent (-1: not known); a restart in Wait
    // mode continues from it instead of from a time, so waiting events are neither lost nor sent twice.
    // -1 also while a preserved seek is pending and after any change of the start place (Pause, seek,
    // unload); written under sync_ (publish_resume_event_index) so a seek request and a worker store cannot cross.
    std::atomic<int32_t> resume_event_index_{ -1 };
    // a place a Seek chose that has not been played (made while paused or stopped, or still waiting behind the
    // kept queue when the run was stopped): song time (-1: none) and first event. A continuation that starts there plays the
    // events exactly at it; everywhere else they have been sent (DD-007). Resume and any other start end it. Under sync_.
    int64_t unplayed_seek_microseconds_ = -1;
    int32_t unplayed_seek_event_index_ = -1;
    // the same for every start in the Drop modes, until the run takes its first events (start_place_begins_locked).
    bool unplayed_run_started_ = false;        // a run is on its way to play the place
    bool unplayed_run_sent_nothing_ = false;   // it was stopped before it did: the next start or Pause stands at the place
    // Seeks a preserving loop has taken whose marker is not sent yet, and the last one's place. Under sync_.
    int32_t taken_seeks_unplayed_ = 0;
    int64_t taken_seek_song_microseconds_ = -1;
    int32_t taken_seek_event_index_ = -1;
    std::atomic<bool> run_takes_events_{ false };
    void resume_output_paced_service_hold(int64_t pauseStarted, int64_t completionTicks, bool& entered, int64_t& completionStamp,
        int64_t eventTicks);   // see there
    void start_place_begins_locked();
    void start_place_settled_locked();
    std::atomic<int32_t> next_start_event_index_{ -1 };
    // 1 when start_impl used the requested index; the new Wait worker then starts its simulated service
    // chain at the restart clock (keeps the simulated pacing for the re-sent events). Consumed by the worker.
    std::atomic<int32_t> resume_service_from_clock_{ 0 };
    std::atomic<int32_t> next_start_new_song_{ 0 };
    std::atomic<int32_t> pending_state_chase_forced_{ 0 };
    std::atomic<int32_t> pending_baseline_mask_{ -1 };
    // the clean start (baseline channels, forced chase) a worker has taken and not finished sending. A Stop,
    // Pause, Seek or failing output can interrupt it; restore_unsent_clean_start then asks for it again, or its channels
    // would keep the previous song's volume, pan and program. -1 and 0 = nothing under way.
    std::atomic<int32_t> clean_start_under_way_mask_{ -1 };
    std::atomic<int32_t> clean_start_under_way_forced_{ 0 };
    std::atomic<uint16_t> device_tuned_mask_{0};   // channels where a song started in this engine sets RPN or NRPN values (never cleared)
    uint16_t device_dirty_mask_ = 0;   // channels whose state a song has set since the last baseline (sync_)
    int32_t pause_request_generation_ = 0;
    int32_t pause_acknowledged_generation_ = 0;
    int32_t preserved_seek_generation_ = 0;
    std::deque<PreservedSeekRequest> preserved_seek_requests_;
    int64_t intended_timeline_override_microseconds_ = -1;
    bool virtual_forward_drop_active_ = false;
    std::atomic<int32_t> overflow_policy_{ 0 };
    int64_t transport_base_ticks_ = 0;
    int64_t run_start_stamp_ = 0;
    int32_t output_paced_hold_depth_ = 0;
    int64_t output_paced_hold_start_stamp_ = 0;
    int64_t output_paced_hold_transport_ticks_ = 0;
    // while a hold with an allowance runs, the song clock runs on up to this transport time.
    bool output_paced_hold_elastic_ = false;
    int64_t output_paced_hold_cap_ticks_ = 0;
    // the sum of every shift the Output-paced timeline made to the song clock (holds and group slips), so
    // the burst loop can tell, without the lock, what was already held back inside a group and inside a burst.
    std::atomic<int64_t> output_paced_slip_total_{ 0 };
    // after a group slip the song clock reads this value (what it read just before the slip) until the
    // shifted clock has caught up with it: it stands still for the slip's length instead of stepping back. Valid only
    // for the clock anchors it was set with, so a seek, pause, start or speed change drops it by itself.
    bool output_paced_floor_set_ = false;
    int64_t output_paced_floor_ticks_ = 0;
    int64_t output_paced_floor_base_ = 0;
    int64_t output_paced_floor_run_start_ = 0;
    bool output_paced_floor_valid_locked() const
    {
        return output_paced_floor_set_ && output_paced_floor_base_ == transport_base_ticks_ &&
            output_paced_floor_run_start_ == run_start_stamp_;
    }
    // The running song clock at clock stamp `now` (state Playing, no hold considered), never below the floor.
    int64_t running_transport_ticks_locked(int64_t now) const
    {
        const int64_t raw = models::wrap_sub(models::wrap_add(transport_base_ticks_, now), run_start_stamp_);
        return output_paced_floor_valid_locked() && output_paced_floor_ticks_ > raw ? output_paced_floor_ticks_ : raw;
    }
    // The sending thread only: the burst's current send group is paced as a whole when it closes (its channel
    // messages take no hold each).
    bool burst_group_paced_ = false;
    // The sending thread only: a channel rule is on, so the burst's sends look each message up; and the channel of the
    // last song message sent with another value because of a rule (-1: none), counted once the send is known to count.
    bool burst_ruled_ = false;
    int rewritten_channel_ = -1;
    bool left_out_ = false;        // the message in rewritten_channel_ was not sent: a key shift moved it off the keyboard
    uint32_t ruled_word_ = 0;      // else what was sent for it
    bool note_kept_ = false;       // this message, not an earlier one, changed the notes the rules keep: only then is that undone
    // The rules applied to one message (once for each send: a note's release is matched with its start).
    uint32_t rule_word(uint32_t word)
    {
        note_kept_ = false;
        const uint32_t sent = (word & 0xF0u) < 0xB0u ? channel_overrides_.change_note(word, note_kept_) : channel_overrides_.rewrite(word);
        rewritten_channel_ = sent != word ? static_cast<int>(word & 0x0Fu) : -1;
        left_out_ = sent == ChannelOverrideState::kLeftOut;
        ruled_word_ = sent;
        return sent;
    }
    // The message came back refused and is sent again later.
    void undo_refused_rule()
    {
        if (note_kept_) channel_overrides_.undo_last_note();
        note_kept_ = false;
        rewritten_channel_ = -1;
        left_out_ = false;
    }
    // The song's latest value of one attribute at the current position, as its rule makes it; false: none so far.
    bool latest_ruled_value(int channel, ChannelAttribute attribute, int32_t& value);
    // The message as the rules change it (`changed` holds the copy), or `midiEvent` itself.
    const models::EventView& ruled_event(const models::EventView& midiEvent, models::EventView& changed);
    void count_rewritten()
    {
        note_kept_ = false;   // sent
        if (rewritten_channel_ < 0) return;
        if (left_out_) channel_overrides_.record_left_out(rewritten_channel_);
        else channel_overrides_.record_rewritten(rewritten_channel_);
        rewritten_channel_ = -1;
        left_out_ = false;
        channel_overrides_.settle_notes();
    }
    // (option 1): the current send batch goes to an output that takes due times (try_send_short_due); the due
    // clock reading of an event is micros_to_ticks(its time) - burst_due_offset_ (send_due_offset, as the probe).
    bool burst_timed_ = false;
    int64_t burst_due_offset_ = 0;
    std::atomic<int32_t> dispatch_suspended_{ 1 };
    // While an immediate burst runs (dispatch_immediate_burst): the event being sent, or -1. The worker stores it with
    // a relaxed write per event instead of taking the engine lock; snapshot() folds it into the published fields.
    std::atomic<int32_t> burst_event_{ -1 };
    bool silence_when_worker_exits_ = false;
    // (worker thread only): a forced value after a song reset came back refused (Pause released the
    // output's wait); the ordered loop sends the forced values before its next item, not at its next empty-queue boundary.
    bool filter_admitted_ = false;   // worker only: the filters changed during a Pause of this run (dispatch_ordered_work_item)
    bool filter_rest_of_batch_ = false;   // worker only: a Pause was waited out inside a batch: a channel muted meanwhile is left out of its rest
    bool forced_resend_before_next_item_ = false;
    // stop_for_restart() left the output's backlog in place (no reset, no panic); the next transition
    // either keeps it (a matching continuation start) or resets and silences the output. Under sync_.
    bool output_backlog_kept_ = false;
    // (review N1): releases (Note Off, Sustain off) that a Wait-mode restart which kept the output's backlog
    // handed back after MIDI In was turned off (MIDI In's own engine no longer plays them). The next start that keeps the
    // backlog sends them first, right behind it; a transition that silences the output drops them. Under sync_.
    std::vector<SharedLiveFeed::Item> releases_after_kept_backlog_;
    // (review waitrestart P3-1): the current worker has read silence_when_worker_exits_ on its way out (it
    // makes no output call after that unless it read true). Cleared for each new worker. Under sync_.
    bool worker_exit_silence_checked_ = false;
    // the current worker has played the song to its end and takes no more requests (state_ still says Playing
    // until it is out): Pause and Seek then use the way without Preserve, which starts a new worker. Under sync_.
    bool worker_finished_ = false;
    // a Stop, Pause or Seek came before this run told its end: it does not tell it any more (after a Pause the
    // next run does). Under sync_, cleared for each new worker.
    bool end_taken_over_ = false;
    static std::atomic<int32_t> test_pause_restart_delay_ms_;   // tests only; 0, the default, adds nothing
    bool worker_ordered_ = false;   // under sync_: the current run uses the preserving loops
    // worker_past_exit_point() answered true: the worker calls final_reset_finished_ once it has released
    // thread_, also when it ran no final reset. Under sync_.
    bool exit_wake_wanted_ = false;
    // The last run ended because the worker's send failed (device lost); the worker already tried its panic. Under sync_.
    bool last_run_output_failed_ = false;
    bool has_worker_exit_silence_failure_ = false;
    EngineError worker_exit_silence_failure_;
    std::atomic<int32_t> worker_stop_timeout_milliseconds_{ 2000 };
    // a stopped worker's final reset and all-notes-off runs on the worker itself, after the stopping call
    // has returned (SnappySynth with a big SoundFont takes 3-4 s for ResetKDMAPIStream). A transition waits only until
    // the worker has left its output calls (the time limit above, which still catches a hung send) and then a short
    // grace for the reset; a later worker makes no output call before every such reset has finished, and its clock
    // stands still meanwhile. finishing_workers_ counts workers inside that reset (under exit_mutex_).
    std::mutex exit_mutex_;
    std::condition_variable exit_cv_;
    int32_t finishing_workers_ = 0;
    std::atomic<int64_t> final_reset_started_ms_{ 0 };   // steady clock, 0 when no final reset runs
    bool awaiting_predecessor_ = false;   // under sync_: the current worker waits for a final reset; its clock is held
    void wait_for_finishing_workers();
    bool worker_left_output_calls(const std::shared_ptr<platform::Thread>& thread);
    // a transition with no worker (Seek, Stop or Play while stopped) resets the output on a thread of its own,
    // counted like a worker's final reset, with the same grace; false when it is still running after the grace (`status` is
    // then not known). A reset of the same output already queued or running makes another one unneeded (nothing is sent
    // to it before that one ends). Final resets run one at a time (final_reset_order_).
    // (REVIEW3 low): `reportLate`: a failure that comes after the grace is kept for take_late_final_reset_failure.
    // `outputOwner` (output_owner_ when the stop began) is held by the reset thread until its reset returns, so an
    // unload, a start with another output or the engine's owner letting go of the output cannot destroy it mid-reset.
    bool reset_output_off_thread(platform::MidiOutput* output, std::shared_ptr<platform::MidiOutput> outputOwner,
        platform::OutputStatus& status, bool reportLate = true);
    void final_reset_done();   // under no lock: counts one final reset as finished and wakes the front end at the last
    std::timed_mutex final_reset_order_;
    // the device of every final reset now running or queued (under exit_mutex_). A channel control made while its
    // own device is being reset waits in channel_control_requests_, also with no worker, and runs when that reset is over.
    std::vector<const platform::MidiOutput*> resetting_devices_;
    bool output_being_reset_locked();   // under sync_: output_'s device is in resetting_devices_
    void device_reset_over(const platform::MidiOutput* device);   // under no lock: takes it off, runs the controls that waited for it
    platform::MidiOutput* queued_reset_output_ = nullptr;   // under exit_mutex_: a reset_output_off_thread not yet started
    // (REVIEW14 3): output_ has had a final reset (running or done, not failed) since this engine last sent
    // to it: a stop with no worker (closing after Stop, opening a file after Stop) does not reset it a second time
    // (SnappySynth: 3-4 s more). send_generation_ rises at every worker start and at every send outside a worker's run
    // note_direct_send); both under exit_mutex_.
    void note_direct_send();
    // under exit_mutex_: MIDI In's sends to a shared output (MidiOutput::sends_by_others) raise
    // send_generation_ too; read at each reset decision, since they do not pass through this engine.
    void absorb_other_sends_locked(const platform::MidiOutput* output);
    const platform::MidiOutput* others_output_ = nullptr;
    uint64_t others_seen_ = 0;
    uint64_t send_generation_ = 1;
    uint64_t silenced_generation_ = 0;
    bool has_late_reset_failure_ = false;   // under exit_mutex_
    std::string late_reset_failure_;
public:
    // (REVIEW3 low): a background final reset that failed after the stop stopped waiting for it (the grace);
    // true once per failure, with the output's own words.
    bool take_late_final_reset_failure(std::string& message);
    // for a thread that calls into outputs outside the engine (an output open or close off the window thread):
    // waits until no final reset runs, then runs `work` while no final reset can start (they wait for it). False, without
    // running `work`, when a reset still runs after `milliseconds` (a synth that stopped answering).
    bool run_after_final_resets(int32_t milliseconds, const std::function<void()>& work);
    static const int32_t kFinalResetGraceMilliseconds = 300;
    // A final reset still running after this long is reported as a synth that stopped answering.
    static const int32_t kFinalResetHungMilliseconds = 15000;
    static const int32_t kLateResetFailureMilliseconds = 10000;   // a reset that failed after this long is told late
    // Milliseconds the oldest unfinished final reset has been running (0 when none).
    int64_t final_reset_running_milliseconds() const;
private:

    int64_t queue_length_ = 0;
    int64_t outstanding_events_ = 0;
    int64_t maximum_queue_length_ = 0;
    int64_t queue_age_microseconds_ = 0;
    int64_t maximum_queue_age_microseconds_ = 0;
    int64_t processed_events_ = 0;
    uint64_t statistics_epoch_ = 0;   // counts statistics resets (snapshot.statistics_epoch)
    int64_t dropped_events_ = 0;
    int64_t gate_filtered_events_ = 0;
    int64_t musical_limit_rejected_attacks_ = 0;
    int64_t musical_limit_suppressed_releases_ = 0;
    int64_t output_rate_rejected_attacks_ = 0;
    int64_t output_rate_suppressed_releases_ = 0;
    int64_t output_rate_rejected_other_messages_ = 0;
    int64_t output_rate_safety_soft_excess_ = 0;
    int64_t output_rate_safety_bypass_messages_ = 0;
    std::atomic<models::OutputRateGate*> active_output_rate_gate_{ nullptr };
    int64_t virtual_queue_length_ = 0;
    int64_t virtual_outstanding_events_ = 0;
    int64_t virtual_maximum_queue_length_ = 0;
    int64_t last_dispatched_microseconds_ = 0;
    int64_t effective_speed_frontier_microseconds_ = 0;
    int64_t current_lag_microseconds_ = 0;
    int64_t maximum_lag_microseconds_ = 0;
    int32_t published_next_process_ = 0;
    int32_t published_drop_next_arrival_ = 0;
    int32_t published_drop_pending_ = 0;
    bool published_in_service_ = false;
    int32_t published_in_service_event_ = -1;
    bool has_published_queue_ = false;
    int32_t published_oldest_pending_event_ = -1;
    bool has_published_structural_due_work_ = false;
    int32_t published_structural_next_arrival_ = 0;
    int64_t published_structural_pending_ = 0;
    int64_t published_structural_oldest_due_microseconds_ = models::kInt64Max;
    bool published_structural_in_service_ = false;
    int64_t published_structural_in_service_due_microseconds_ = models::kInt64Max;
    int64_t published_structural_future_due_microseconds_ = models::kInt64Max;
    int32_t published_structural_future_count_ = 0;
    SnapshotEligibleCounter snapshot_eligible_;   // v1 _snapshotFilterStart/End, _snapshotEligibleCount, ... (DD-093)
    std::atomic<int32_t> uses_pre_admission_filter_accounting_{ 0 };
    ChannelStateTracker channel_state_;
    ChannelOverrideState channel_overrides_;
    ChannelRoutingState channel_routing_;
    std::deque<ControlRequestPtr> channel_control_requests_;
    std::shared_ptr<const ChannelPlaybackSnapshot> published_channel_state_;
    std::atomic<int32_t> channel_monitoring_enabled_{ 0 };
    std::atomic<int64_t> last_channel_publish_stamp_{ 0 };

    std::function<void()> playback_ended_;
    std::function<void()> final_reset_finished_;   //
    std::function<void(const EngineError&)> playback_failed_;
    std::function<void(int, ChannelAttribute, const EngineError&)> channel_control_failed_;
    std::function<void(int, ChannelAttribute, bool, const EngineError&)> channel_control_failure_detail_;
    std::function<void(const models::EventView&)> send_observer_;
};

} // namespace engine

namespace engine {

// The engine as its owner sees it: v1 PlaybackEngine's public members (see
// the map at the top of this file), forwarded to the shared EngineCore.
// The destructor is v1 Dispose: it stops playback within v1's bounded waits,
// then abandons (detaches) any worker still blocked in an output call; the
// worker keeps the core, the services and the output alive until it returns.
class PlaybackEngine {
public:
    static constexpr int32_t kDefaultQueueLengthLimit = EngineCore::kDefaultQueueLengthLimit;
    static constexpr int64_t kDefaultQueueAgeLimitMicroseconds = EngineCore::kDefaultQueueAgeLimitMicroseconds;
    static constexpr int32_t kDefaultDropBufferCapacity = EngineCore::kDefaultDropBufferCapacity;
    static constexpr int32_t kDefaultIntervalPolyphonyLimit = EngineCore::kDefaultIntervalPolyphonyLimit;

    explicit PlaybackEngine(std::shared_ptr<platform::EngineServices> services)
        : core_(std::make_shared<EngineCore>(std::move(services))) {}
    ~PlaybackEngine()
    {
        core_->dispose();
        core_->abandon_workers();
    }
    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    void set_playback_ended_handler(std::function<void()> h) { core_->set_playback_ended_handler(std::move(h)); }
    void set_playback_failed_handler(std::function<void(const EngineError&)> h) { core_->set_playback_failed_handler(std::move(h)); }
    void set_channel_control_failed_handler(std::function<void(int, ChannelAttribute, const EngineError&)> h)
    { core_->set_channel_control_failed_handler(std::move(h)); }
    void set_channel_control_failure_detail_handler(std::function<void(int, ChannelAttribute, bool, const EngineError&)> h)
    { core_->set_channel_control_failure_detail_handler(std::move(h)); }

    PlaybackState state() { return core_->state(); }
    int64_t processing_microseconds() const { return core_->processing_microseconds(); }
    void set_processing_microseconds(int64_t v) { core_->set_processing_microseconds(v); }
    ServiceDurationMode service_duration_mode() const { return core_->service_duration_mode(); }
    void set_service_duration_mode(ServiceDurationMode v) { core_->set_service_duration_mode(v); }
    int64_t midi_bitrate() const { return core_->midi_bitrate(); }
    void set_midi_bitrate(int64_t v) { core_->set_midi_bitrate(v); }
    int64_t events_per_second() const { return core_->events_per_second(); }
    void set_events_per_second(int64_t v) { core_->set_events_per_second(v); }
    void set_service_configuration(ServiceDurationMode mode, int64_t processingMicroseconds, int64_t midiBitrate,
        int64_t eventsPerSecond)
    { core_->set_service_configuration(mode, processingMicroseconds, midiBitrate, eventsPerSecond); }
    bool simulate_slowdown() const { return core_->simulate_slowdown(); }
    void set_simulate_slowdown(bool v) { core_->set_simulate_slowdown(v); }
    bool apply_queue_limit_without_slowdown() const { return core_->apply_queue_limit_without_slowdown(); }
    void set_apply_queue_limit_without_slowdown(bool v) { core_->set_apply_queue_limit_without_slowdown(v); }
    bool chase_midi_state_on_play_seek() const { return core_->chase_midi_state_on_play_seek(); }
    void set_chase_midi_state_on_play_seek(bool v) { core_->set_chase_midi_state_on_play_seek(v); }
    void request_clean_start(bool newOutput, bool newSong) { core_->request_clean_start(newOutput, newSong); }
    int32_t resume_event_index() const { return core_->resume_event_index(); }
    void request_next_start_event_index(int32_t index) { core_->request_next_start_event_index(index); }
    void rechase_output() { core_->rechase_output(); }
    bool preserve_playback_queue_on_pause_seek() const { return core_->preserve_playback_queue_on_pause_seek(); }
    void set_preserve_playback_queue_on_pause_seek(bool v) { core_->set_preserve_playback_queue_on_pause_seek(v); }
    bool output_paced_timeline() const { return core_->output_paced_timeline(); }
    void set_output_paced_timeline(bool v) { core_->set_output_paced_timeline(v); }
    int64_t output_paced_allowance_microseconds() const { return core_->output_paced_allowance_microseconds(); }
    void set_output_paced_allowance_microseconds(int64_t v) { core_->set_output_paced_allowance_microseconds(v); }
    void set_behind_yield_microseconds(int64_t microseconds) { core_->set_behind_yield_microseconds(microseconds); }
    void set_behind_yield_check_every(int sends) { core_->set_behind_yield_check_every(sends); }
    bool scale_note_interval_by_traffic() const { return core_->scale_note_interval_by_traffic(); }
    void set_scale_note_interval_by_traffic(bool v) { core_->set_scale_note_interval_by_traffic(v); }
    bool interval_polyphony_limit_enabled() const { return core_->interval_polyphony_limit_enabled(); }
    void set_interval_polyphony_limit_enabled(bool v) { core_->set_interval_polyphony_limit_enabled(v); }
    int32_t interval_polyphony_limit() const { return core_->interval_polyphony_limit(); }
    void set_interval_polyphony_limit(int32_t v) { core_->set_interval_polyphony_limit(v); }
    int32_t queue_length_limit() const { return core_->queue_length_limit(); }
    void set_queue_length_limit(int32_t v) { core_->set_queue_length_limit(v); }
    bool queue_age_limit_enabled() const { return core_->queue_age_limit_enabled(); }
    void set_queue_age_limit_enabled(bool v) { core_->set_queue_age_limit_enabled(v); }
    int64_t queue_age_limit_microseconds() const { return core_->queue_age_limit_microseconds(); }
    void set_queue_age_limit_microseconds(int64_t v) { core_->set_queue_age_limit_microseconds(v); }
    int32_t drop_buffer_capacity() const { return core_->drop_buffer_capacity(); }
    void set_drop_buffer_capacity(int32_t v) { core_->set_drop_buffer_capacity(v); }
    OverflowPolicy overflow_policy() const { return core_->overflow_policy(); }
    void set_overflow_policy(OverflowPolicy v) { core_->set_overflow_policy(v); }
    int32_t worker_stop_timeout_milliseconds() const { return core_->worker_stop_timeout_milliseconds(); }
    void set_worker_stop_timeout_milliseconds(int32_t v) { core_->set_worker_stop_timeout_milliseconds(v); }

    // The engine shares ownership of the song and the output (v1's worker
    // keeps them reachable the same way).
    EngineError start(std::shared_ptr<const PlaybackSong> song, std::shared_ptr<platform::MidiOutput> output,
        ProcessingMode mode, int64_t startMicroseconds = 0, bool startPaused = false, bool continuation = false)
    { return core_->start(std::move(song), std::move(output), mode, startMicroseconds, startPaused, continuation); }
    EngineError seek(int64_t targetMicroseconds) { return core_->seek(targetMicroseconds); }
    void set_tempo_scale(int percent) { core_->set_tempo_scale(percent); }
    void notify_source_grown() { core_->notify_source_grown(); }
    void attach_shared_live(std::shared_ptr<SharedLiveFeed> feed) { core_->attach_shared_live(std::move(feed)); }
    int64_t run_start_stamp() { return core_->run_start_stamp(); }
    int64_t clock_ticks_now() { return core_->clock_ticks_now(); }
    int tempo_scale() const { return core_->tempo_scale(); }
    EngineError pause() { return core_->pause(); }
    void resume() { core_->resume(); }
    EngineError stop() { return core_->stop(); }
    EngineError stop_for_restart() { return core_->stop_for_restart(); }
    EngineError unload() { return core_->unload(); }
    EngineError dispose() { return core_->dispose(); }
    bool has_live_worker() { return core_->has_live_worker(); }
    bool worker_past_exit_point() { return core_->worker_past_exit_point(); }
    int64_t final_reset_running_milliseconds() const { return core_->final_reset_running_milliseconds(); }
    bool run_after_final_resets(int32_t milliseconds, const std::function<void()>& work)
    { return core_->run_after_final_resets(milliseconds, work); }
    bool take_late_final_reset_failure(std::string& message) { return core_->take_late_final_reset_failure(message); }
    void set_final_reset_finished_handler(std::function<void()> h) { core_->set_final_reset_finished_handler(std::move(h)); }
    std::shared_ptr<EngineCore> core_handle() const { return core_; }
    bool has_attached_song() { return core_->has_attached_song(); }
    bool has_attached_output() { return core_->has_attached_output(); }

    PlaybackSnapshot snapshot() { return core_->snapshot(); }
    void reset_statistics() { core_->reset_statistics(); }
    void set_channel_monitoring(bool enabled) { core_->set_channel_monitoring(enabled); }
    bool chase_state_for_new_monitor(ChannelControlCompletion completion)
    { return core_->chase_state_for_new_monitor(std::move(completion)); }
    std::shared_ptr<const ChannelPlaybackSnapshot> channel_snapshot() const { return core_->channel_snapshot(); }
    int32_t channel_override(int channel, ChannelAttribute attribute) const { return core_->channel_override(channel, attribute); }
    EngineError set_channel_override(int channel, ChannelAttribute attribute, int32_t value)
    { return core_->set_channel_override(channel, attribute, value); }
    ChannelRule channel_rule(int channel, ChannelAttribute attribute) const { return core_->channel_rule(channel, attribute); }
    EngineError set_channel_rule(int channel, ChannelAttribute attribute, const ChannelRule& rule)
    { return core_->set_channel_rule(channel, attribute, rule); }
    ChannelNoteRule channel_note_rule(int channel) const { return core_->channel_note_rule(channel); }
    EngineError set_channel_note_rule(int channel, const ChannelNoteRule& rule) { return core_->set_channel_note_rule(channel, rule); }
    bool is_channel_enabled(int channel) const { return core_->is_channel_enabled(channel); }
    EngineError set_channel_enabled(int channel, bool enabled) { return core_->set_channel_enabled(channel, enabled); }
    EngineError chase_latest_source_channel_attribute(int channel, ChannelAttribute attribute,
        ChannelControlCompletion completion = ChannelControlCompletion())
    { return core_->chase_latest_source_channel_attribute(channel, attribute, std::move(completion)); }
    EngineError send_explicit_channel_attribute(int channel, ChannelAttribute attribute, int32_t value,
        ChannelControlCompletion completion = ChannelControlCompletion())
    { return core_->send_explicit_channel_attribute(channel, attribute, value, std::move(completion)); }

    const TimeConversion& time() const { return core_->time(); }
    int32_t wake_generation() const { return core_->wake_generation(); }
    // Harness hook: must outlive any worker the engine abandons.
    void set_send_observer(std::function<void(const models::EventView&)> observer)
    { core_->set_send_observer(std::move(observer)); }

private:
    std::shared_ptr<EngineCore> core_;
};

} // namespace engine
} // namespace midibn
