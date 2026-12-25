// v1 PlaybackEngine.cs: construction, settings, transport (Start, Seek,
// Pause, Resume, Stop, Unload), channel controls, snapshots, publication,
// output sends, waits and transport time. The worker loops are in
// engine_worker.cpp (classic modes) and engine_ordered.cpp (ordered modes).
#include "engine_internal.h"
#include "midibn/engine/send_timing_probe.h"   //
#include "midibn/engine/wait_stats.h"   // (test only, off unless --spare-count)

#include "midibn/models/rate.h"

#include <string>
#include <thread>

namespace midibn {
namespace engine {

using models::EventView;
using models::kInt64Max;
using models::max64;
using models::min64;

namespace {

int32_t wrap_increment(int32_t value) { return static_cast<int32_t>(static_cast<uint32_t>(value) + 1u); }

const char* output_error_type(platform::OutputErrorKind kind)
{
    switch (kind) {
    case platform::OutputErrorKind::None: return "";
    case platform::OutputErrorKind::InvalidOperation: return "InvalidOperationException";
    case platform::OutputErrorKind::NotSupported: return "NotSupportedException";
    case platform::OutputErrorKind::Win32: return "Win32Exception";
    case platform::OutputErrorKind::FileNotFound: return "FileNotFoundException";
    case platform::OutputErrorKind::BadImageFormat: return "BadImageFormatException";
    case platform::OutputErrorKind::EntryPointNotFound: return "EntryPointNotFoundException";
    case platform::OutputErrorKind::DirectoryNotFound: return "DirectoryNotFoundException";
    case platform::OutputErrorKind::DriveNotFound: return "DriveNotFoundException";
    case platform::OutputErrorKind::PathTooLong: return "PathTooLongException";
    case platform::OutputErrorKind::UnauthorizedAccess: return "UnauthorizedAccessException";
    case platform::OutputErrorKind::IoError: return "IOException";
    case platform::OutputErrorKind::OperationCanceled: return "OperationCanceledException";
    case platform::OutputErrorKind::OutOfMemory: return "OutOfMemoryException";
    }
    return "Exception";
}

// The name of a setting as the person sees it, for the messages about values outside their range.
std::string setting_name(const std::string& parameter)
{
    if (parameter == "eventsPerSecond") return "events-per-second setting";
    if (parameter == "attacksPerSecond") return "note-starts-per-second setting";
    if (parameter == "intervalMicroseconds") return "note interval setting";
    if (parameter == "intervalPolyphonyLimit") return "notes-per-interval setting";
    if (parameter == "minimumActiveMicroseconds") return "minimum note length setting";
    if (parameter == "bitrate" || parameter == "midiBitrate") return "MIDI bitrate setting";
    if (parameter == "capacity") return "queue length limit";
    if (parameter == "channel") return "MIDI channel number";
    if (parameter == "value") return "channel override value";
    if (parameter == "attribute") return "channel attribute";
    if (parameter.empty()) return "setting";
    return "setting \"" + parameter + "\"";
}

} // namespace

// ---------------------------------------------------------------- errors

EngineError EngineCore::from_model(const models::ModelException& exception)
{
    EngineError error;
    error.type = exception.type;
    error.message = exception.message;
    // The models throw with the texts of the .NET exceptions v1 raised (their traces are compared with v1's);
    // the engine states what went wrong in plain words instead (register entry DD-003). The messages of the
    // models' own checks ("The rate pacer has no reservation to complete." ...) are already clear and stay.
    const std::string& type = exception.type;
    if (type == "ArgumentOutOfRangeException") {
        error.message = "The " + setting_name(exception.param) + " is outside the range the player accepts. "
                        "Choose a value inside the allowed range.";
    }
    else if (type == "OverflowException") {
        error.message = "A playback calculation became too large for the player to handle. "
                        "Use a smaller processing time, MIDI bitrate or events-per-second setting.";
    }
    else if (type == "IndexOutOfRangeException") {
        error.message = "Playback hit an internal limit (an index outside its range). "
                        "Stop and start playback again; if it keeps happening, report it with the song.";
    }
    else if (type == "ArgumentNullException") {
        error.message = "A value that playback needs was missing. Stop and start playback again.";
    }
    return error;
}

void EngineCore::raise(const char* type, const std::string& message)
{
    throw EngineError::make(type, message);
}

EngineError EngineCore::output_error(const platform::OutputStatus& status)
{
    EngineError error = EngineError::make(output_error_type(status.kind), status.message);
    if (!status.inner.empty()) error.inner_message = status.inner;
    return error;
}

void EngineCore::check_output(const platform::OutputStatus& status)
{
    if (!status.ok()) throw output_error(status);
}

void EngineCore::ChannelControlRequest::complete(const EngineError& error)
{
    if (completed.exchange(1) != 0) return;
    if (!completion) return;
    try {
        completion(error);
    }
    catch (...) {
    }
}

// ---------------------------------------------------------------- construction

namespace {

// v1 keeps `_thread` pointing at a Thread whose Start threw: IsAlive is false
// and a later Join throws ThreadStateException (see stop_worker_for_transition).
class UnstartedThread : public platform::Thread {
public:
    void join() override {}
    bool join(int32_t) override { return false; }
    bool is_alive() const override { return false; }
    bool is_current() const override { return false; }
    void detach() override {}
};

} // namespace

EngineCore::EngineCore(std::shared_ptr<platform::EngineServices> services)
    : services_owner_(std::move(services)), services_(*services_owner_), clock_(services_.clock()),
      time_(services_.clock().frequency()),
      service_settings_(std::make_shared<const ServiceDurationSettings>(ServiceDurationMode::ProcessingTime, 0,
          models::kFivePinDinBitrate, 10000))
{
    set_behind_yield_microseconds(services_.behind_yield_interval_microseconds());
    // v1 field initialisers: _wake, then _pauseAcknowledged (both ManualReset, clear).
    wake_ = services_.create_wake_event(platform::WakeEventRole::Wake, false, false);
    pause_acknowledged_ = services_.create_wake_event(platform::WakeEventRole::PauseAcknowledged, false, false);
}

EngineCore::~EngineCore()
{
    // The last owner is either PlaybackEngine (after Dispose, with no live
    // worker or with every live worker already detached) or the closure of
    // the last worker, released on that worker's own thread. Neither may wait
    // for a worker here: v1 never waits beyond its bounded Join.
    for (std::shared_ptr<platform::Thread>& thread : threads_)
        if (thread->is_current() || thread->is_alive()) thread->detach();
}

void EngineCore::abandon_workers()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    // v1: a worker still blocked in an output call after Dispose's bounded
    // waits is a background thread the process simply leaves behind.
    for (std::shared_ptr<platform::Thread>& thread : threads_)
        if (thread->is_alive()) thread->detach();
    // Nobody can observe the abandoned worker's events any more.
    playback_ended_ = std::function<void()>();
    final_reset_finished_ = std::function<void()>();   //
    playback_failed_ = std::function<void(const EngineError&)>();
    channel_control_failed_ = std::function<void(int, ChannelAttribute, const EngineError&)>();
    channel_control_failure_detail_ = std::function<void(int, ChannelAttribute, bool, const EngineError&)>();
}

void EngineCore::set_playback_ended_handler(std::function<void()> handler)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    playback_ended_ = std::move(handler);
}

void EngineCore::set_final_reset_finished_handler(std::function<void()> handler)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    final_reset_finished_ = std::move(handler);
}

void EngineCore::set_playback_failed_handler(std::function<void(const EngineError&)> handler)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    playback_failed_ = std::move(handler);
}

void EngineCore::set_channel_control_failed_handler(std::function<void(int, ChannelAttribute, const EngineError&)> handler)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    channel_control_failed_ = std::move(handler);
}

void EngineCore::set_channel_control_failure_detail_handler(std::function<void(int, ChannelAttribute, bool, const EngineError&)> handler)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    channel_control_failure_detail_ = std::move(handler);
}

EngineError EngineCore::dispose()
{
    // v1 Dispose: Unload, then the two wait handles are disposed (they stay
    // allocated here until destruction).
    return unload();
}

// ---------------------------------------------------------------- settings

PlaybackState EngineCore::state()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return state_;
}

void EngineCore::set_processing_microseconds(int64_t value)
{
    if (value < 0) value = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        std::shared_ptr<const ServiceDurationSettings> previous = settings();
        if (previous->processing_microseconds == value) return;
        publish_settings(std::make_shared<const ServiceDurationSettings>(previous->mode, value,
            previous->midi_bitrate, previous->events_per_second));
    }
    signal_wake();
}

void EngineCore::set_service_duration_mode(ServiceDurationMode value)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        std::shared_ptr<const ServiceDurationSettings> previous = settings();
        if (previous->mode == value) return;
        publish_settings(std::make_shared<const ServiceDurationSettings>(value, previous->processing_microseconds,
            previous->midi_bitrate, previous->events_per_second));
    }
    signal_wake();
}

void EngineCore::set_midi_bitrate(int64_t value)
{
    if (value < 1) value = 1;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        std::shared_ptr<const ServiceDurationSettings> previous = settings();
        if (previous->midi_bitrate == value) return;
        publish_settings(std::make_shared<const ServiceDurationSettings>(previous->mode,
            previous->processing_microseconds, value, previous->events_per_second));
    }
    signal_wake();
}

void EngineCore::set_events_per_second(int64_t value)
{
    if (value < 0) value = 0;
    if (value > 9999999) value = 9999999;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        std::shared_ptr<const ServiceDurationSettings> previous = settings();
        if (previous->events_per_second == value) return;
        publish_settings(std::make_shared<const ServiceDurationSettings>(previous->mode,
            previous->processing_microseconds, previous->midi_bitrate, value));
    }
    signal_wake();
}

void EngineCore::set_service_configuration(ServiceDurationMode mode, int64_t processingMicroseconds,
    int64_t midiBitrate, int64_t eventsPerSecond)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        // v1 always publishes a new settings object here, even for equal values.
        publish_settings(std::make_shared<const ServiceDurationSettings>(mode, max64(0, processingMicroseconds),
            max64(1, midiBitrate), max64(0, min64(9999999, eventsPerSecond))));
    }
    signal_wake();
}

void EngineCore::set_simulate_slowdown(bool value)
{
    simulate_slowdown_.store(value ? 1 : 0);
    signal_wake();
}

void EngineCore::set_chase_midi_state_on_play_seek(bool value)
{
    chase_midi_state_on_play_seek_.store(value ? 1 : 0);
    if (!value) pending_state_chase_event_index_.exchange(-1);
}

namespace {

// the channels on which the song sets any state (controller, program, pitch bend, pressure, RPN/NRPN, reset).
// Those are the channels whose device state can outlive the song.
uint16_t song_state_channel_mask(const PlaybackSong& song)
{
    const ChaseIndex* index = song.chase_index;
    if (index == nullptr) return 0;
    uint16_t mask = 0;
    for (int channel = 0; channel < 16; ++channel) {
        bool any = !index->parameters(channel).empty() || index->selectors(channel).count() != 0 ||
            index->resets(channel).count() != 0;
        for (int slot = 0; !any && slot < ChaseIndex::kSlotsPerChannel; ++slot) any = index->state(channel, slot).count() != 0;
        if (any) mask = static_cast<uint16_t>(mask | (1u << channel));
    }
    return mask;
}

// the channels where the song sets registered or non-registered parameters (bend range, tuning)
uint16_t song_parameter_channel_mask(const PlaybackSong& song)
{
    uint16_t mask = 0;
    for (int channel = 0; song.chase_index != nullptr && channel < 16; ++channel)
        if (!song.chase_index->parameters(channel).empty()) mask = static_cast<uint16_t>(mask | (1u << channel));
    return mask;
}

} // namespace

void EngineCore::set_interval_polyphony_limit(int32_t value)
{
    if (value < 1) value = 1;
    if (value > kDefaultIntervalPolyphonyLimit) value = kDefaultIntervalPolyphonyLimit;
    interval_polyphony_limit_.store(value);
}

void EngineCore::set_queue_length_limit(int32_t value)
{
    if (value < 1) value = 1;
    if (value > 1000000) value = 1000000;
    queue_length_limit_.store(value);
    signal_wake();
}

void EngineCore::set_queue_age_limit_enabled(bool value)
{
    queue_age_limit_enabled_.store(value ? 1 : 0);
    signal_wake();
}

void EngineCore::set_queue_age_limit_microseconds(int64_t value)
{
    if (value < 1) value = 1;
    if (value > 3600000000LL) value = 3600000000LL;
    queue_age_limit_microseconds_.exchange(value);
    signal_wake();
}

// ---------------------------------------------------------------- transport

EngineError EngineCore::start(std::shared_ptr<const PlaybackSong> song, std::shared_ptr<platform::MidiOutput> output,
    ProcessingMode mode, int64_t startMicroseconds, bool startPaused, bool continuation)
{
    EngineError error;
    capture([&] { start_impl(song, output, mode, startMicroseconds, startPaused, continuation); }, error);
    if (!error.ok()) {
        // a start that failed leaves no output backlog unsilenced (a restart kept it for this start).
        bool kept;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            kept = output_backlog_kept_;
        }
        if (kept) {
            EngineError ignored;
            capture([&] { stop_worker_for_transition("stopping playback", ChannelTransitionBoundary::Stop); }, ignored);
        }
    }
    return error;
}

void EngineCore::start_impl(std::shared_ptr<const PlaybackSong> song, std::shared_ptr<platform::MidiOutput> output,
    ProcessingMode mode, int64_t startMicroseconds, bool startPaused, bool continuation)
{
    const int32_t requestedStartEventIndex = next_start_event_index_.exchange(-1);   // one-shot, taken first
    if (!song) raise("ArgumentNullException", "No song was supplied to start playback.");
    if (output == nullptr) raise("ArgumentNullException", "No MIDI output was supplied to start playback.");
    bool virtualForward = mode == ProcessingMode::Drop && simulate_slowdown_.load() == 0 &&
        apply_queue_limit_without_slowdown_.load() != 0;
    OverflowPolicy startPolicy = static_cast<OverflowPolicy>(overflow_policy_.load());
    bool ageLimited = mode == ProcessingMode::Drop && queue_age_limit_enabled_.load() != 0;
    if (ageLimited && virtualForward)
        raise("InvalidOperationException", "Queue waiting-time limits require a retained delayed queue and cannot be combined with forward-only admission.");
    if (ageLimited && startPolicy != OverflowPolicy::DropOldest && startPolicy != OverflowPolicy::DropOldestCompleteNote &&
        startPolicy != OverflowPolicy::ClearBufferAndCatchUp)
        raise("InvalidOperationException", "Choose Drop oldest complete note, Drop oldest events, or Clear buffer for a queue waiting-time limit.");
    if (virtualForward && startPolicy != OverflowPolicy::DropNewest && startPolicy != OverflowPolicy::DropIncomingCompleteNotes)
        raise("InvalidOperationException", "This overflow policy can remove MIDI that was already sent. Turn on Simulate slowdown, or choose Drop incoming complete notes or Drop newest events.");
    // the output's backlog left by stop_for_restart() is kept only when this start continues the same
    // song on the same output in Wait mode from the place that stop published; otherwise the stop below silences it.
    bool keepOutputBacklog;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        keepOutputBacklog = output_backlog_kept_ && continuation && mode == ProcessingMode::Queue &&
            requestedStartEventIndex >= 0 && song == song_ && output_ != nullptr &&
            output->sends_to() == output_->sends_to();   // (P3-3): the same device, also through MIDI In's shared view
    }
    // (review waitrestart P3-2): the stop may still refuse to keep (the old run's output failed); what it
    // really did decides the place below.
    keepOutputBacklog = stop_worker_for_transition("stopping playback", ChannelTransitionBoundary::Stop, keepOutputBacklog);
    output->set_source_file(song->file_path);
    startMicroseconds = clamp_position(*song, startMicroseconds);
    std::lock_guard<std::recursive_mutex> lock(sync_);
    // the place of a Seek that has not been played yet. The caller's time went through the tempo map and back, so
    // it may differ by the rounding (at 400 % one microsecond of the timeline is four of the song).
    // when the run that was to play it was stopped before it sent anything, its clock may have gone on a little.
    const bool atUnplayedSeek = continuation && unplayed_seek_microseconds_ >= 0 && song == song_ &&
        startMicroseconds >= unplayed_seek_microseconds_ - 5 &&
        (startMicroseconds <= unplayed_seek_microseconds_ + 5 || unplayed_run_sent_nothing_);
    if (atUnplayedSeek && unplayed_run_sent_nothing_) startMicroseconds = unplayed_seek_microseconds_;
    if (!atUnplayedSeek) unplayed_seek_microseconds_ = -1;   // else kept: start_worker_locked decides what it becomes
    unplayed_run_sent_nothing_ = false;
    unplayed_run_started_ = false;
    song_ = song;
    events_ = song->events;
    shared_view_.reset();   // start_worker_locked makes the view of this song when MIDI In shares
    time_map_.reset(tempo_scale_percent_.load());
    events_.map = &time_map_;
    payload_store_ = song->payload_store;
    live_payloads_ = song->live_payloads;
    output_ = output.get();
    output_owner_ = output;
    mode_ = mode;
    virtual_forward_drop_active_ = virtualForward;
    start_event_index_ = atUnplayedSeek ? unplayed_seek_event_index_
        : continuation ? find_first_event_after(*song, startMicroseconds)
                                      : find_first_event_at_or_after(*song, startMicroseconds);
    {
        // a Wait-mode restart continues at the first event not yet sent (by place, so events that share
        // one time are neither skipped nor sent twice); the events already due are then sent at once, in order.
        // the request was taken at the top of start_impl, so one left by a failed start is never used
        // by a later, unrelated start; only a continuation (a restart) honours it.
        // with the output's backlog kept, the place is used also when it is later than the time's own
        // place (events sent between the position read and the stop): they are in the kept backlog, never sent twice.
        const bool useRequested = continuation && requestedStartEventIndex >= 0 && mode == ProcessingMode::Queue &&
            (requestedStartEventIndex < start_event_index_ || keepOutputBacklog);
        if (useRequested) start_event_index_ = requestedStartEventIndex;
        resume_service_from_clock_.store(useRequested ? 1 : 0);
        // in Wait mode nothing before this event is unsent, so it is the place until the worker publishes its own.
        // It used to be -1 until the worker ran: a second restart before that (two settings switched quickly on a busy PC)
        // continued by the clock and lost every message that had become due since.
        resume_event_index_.store(mode == ProcessingMode::Queue ? start_event_index_ : -1, std::memory_order_release);
        if (mode != ProcessingMode::Queue && unplayed_seek_microseconds_ < 0) {   // every start's place, until it is played
            unplayed_seek_microseconds_ = startMicroseconds;
            unplayed_seek_event_index_ = start_event_index_;
        }
    }
    // (DD-280): one-shot requests of the front end for a device that has not seen this song's state.
    const bool cleanNewOutput = next_start_new_output_.exchange(0) != 0;
    const bool cleanNewSong = next_start_new_song_.exchange(0) != 0;
    const uint16_t songStateMask = song_state_channel_mask(*song);
    device_tuned_mask_.store(static_cast<uint16_t>(device_tuned_mask_.load() | song_parameter_channel_mask(*song)));   // written only here
    restore_unsent_clean_start();
    const int32_t unsentMask = pending_baseline_mask_.load();   // a clean start the last run did not finish (or begin)
    const bool unsentForced = unsentMask > 0 && pending_state_chase_forced_.load() != 0;
    int32_t baselineMask = -1;
    if (cleanNewOutput || cleanNewSong) {
        baselineMask = static_cast<int32_t>(songStateMask | device_dirty_mask_);
        device_dirty_mask_ = cleanNewOutput ? static_cast<uint16_t>(baselineMask) : songStateMask;
    }
    else {
        device_dirty_mask_ = static_cast<uint16_t>(device_dirty_mask_ | songStateMask);
    }
    if (unsentMask > 0) baselineMask = (baselineMask < 0 ? 0 : baselineMask) | unsentMask;
    pending_state_chase_forced_.store(cleanNewOutput || unsentForced ? 1 : 0);
    pending_baseline_mask_.store(baselineMask);
    pending_state_chase_event_index_.store((chase_midi_state_on_play_seek() || cleanNewOutput || unsentForced) && start_event_index_ > 0
        ? start_event_index_ : -1);
    has_published_queue_ = false;
    has_published_structural_due_work_ = false;
    uses_pre_admission_filter_accounting_.store(0);
    int64_t startTimeline = to_timeline_us(startMicroseconds);
    transport_base_ticks_ = micros_to_ticks(startTimeline);
    run_start_stamp_ = now_stamp();
    output_paced_hold_depth_ = 0;
    output_paced_hold_start_stamp_ = 0;
    output_paced_hold_transport_ticks_ = 0;
    output_paced_hold_elastic_ = false;
    output_paced_hold_cap_ticks_ = 0;
    reset_statistics_locked();
    if (channel_monitoring_enabled_.load() != 0) {
        channel_state_.reset_all_direct();
        std::shared_ptr<ChannelPlaybackSnapshot> channelSnapshot = channel_state_.create_snapshot();
        channel_overrides_.apply_to_snapshot(*channelSnapshot);
        channel_routing_.apply_to_snapshot(*channelSnapshot);
        std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>(channelSnapshot));
    }
    channel_overrides_.mark_all_forced_pending();
    last_dispatched_microseconds_ = startTimeline;
    effective_speed_frontier_microseconds_ = startTimeline;
    state_ = startPaused ? PlaybackState::Paused : PlaybackState::Playing;
    dispatch_suspended_.store(startPaused ? 1 : 0);
    last_run_output_failed_ = false;
    silence_when_worker_exits_ = false;
    has_worker_exit_silence_failure_ = false;
    worker_exit_silence_failure_ = EngineError();
    try {
        start_worker_locked();
        output_backlog_kept_ = false;   // the kept backlog is now ahead of this run's sends
    }
    catch (...) {
        // DD-045: a playback thread that cannot be started leaves the engine Stopped (v1 stayed Playing with no
        // worker, so the window kept showing a playback that was not running).
        state_ = PlaybackState::Stopped;
        dispatch_suspended_.store(0);
        throw;
    }
}

void EngineCore::reap_finished_threads_locked()
{
    for (size_t i = 0; i < threads_.size();) {
        platform::Thread* t = threads_[i].get();
        if (t != thread_.get() && !t->is_current() && !t->is_alive()) threads_.erase(threads_.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
}

void EngineCore::start_worker_locked()
{
    // v1: _thread = new Thread(PlaybackWorker) { Name = "MIDI bottleneck scheduler",
    // IsBackground = true, Priority = AboveNormal }; _thread.Start();
    reap_finished_threads_locked();
    worker_exit_silence_checked_ = false;   // for the worker started below
    worker_finished_ = false;   //
    end_taken_over_ = false;   //
    worker_ordered_ = worker_uses_ordered_loops(mode_);   //
    taken_seeks_unplayed_ = 0;   //
    overrides_after_reset_.fill(0);   // this run sends all forced values itself
    if (!output_backlog_kept_) unsent_silences_.store(0);   // the output was reset
    if (state_ == PlaybackState::Playing) start_place_begins_locked();   // a run that starts paused: resume()
    exit_wake_wanted_ = false;   //
    {   // this run may send: a later stop resets the output again
        std::lock_guard<std::mutex> exitLock(exit_mutex_);
        ++send_generation_;
    }
    prepare_shared_view_locked();   //
    if (output_ != nullptr) output_->resume_blocked_sender();   // sends are accepted again (released by the last Stop/Pause)
    // (review N1): a key's release that MIDI In (turned off meanwhile) gave back at the restart that kept the
    // output's backlog: sent now, behind that backlog and before this run's first message, so the note it ends (sent by
    // the earlier run) is not left sounding. Nothing is invented: these are the key's own queued messages.
    if (!releases_after_kept_backlog_.empty()) {
        if (output_ != nullptr && output_backlog_kept_)
            for (const SharedLiveFeed::Item& item : releases_after_kept_backlog_) {
                platform::OutputStatus status = output_->send_short(static_cast<uint32_t>(item.status) |
                    (static_cast<uint32_t>(item.data1) << 8) | (static_cast<uint32_t>(item.data2) << 16));
                (void)status;   // a failing output is reported by the run's own first send
            }
        releases_after_kept_backlog_.clear();
    }
    platform::PlatformError error;
    // The body owns the core: an abandoned worker keeps everything it uses.
    std::shared_ptr<EngineCore> self = shared_from_this();
    std::unique_ptr<platform::Thread> started = services_.start_thread([self] { self->playback_worker(); },
        platform::ThreadPriority::AboveNormal, "MIDI bottleneck scheduler", error);
    if (!started) {
        // v1 assigned _thread before Thread.Start threw, so its next Stop failed too; v2 keeps the marker
        // (Stop recognises it and stops cleanly, DD-003), start_impl returns the engine to Stopped (DD-045)
        // and the cause is reported clearly.
        unstarted_ = std::make_shared<UnstartedThread>();
        thread_ = unstarted_;
        state_ = PlaybackState::Stopped;   // also for the new run after a Seek or Pause (it stayed Playing or Paused)
        dispatch_suspended_.store(0);
        raise("OutOfMemoryException", error.message.empty() ? messages::playback_thread_not_started() : error.message);
    }
    thread_ = std::shared_ptr<platform::Thread>(started.release());
    threads_.push_back(thread_);
}

EngineError EngineCore::seek(int64_t targetMicroseconds)
{
    EngineError error;
    capture([&] { seek_impl(targetMicroseconds); }, error);
    return error;
}

void EngineCore::seek_impl(int64_t targetMicroseconds)
{
    std::shared_ptr<const PlaybackSong> song;
    PlaybackState previousState;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        song = song_;
        if (!song) return;
        targetMicroseconds = clamp_position(*song, targetMicroseconds);
        previousState = state_;
        // worker_ordered_: the option may have been switched on since this run began, and only the preserving
        // loops take the request; the others ended the song at it.
        if (preserve_playback_queue_on_pause_seek() && worker_ordered_ &&
            (previousState == PlaybackState::Playing || previousState == PlaybackState::Paused) &&
            thread_ && thread_->is_alive() && !worker_finished_) {
            if (static_cast<int32_t>(preserved_seek_requests_.size()) >= kMaximumPendingPreservedSeeks)
                raise("InvalidOperationException", "Too many playback-preserving Seek requests are pending. Resume or wait for the retained queue to advance before seeking again.");
            preserved_seek_generation_ = wrap_increment(preserved_seek_generation_);
            PreservedSeekRequest request;
            request.generation = preserved_seek_generation_;
            int64_t targetTimeline = to_timeline_us(targetMicroseconds);
            request.target_microseconds = targetTimeline;
            request.target_event_index = first_event_at_or_after_timeline(targetTimeline);
            request.target_song_microseconds = targetMicroseconds;
            request.resolved_percent = time_map_.percent();
            preserved_seek_requests_.push_back(request);
            // paused, the worker may take the request before a restart; nothing at the target is sent until Resume
            unplayed_seek_microseconds_ = previousState == PlaybackState::Paused ? targetMicroseconds : -1;
            unplayed_seek_event_index_ = request.target_event_index;
            resume_event_index_.store(-1, std::memory_order_release);   // the place is the seek target now
            intended_timeline_override_microseconds_ = targetTimeline;
            signal_wake();
            return;
        }
    }

    stop_worker_for_transition("seeking", ChannelTransitionBoundary::Seek);

    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        // The worker is stopped: the map starts again as one segment at the scale now set, so that a seek (like a
        // start) is never affected by changes of the scale made earlier in the song.
        time_map_.reset(tempo_scale_percent_.load());
        int64_t targetTimeline = to_timeline_us(targetMicroseconds);
        transport_base_ticks_ = micros_to_ticks(targetTimeline);
        start_event_index_ = find_first_event_at_or_after(*song, targetMicroseconds);
        unplayed_seek_microseconds_ = targetMicroseconds;   // also while playing
        unplayed_run_sent_nothing_ = false;
        unplayed_run_started_ = false;
        unplayed_seek_event_index_ = start_event_index_;
        resume_event_index_.store(mode_ == ProcessingMode::Queue ? start_event_index_ : -1, std::memory_order_release);   // as in start()
        restore_unsent_clean_start();
        pending_state_chase_event_index_.store((chase_midi_state_on_play_seek() || pending_state_chase_forced_.load() != 0) && start_event_index_ > 0
            ? start_event_index_ : -1);
        has_published_queue_ = false;
        has_published_structural_due_work_ = false;
        uses_pre_admission_filter_accounting_.store(0);
        reset_statistics_locked();
        last_dispatched_microseconds_ = targetTimeline;
        effective_speed_frontier_microseconds_ = targetTimeline;
        intended_timeline_override_microseconds_ = -1;
        preserved_seek_requests_.clear();
        thread_.reset();

        if (previousState == PlaybackState::Playing || previousState == PlaybackState::Paused) {
            state_ = previousState;
            dispatch_suspended_.store(state_ == PlaybackState::Playing ? 0 : 1);
            if (state_ == PlaybackState::Playing) run_start_stamp_ = now_stamp();
            start_worker_locked();
        }
        else {
            state_ = PlaybackState::Stopped;
            dispatch_suspended_.store(1);
        }
    }
    signal_wake();
}

void EngineCore::set_tempo_scale(int percent)
{
    if (percent < 10) percent = 10;
    if (percent > 400) percent = 400;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (percent == tempo_scale_percent_.load()) return;
    tempo_scale_percent_.store(percent);
    bool running = (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused) && song_ &&
        thread_ && thread_->is_alive();
    if (!running) return;   // the next start or seek begins at the new scale
    // Paused: nothing is dispatched and the clock stands still, so a drag of the number adds nothing to the map; the
    // scale reached at the end is added once when playback resumes (resume()).
    if (state_ == PlaybackState::Paused) return;
    // Re-anchor a little ahead of the clock (the worker may still be looking at an event it has just found due): the
    // new segment starts at the song time that the current map puts there, so the map stays continuous.
    const int64_t kGuardMicroseconds = 5000;
    int64_t now = ticks_to_micros(current_transport_ticks_locked());
    if (state_ == PlaybackState::Playing) now += kGuardMicroseconds;
    if (!time_map_.append_at_timeline(now, percent)) {
        tempo_scale_percent_.store(time_map_.percent());   // out of room (a very long drag): keep the last scale
        return;
    }
    signal_wake();
}

EngineError EngineCore::pause()
{
    EngineError error;
    capture([&] { pause_impl(); }, error);
    return error;
}

std::atomic<int32_t> EngineCore::test_pause_restart_delay_ms_{0};

void EngineCore::pause_impl()
{
    std::shared_ptr<const PlaybackSong> song;
    int32_t preservingGeneration = 0;
    int64_t waitingSeek = -1;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (state_ != PlaybackState::Playing) return;
        song = song_;
        if (preserve_playback_queue_on_pause_seek() && thread_ && thread_->is_alive() && !worker_finished_) {
            freeze_transport_locked();
            state_ = PlaybackState::Paused;
            dispatch_suspended_.store(1);
            pause_request_generation_ = wrap_increment(pause_request_generation_);
            preservingGeneration = pause_request_generation_;
            pause_acknowledged_->reset();
            // the run keeps its queue and its keys; new keys sound at once on MIDI In's own engine
            // while paused (releases of keys the run took still follow them into its queue).
            if (shared_run_feed_) shared_run_feed_->set_paused_for(shared_current_owner_.load(), true);
        }
        else if (!preserved_seek_requests_.empty()) {
            // a Seek made with Preserve on still waits behind a full output's message, and Preserve is off now: this
            // Pause ends the run that would have taken it, so the Seek is made here, paused (it was forgotten).
            waitingSeek = preserved_seek_requests_.back().target_song_microseconds;
            freeze_transport_locked();
            state_ = PlaybackState::Paused;
            dispatch_suspended_.store(1);
        }
        else if (thread_) end_taken_over_ = true;   // from here the new run below tells the end
    }

    if (waitingSeek >= 0) {
        seek_impl(waitingSeek);
        return;
    }

    if (preservingGeneration != 0) {
        signal_wake();
        {   // Pause releases a waiting sender
            platform::MidiOutput* o;
            { std::lock_guard<std::recursive_mutex> lock(sync_); o = output_; }
            if (o != nullptr) o->release_blocked_sender();
        }
        int32_t timeout = worker_stop_timeout_milliseconds_.load();
        if (pause_acknowledged_->wait(timeout)) return;
        stop_worker_for_transition("acknowledging playback-preserving Pause", ChannelTransitionBoundary::Pause);
        raise("PlaybackWorkerTimeoutException", "The MIDI output call did not return within " + std::to_string(timeout) +
            " ms while pausing with queue preservation. Playback was stopped and no replacement scheduler was started.");
    }

    // Pause is a native-output boundary, not merely a scheduler flag.
    stop_worker_for_transition("pausing playback", ChannelTransitionBoundary::Pause);
    if (const int32_t delayMs = test_pause_restart_delay_ms_.load(std::memory_order_relaxed))   // tests only
        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));

    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (!song || song_ != song) return;
        int64_t pausedMicroseconds = ticks_to_micros(transport_base_ticks_);   // timeline time (= song time at 100 %)
        {
            int64_t durationTimeline = scaled_duration(song->duration_us);
            if (pausedMicroseconds < 0) pausedMicroseconds = 0;
            else if (pausedMicroseconds > durationTimeline) pausedMicroseconds = durationTimeline;
        }
        transport_base_ticks_ = micros_to_ticks(pausedMicroseconds);
        // The events at the paused time have already been sent; v1 restarted at the first event at or after it and so
        // sent an event that landed exactly on the paused time a second time (register entry DD-007).
        start_event_index_ = song_index_of(events_.lower_bound_by_time(pausedMicroseconds == models::kInt64Max ? pausedMicroseconds
                                                                                                  : pausedMicroseconds + 1));
        // a run that had reached the end has sent everything: nothing of it is sent again.
        const bool allSent = worker_finished_;
        if (allSent) unplayed_run_sent_nothing_ = false;
        if (unplayed_run_sent_nothing_) {   // except when the run had not sent anything yet: it stands at its place
            unplayed_run_sent_nothing_ = false;
            pausedMicroseconds = to_timeline_us(unplayed_seek_microseconds_);
            transport_base_ticks_ = micros_to_ticks(pausedMicroseconds);
            start_event_index_ = unplayed_seek_event_index_;
        }
        // (the user's answer B to handoff question 10): in Wait ("Wait so nothing is missed") Pause keeps the
        // messages that were due and still waiting even with "Preserve playback queue on Pause and Seek" off: playback
        // continues from the first event the worker had not sent yet (the place a Wait-mode restart uses). The Drop modes
        // still discard them, as that setting says.
        const int32_t waitResume = mode_ == ProcessingMode::Queue ? resume_event_index_.load(std::memory_order_acquire) : -1;
        const bool keepWaiting = !allSent && waitResume >= 0 && waitResume < start_event_index_;
        if (keepWaiting) start_event_index_ = waitResume;
        if (allSent) start_event_index_ = song_index_of(event_count());
        // A restarting setting change while paused continues from the same kept place; otherwise nothing stale stays
        // A seek while paused replaces the place with the seek target.
        resume_event_index_.store(mode_ == ProcessingMode::Queue ? start_event_index_ : -1, std::memory_order_release);   // as in start()
        restore_unsent_clean_start();
        pending_state_chase_event_index_.store((chase_midi_state_on_play_seek() || pending_state_chase_forced_.load() != 0) && start_event_index_ > 0
            ? start_event_index_ : -1);
        effective_speed_frontier_microseconds_ = pausedMicroseconds;
        has_published_queue_ = false;
        has_published_structural_due_work_ = false;
        uses_pre_admission_filter_accounting_.store(0);
        state_ = PlaybackState::Paused;
        dispatch_suspended_.store(1);
        last_run_output_failed_ = false;
        silence_when_worker_exits_ = false;
        has_worker_exit_silence_failure_ = false;
        worker_exit_silence_failure_ = EngineError();
        start_worker_locked();
    }
    signal_wake();
}

void EngineCore::resume()
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (state_ != PlaybackState::Paused) return;
        run_start_stamp_ = now_stamp();
        start_place_begins_locked();   // it is played now; once the run has sent something
        // A scale set while paused starts here (the clock is at the paused position; nothing has been dispatched past it).
        int32_t scale = tempo_scale_percent_.load();
        if (song_ && thread_ && thread_->is_alive() && time_map_.percent() != scale &&
            !time_map_.append_at_timeline(ticks_to_micros(current_transport_ticks_locked()), scale))
            tempo_scale_percent_.store(time_map_.percent());   // out of room: keep the last scale
        state_ = PlaybackState::Playing;
        dispatch_suspended_.store(0);
        if (output_ != nullptr) output_->resume_blocked_sender();   // after a Pause that kept the worker
        if (shared_run_feed_) shared_run_feed_->set_paused_for(shared_current_owner_.load(), false);   //
    }
    signal_wake();
}

EngineError EngineCore::stop()
{
    EngineError error;
    capture([&] { stop_worker_for_transition("stopping playback", ChannelTransitionBoundary::Stop); }, error);
    return error;
}

EngineError EngineCore::stop_for_restart()
{
    EngineError error;
    capture([&] { stop_worker_for_transition("stopping playback", ChannelTransitionBoundary::Stop, true); }, error);
    return error;
}

bool EngineCore::stop_worker_for_transition(const char* operation, ChannelTransitionBoundary channelBoundary,
    bool keepOutputBacklog)
{
    // (review F1): the run's feed is held while the worker stops (keys keep arriving, in order, and wait);
    // when this returns (also by an exception), a Wait-mode run's taken but unsent keys go to MIDI In's own engine first,
    // then what waited, then later keys. Nothing a Wait run accepted is lost, and no release overtakes its note.
    struct SharedHold {
        EngineCore* core;
        std::shared_ptr<SharedLiveFeed> feed;
        SharedLiveFeed::Owner owner = 0;
        bool workerStopped = false;
        ~SharedHold() { core->finish_shared_live_run(feed, owner, workerStopped); }
    } sharedHold{ this, nullptr, 0, false };
    sharedHold.owner = hold_shared_live_run(sharedHold.feed);
    std::shared_ptr<platform::Thread> thread;
    platform::MidiOutput* output;
    std::shared_ptr<platform::MidiOutput> outputOwner;
    bool lostDevice = false;
    bool keep = false;
    bool hadWorker = false;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        hadWorker = thread_ != nullptr;
        if (state_ == PlaybackState::Playing) freeze_transport_locked();
        // `output` is released below, before the join)
        state_ = PlaybackState::Stopped;
        dispatch_suspended_.store(1);
        thread = thread_;
        // A thread whose Start failed has nothing to wait for: v1 joined it and failed again ("Thread has not been
        // started"), so Stop could never recover; v2 stops cleanly (register entry DD-003).
        if (thread && thread == unstarted_) {
            thread_.reset();
            unstarted_.reset();
            thread.reset();
        }
        output = output_;
        outputOwner = output_owner_;   // kept alive by a reset that outlives this call
        lostDevice = last_run_output_failed_;
        has_worker_exit_silence_failure_ = false;
        worker_exit_silence_failure_ = EngineError();
        // a Wait-mode restart leaves the output's backlog (no reset, no panic) for the next start to
        // keep or silence; every other transition silences, including one after such a stop (the kept backlog is
        // then reset here, below).
        keep = keepOutputBacklog && mode_ == ProcessingMode::Queue && !virtual_forward_drop_active_ &&
            !lostDevice && (thread != nullptr || output_backlog_kept_);
        output_backlog_kept_ = keep;
        if (!keep) releases_after_kept_backlog_.clear();   // this stop silences the output
        silence_when_worker_exits_ = thread != nullptr && !keep;
        if (thread != nullptr) end_taken_over_ = true;   //
        intended_timeline_override_microseconds_ = -1;
        if (!preserved_seek_requests_.empty()) {   // the position shown is this Seek's, and nothing there was sent
            unplayed_seek_microseconds_ = preserved_seek_requests_.back().target_song_microseconds;
            unplayed_seek_event_index_ = preserved_seek_requests_.back().target_event_index;
        }
        else if (taken_seeks_unplayed_ > 0) {   // the same when the worker has taken the Seek and older messages are before it
            unplayed_seek_microseconds_ = taken_seek_song_microseconds_;
            unplayed_seek_event_index_ = taken_seek_event_index_;
            unplayed_run_sent_nothing_ = true;   // its clock has gone on from there
        }
        taken_seeks_unplayed_ = 0;
        preserved_seek_requests_.clear();
    }
    // a reset that failed is reported at the end: the Channels window's state, the waiting channel changes and the
    // counts are put right first (they used to be skipped, so the window went on showing the notes of the stopped song).
    bool hasResetFailure = false;
    EngineError resetFailure;
    signal_wake();
    // a worker waiting in a synth's full event buffer ("no limit") must come back before we join it.
    if (output != nullptr && thread) output->release_blocked_sender();

    if (!thread) {
        // when the last run ended because the output failed, the worker already tried its panic and
        // the device that refused it cannot be reached; Stop and close must still finish.
        // off the window thread (SnappySynth's reset reloads its SoundFont: 3-4 s); a failure within the
        // grace is still reported here.
        if (output != nullptr && !keep) {
            platform::OutputStatus status;
            if (reset_output_off_thread(output, outputOwner, status, !lostDevice) && !lostDevice) {
                try { check_output(status); }
                catch (const EngineError& e) { hasResetFailure = true; resetFailure = e; }
            }
        }
    }
    else if (!thread->is_current()) {
        int32_t timeout = worker_stop_timeout_milliseconds_.load();
        if (!worker_left_output_calls(thread)) {
            bool silenceHere = false;
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                if (keep) {
                    // no restart follows a failed stop; the worker silences the output when its
                    // call returns, as after any stop.
                    // (review waitrestart P3-1): unless its call returned after the join gave up and it has
                    // already read "no silence" on its way out (or has left): then nobody else would, so it is done
                    // here; that worker makes no further output call.
                    if (worker_exit_silence_checked_ || thread_ != thread) silenceHere = true;
                    else silence_when_worker_exits_ = true;
                    output_backlog_kept_ = false;
                    releases_after_kept_backlog_.clear();   // silenced
                    keep = false;
                }
                queue_length_ = 0;
                outstanding_events_ = 0;
                current_lag_microseconds_ = 0;
            }
            if (silenceHere && output != nullptr) {
                platform::OutputStatus status = platform::reset_and_silence(output);
                (void)status;   // the timeout below is the error reported
            }
            raise("PlaybackWorkerTimeoutException", "The MIDI output call did not return within " +
                std::to_string(timeout) + " ms while " + operation +
                ". Playback remains stopped and no replacement scheduler was started. "
                "The output is not reset concurrently with its active call; a final reset and all-notes-off panic "
                "will run after that call returns.");
        }
        sharedHold.workerStopped = true;
        // the worker has left its output calls; its final reset gets a short grace here (so a reset that
        // fails at once is still reported by this call) and otherwise finishes in the background. A later worker waits
        // for it before its first output call; a reset that never returns is reported by the front end
        // (final_reset_running_milliseconds), never waited for here.
        const bool finished = thread->join(kFinalResetGraceMilliseconds);

        bool hasExitFailure = false;
        EngineError exitSilenceFailure;
        if (finished) {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            hasExitFailure = has_worker_exit_silence_failure_;
            exitSilenceFailure = worker_exit_silence_failure_;
            has_worker_exit_silence_failure_ = false;
            worker_exit_silence_failure_ = EngineError();
        }
        if (hasExitFailure && !lostDevice) {
            EngineError error = EngineError::make("InvalidOperationException",
                std::string("The scheduler stopped, but MIDI reset/all-notes-off failed while ") + operation + ".");
            error.inner_type = exitSilenceFailure.type;
            error.inner_message = exitSilenceFailure.message;
            hasResetFailure = true;
            resetFailure = error;
        }
    }

    std::vector<ControlRequestPtr> retiredControls;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        queue_length_ = 0;
        outstanding_events_ = 0;
        current_lag_microseconds_ = 0;
        start_place_settled_locked();   //
        if (channelBoundary == ChannelTransitionBoundary::Stop) effective_speed_frontier_microseconds_ = 0;
        // with no worker, what waits here waits for a final reset (submit_channel_control); it runs after that.
        // a worker past its exit point has retired its own there. What came later (a mute during its final reset)
        // was lost here at the next Play or Stop; that worker, the next one or the end of that reset runs it.
        if (hadWorker && !worker_exit_silence_checked_)
            retiredControls = drain_channel_control_requests_locked();
    }
    complete_retired_channel_controls(retiredControls, EngineError::make("OperationCanceledException",
        std::string("The channel-control request was retired by the ") + operation + " boundary."));
    channel_overrides_.mark_all_forced_pending();
    // Silenced, and the song goes on elsewhere. Not at Pause: the notes' releases still come.
    if (!keep && channelBoundary != ChannelTransitionBoundary::Pause) channel_overrides_.forget_notes(-1);
    if (channelBoundary == ChannelTransitionBoundary::Stop) {
        channel_overrides_.reset_statistics();
        channel_routing_.reset_statistics();
    }
    if (channel_monitoring_enabled_.load() != 0) {
        if (channelBoundary == ChannelTransitionBoundary::Pause) channel_state_.pause_boundary_direct();
        else if (channelBoundary == ChannelTransitionBoundary::Seek) channel_state_.seek_boundary_direct();
        else channel_state_.stop_boundary_direct();
        publish_channel_state(true);
    }
    if (hasResetFailure) throw resetFailure;
    return keep;
}

// true once the worker has read its exit decision (it makes no output call after that but its final reset)
// or has ended; false when it is still inside an output call after the worker stop time limit.
bool EngineCore::worker_left_output_calls(const std::shared_ptr<platform::Thread>& thread)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(worker_stop_timeout_milliseconds_.load());
    for (;;) {
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (thread_ != thread || worker_exit_silence_checked_ || !thread->is_alive()) return true;
        }
        const auto now = std::chrono::steady_clock::now();
        // At the limit one last timed join, as before: a call that returns right then is handled by the timeout path.
        if (now >= deadline) return thread->join(0) && false;
        std::unique_lock<std::mutex> exitLock(exit_mutex_);   // never held while sync_ is taken (the worker's order is sync_ first)
        exit_cv_.wait_for(exitLock, std::min<std::chrono::steady_clock::duration>(deadline - now, std::chrono::milliseconds(10)));
    }
}

// the worker's first step. While an earlier worker's final reset runs, this run's clock stands still (the
// song starts at its place when the reset is over) and nothing is sent. A run stopped meanwhile stops waiting.
void EngineCore::wait_for_finishing_workers()
{
    bool held = false;
    for (;;) {
        {
            std::unique_lock<std::mutex> exitLock(exit_mutex_);
            if (finishing_workers_ == 0) break;
            if (held) exit_cv_.wait_for(exitLock, std::chrono::milliseconds(10));
            if (finishing_workers_ == 0) break;
        }
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (!(thread_ && thread_->is_current()) || state_ == PlaybackState::Stopped || state_ == PlaybackState::Completed) break;
        if (!held) {
            if (state_ == PlaybackState::Playing) transport_base_ticks_ = current_transport_ticks_locked();
            awaiting_predecessor_ = true;
            held = true;
        }
    }
    if (!held) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    awaiting_predecessor_ = false;
    if (thread_ && thread_->is_current()) run_start_stamp_ = now_stamp();
}

bool EngineCore::reset_output_off_thread(platform::MidiOutput* output, std::shared_ptr<platform::MidiOutput> outputOwner,
    platform::OutputStatus& status, bool reportLate)
{
    uint64_t generation;
    {
        std::lock_guard<std::mutex> exitLock(exit_mutex_);
        absorb_other_sends_locked(output);   // MIDI In's keys count as sends since the last reset
        // already reset (or being reset) since this engine last sent to it: nothing to do, no failure.
        if (silenced_generation_ == send_generation_) { status = platform::OutputStatus(); return true; }
        if (queued_reset_output_ == output) return false;   // one is queued for it: that reset does this one's work
        if (finishing_workers_++ == 0)
            final_reset_started_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count() | 1);
        queued_reset_output_ = output;
        resetting_devices_.push_back(output->sends_to());   //
        generation = send_generation_;
        silenced_generation_ = generation;
    }
    const platform::MidiOutput* const device = output->sends_to();
    struct Result {
        platform::OutputStatus status;
        std::atomic<bool> done{ false };
        bool caller_gone = false;   // under exit_mutex_: the stop stopped waiting (the grace); a failure is kept for later
        bool report_late = true;
    };
    std::shared_ptr<Result> result = std::make_shared<Result>();
    result->report_late = reportLate;
    std::shared_ptr<EngineCore> self = shared_from_this();
    platform::PlatformError error;
    // the thread owns the output while it resets it. Before, it had only the raw pointer: when the reset ran past
    // the grace (a busy PC, a slow synth), the engine's unload dropped output_owner_ and the output's last owner could destroy
    // it mid-reset (test_background_reset_keeps_its_output_alive; the likely cause of the abort, exit code 0xc0000409, just
    // after a test ended in 3 of 30 busy-PC runs of engine-tests and app-tests on 12-12).
    std::unique_ptr<platform::Thread> started = services_.start_thread([self, output, device, outputOwner, result, generation]() mutable {
        {
            std::lock_guard<std::timed_mutex> order(self->final_reset_order_);
            {
                std::lock_guard<std::mutex> exitLock(self->exit_mutex_);
                if (self->queued_reset_output_ == output) self->queued_reset_output_ = nullptr;
            }
            result->status = platform::reset_and_silence(output);
        }
        self->device_reset_over(device);   // before the count below lets a new run or a close go on
        outputOwner.reset();   // the reset is over: the output may go now (before final_reset_done wakes a waiting close)
        {
            std::lock_guard<std::mutex> exitLock(self->exit_mutex_);
            result->done.store(true);
            if (!result->status.ok()) {
                if (self->silenced_generation_ == generation) self->silenced_generation_ = 0;   // the next stop tries again
                if (result->caller_gone && result->report_late) {   // REVIEW3 low: nobody would report it otherwise
                    self->has_late_reset_failure_ = true;
                    self->late_reset_failure_ = result->status.message;
                }
            }
        }
        self->final_reset_done();
    }, platform::ThreadPriority::Normal, "MIDI output reset", error);
    if (!started) {   // no thread: reset here, as before
        {
            std::lock_guard<std::mutex> exitLock(exit_mutex_);
            if (queued_reset_output_ == output) queued_reset_output_ = nullptr;
        }
        {
            std::lock_guard<std::timed_mutex> order(final_reset_order_);
            status = platform::reset_and_silence(output);
        }
        if (!status.ok()) {
            std::lock_guard<std::mutex> exitLock(exit_mutex_);
            if (silenced_generation_ == generation) silenced_generation_ = 0;
        }
        device_reset_over(device);
        final_reset_done();
        return true;
    }
    std::shared_ptr<platform::Thread> thread(started.release());
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        threads_.push_back(thread);
    }
    (void)thread->join(kFinalResetGraceMilliseconds);
    {
        std::lock_guard<std::mutex> exitLock(exit_mutex_);
        if (!result->done.load()) { result->caller_gone = true; return false; }
    }
    status = result->status;
    return true;
}

// a send made outside a worker's run (an override, a forced value or a channel's silencing while stopped,
// the earlier change's late controls after a final reset) means the output needs its reset again at the next stop or start.
// Before this only a worker start raised the generation, so skipped the reset of a Start that followed an
// override sent while stopped (engine harness override-while-stopped; v1 and a7f36a19 reset there).
void EngineCore::note_direct_send()
{
    std::lock_guard<std::mutex> exitLock(exit_mutex_);
    ++send_generation_;
}

// MIDI In's live view sends through SharedOutputHub, not through this engine, so its keys played while the
// song is stopped never raised send_generation_ and the song's next Stop or Start skipped its reset (a7f36a19 reset there).
// The song's view counts those sends; a change since the last look raises the generation. Another output object than last
// time with a count above 0 raises it as well (unknown sends; at worst one reset more, as before an earlier change).
void EngineCore::absorb_other_sends_locked(const platform::MidiOutput* output)
{
    const uint64_t others = output != nullptr ? output->sends_by_others() : 0;
    if (output != others_output_) {
        others_output_ = output;
        if (others != 0) ++send_generation_;
    }
    else if (others != others_seen_) {
        ++send_generation_;
    }
    others_seen_ = others;
}

bool EngineCore::take_late_final_reset_failure(std::string& message)
{
    std::lock_guard<std::mutex> exitLock(exit_mutex_);
    if (!has_late_reset_failure_) return false;
    has_late_reset_failure_ = false;
    message.swap(late_reset_failure_);
    late_reset_failure_.clear();
    return true;
}

bool EngineCore::output_being_reset_locked()
{
    if (output_ == nullptr) return false;
    const platform::MidiOutput* const device = output_->sends_to();
    std::lock_guard<std::mutex> exitLock(exit_mutex_);
    return std::find(resetting_devices_.begin(), resetting_devices_.end(), device) != resetting_devices_.end();
}

// made a channel control wait for the worker's own final reset. When the song has already ended,
// Stop's reset runs with no worker: a mute or a sent value went out in the middle of it and the synth could forget it.
void EngineCore::device_reset_over(const platform::MidiOutput* device)
{
    std::vector<ControlRequestPtr> waited;
    std::vector<EngineError> errors;
    std::vector<OverrideFailure> overrideFailures;
    {
        // no other final reset begins while these are sent (a second Stop that read its state just before this). Taken
        // before sync_, as everywhere; never call this with final_reset_order_ held.
        std::lock_guard<std::timed_mutex> order(final_reset_order_);
        std::lock_guard<std::recursive_mutex> lock(sync_);
        {
            std::lock_guard<std::mutex> exitLock(exit_mutex_);
            const auto it = std::find(resetting_devices_.begin(), resetting_devices_.end(), device);
            if (it != resetting_devices_.end()) resetting_devices_.erase(it);
        }
        // A worker takes them itself (a new run at its first boundary); another reset of the same device runs them after it.
        if (thread_ != nullptr || output_being_reset_locked()) return;
        waited = drain_channel_control_requests_locked();
        for (const ControlRequestPtr& request : waited) {   // as submit_channel_control's immediate path, under the same lock
            EngineError error;
            capture([&] {
                execute_channel_control(*request);
                if (request->kind == ChannelControlKind::SetEnabled && request->value != 0) apply_pending_overrides();
            }, error);
            errors.push_back(error);
        }
        const bool overridesWait = std::any_of(overrides_after_reset_.begin(), overrides_after_reset_.end(), [](int32_t m) { return m != 0; });
        if (waited.empty() && !overridesWait) return;
        overrideFailures = send_overrides_after_reset_locked();
    }
    publish_channel_state(true);
    for (size_t i = 0; i < waited.size(); ++i) waited[i]->complete(errors[i]);
    report_override_failures(overrideFailures);
}

// set_channel_override sent a forced value in the middle of a final reset, which could undo it, or left it for the
// next Play when the stopped worker was still in its reset. Such a value goes out here, when no reset runs any more.
std::vector<EngineCore::OverrideFailure> EngineCore::send_overrides_after_reset_locked()
{
    std::vector<OverrideFailure> failures;
    for (int channel = 0; channel < 16; ++channel) {
        const int32_t wanted = overrides_after_reset_[static_cast<size_t>(channel)];
        overrides_after_reset_[static_cast<size_t>(channel)] = 0;
        if (wanted == 0 || output_ == nullptr || !channel_routing_.is_enabled(channel)) continue;
        const int32_t pending = channel_overrides_.take_pending_mask(channel);
        int32_t left = pending;
        for (int32_t index = 0; index < 31; ++index) {
            const int32_t bit = 1 << index;
            if ((pending & wanted & bit) == 0) continue;
            const ChannelAttribute attribute = static_cast<ChannelAttribute>(index);
            const int32_t value = channel_overrides_.get_value(channel, attribute);
            if (value == ChannelOverrideState::kAutoValue) continue;
            EngineError error;
            if (capture([&] { send_protected_event(ChannelOverrideState::create_message(channel, attribute, value, 0)); }, error)) {
                left &= ~bit;
                if (channel_monitoring_enabled_.load() != 0) channel_state_.record_override_applied(channel, attribute, value);
            }
            else failures.push_back({ channel, attribute, error });
        }
        channel_overrides_.requeue(channel, left);
    }
    return failures;
}

void EngineCore::report_override_failures(const std::vector<OverrideFailure>& failures)
{
    if (failures.empty()) return;
    std::function<void(int, ChannelAttribute, const EngineError&)> handler;
    std::function<void(int, ChannelAttribute, bool, const EngineError&)> detail;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        handler = channel_control_failed_;
        detail = channel_control_failure_detail_;
    }
    for (const OverrideFailure& f : failures) {
        if (handler) handler(f.channel, f.attribute, f.error);
        if (detail) detail(f.channel, f.attribute, false, f.error);
    }
}

void EngineCore::final_reset_done()
{
    bool last;
    {
        std::lock_guard<std::mutex> exitLock(exit_mutex_);
        last = --finishing_workers_ == 0;
        if (last) final_reset_started_ms_.store(0);
    }
    exit_cv_.notify_all();
    if (!last) return;
    std::function<void()> handler;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        handler = final_reset_finished_;
    }
    if (handler) handler();
}

bool EngineCore::run_after_final_resets(int32_t milliseconds, const std::function<void()>& work)
{
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    {
        std::unique_lock<std::mutex> exitLock(exit_mutex_);
        if (!exit_cv_.wait_until(exitLock, deadline, [this] { return finishing_workers_ == 0; }))
            return false;
    }
    // A reset that began meanwhile finishes first; within the same limit (one that never ends must not hold the caller).
    std::unique_lock<std::timed_mutex> order(final_reset_order_, std::defer_lock);
    if (!order.try_lock_until(deadline)) return false;
    if (work) work();
    return true;
}

int64_t EngineCore::final_reset_running_milliseconds() const
{
    const int64_t started = final_reset_started_ms_.load();
    if (started == 0) return 0;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return now > started ? now - started : 1;
}

bool EngineCore::has_live_worker()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return thread_ && thread_->is_alive();
}

bool EngineCore::worker_past_exit_point()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (!(thread_ && thread_->is_alive() && worker_exit_silence_checked_)) return false;
    exit_wake_wanted_ = true;   // the worker wakes the front end once thread_ is released (WakeAtExit)
    return true;
}

EngineError EngineCore::unload()
{
    EngineError error;
    capture([&] { unload_impl(); }, error);
    return error;
}

void EngineCore::unload_impl()
{
    // a silence failure must not leave the song and output attached once no worker is alive;
    // it is reported after the clearing, as before.
    EngineError stopFailure;
    bool hasStopFailure = false;
    try { stop_worker_for_transition("stopping playback", ChannelTransitionBoundary::Stop); }
    catch (const EngineError& e) { stopFailure = e; hasStopFailure = true; }
    struct Unloaded {   // controls that waited for a reset end here, outside sync_ (declared before the lock)
        std::vector<ControlRequestPtr> controls;
        ~Unloaded() { for (const ControlRequestPtr& r : controls) r->complete(EngineError::make("OperationCanceledException", "The song was unloaded before the channel-control request reached the output.")); }
    } unloaded;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (thread_ && thread_->is_alive()) {
        if (hasStopFailure) throw stopFailure;
        raise("InvalidOperationException", "The MIDI scheduler did not stop in time, so its song cannot yet be unloaded safely.");
    }
    unloaded.controls = drain_channel_control_requests_locked();
    if (output_ != nullptr) output_->set_source_file(std::string());
    song_.reset();
    events_ = models::EventSource();
    shared_view_.reset();   //
    payload_store_ = nullptr;
    live_payloads_ = nullptr;
    output_ = nullptr;
    output_owner_.reset();
    start_event_index_ = 0;
    unplayed_seek_microseconds_ = -1;
    unplayed_run_sent_nothing_ = false;
    unplayed_run_started_ = false;
    resume_event_index_.store(-1, std::memory_order_release);   //
    restore_unsent_clean_start();
    if (pending_baseline_mask_.load() > 0)   // the next song's clean start covers what this one did not send
        device_dirty_mask_ = static_cast<uint16_t>(device_dirty_mask_ | pending_baseline_mask_.load());
    pending_state_chase_event_index_.store(-1);
    pending_state_chase_forced_.store(0);
    pending_baseline_mask_.store(-1);
    intended_timeline_override_microseconds_ = -1;
    preserved_seek_requests_.clear();
    last_dispatched_microseconds_ = 0;
    effective_speed_frontier_microseconds_ = 0;
    transport_base_ticks_ = 0;
    reset_statistics_locked();
    channel_overrides_.clear();
    channel_routing_.clear();
    channel_control_requests_.clear();
    if (channel_monitoring_enabled_.load() != 0) {
        channel_state_.reset_all_direct();
        std::shared_ptr<ChannelPlaybackSnapshot> channelSnapshot = channel_state_.create_snapshot();
        channel_overrides_.apply_to_snapshot(*channelSnapshot);
        channel_routing_.apply_to_snapshot(*channelSnapshot);
        std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>(channelSnapshot));
    }
    if (hasStopFailure) throw stopFailure;
}

bool EngineCore::has_attached_song()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return song_ != nullptr;
}

bool EngineCore::has_attached_output()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return output_ != nullptr;
}

// ---------------------------------------------------------------- statistics and channels

void EngineCore::reset_statistics()
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        maximum_queue_length_ = outstanding_events_;
        maximum_queue_age_microseconds_ = queue_age_microseconds_;
        ++statistics_epoch_;   //
        processed_events_ = 0;
        dropped_events_ = 0;
        gate_filtered_events_ = 0;
        musical_limit_rejected_attacks_ = 0;
        musical_limit_suppressed_releases_ = 0;
        output_rate_rejected_attacks_ = 0;
        output_rate_suppressed_releases_ = 0;
        output_rate_rejected_other_messages_ = 0;
        output_rate_safety_soft_excess_ = 0;
        output_rate_safety_bypass_messages_ = 0;
        virtual_maximum_queue_length_ = virtual_outstanding_events_;
        maximum_lag_microseconds_ = current_lag_microseconds_;
    }
    channel_overrides_.reset_statistics();
    channel_routing_.reset_statistics();
    if (channel_monitoring_enabled_.load() != 0) {
        channel_state_.request_statistics_reset();
        std::shared_ptr<const ChannelPlaybackSnapshot> published = std::atomic_load(&published_channel_state_);
        if (published) {
            std::shared_ptr<ChannelPlaybackSnapshot> reset = published->with_statistics_reset();
            channel_overrides_.apply_to_snapshot(*reset);
            channel_routing_.apply_to_snapshot(*reset);
            std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>(reset));
        }
    }
}

void EngineCore::set_channel_monitoring(bool enabled)
{
    channel_monitoring_enabled_.store(enabled ? 1 : 0);
    if (enabled) {
        channel_state_.request_full_reset();
        std::shared_ptr<ChannelPlaybackSnapshot> snapshot = ChannelPlaybackSnapshot::empty();
        channel_overrides_.apply_to_snapshot(*snapshot);
        channel_routing_.apply_to_snapshot(*snapshot);
        std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>(snapshot));
        last_channel_publish_stamp_.exchange(0);
    }
    else std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>());
}

int32_t EngineCore::channel_override(int channel, ChannelAttribute attribute) const
{
    if (channel < 0 || channel >= 16 || static_cast<int>(attribute) < 0 ||
        static_cast<int>(attribute) >= ChannelOverrideState::kAttributeCount)
        return ChannelOverrideState::kAutoValue;
    return channel_overrides_.get_value(channel, attribute);
}

bool EngineCore::is_channel_enabled(int channel) const
{
    if (channel < 0 || channel >= 16) return false;
    return channel_routing_.is_enabled(channel);
}

std::shared_ptr<const ChannelPlaybackSnapshot> EngineCore::channel_snapshot() const
{
    return std::atomic_load(&published_channel_state_);
}

bool EngineCore::chase_state_for_new_monitor(ChannelControlCompletion completion)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        std::shared_ptr<const PlaybackSong> song = song_;
        if (!thread_ || !song || output_ == nullptr || chase_midi_state_on_play_seek_.load() == 0) return false;
        ControlRequestPtr request = std::make_shared<ChannelControlRequest>();
        request->kind = ChannelControlKind::MonitorStateChase;
        request->expected_song = song;
        request->channel = -1;
        request->completion = std::move(completion);
        channel_control_requests_.push_back(request);
    }
    signal_wake();
    return true;
}

EngineError EngineCore::set_channel_override(int channel, ChannelAttribute attribute, int32_t value)
{
    EngineError error;
    capture([&] {
        if (!channel_overrides_.set_value(channel, attribute, value)) return;
        if (value == ChannelOverrideState::kAutoValue) {
            if (channel_monitoring_enabled_.load() != 0) channel_state_.mark_attribute_historical_direct(channel, attribute);
            publish_channel_state(true);
            return;
        }

        bool sentDirectly = false;
        try {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            // never in the middle of a final reset (submit_channel_control); sent when it is over.
            if (thread_ ? worker_exit_silence_checked_ : output_being_reset_locked())
                overrides_after_reset_[static_cast<size_t>(channel)] |= 1 << static_cast<int>(attribute);
            else if (!thread_ && output_ != nullptr && channel_routing_.is_enabled(channel)) {
                // v1 sends the MidiEvent through an implicit MidiEventView conversion (event index 0).
                EventView message = ChannelOverrideState::create_message(channel, attribute, value, 0);
                send_protected_event(message);
                if (channel_monitoring_enabled_.load() != 0) {
                    channel_state_.record_override_applied(channel, attribute, value);
                    if (channel_overrides_.get_value(channel, attribute) != value)
                        channel_state_.mark_attribute_historical_direct(channel, attribute);
                }
                // Consume the pending bit installed by SetValue. No worker
                // can start while the lifecycle lock is held.
                int32_t pending = channel_overrides_.take_pending_mask(channel);
                channel_overrides_.requeue(channel, pending & ~(1 << static_cast<int>(attribute)));
                sentDirectly = true;
            }
        }
        catch (...) {
            publish_channel_state(true);
            throw;
        }
        if (!sentDirectly) signal_wake();
        publish_channel_state(true);
    }, error);
    return error;
}

ChannelRule EngineCore::channel_rule(int channel, ChannelAttribute attribute) const
{
    if (channel < 0 || channel >= 16 || !ChannelRule::supports(attribute)) return ChannelRule();
    return channel_overrides_.rule(channel, attribute);
}

bool EngineCore::latest_ruled_value(int channel, ChannelAttribute attribute, int32_t& value)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    int latest = 0;
    if (!song_ || !song_->try_get_latest_source_value(channel, attribute,
            clamp_position(*song_, to_song_us(ticks_to_micros(current_transport_ticks_locked()))), latest)) return false;
    value = channel_rule(channel, attribute).apply(attribute, latest);
    return true;
}

EngineError EngineCore::set_channel_rule(int channel, ChannelAttribute attribute, const ChannelRule& rule)
{
    EngineError error;
    capture([&] {
        if (!channel_overrides_.set_rule(channel, attribute, rule)) return;
        publish_channel_state(true);
        // Heard at once: the song's latest value goes out again, through the same route as "send the song's latest
        // value". Not over a forced value, which wins over the rule.
        if (channel_overrides_.get_value(channel, attribute) != ChannelOverrideState::kAutoValue) return;
        ControlRequestPtr request = std::make_shared<ChannelControlRequest>();
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (output_ == nullptr || !channel_routing_.is_enabled(channel) ||
                !latest_ruled_value(channel, attribute, request->value)) return;
        }
        request->kind = ChannelControlKind::Chase;
        request->channel = channel;
        request->attribute = attribute;
        submit_channel_control(request);
    }, error);
    return error;
}

EngineError EngineCore::set_channel_note_rule(int channel, const ChannelNoteRule& rule)
{
    EngineError error;
    capture([&] {
        bool playing;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            playing = thread_ != nullptr || output_backlog_kept_;
        }
        if (channel_overrides_.set_note_rule(channel, rule, playing)) publish_channel_state(true);
    }, error);
    return error;
}

EngineError EngineCore::set_channel_enabled(int channel, bool enabled)
{
    EngineError error;
    capture([&] {
        ControlRequestPtr request = std::make_shared<ChannelControlRequest>();
        request->kind = ChannelControlKind::SetEnabled;
        request->channel = channel;
        request->attribute = ChannelAttribute::BankMsb;
        request->value = enabled ? 1 : 0;
        submit_channel_control(request);
    }, error);
    return error;
}

EngineError EngineCore::chase_latest_source_channel_attribute(int channel, ChannelAttribute attribute,
    ChannelControlCompletion completion)
{
    EngineError error;
    capture([&] {
        if (!channel_routing_.is_enabled(channel)) {
            EngineError failure = EngineError::make("InvalidOperationException",
                "Enable this MIDI channel before restoring its source value.");
            if (completion) { completion(failure); return; }
            throw failure;
        }
        std::shared_ptr<const PlaybackSong> song;
        int64_t positionMicroseconds;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            song = song_;
            positionMicroseconds = !song ? 0 : to_song_us(ticks_to_micros(current_transport_ticks_locked()));
        }
        int value = 0;
        if (!song || !song->try_get_latest_source_value(channel, attribute, clamp_position(*song, positionMicroseconds),
                value)) {
            EngineError failure = EngineError::make("InvalidOperationException",
                "No source MIDI value for this channel attribute exists at the current position.");
            if (completion) { completion(failure); return; }
            throw failure;
        }
        ControlRequestPtr request = std::make_shared<ChannelControlRequest>();
        request->kind = ChannelControlKind::Chase;
        request->channel = channel;
        request->attribute = attribute;
        // The song's value goes out as the song's own message would: changed by a rule (never on a forced value).
        request->value = channel_overrides_.get_value(channel, attribute) == ChannelOverrideState::kAutoValue
            ? channel_rule(channel, attribute).apply(attribute, value) : value;
        request->completion = completion;
        submit_channel_control(request);
    }, error);
    return error;
}

EngineError EngineCore::send_explicit_channel_attribute(int channel, ChannelAttribute attribute, int32_t value,
    ChannelControlCompletion completion)
{
    EngineError error;
    capture([&] {
        ControlRequestPtr request = std::make_shared<ChannelControlRequest>();
        request->kind = ChannelControlKind::Chase;
        request->channel = channel;
        request->attribute = attribute;
        request->value = value;
        request->completion = completion;
        submit_channel_control(request);
    }, error);
    return error;
}

void EngineCore::submit_channel_control(const ControlRequestPtr& request)
{
    bool queued;
    bool failed = false;
    EngineError immediateError;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        queued = thread_ != nullptr || output_being_reset_locked();   // never in the middle of a final reset
        if (queued) channel_control_requests_.push_back(request);
        else {
            failed = !capture([&] {
                execute_channel_control(*request);
                if (request->kind == ChannelControlKind::SetEnabled && request->value != 0) apply_pending_overrides();
            }, immediateError);
        }
    }
    if (queued) {
        // Nothing is observable until the worker reaches the ordered boundary.
        signal_wake();
        return;
    }
    // Publish first so a callback cannot read the pre-control snapshot.
    publish_channel_state(true);
    request->complete(failed ? immediateError : EngineError());
    if (failed && !request->has_completion()) throw immediateError;
}

void EngineCore::apply_pending_channel_controls()
{
    send_unsent_silences();
    while (true) {
        ControlRequestPtr request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (channel_control_requests_.empty()) return;
            request = channel_control_requests_.front();
            channel_control_requests_.pop_front();
        }
        EngineError error;
        bool sent = true;
        bool failed = !capture([&] { sent = execute_channel_control(*request); }, error);
        if (!failed && !sent) {   // a Pause that keeps the queue; it is sent when playing goes on
            std::lock_guard<std::recursive_mutex> lock(sync_);
            channel_control_requests_.push_front(request);
            return;
        }
        if (failed) {
            std::function<void(int, ChannelAttribute, const EngineError&)> handler;
            std::function<void(int, ChannelAttribute, bool, const EngineError&)> detail;
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                handler = channel_control_failed_;
                detail = channel_control_failure_detail_;
            }
            if (handler) handler(request->channel, request->attribute, error);
            if (detail) detail(request->channel, request->attribute, request->kind == ChannelControlKind::SetEnabled, error);
        }
        publish_channel_state(true);
        // The callback may immediately refresh Channels. It must never
        // outrun the snapshot representing this exact control result.
        request->complete(failed ? error : EngineError());
    }
}

// a run does its channel controls during a Pause too, after Pause has returned. When Play came between the output
// giving such a message back and last_send_refused_on_release(), that saw no Pause any more and the message counted as sent: a sent
// value or a channel's silencing was lost. The output's answer is about its last send only, so it is asked for at any time.
bool EngineCore::control_send_given_back() { return output_ != nullptr && output_->take_refused_on_release(); }

// something the user asked for has not reached the output yet. A run looks before it calls itself over; what came
// after its last look was cancelled (channel controls: the channel stayed on and went on sounding) or left waiting (forced values).
bool EngineCore::channel_work_waits_locked()
{
    return !channel_control_requests_.empty() || unsent_silences_.load() != 0 || forced_value_can_go_out();
}

// a forced value of a channel that is off waits until the channel is on again. The preserving loops took it for
// something to send first: with nothing taken from the song meanwhile, the song stood still.
bool EngineCore::forced_value_can_go_out()
{
    if (!channel_overrides_.has_pending_output()) return false;
    for (int channel = 0; channel < 16; ++channel)
        if (channel_routing_.is_enabled(channel) && channel_overrides_.pending_mask(channel) != 0) return true;
    return false;
}

// what a stopped run did not reach. A channel switched off or on stays asked for: it is not about a place in the song,
// so the end of this run's reset or the next run does it (it was cancelled, and the channel went on playing after Play).
std::vector<EngineCore::ControlRequestPtr> EngineCore::drain_unreached_controls_locked()
{
    std::vector<ControlRequestPtr> requests = drain_channel_control_requests_locked();
    for (const ControlRequestPtr& request : requests)
        if (request->kind == ChannelControlKind::SetEnabled) channel_control_requests_.push_back(request);
    requests.erase(std::remove_if(requests.begin(), requests.end(),
        [](const ControlRequestPtr& request) { return request->kind == ChannelControlKind::SetEnabled; }), requests.end());
    return requests;
}

std::vector<EngineCore::ControlRequestPtr> EngineCore::drain_channel_control_requests_locked()
{
    std::vector<ControlRequestPtr> requests;
    if (channel_control_requests_.empty()) return requests;
    requests.reserve(channel_control_requests_.size());
    while (!channel_control_requests_.empty()) {
        requests.push_back(channel_control_requests_.front());
        channel_control_requests_.pop_front();
    }
    return requests;
}

void EngineCore::complete_retired_channel_controls(const std::vector<ControlRequestPtr>& requests,
    const EngineError& error)
{
    for (const ControlRequestPtr& request : requests) request->complete(error);
}

// a channel is switched off at once, also when a Pause made a full output give its silencing messages back. They
// used to be lost: the channel's note ends are then left out, so its sounding notes went on after Play.
void EngineCore::send_unsent_silences()
{
    const int32_t channels = unsent_silences_.load();
    if (channels == 0 || dispatch_suspended_.load() != 0 || output_ == nullptr) return;
    for (int channel = 0; channel < 16; ++channel) {
        if ((channels & (1 << channel)) == 0) continue;
        for (int controller : { 64, 120, 123 }) {
            send_protected_event(ChannelOverrideState::create_controller_message(channel, controller, 0, 0));
            if (control_send_given_back()) return;
        }
        unsent_silences_.fetch_and(~(1 << channel));
    }
}

bool EngineCore::execute_channel_control(const ChannelControlRequest& request)
{
    if (request.kind == ChannelControlKind::MonitorStateChase) {
        std::shared_ptr<const PlaybackSong> song;
        platform::MidiOutput* output;
        int64_t position;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            song = song_;
            output = output_;
            position = to_song_us(ticks_to_micros(current_transport_ticks_locked()));
        }
        if (song != request.expected_song || output == nullptr)
            raise("InvalidOperationException", "The MIDI file or output changed before Channels could refresh.");
        if (chase_midi_state_on_play_seek_.load() == 0 || channel_monitoring_enabled_.load() == 0) return true;
        int32_t exclusive = song->events.lower_bound_by_time(clamp_position(*song, position));
        std::vector<EventView> messages = chase_messages(*song, exclusive, 0);
        for (const EventView& message : messages) {
            if (!is_active() || channel_monitoring_enabled_.load() == 0)
                raise("InvalidOperationException", "Playback changed before Channels could refresh.");
            send_rate_counted_essential_event(*output, message);
            if (control_send_given_back()) return false;
            if (channel_monitoring_enabled_.load() != 0) channel_state_.record_monitor_state_chase_applied(message);
        }
        return true;
    }
    if (request.kind == ChannelControlKind::SetEnabled) {
        bool enabled = request.value != 0;
        if (enabled) {
            if (!gate_forgets_silenced_notes()) unsent_silences_.fetch_and(~(1 << request.channel));   // on again: its note ends go out themselves
            if (channel_routing_.set_enabled(request.channel, true))
                channel_overrides_.mark_channel_forced_pending(request.channel);
            return true;
        }
        if (!channel_routing_.is_enabled(request.channel)) return true;
        if (output_ != nullptr) {
            for (int controller : { 64, 120, 123 }) {
                send_protected_event(ChannelOverrideState::create_controller_message(request.channel, controller, 0, 0));
                if (control_send_given_back()) unsent_silences_.fetch_or(1 << request.channel);
            }
        }
        channel_overrides_.forget_notes(request.channel);
        channel_routing_.set_enabled(request.channel, false);
        if (channel_monitoring_enabled_.load() != 0) channel_state_.silence_channel_direct(request.channel);
        return true;
    }
    if (output_ == nullptr) raise("InvalidOperationException", "No MIDI output session is available.");
    if (!channel_routing_.is_enabled(request.channel))
        raise("InvalidOperationException", "Enable this MIDI channel before restoring its source value.");
    send_rate_counted_essential_event(*output_,
        ChannelOverrideState::create_message(request.channel, request.attribute, request.value, 0));
    if (control_send_given_back()) return false;
    if (channel_monitoring_enabled_.load() != 0)
        channel_state_.record_manual_chase_applied(request.channel, request.attribute, request.value);
    return true;
}

// ---------------------------------------------------------------- snapshot

PlaybackSnapshot EngineCore::snapshot()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    settle_immediate_burst_locked();
    int64_t playbackTicks = current_transport_ticks_locked();
    bool active = state_ == PlaybackState::Playing || state_ == PlaybackState::Paused;
    // Source arrivals continue while an output call is blocked.
    if (mode_ == ProcessingMode::Queue && has_published_queue_ && active) {
        measure_published_due_work(published_next_process_, 0, -1, kInt64Max, published_in_service_,
            published_in_service_due_microseconds(), kInt64Max, 0, playbackTicks);
    }
    else if (mode_ == ProcessingMode::Drop && has_published_queue_ && active) {
        measure_published_due_work(published_drop_next_arrival_, published_drop_pending_,
            published_oldest_pending_event_, kInt64Max, published_in_service_, published_in_service_due_microseconds(),
            kInt64Max, 0, playbackTicks);
    }
    else if (has_published_structural_due_work_ && active) {
        measure_published_due_work(published_structural_next_arrival_, published_structural_pending_, -1,
            published_structural_oldest_due_microseconds_, published_structural_in_service_,
            published_structural_in_service_due_microseconds_, published_structural_future_due_microseconds_,
            published_structural_future_count_, playbackTicks);
    }
    int64_t playbackUs = ticks_to_micros(playbackTicks);
    PlaybackSnapshot s;
    s.state = state_;
    std::shared_ptr<const ServiceDurationSettings> current = settings();
    s.processing_microseconds = current->processing_microseconds;
    s.service_duration_mode = current->mode;
    s.midi_bitrate = current->midi_bitrate;
    s.events_per_second = current->events_per_second;
    s.simulate_slowdown = simulate_slowdown_.load() != 0;
    s.queue_length_limit_enabled = mode_ == ProcessingMode::Drop;
    s.processing_mode = mode_;
    s.queue_length_limit = queue_length_limit_.load();
    s.queue_age_limit_enabled = queue_age_limit_enabled_.load() != 0;
    s.queue_age_limit_microseconds = queue_age_limit_microseconds_.load();
    s.queue_age_microseconds = queue_age_microseconds_;
    s.maximum_queue_age_microseconds = maximum_queue_age_microseconds_;
    s.overflow_policy = static_cast<OverflowPolicy>(overflow_policy_.load());
    s.queue_length = queue_length_;
    s.outstanding_events = outstanding_events_;
    s.maximum_queue_length = maximum_queue_length_;
    s.processed_events = processed_events_;
    s.statistics_epoch = statistics_epoch_;   //
    s.dropped_events = dropped_events_;
    s.gate_filtered_events = gate_filtered_events_;
    s.musical_limit_rejected_attacks = musical_limit_rejected_attacks_;
    s.musical_limit_suppressed_releases = musical_limit_suppressed_releases_;
    s.output_rate_rejected_attacks = output_rate_rejected_attacks_;
    s.output_rate_suppressed_releases = output_rate_suppressed_releases_;
    s.output_rate_rejected_other_messages = output_rate_rejected_other_messages_;
    s.output_rate_safety_soft_excess = output_rate_safety_soft_excess_;
    s.output_rate_safety_bypass_messages = output_rate_safety_bypass_messages_;
    s.virtual_queue_active = virtual_forward_drop_active_;
    s.virtual_queue_length = virtual_queue_length_;
    s.virtual_outstanding_events = virtual_outstanding_events_;
    s.virtual_maximum_queue_length = virtual_maximum_queue_length_;
    // Positions are reported in the song's own time (the position bar shows the file); lag and queue age stay in the
    // scaled time the models run in.
    s.playback_microseconds = to_song_us(playbackUs);
    int64_t intended = intended_timeline_override_microseconds_ >= 0 ? intended_timeline_override_microseconds_ : playbackUs;
    s.intended_timeline_microseconds = !song_ ? 0 : min64(to_song_us(intended), song_->duration_us);
    s.last_dispatched_timeline_microseconds = to_song_us(last_dispatched_microseconds_);
    s.effective_speed_frontier_microseconds = to_song_us(mode_ == ProcessingMode::PerNoteIntervalGate ||
        mode_ == ProcessingMode::DelayedNoteOff || mode_ == ProcessingMode::OutputRateLimit
        ? effective_speed_frontier_microseconds_ : last_dispatched_microseconds_);
    s.current_lag_microseconds = current_lag_microseconds_;
    s.maximum_lag_microseconds = maximum_lag_microseconds_;
    return s;
}

void EngineCore::measure_published_due_work(int32_t nextSource, int64_t admittedPending, int32_t admittedOldestEvent,
    int64_t admittedOldestDueMicroseconds, bool inService, int64_t inServiceDueMicroseconds,
    int64_t structuralDueMicroseconds, int32_t structuralDueCount, int64_t playbackTicks)
{
    int32_t dueEnd = preserved_seek_requests_.empty() ? find_first_event_after_transport(nextSource, playbackTicks)
                                                      : nextSource;
    int64_t newlyDue = count_snapshot_eligible(nextSource, dueEnd);
    int64_t playbackMicroseconds = ticks_to_micros(playbackTicks);
    int64_t dueStructural = structuralDueCount > 0 && structuralDueMicroseconds <= playbackMicroseconds
        ? structuralDueCount : 0;
    queue_length_ = max64(0, admittedPending + newlyDue + dueStructural);
    outstanding_events_ = queue_length_ + (inService ? 1 : 0);
    if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;

    int64_t oldest = kInt64Max;
    if (inService && inServiceDueMicroseconds != kInt64Max) oldest = min64(oldest, inServiceDueMicroseconds);
    if (admittedPending > 0) {
        if (admittedOldestEvent >= 0) oldest = min64(oldest, event_micros(admittedOldestEvent));
        if (admittedOldestDueMicroseconds != kInt64Max) oldest = min64(oldest, admittedOldestDueMicroseconds);
    }
    if (snapshot_eligible_.first_eligible() >= 0) oldest = min64(oldest, event_micros(snapshot_eligible_.first_eligible()));
    if (dueStructural > 0) oldest = min64(oldest, structuralDueMicroseconds);
    queue_age_microseconds_ = oldest == kInt64Max ? 0 : max64(0, models::wrap_sub(playbackMicroseconds, oldest));
    if (queue_age_microseconds_ > maximum_queue_age_microseconds_) maximum_queue_age_microseconds_ = queue_age_microseconds_;
}

int64_t EngineCore::published_in_service_due_microseconds()
{
    return published_in_service_event_ >= 0 && published_in_service_event_ < event_count()
        ? event_micros(published_in_service_event_) : kInt64Max;
}

int64_t EngineCore::count_snapshot_eligible(int32_t startInclusive, int32_t endExclusive)
{
    // v1's decisions and results; the counter no longer rescans the backlog when the start moves (DD-093).
    bool filtersActive = has_active_source_filters();
    int32_t routingGeneration = filtersActive ? channel_routing_.filter_generation() : 0;
    int32_t overrideGeneration = filtersActive ? channel_overrides_.filter_generation() : 0;
    return snapshot_eligible_.count(startInclusive, endExclusive, filtersActive, routingGeneration, overrideGeneration,
        [this](int32_t index) {
            if (passes_source_filters_quickly(index)) return true;
            EventView midiEvent = event_at(index);
            if (channel_routing_.should_filter(midiEvent)) return false;
            ChannelAttribute attribute;
            int32_t forcedValue;
            return !channel_overrides_.should_suppress(midiEvent, attribute, forcedValue);
        });
}

// ---------------------------------------------------------------- publication

void EngineCore::update_queue(int64_t queue, bool inService)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        queue_length_ = queue;
        outstanding_events_ = queue + (inService ? 1 : 0);
        if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
    }
    publish_channel_state(false);
}

void EngineCore::publish_structural_due_work(int32_t nextArrival, int64_t pending, int64_t oldestPendingDueMicroseconds,
    bool inService, int64_t inServiceDueMicroseconds, int64_t futureDueMicroseconds, int32_t futureDueCount)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        has_published_structural_due_work_ = true;
        published_structural_next_arrival_ = nextArrival;
        published_structural_pending_ = max64(0, pending);
        published_structural_oldest_due_microseconds_ = pending > 0 ? oldestPendingDueMicroseconds : kInt64Max;
        published_structural_in_service_ = inService;
        published_structural_in_service_due_microseconds_ = inService ? inServiceDueMicroseconds : kInt64Max;
        published_structural_future_due_microseconds_ = futureDueMicroseconds;
        published_structural_future_count_ = futureDueCount < 0 ? 0 : futureDueCount;
        queue_length_ = published_structural_pending_;
        outstanding_events_ = queue_length_ + (inService ? 1 : 0);
        if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
    }
    publish_channel_state(false);
}

// The first send of an immediate burst: publishes what v1 publishes before every send of such a burst (an event is in
// service, nothing else is waiting) with the engine lock, once. The event being sent is afterwards written with
// `burst_event_` alone (register entry DD-065); snapshot() and the end of the burst fold it into the published fields,
// so a reader sees the same values it saw when every event took the lock.
void EngineCore::begin_immediate_burst(int32_t nextSource, int32_t eventIndex)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        published_in_service_ = true;
        published_in_service_event_ = eventIndex;
        has_published_queue_ = true;
        if (mode_ == ProcessingMode::Queue) published_next_process_ = nextSource;
        else {
            published_drop_next_arrival_ = nextSource;
            published_drop_pending_ = 0;
            published_oldest_pending_event_ = -1;
        }
        queue_length_ = 0;
        outstanding_events_ = 1;
        if (maximum_queue_length_ < 1) maximum_queue_length_ = 1;
        burst_event_.store(eventIndex, std::memory_order_relaxed);
    }
    publish_channel_state(false);
}

// Called with the engine lock held. The burst always publishes "next = event + 1".
void EngineCore::settle_immediate_burst_locked()
{
    int32_t event = burst_event_.load(std::memory_order_relaxed);
    if (event < 0) return;
    published_in_service_event_ = event;
    if (mode_ == ProcessingMode::Queue) published_next_process_ = event + 1;
    else published_drop_next_arrival_ = event + 1;
}

void EngineCore::end_immediate_burst_locked()
{
    settle_immediate_burst_locked();
    burst_event_.store(-1, std::memory_order_relaxed);
}

void EngineCore::publish_drop_queue(int32_t nextArrival, int32_t pending, bool inService)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        published_drop_next_arrival_ = nextArrival;
        published_drop_pending_ = pending < 0 ? 0 : pending;
        published_in_service_ = inService;
        if (!inService) published_in_service_event_ = -1;
        published_oldest_pending_event_ = -1;
        has_published_queue_ = true;
        queue_length_ = published_drop_pending_;
        outstanding_events_ = queue_length_ + (inService ? 1 : 0);
        if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
    }
    publish_channel_state(false);
}

void EngineCore::publish_drop_queue(int32_t nextArrival, const models::PendingMidiQueue& pending, bool inService,
    int64_t logicalNowMicroseconds)
{
    int32_t oldest = pending.count() == 0 ? -1 : pending.oldest_event_index();
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        published_drop_next_arrival_ = nextArrival;
        published_drop_pending_ = pending.count();
        published_in_service_ = inService;
        if (!inService) published_in_service_event_ = -1;
        published_oldest_pending_event_ = oldest;
        has_published_queue_ = true;
        queue_length_ = pending.count();
        outstanding_events_ = queue_length_ + (inService ? 1 : 0);
        if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
        queue_age_microseconds_ = oldest < 0 ? 0 : max64(0, models::wrap_sub(logicalNowMicroseconds, event_micros(oldest)));
        if (queue_age_microseconds_ > maximum_queue_age_microseconds_) maximum_queue_age_microseconds_ = queue_age_microseconds_;
    }
    publish_channel_state(false);
}

bool EngineCore::queue_age_exceeded(const models::PendingMidiQueue& pending, int64_t logicalNowMicroseconds,
    int64_t limit)
{
    if (pending.count() == 0) return false;
    return models::wrap_sub(logicalNowMicroseconds, event_micros(pending.oldest_event_index())) > limit;
}

void EngineCore::publish_unlimited_queue(int32_t nextProcess, int64_t eligiblePending, bool inService)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    published_next_process_ = nextProcess;
    published_in_service_ = inService;
    if (!inService) published_in_service_event_ = -1;
    has_published_queue_ = true;
    queue_length_ = max64(0, eligiblePending);
    outstanding_events_ = queue_length_ + (inService ? 1 : 0);
    maximum_queue_length_ = max64(maximum_queue_length_, outstanding_events_);
}

void EngineCore::set_current_lag(int64_t lag)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    current_lag_microseconds_ = lag;
}

void EngineCore::record_channel_drop(int32_t eventIndex)
{
    if (channel_monitoring_enabled_.load() == 0) return;
    channel_state_.record_dropped(event_at(eventIndex));
    publish_channel_state(false);
}

void EngineCore::publish_channel_state(bool force)
{
    if (channel_monitoring_enabled_.load() == 0) return;
    publish_channel_state_at(now_stamp(), force);
}

void EngineCore::publish_channel_state_at(int64_t now, bool force)
{
    if (channel_monitoring_enabled_.load() == 0) return;
    int64_t previous = last_channel_publish_stamp_.load();
    if (!force && previous != 0 && models::wrap_sub(now, previous) < time_.frequency_over_60()) return;
    last_channel_publish_stamp_.exchange(now);
    std::shared_ptr<ChannelPlaybackSnapshot> snapshot = channel_state_.create_snapshot();
    channel_overrides_.apply_to_snapshot(*snapshot);
    channel_routing_.apply_to_snapshot(*snapshot);
    std::atomic_store(&published_channel_state_, std::shared_ptr<const ChannelPlaybackSnapshot>(snapshot));
}

void EngineCore::publish_channel_state_before_wait(int64_t targetTicks, int64_t nowTicks)
{
    if (channel_monitoring_enabled_.load() == 0) return;
    // Publish a completed short burst before sleeping for a sparse gap.
    if (targetTicks > models::wrap_add(nowTicks, time_.frequency_over_60())) publish_channel_state(true);
    else publish_channel_state(false);
}

// ---------------------------------------------------------------- output sends

void EngineCore::set_behind_yield_microseconds(int64_t microseconds)
{
    behind_last_stamp_.store(0, std::memory_order_relaxed);
    const int64_t ticks = microseconds > 0 ? std::max<int64_t>(1, microseconds * clock_.frequency() / 1000000) : 0;
    // the flag the per-send checks read follows the value; switched off before it, on after it.)
    if (ticks == 0) behind_yield_on_.store(0, std::memory_order_relaxed);
    behind_yield_ticks_.store(ticks, std::memory_order_relaxed);
    if (ticks != 0) behind_yield_on_.store(1, std::memory_order_relaxed);
}

void EngineCore::yield_if_behind_slow(platform::MidiOutput* output)
{
    const uint32_t mask = behind_check_mask_.load(std::memory_order_relaxed);
    if ((behind_send_count_.fetch_add(1, std::memory_order_relaxed) & mask) != mask) return;
    // Behind: sending for a while without a wait. Give the other threads a turn (once per interval).
    int64_t now = clock_.now_ticks();
    int64_t last = behind_last_stamp_.load(std::memory_order_relaxed);
    if (last == 0) behind_last_stamp_.store(now, std::memory_order_relaxed);
    else if (now - last >= behind_yield_ticks_.load(std::memory_order_relaxed)) {
        // (review P2-1): nothing collected waits through the pause; the event thread can work on it meanwhile.
        if (output != nullptr) output->flush_send_batch();
        services_.yield_to_others();
        behind_last_stamp_.store(clock_.now_ticks(), std::memory_order_relaxed);
    }
}

void EngineCore::send_to_output(platform::MidiOutput& output, const EventView& midiEvent)
{
    if (t_worker_core_ != this) note_direct_send();   // not a worker's run: the next stop resets again
    send_to_output_in_worker_run(output, midiEvent);
}

// send_to_output without its per-thread read. send_scheduled_event's callers (dispatch, dispatch_midi_event,
// dispatch_unless_refused_on_release, dispatch_ordered_work_item, send_burst_event) are reached only from the 13 loop
// functions, which only playback_worker calls, between its WorkerMark(this) and the line that clears t_worker_core_:
// there t_worker_core_ == this always, so send_to_output's note_direct_send() never ran for these sends.
void EngineCore::send_to_output_in_worker_run(platform::MidiOutput& output, const EventView& midiEvent)
{
    if (send_observer_) send_observer_(midiEvent);
    yield_if_behind(&output);
    if (midiEvent.kind == EventKind::SystemExclusive) {
        // v1 IMidiOutput.Send with a SysEx event: the backend assembles fragments.
        std::vector<uint8_t> bytes(static_cast<size_t>(midiEvent.data_length > 0 ? midiEvent.data_length : 0));
        const EventStore* store = payload_store_;
        if (midiEvent.data_length > 3 && midiEvent.track == kSharedLiveTrack && t_shared_live_run_ != nullptr)
            t_shared_live_run_->view->copy_payload(midiEvent.source_index, bytes.data(), bytes.size());   //
        else if (midiEvent.data_length > 3 && live_payloads_ != nullptr)
            live_payloads_->copy_payload(midiEvent.source_index, bytes.data(), bytes.size());
        else if (midiEvent.data_length > 3 && store != nullptr) {
            const EventRecord& record = store->records[midiEvent.source_index];
            if (record.payload_offset >= 0)
                store->payloads.copy_to(record.payload_offset, bytes.data(), bytes.size());
        }
        else {
            for (int i = 0; i < midiEvent.data_length && i < 3; ++i) bytes[static_cast<size_t>(i)] = midiEvent.bytes[i];
        }
        output::SystemExclusiveEvent fragment;
        fragment.status = midiEvent.status();
        fragment.data = bytes.empty() ? nullptr : bytes.data();
        fragment.length = bytes.size();
        fragment.event_index = midiEvent.event_index();
        fragment.tick = midiEvent.tick;
        fragment.micros = midiEvent.micros;
        check_output(output.send_long(fragment));
        return;
    }
    // The v2 output contract leaves the v1 DataLength == 0 early return to the caller.
    if (midiEvent.data_length == 0) return;
    uint32_t packed = static_cast<uint32_t>(midiEvent.routed_channel_plus_one != 0 ? midiEvent.status() : midiEvent.bytes[0]) |
        (static_cast<uint32_t>(midiEvent.bytes[1]) << 8) | (static_cast<uint32_t>(midiEvent.bytes[2]) << 16);
    check_output(output.send_short(packed));
}

const EventView& EngineCore::ruled_event(const EventView& midiEvent, EventView& changed)
{
    rewritten_channel_ = -1;
    left_out_ = false;
    note_kept_ = false;
    if (midiEvent.data_length < 2 || midiEvent.data_length > 3) return midiEvent;
    const uint32_t word = static_cast<uint32_t>(midiEvent.status()) | (static_cast<uint32_t>(midiEvent.bytes[1]) << 8) |
        (static_cast<uint32_t>(midiEvent.data_length > 2 ? midiEvent.bytes[2] : 0) << 16);
    const uint32_t sent = rule_word(word);
    if (sent == word || left_out_) return midiEvent;
    changed = midiEvent;
    changed.bytes[1] = static_cast<uint8_t>(sent >> 8);
    if (changed.data_length > 2) changed.bytes[2] = static_cast<uint8_t>(sent >> 16);
    return changed;
}

bool EngineCore::send_scheduled_event(const EventView& songEvent, bool trackChannels)
{
    EventView changed;
    const bool ruled = channel_overrides_.any_rules();
    const EventView& midiEvent = ruled ? ruled_event(songEvent, changed) : songEvent;
    if (ruled && left_out_) return true;   // off the keyboard: not sent; count_rewritten counts it
    // The callers of this form do not use the transport time around the send, so it is not read (each read locks
    // the engine and reads the clock; register entry DD-011).
    bool pacedHold = begin_output_paced_hold(paced_event_ticks(midiEvent));
    try {
        send_to_output_in_worker_run(*output_, midiEvent);   // only worker runs come here
    }
    catch (...) {
        end_output_paced_hold(pacedHold);
        throw;
    }
    end_output_paced_hold(pacedHold);
    if (active_output_rate_gate_.load() != nullptr) record_output_rate_dispatch(midiEvent, ticks_to_micros(now_stamp()), false);
    if (trackChannels) channel_state_.record_successful(midiEvent);
    return true;
}

bool EngineCore::send_scheduled_event(const EventView& songEvent, bool trackChannels, int64_t& providerSendStart,
    int64_t& providerSendEnd)
{
    EventView changed;
    const bool ruled = channel_overrides_.any_rules();
    const EventView& midiEvent = ruled ? ruled_event(songEvent, changed) : songEvent;
    providerSendStart = current_transport_ticks();
    if (ruled && left_out_) { providerSendEnd = providerSendStart; return true; }
    bool pacedHold = begin_output_paced_hold(paced_event_ticks(midiEvent));
    try {
        send_to_output_in_worker_run(*output_, midiEvent);   // only worker runs come here
    }
    catch (...) {
        end_output_paced_hold(pacedHold);
        throw;
    }
    end_output_paced_hold(pacedHold);
    if (SendDueProbe probe = g_send_due_probe.load(std::memory_order_relaxed)) {   // (98 log only)
        int64_t offset = 0;
        if (send_due_offset(offset)) probe(micros_to_ticks(midiEvent.micros) - offset);
    }
    providerSendEnd = current_transport_ticks();
    if (active_output_rate_gate_.load() != nullptr) record_output_rate_dispatch(midiEvent, ticks_to_micros(now_stamp()), false);
    if (trackChannels) channel_state_.record_successful(midiEvent);
    return true;
}

void EngineCore::send_protected_event(platform::MidiOutput& output, const EventView& midiEvent)
{
    bool pacedHold = begin_output_paced_hold();
    try {
        send_to_output(output, midiEvent);
    }
    catch (...) {
        end_output_paced_hold(pacedHold);
        throw;
    }
    end_output_paced_hold(pacedHold);
    if (active_output_rate_gate_.load() != nullptr) {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        output_rate_safety_bypass_messages_++;
    }
}

void EngineCore::send_rate_counted_essential_event(platform::MidiOutput& output, const EventView& midiEvent)
{
    bool pacedHold = begin_output_paced_hold();
    try {
        send_to_output(output, midiEvent);
    }
    catch (...) {
        end_output_paced_hold(pacedHold);
        throw;
    }
    end_output_paced_hold(pacedHold);
    models::OutputRateGate* gate = active_output_rate_gate_.load();
    if (gate != nullptr && gate->record_exceptional_dispatch(ticks_to_micros(now_stamp()))) {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        output_rate_safety_soft_excess_++;
    }
}

void EngineCore::record_output_rate_dispatch(const EventView&, int64_t dispatchTimestamp, bool protectedTraffic)
{
    models::OutputRateGate* gate = active_output_rate_gate_.load();
    if (gate == nullptr || !gate->record_dispatch(dispatchTimestamp, protectedTraffic)) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    output_rate_safety_soft_excess_++;
}

// ---------------------------------------------------------------- pending work at boundaries

void EngineCore::apply_pending_overrides()
{
    if (!channel_overrides_.any_changes() || output_ == nullptr) return;
    if (t_worker_core_ == this && dispatch_suspended_.load() != 0) return;   // they stay waiting during a Pause
    bool trackChannels = channel_monitoring_enabled_.load() != 0;
    bool applied = false;
    for (int channel = 0; channel < 16; ++channel) {
        int32_t mask = channel_overrides_.take_pending_mask(channel);
        if (!channel_routing_.is_enabled(channel)) {
            channel_overrides_.requeue(channel, mask);
            continue;
        }
        // Wait mode: values with a rule that came back refused after a song's reset (send_forced_after_song_reset). The
        // song's value at this place is sent, so a Seek or a restart in between cannot bring back an older one.
        for (int32_t ruled = channel_overrides_.take_refused_rules(channel), a = 0; ruled != 0; ruled >>= 1, ++a) {
            const ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
            int32_t value;
            if ((ruled & 1) == 0 || channel_overrides_.get_value(channel, attribute) != ChannelOverrideState::kAutoValue ||
                !latest_ruled_value(channel, attribute, value)) continue;
            send_rate_counted_essential_event(ChannelOverrideState::create_message(channel, attribute, value, 0));
            if (last_send_refused_on_release()) {   // given back unsent at another Pause: this and the rest are sent when playing goes on
                channel_overrides_.keep_refused_rules(channel, ruled << a);
                channel_overrides_.requeue(channel, mask);
                forced_resend_before_next_item_ = true;
                if (applied) publish_channel_state(true);
                return;
            }
            if (trackChannels) channel_state_.record_override_applied(channel, attribute, value);
            applied = true;
        }
        while (mask != 0) {
            int32_t bit = mask & -mask;
            int attributeIndex = 0;
            int32_t scan = bit;
            while ((scan >>= 1) != 0) attributeIndex++;
            ChannelAttribute attribute = static_cast<ChannelAttribute>(attributeIndex);
            int32_t value = channel_overrides_.get_value(channel, attribute);
            mask &= ~bit;
            if (value == ChannelOverrideState::kAutoValue) continue;
            try {
                // v1: SendRateCountedEssentialEvent(MidiEvent) - implicit view, event index 0.
                EventView forcedMessage = ChannelOverrideState::create_message(channel, attribute, value, 0);
                send_rate_counted_essential_event(forcedMessage);
                if (last_send_refused_on_release()) {   // given back unsent at a Pause: sent when playing goes on
                    channel_overrides_.requeue(channel, mask | bit);
                    if (applied) publish_channel_state(true);
                    return;
                }
                if (trackChannels) {
                    channel_state_.record_override_applied(channel, attribute, value);
                    // Preserve the wire value as historical unless it is still the forced value.
                    if (channel_overrides_.get_value(channel, attribute) != value)
                        channel_state_.mark_attribute_historical_direct(channel, attribute);
                }
                applied = true;
            }
            catch (...) {
                channel_overrides_.requeue(channel, mask | bit);
                throw;
            }
        }
    }
    if (applied) publish_channel_state(true);
}

void EngineCore::send_forced_after_song_reset(const EventView& songEvent, bool publish)
{
    int32_t mask = channel_overrides_.forced_after_song_reset_mask(songEvent);
    if (mask == 0 || output_ == nullptr) return;
    const int channel = songEvent.channel();
    if (!channel_routing_.is_enabled(channel)) {
        channel_overrides_.requeue(channel, mask);   // sent when the channel is switched on again
        return;
    }
    const bool trackChannels = channel_monitoring_enabled_.load() != 0;
    const int32_t all = mask;
    while (mask != 0) {
        const int32_t bit = mask & -mask;
        int attributeIndex = 0;
        for (int32_t scan = bit; (scan >>= 1) != 0;) attributeIndex++;
        mask &= ~bit;
        const ChannelAttribute attribute = static_cast<ChannelAttribute>(attributeIndex);
        const int32_t value = channel_overrides_.value_after_song_reset(channel, attribute);
        if (value == ChannelOverrideState::kAutoValue) continue;
        try {
            // As apply_pending_overrides: an essential message, not a song event.
            send_rate_counted_essential_event(ChannelOverrideState::create_message(channel, attribute, value, 0));
        }
        catch (...) {
            channel_overrides_.requeue(channel, mask | bit);
            throw;
        }
        if (trackChannels) channel_state_.record_override_applied(channel, attribute, value);
    }
    // Wait mode: a message that came back refused because Stop or Pause released the output's wait is sent again with
    // all forced values when playing goes on (Stop, Pause and Seek mark them waiting); so are the values with a rule.
    if (last_send_refused_on_release()) {
        channel_overrides_.keep_refused_rules(channel, all);
        channel_overrides_.mark_channel_forced_pending(channel);
        forced_resend_before_next_item_ = true;   // the ordered loop sends them before its next item
    }
    if (trackChannels && publish) publish_channel_state(true);
}

std::vector<EventView> EngineCore::chase_messages(const PlaybackSong& song, int32_t eventIndexExclusive,
    int64_t micros) const
{
    std::vector<EventView> result;
    if (song.chase_index == nullptr) return result;
    ChannelRouting routing = channel_routing_.routing_snapshot();
    ChannelOverrideValues overrides = channel_overrides_.values_snapshot();
    std::vector<ChaseMessage> messages = song.chase_index->messages(eventIndexExclusive, &routing, &overrides);
    result.reserve(messages.size());
    for (const ChaseMessage& m : messages) {
        // The state the song has built up is sent as its own messages would have been: changed by the rules.
        const uint32_t word = channel_overrides_.rewrite(static_cast<uint32_t>(m.bytes[0]) |
            (static_cast<uint32_t>(m.bytes[1]) << 8) | (static_cast<uint32_t>(m.length > 2 ? m.bytes[2] : 0) << 16));
        // v1 MidiEventView.FromEvent(message, -1) over a generated MidiEvent.
        result.push_back(EventView::create(0, micros, 0, m.kind, m.bytes[0] & 0x0F, m.bytes[0], -1,
            static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word >> 16), m.length));
    }
    return result;
}

void EngineCore::apply_pending_state_chase()
{
    // when this is left, the run reads its clock and takes what is due; not when it was stopped meanwhile.
    struct TakesEvents {
        EngineCore* core;
        ~TakesEvents() { if (core->dispatch_suspended_.load() == 0) core->run_takes_events_.store(true); }
    } takesEvents{ this };
    int32_t eventIndexExclusive = pending_state_chase_event_index_.exchange(-1);
    // the one-shot baseline and the forced chase of a new output or a new song (see request_clean_start).
    const int32_t baselineMask = pending_baseline_mask_.exchange(-1);
    const bool forced = pending_state_chase_forced_.exchange(0) != 0;
    if (baselineMask > 0) {
        clean_start_under_way_mask_.store(baselineMask);
        clean_start_under_way_forced_.store(forced ? 1 : 0);
    }
    const bool chaseDue = eventIndexExclusive >= 0 && (chase_midi_state_on_play_seek_.load() != 0 || forced);
    if (!chaseDue && baselineMask < 0) return;
    if (!chaseDue) eventIndexExclusive = 0;
    std::shared_ptr<const PlaybackSong> song;
    platform::MidiOutput* output;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        song = song_;
        output = output_;
    }
    if (!song || output == nullptr) return;
    std::vector<EventView> messages = chaseDue ? chase_messages(*song, eventIndexExclusive, 0) : std::vector<EventView>();
    if (baselineMask >= 0) {
        std::vector<EventView> baseline = baseline_messages(*song, static_cast<uint16_t>(baselineMask), eventIndexExclusive,
            messages);
        baseline.insert(baseline.end(), messages.begin(), messages.end());
        messages.swap(baseline);
    }
    bool trackChannels = channel_monitoring_enabled_.load() != 0;
    // a Pause that keeps the queue, before or during one of these messages: all of them are asked for again and
    // go out when playing goes on. Those left used to be sent during the Pause, and one a full output gave back was lost.
    auto askAgain = [&] {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (state_ != PlaybackState::Paused) return;   // stopped: the next start asks for its own
        clean_start_sent();
        if (chaseDue && pending_state_chase_event_index_.load() < 0) pending_state_chase_event_index_.store(eventIndexExclusive);
        if (baselineMask >= 0) {
            const int32_t newer = pending_baseline_mask_.load();
            pending_baseline_mask_.store((newer < 0 ? 0 : newer) | baselineMask);
        }
        if (forced) pending_state_chase_forced_.store(1);
    };
    for (const EventView& message : messages) {
        if (!is_active()) return;
        if (dispatch_suspended_.load() != 0) { askAgain(); return; }
        send_rate_counted_essential_event(*output, message);
        if (last_send_refused_on_release()) { askAgain(); return; }
        if (trackChannels) channel_state_.record_successful(message);
    }
    if (is_active()) clean_start_sent();   // a Stop during the last send may have refused it
    if (!messages.empty()) publish_channel_state(true);
}

void EngineCore::clean_start_sent()
{
    clean_start_under_way_mask_.store(-1);
    clean_start_under_way_forced_.store(0);
}

void EngineCore::restore_unsent_clean_start()
{
    const int32_t mask = clean_start_under_way_mask_.exchange(-1);
    const bool forced = clean_start_under_way_forced_.exchange(0) != 0;
    if (mask <= 0) return;
    const int32_t pending = pending_baseline_mask_.load();
    pending_baseline_mask_.store((pending < 0 ? 0 : pending) | mask);
    if (forced) pending_state_chase_forced_.store(1);
}

// (DD-280). The neutral baseline for the channels in `channelMask`, sent before the chase of a new
// output or a new song: all notes off and reset all controllers, then bank 0 / program 0 / volume 100 / pan 64 for each
// of those that the chase at `eventIndexExclusive` does not supply, that no override forces, and that the song does not
// set itself before the first note of that channel at or after the start (the song's own message then arrives first
// anyway; looking ahead is bounded, and when it runs out the baseline is sent). Disabled channels get nothing.
std::vector<EventView> EngineCore::baseline_messages(const PlaybackSong& song, uint16_t channelMask,
    int32_t eventIndexExclusive, const std::vector<EventView>& chase) const
{
    std::vector<EventView> result;
    if (channelMask == 0) return result;
    ChannelRouting routing = channel_routing_.routing_snapshot();
    ChannelOverrideValues overrides = channel_overrides_.values_snapshot();
    struct Item { ChannelAttribute attribute; int controller; int value; };   // controller -1 = program change
    static const Item items[] = {
        { ChannelAttribute::BankMsb, 0, 0 }, { ChannelAttribute::BankLsb, 32, 0 }, { ChannelAttribute::Program, -1, 0 },
        { ChannelAttribute::Volume, 7, 100 }, { ChannelAttribute::Pan, 10, 64 } };
    const int itemCount = 5;
    unsigned supplied[16] = {};
    for (const EventView& m : chase) {
        const int ch = m.channel();
        const unsigned status = m.status() & 0xF0u;
        if (ch < 0 || ch > 15) continue;
        for (int i = 0; i < itemCount; ++i) {
            if (items[i].controller < 0 ? status == 0xC0u
                                        : (status == 0xB0u && m.data_length > 1 && m.data_byte(1) == items[i].controller))
                supplied[ch] |= 1u << i;
        }
    }
    unsigned wanted[16] = {};
    int32_t firstSet[16][5];
    int32_t scanEnd = -1;
    for (int ch = 0; ch < 16; ++ch) {
        if ((channelMask & (1u << ch)) == 0 || !routing.is_enabled(ch)) continue;
        for (int i = 0; i < itemCount; ++i) {
            firstSet[ch][i] = -1;
            if ((supplied[ch] & (1u << i)) != 0 || overrides.get(ch, items[i].attribute) != ChannelOverrideValues::kAuto) continue;
            wanted[ch] |= 1u << i;
            if (song.chase_index == nullptr) continue;
            const IndexSeries& series = song.chase_index->state(ch, items[i].controller < 0 ? ChaseIndex::kProgramSlot
                                                                                           : items[i].controller);
            int32_t lo = 0, hi = series.count();
            while (lo < hi) {   // the first entry at or after the start
                const int32_t mid = lo + (hi - lo) / 2;
                if (series[mid].event_index < eventIndexExclusive) lo = mid + 1; else hi = mid;
            }
            if (lo < series.count()) {
                firstSet[ch][i] = series[lo].event_index;
                if (firstSet[ch][i] > scanEnd) scanEnd = firstSet[ch][i];
            }
        }
    }
    // Where each channel's first note is (only as far as a song-set value could matter, and at most this far).
    const int32_t kLookAhead = 200000;
    int32_t firstNote[16];
    for (int ch = 0; ch < 16; ++ch) firstNote[ch] = INT32_MAX;
    int32_t scanned = eventIndexExclusive - 1;
    if (scanEnd >= 0) {
        const int32_t count = song.events.count();
        int32_t last = scanEnd < count ? scanEnd : count - 1;
        if (last > eventIndexExclusive + kLookAhead) last = eventIndexExclusive + kLookAhead;
        for (int32_t i = eventIndexExclusive; i <= last; ++i) {
            const EventView v = song.events.at(i);
            if (v.valid && (v.status() & 0xF0u) == 0x90u && v.data_length > 2 && v.data_byte(2) > 0) {
                const int ch = v.channel();
                if (ch >= 0 && ch < 16 && firstNote[ch] == INT32_MAX) firstNote[ch] = i;
            }
        }
        scanned = last;
    }
    for (int ch = 0; ch < 16; ++ch) {
        if ((channelMask & (1u << ch)) == 0 || !routing.is_enabled(ch)) continue;
        result.push_back(ChannelOverrideState::create_controller_message(ch, 123, 0, -1));
        result.push_back(ChannelOverrideState::create_controller_message(ch, 121, 0, -1));
        if ((device_tuned_mask_.load() & (1u << ch)) != 0) {
            // "reset all controllers" leaves the bend range and the tuning as they are (MIDI's own rule, RP-015), so a song that
            // changed them put the next one out of tune: bend range 2, fine and coarse tuning 0, then no parameter selected
            static const int tuned[][2] = { { 101, 0 }, { 100, 0 }, { 6, 2 }, { 38, 0 }, { 100, 1 }, { 6, 64 }, { 38, 0 }, { 100, 2 }, { 6, 64 }, { 101, 127 }, { 100, 127 } };
            for (const auto& t : tuned) result.push_back(ChannelOverrideState::create_controller_message(ch, t[0], t[1], -1));
            // a song that sets these and then sends "reset all controllers" still has them, but the chase leaves out what
            // came before such a reset. They are sent as in the song: the values, then the reset (some synths clear them at it).
            IndexEntry reset;
            if (song.chase_index != nullptr && song.chase_index->resets(ch).latest_before(eventIndexExclusive, reset)) {
                bool any = false;
                for (const ChaseIndex::ParameterSeries& parameter : song.chase_index->parameters(ch)) {
                    IndexEntry set;
                    if (parameter.key < 0 || parameter.key > 2 || !parameter.values.latest_before(eventIndexExclusive, set) ||
                        set.event_index > reset.event_index) continue;
                    const int again[][2] = { { 101, 0 }, { 100, parameter.key }, { 6, (set.value >> 7) & 0x7F }, { 38, set.value & 0x7F } };
                    for (const auto& t : again) result.push_back(ChannelOverrideState::create_controller_message(ch, t[0], t[1], -1));
                    any = true;
                }
                if (any) for (int controller : { 101, 100, 121 })
                    result.push_back(ChannelOverrideState::create_controller_message(ch, controller, controller == 121 ? 0 : 127, -1));
            }
        }
        for (int i = 0; i < itemCount; ++i) {
            if ((wanted[ch] & (1u << i)) == 0) continue;
            // The song sets this itself before the channel's first note: its message comes first, nothing to cover.
            const int32_t set = firstSet[ch][i];
            if (set >= 0 && set <= scanned && set < firstNote[ch]) continue;
            result.push_back(items[i].controller < 0
                ? ChannelOverrideState::create_message(ch, ChannelAttribute::Program, items[i].value, -1)
                : ChannelOverrideState::create_controller_message(ch, items[i].controller, items[i].value, -1));
        }
    }
    return result;
}

void EngineCore::request_clean_start(bool newOutput, bool newSong)
{
    if (newOutput) next_start_new_output_.store(1);
    if (newSong) next_start_new_song_.store(1);
}

void EngineCore::rechase_output()
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        const bool running = (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused) && song_ &&
            thread_ && thread_->is_alive();
        if (!running) {
            // Stopped or nothing attached: the next start treats the output as new (the song is read then).
            next_start_new_output_.store(1);
            return;
        }
        const int64_t songPosition = clamp_position(*song_, to_song_us(ticks_to_micros(current_transport_ticks_locked())));
        const int32_t exclusive = find_first_event_after(*song_, songPosition);
        pending_baseline_mask_.store(static_cast<int32_t>(song_state_channel_mask(*song_) | device_dirty_mask_));
        device_dirty_mask_ = static_cast<uint16_t>(device_dirty_mask_ | song_state_channel_mask(*song_));
        pending_state_chase_forced_.store(1);
        pending_state_chase_event_index_.store(exclusive > 0 ? exclusive : -1);
    }
    // the baseline's "reset all controllers" undoes forced values on the device, and the baseline
    // and the chase leave forced items out; the forced values are sent again right after them, as at every boundary.
    channel_overrides_.mark_all_forced_pending();
    signal_wake();
}

// ---------------------------------------------------------------- source filters

bool EngineCore::has_active_source_filters() const
{
    return channel_routing_.any_disabled() || channel_overrides_.any_overrides();
}

bool EngineCore::mark_source_filtered(int32_t eventIndex, FilteredSourceEvents& filtered)
{
    if (filtered.contains(eventIndex)) return true;
    return mark_new_source_filtered(eventIndex, filtered);
}

// An exact shortcut of the two source filters (DD-093): a stored event whose channel is neither disabled nor has an
// override (or that has no channel) passes both, which its 24-byte record shows without building an event view. False
// means "decide it the full way".
bool EngineCore::passes_source_filters_quickly(int32_t eventIndex) const
{
    if (!events_.is_compact()) return false;
    int channel = events_.store->records.message_at(eventIndex).channel();
    if (channel < 0 || channel >= 16) return true;
    return (channel_routing_.disabled_mask() & (1 << channel)) == 0 && channel_overrides_.status_mask(channel) == 0;
}

bool EngineCore::mark_new_source_filtered(int32_t eventIndex, FilteredSourceEvents& filtered)
{
    if (passes_source_filters_quickly(eventIndex)) return false;
    EventView midiEvent = event_at(eventIndex);
    // (project decision of 12-01): played keys that joined the song's engine (unticked "Live notes skip the
    // song's queue") follow the Channels window like the song's own events. Track routing rewrites only the song's
    // own event list (played keys have no track), so it never applies to them.
    if (channel_routing_.should_filter(midiEvent)) {
        filtered.add(eventIndex);
        channel_routing_.record_filtered(midiEvent.channel());
        uses_pre_admission_filter_accounting_.store(1);
        return true;
    }
    ChannelAttribute attribute;
    int32_t forcedValue;
    if (channel_overrides_.should_suppress(midiEvent, attribute, forcedValue)) {
        filtered.add(eventIndex);
        channel_overrides_.record_suppressed(midiEvent.channel());
        uses_pre_admission_filter_accounting_.store(1);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- service clock

int64_t EngineCore::next_playback_service_microseconds(models::ServiceDurationClock& clock,
    const EventView& midiEvent)
{
    // Source filtering and finite-queue bookkeeping must not reactivate the
    // remembered service model while Rate is None.
    return simulate_slowdown_.load() == 0 ? 0 : clock.next_microseconds(midiEvent);
}

void EngineCore::update_service_clock(models::ServiceDurationClock& clock,
    std::shared_ptr<const ServiceDurationSettings>& current, uint32_t& seenGeneration)
{
    // publish_settings stores the object and then raises the counter, and `current` was loaded after
    // `seenGeneration` was read, so an unmoved counter means no object newer than `current` has been counted yet:
    // loading it would at most find one whose counter rise is still to come, which the next round finds as before.
    const uint32_t generation = settings_generation();
    if (generation == seenGeneration) return;
    seenGeneration = generation;
    std::shared_ptr<const ServiceDurationSettings> latest = settings();
    if (latest == current) return;
    current = latest;
    // A new model starts with a fresh fractional phase at the next service start.
    clock = latest->create_clock();
}

// ---------------------------------------------------------------- waits

namespace { thread_local platform::Waiter* t_worker_waiter = nullptr; }   //
void EngineCore::set_worker_waiter(platform::Waiter* waiter) { t_worker_waiter = waiter; }

bool EngineCore::wait_while_paused() { return wait_while_paused(t_shared_live_run_); }

bool EngineCore::wait_while_paused(SharedLiveRun* sharedRun, int64_t* pausedSince)
{
    const int32_t routingBefore = channel_routing_.filter_generation(), overridesBefore = channel_overrides_.filter_generation();
    filter_rest_of_batch_ = false;
    while (true) {
        PlaybackState state;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            state = state_;
        }
        if (state == PlaybackState::Playing) {
            // the preserving loops absorb after their Pause shift instead
            if (sharedRun != nullptr && !sharedRun->ordered) absorb_shared_live(*sharedRun);
            // dispatch_ordered_work_item
            if (channel_routing_.filter_generation() != routingBefore || channel_overrides_.filter_generation() != overridesBefore)
                filter_admitted_ = true;
            return true;
        }
        if (state != PlaybackState::Paused) return false;
        if (pausedSince != nullptr && *pausedSince == 0) *pausedSince = now_stamp();
        acknowledge_preserved_pause();
        int32_t wakeGeneration = wake_generation();
        apply_pending_channel_controls();
        wake_->reset();
        if (wakeGeneration != wake_generation()) continue;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            state = state_;
        }
        if (state == PlaybackState::Paused) {
            // (project decision): nothing is timed while paused, so the 1 ms timer request is given back; the first
            // wait after Play takes it again.
            if (t_worker_waiter != nullptr) t_worker_waiter->idle();
            wake_->wait(-1);
        }
    }
}

void EngineCore::acknowledge_preserved_pause()
{
    bool signal = false;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (state_ == PlaybackState::Paused && preserve_playback_queue_on_pause_seek() &&
            pause_acknowledged_generation_ != pause_request_generation_) {
            pause_acknowledged_generation_ = pause_request_generation_;
            signal = true;
        }
    }
    if (signal) pause_acknowledged_->set();
}

void EngineCore::signal_wake()
{
    wake_generation_.fetch_add(1u);
    wake_->set();
}

bool EngineCore::wait_microseconds(platform::Waiter& waiter, int64_t microseconds)
{
    // Waiting gives every other thread the processor, so the "behind" stretch starts again after this wait.
    if (behind_yield_on_.load(std::memory_order_relaxed) != 0) behind_last_stamp_.store(clock_.now_ticks(), std::memory_order_relaxed);
    platform::PlatformError error;
    platform::WaitResult result = waiter.wait(microseconds, error);
    if (result == platform::WaitResult::Failed) raise(error.type.c_str(), error.message);
    return result == platform::WaitResult::Elapsed;
}

namespace {
// (test only): times one timer wait and its last-moment loop into g_wait_stats when --spare-count turned it on; when off,
// the constructor does one relaxed load and nothing else (no clock reads, no writes).
struct WaitTimer {
    const platform::Clock& clock;
    const bool on;
    int64_t spinStart = 0;
    bool spinning = false;
    explicit WaitTimer(const platform::Clock& c) : clock(c), on(g_wait_stats.on.load(std::memory_order_relaxed)) {}
    int64_t begin() const { return on ? clock.now_ticks() : 0; }
    void end(int64_t start, int64_t askedMicros, bool elapsed)
    {
        if (!on) return;
        const int64_t took = clock.now_ticks() - start;
        wait_stats_add(g_wait_stats.waits, 1);
        if (elapsed) {
            wait_stats_add(g_wait_stats.timer_waits, 1);
            const int64_t freq = clock.frequency();
            const int64_t err = took - askedMicros * freq / 1000000;   // ticks; negative = the timer woke early
            wait_stats_add(g_wait_stats.wake_err, err);
            if (err < 0) wait_stats_max(g_wait_stats.early_max, -err); else wait_stats_max(g_wait_stats.late_max, err);
        }
        if (elapsed) { spinStart = clock.now_ticks(); spinning = true; }
    }
    ~WaitTimer()
    {
        if (!on || !spinning) return;
        const int64_t d = clock.now_ticks() - spinStart;
        wait_stats_add(g_wait_stats.spins, 1);
        wait_stats_add(g_wait_stats.spin_total, d);
        wait_stats_max(g_wait_stats.spin_max, d);
    }
};
} // namespace

void EngineCore::wait_until(platform::Waiter& waiter, int64_t targetTicks, int32_t iterationWakeGeneration)
{
    while (is_active()) {
        wake_->reset();
        if (iterationWakeGeneration != wake_generation()) return;
        if (!is_playing()) return;
        int64_t remainingTicks = ticks_until_transport(targetTicks);   // see there)
        if (remainingTicks <= 0) return;
        int64_t remainingUs = max64(1, ticks_to_micros(remainingTicks));
        WaitTimer stat(clock_);   // test
        const int64_t statStart = stat.begin();
        const bool statElapsed = wait_microseconds(waiter, remainingUs);
        stat.end(statStart, remainingUs, statElapsed);
        if (!statElapsed) return;

        // The waitable timer deliberately wakes about 200 us early.
        waiter.begin_spin(); // v1: SpinWait spin = new SpinWait();
        while (targetTicks > current_transport_ticks() && is_playing()) {
            if (wake_->poll()) return;
            waiter.spin_once();
        }
        return;
    }
}

void EngineCore::wait_until_stopwatch(platform::Waiter& waiter, int64_t targetStamp, int32_t wakeGeneration)
{
    while (is_active()) {
        wake_->reset();
        if (wakeGeneration != this->wake_generation() || !is_playing()) return;
        int64_t remaining = models::wrap_sub(targetStamp, now_stamp());
        if (remaining <= 0) return;
        int64_t remainingUs = max64(1, ticks_to_micros(remaining));
        WaitTimer stat(clock_);   // test
        const int64_t statStart = stat.begin();
        const bool statElapsed = wait_microseconds(waiter, remainingUs);
        stat.end(statStart, remainingUs, statElapsed);
        if (!statElapsed) return;
        waiter.begin_spin(); // v1: SpinWait spin = new SpinWait();
        while (targetStamp > now_stamp() && is_playing()) {
            if (wake_->poll()) return;
            waiter.spin_once();
        }
        return;
    }
}

bool EngineCore::is_active()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return state_ == PlaybackState::Playing || state_ == PlaybackState::Paused;
}

bool EngineCore::is_playing()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return state_ == PlaybackState::Playing;
}

bool EngineCore::should_retire_worker_at_dispatch_boundary()
{
    if (dispatch_suspended_.load() == 0 && is_playing()) return false;
    return !wait_out_preserved_pause();   // the rest of the batch used to go out during the Pause
}

// inside a batch of the ordinary loops, during a Pause that keeps this worker: waits until playing goes on. False:
// this is no such Pause, or the run is over. MIDI In's keys are taken at the loop's next pass, not here (the view would move).
bool EngineCore::wait_out_preserved_pause()
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (state_ == PlaybackState::Playing) return true;
        if (state_ != PlaybackState::Paused || !preserve_playback_queue_on_pause_seek()) return false;
    }
    if (!wait_while_paused(nullptr)) return false;
    filter_rest_of_batch_ = true;
    return true;
}

// ---------------------------------------------------------------- transport time

int64_t EngineCore::current_transport_ticks()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return current_transport_ticks_locked();
}

int64_t EngineCore::current_transport_ticks_and_stamp(int64_t& stamp)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    stamp = kNoClockStamp;
    // Every other case is current_transport_ticks_locked's own (a hold, a pause, a predecessor wait).
    if (state_ != PlaybackState::Playing || awaiting_predecessor_ || output_paced_hold_depth_ > 0)
        return current_transport_ticks_locked();
    // The same single reading and value as current_transport_ticks_locked's running case.
    const int64_t now = now_stamp();
    const int64_t ticks = running_transport_ticks_locked(now);
    // The stamp only when the song clock is exactly base + time since the run start at it (not a group slip's floor).
    if (ticks == models::wrap_sub(models::wrap_add(transport_base_ticks_, now), run_start_stamp_)) stamp = now;
    return ticks;
}

bool EngineCore::send_due_offset(int64_t& offset)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (state_ != PlaybackState::Playing || output_paced_hold_depth_ > 0) return false;
    offset = models::wrap_sub(transport_base_ticks_, run_start_stamp_);
    return true;
}

int64_t EngineCore::current_transport_ticks_locked()
{
    if (state_ == PlaybackState::Playing && !awaiting_predecessor_) {
        if (output_paced_hold_depth_ > 0) {
            if (!output_paced_hold_elastic_) return output_paced_hold_transport_ticks_;
            // within the allowance the song clock runs on during the send.
            return min64(output_paced_hold_cap_ticks_, running_transport_ticks_locked(now_stamp()));
        }
        return running_transport_ticks_locked(now_stamp());   // never below a group slip's floor)
    }
    return transport_base_ticks_;
}

void EngineCore::freeze_transport_locked()
{
    transport_base_ticks_ = current_transport_ticks_locked();
    run_start_stamp_ = now_stamp();
    output_paced_hold_depth_ = 0;
    output_paced_hold_start_stamp_ = 0;
    output_paced_hold_transport_ticks_ = 0;
    output_paced_hold_elastic_ = false;
    output_paced_hold_cap_ticks_ = 0;
}

// Tests only: how many holds (not nested) and group slips were applied in this process.
static std::atomic<int64_t> g_testOutputPacedHolds{ 0 };
static std::atomic<int64_t> g_testOutputPacedGroupSlips{ 0 };

bool EngineCore::begin_output_paced_hold(int64_t eventTicks)
{
    if (output_paced_timeline_.load() == 0) return false;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (state_ != PlaybackState::Playing) return false;
    if (output_paced_hold_depth_ == 0) {
        g_testOutputPacedHolds.fetch_add(1, std::memory_order_relaxed);
        int64_t now = now_stamp();
        output_paced_hold_transport_ticks_ = running_transport_ticks_locked(now);
        output_paced_hold_start_stamp_ = now;
        // with an allowance (and the message's intended time known) the clock may run on until the
        // message is the allowance late; it stops only beyond that. None keeps the literal hold.
        int64_t allowance = eventTicks == kNoPacedEventTicks ? 0 : output_paced_allowance_ticks();
        output_paced_hold_elastic_ = allowance > 0;
        output_paced_hold_cap_ticks_ = output_paced_hold_elastic_
            ? max64(output_paced_hold_transport_ticks_, saturating_add_ticks(eventTicks, allowance))
            : 0;
    }
    output_paced_hold_depth_++;
    return true;
}

void EngineCore::end_output_paced_hold(bool entered)
{
    if (!entered) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (output_paced_hold_depth_ <= 0) return;
    output_paced_hold_depth_--;
    if (output_paced_hold_depth_ != 0) return;
    if (state_ == PlaybackState::Playing) {
        const bool floorValid = output_paced_floor_valid_locked();   // a group slip's floor outlives this shift
        int64_t shift;
        if (!output_paced_hold_elastic_)
            shift = max64(0, models::wrap_sub(now_stamp(), output_paced_hold_start_stamp_));
        else {
            // Only the part of the send beyond the allowance makes the song slip (the clock is never sped up later).
            int64_t live = models::wrap_sub(models::wrap_add(transport_base_ticks_, now_stamp()), run_start_stamp_);
            shift = max64(0, models::wrap_sub(live, output_paced_hold_cap_ticks_));
        }
        run_start_stamp_ = saturating_add_ticks(run_start_stamp_, shift);
        if (floorValid) output_paced_floor_run_start_ = run_start_stamp_;
        if (shift > 0) output_paced_slip_total_.fetch_add(shift, std::memory_order_relaxed);
    }
    output_paced_hold_start_stamp_ = 0;
    output_paced_hold_transport_ticks_ = 0;
    output_paced_hold_elastic_ = false;
    output_paced_hold_cap_ticks_ = 0;
}

int64_t EngineCore::output_paced_slip_ticks(int64_t heldTicks, int64_t dueStamp)
{
    int64_t allowance = output_paced_allowance_ticks();
    if (allowance <= 0 || dueStamp == kNoPacedEventTicks) return heldTicks;
    int64_t late = models::wrap_sub(now_stamp(), dueStamp);
    return min64(max64(0, heldTicks), max64(0, models::wrap_sub(late, allowance)));
}

// see the header. The clock is not stepped back for its readers: it reads what it read just before the
// slip until the shifted clock has caught up (it stands still for the slip's length, after the group instead of
// during each send), so the position never goes backwards and the worker's next "what is due" reading is not earlier
// than its last one.
void EngineCore::apply_output_paced_group_slip(int64_t ticks, int64_t lastEventTicks)
{
    if (ticks <= 0 || output_paced_timeline_.load() == 0) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (state_ != PlaybackState::Playing || output_paced_hold_depth_ != 0) return;
    const int64_t now = now_stamp();
    const int64_t allowance = lastEventTicks == kNoPacedEventTicks ? 0 : output_paced_allowance_ticks();
    if (allowance > 0) {
        // Only the part by which the group's last message is later than the allowance (as a hold with an allowance
        // does for one message); the shifted clock is the measure, not the floor a former slip left.
        const int64_t raw = models::wrap_sub(models::wrap_add(transport_base_ticks_, now), run_start_stamp_);
        ticks = min64(ticks, models::wrap_sub(raw, saturating_add_ticks(lastEventTicks, allowance)));
        if (ticks <= 0) return;
    }
    const int64_t before = running_transport_ticks_locked(now);
    run_start_stamp_ = saturating_add_ticks(run_start_stamp_, ticks);
    output_paced_floor_ticks_ = before;
    output_paced_floor_base_ = transport_base_ticks_;
    output_paced_floor_run_start_ = run_start_stamp_;
    output_paced_floor_set_ = true;
    output_paced_slip_total_.fetch_add(ticks, std::memory_order_relaxed);
    g_testOutputPacedGroupSlips.fetch_add(1, std::memory_order_relaxed);
}

int64_t EngineCore::test_output_paced_group_slips() { return g_testOutputPacedGroupSlips.load(std::memory_order_relaxed); }
int64_t EngineCore::test_output_paced_holds() { return g_testOutputPacedHolds.load(std::memory_order_relaxed); }

int64_t EngineCore::ticks_until_transport(int64_t targetTicks)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    const int64_t remaining = models::wrap_sub(targetTicks, current_transport_ticks_locked());
    if (remaining <= 0 || state_ != PlaybackState::Playing || output_paced_hold_depth_ != 0 ||
        !output_paced_floor_valid_locked()) return remaining;
    // Not reached yet, so the target is above the floor: the clock reads it when the shifted clock gets there.
    return models::wrap_sub(targetTicks, models::wrap_sub(models::wrap_add(transport_base_ticks_, now_stamp()), run_start_stamp_));
}

void EngineCore::start_output_paced_service_hold(int64_t serviceTicks, bool& entered, int64_t& completionStamp,
    int64_t eventTicks)
{
    entered = begin_output_paced_hold(eventTicks);
    completionStamp = entered ? saturating_add_ticks(now_stamp(), max64(0, serviceTicks)) : kInt64Max;
}

// a Pause that kept this worker ("Preserve playback queue" switched on during the song) is over and a message is in
// its simulated time. That time goes by the clock: without this it ran out during the Pause and the message went out at once at
// Play; the Pause had also ended the song clock's hold. A Pause just before the hold began left no completion time at all.
void EngineCore::resume_output_paced_service_hold(int64_t pauseStarted, int64_t completionTicks, bool& entered,
    int64_t& completionStamp, int64_t eventTicks)
{
    if (!output_paced_timeline()) return;
    if (completionStamp == kInt64Max) {
        start_output_paced_service_hold(max64(0, models::wrap_sub(completionTicks, current_transport_ticks())), entered,
            completionStamp, eventTicks);
        return;
    }
    completionStamp = saturating_add_ticks(completionStamp, max64(0, models::wrap_sub(now_stamp(), pauseStarted)));
    entered = begin_output_paced_hold(eventTicks);
}

// in the Drop modes a restart goes by the clock, so one that came before the new run had sent anything (it waits for
// the last run's reset, or a busy PC has not let it begin) lost the events at the run's own place. The place is kept until the
// run takes its first events (after its state chase, apply_pending_state_chase). Wait mode has its own exact place (resume_event_index_), and a preserving run
// hands over a waiting Seek itself.
void EngineCore::start_place_begins_locked()
{
    if (unplayed_seek_microseconds_ < 0) return;
    if (mode_ == ProcessingMode::Queue || worker_ordered_) { unplayed_seek_microseconds_ = -1; return; }
    unplayed_run_started_ = true;
    run_takes_events_.store(false);
}

// The run has been stopped. The place stands when it never came to taking events.
void EngineCore::start_place_settled_locked()
{
    if (!unplayed_run_started_) return;
    unplayed_run_started_ = false;
    unplayed_run_sent_nothing_ = unplayed_seek_microseconds_ >= 0 && !run_takes_events_.load();
    if (!unplayed_run_sent_nothing_) unplayed_seek_microseconds_ = -1;
}

void EngineCore::reset_statistics_locked()
{
    ++statistics_epoch_;   //
    queue_length_ = 0;
    outstanding_events_ = 0;
    maximum_queue_length_ = 0;
    queue_age_microseconds_ = 0;
    maximum_queue_age_microseconds_ = 0;
    processed_events_ = 0;
    dropped_events_ = 0;
    gate_filtered_events_ = 0;
    musical_limit_rejected_attacks_ = 0;
    musical_limit_suppressed_releases_ = 0;
    output_rate_rejected_attacks_ = 0;
    output_rate_suppressed_releases_ = 0;
    output_rate_rejected_other_messages_ = 0;
    output_rate_safety_soft_excess_ = 0;
    output_rate_safety_bypass_messages_ = 0;
    virtual_queue_length_ = 0;
    virtual_outstanding_events_ = 0;
    virtual_maximum_queue_length_ = 0;
    last_dispatched_microseconds_ = 0;
    effective_speed_frontier_microseconds_ = 0;
    current_lag_microseconds_ = 0;
    maximum_lag_microseconds_ = 0;
    snapshot_eligible_.reset();
    published_oldest_pending_event_ = -1;
}

int64_t EngineCore::clamp_position(const PlaybackSong& song, int64_t microseconds)
{
    if (microseconds < 0) return 0;
    if (microseconds > song.duration_us) return song.duration_us;
    return microseconds;
}

int32_t EngineCore::find_first_event_after_transport(int32_t startIndex, int64_t transportTicks) const
{
    int32_t low = startIndex < 0 ? 0 : startIndex;
    int32_t high = event_count();
    int64_t latestDue;
    if (time_.latest_microseconds_due(transportTicks, latestDue)) {
        // Compare the stored times with one threshold (no conversion per probe), and look near the start first: the
        // answer is usually a few events ahead of where the last search ended (register entry DD-066).
        int32_t probe = low;
        int32_t step = 1;
        while (probe < high) {
            if (event_micros(probe) > latestDue) { high = probe; break; }
            low = probe + 1;
            if (high - probe <= step) break;
            probe += step;
            step <<= 1;
        }
        while (low < high) {
            int32_t middle = low + ((high - low) / 2);
            if (event_micros(middle) <= latestDue) low = middle + 1;
            else high = middle;
        }
        return low;
    }
    while (low < high) {
        int32_t middle = low + ((high - low) / 2);
        if (event_ticks(middle) <= transportTicks) low = middle + 1;
        else high = middle;
    }
    return low;
}
// ---------------------------------------------------------------- MIDI In shares this engine

thread_local EngineCore::SharedLiveRun* EngineCore::t_shared_live_run_ = nullptr;
thread_local const EngineCore* EngineCore::t_worker_core_ = nullptr;   //
EngineCore::SharedLiveRun* EngineCore::shared_live_run() { return t_shared_live_run_; }   //
void EngineCore::set_shared_live_run(SharedLiveRun* run) { t_shared_live_run_ = run; }

void EngineCore::attach_shared_live(std::shared_ptr<SharedLiveFeed> feed)
{
    {
        // (review F2): a change takes effect at the next run, in both directions, as the help says. An
        // open run keeps its feed (shared_run_feed_) until it ends, so a key's release never overtakes its note.
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (feed == shared_live_feed_) return;
        shared_live_feed_ = feed;
    }
    if (feed) {
        std::weak_ptr<EngineCore> weak = shared_from_this();
        feed->set_wake([weak] {
            if (std::shared_ptr<EngineCore> core = weak.lock()) core->signal_wake();
        });
    }
}

bool EngineCore::worker_uses_ordered_loops(ProcessingMode mode) const
{
    return preserve_playback_queue_on_pause_seek() &&
        (mode == ProcessingMode::Queue || mode == ProcessingMode::Drop || mode == ProcessingMode::PerNoteIntervalGate ||
         mode == ProcessingMode::DelayedNoteOff || mode == ProcessingMode::NoteAttackLimit ||
         mode == ProcessingMode::OutputRateLimit);
}

// Under sync_, no worker of this engine running (start_worker_locked): every run starts with the song alone. The
// merged view is used while MIDI In shares this engine, in the classic and the preserving loops.
void EngineCore::prepare_shared_view_locked()
{
    const bool want = shared_live_feed_ && song_ && song_->live_payloads == nullptr;
    if (want) {
        // (review F7): a new view per run, never a reused one, so a reader still holding an earlier
        // run's live count (an abandoned worker) never sees slots this run rewrites.
        models::EventSource songEvents = song_->events;
        songEvents.map = &time_map_;
        shared_view_ = std::make_shared<MergedLiveView>(songEvents);
        events_ = models::EventSource(static_cast<const models::EventViewStore*>(shared_view_.get()));
    }
    else if (shared_view_) {
        if (song_ && events_.views == shared_view_.get()) {
            events_ = song_->events;
            events_.map = &time_map_;
        }
        shared_view_.reset();   // a worker still holding it keeps its own reference
    }
}

int32_t EngineCore::song_index_of(int32_t position) const
{
    if (!shared_view_ || events_.views != shared_view_.get()) return position;
    return shared_view_->song_index_at_or_after(position);
}

// The worker, each time a pass finds the engine Playing (the top of all classic loops): the first time the run's feed
// opens; then every waiting live message is inserted at the transport's current time, so it is due at once and lands
// after everything this worker has already taken in (all of it was due at an earlier time).
void EngineCore::absorb_shared_live(SharedLiveRun& run)
{
    if (run.ended) return;
    if (!run.opened) {
        run.feed->open_for(run.owner);
        run.opened = true;
        return;
    }
    // a view that could not hold a whole feed more ends the intake (nothing is ever dropped here).
    if (run.view->live_count() > MergedLiveView::kCapacity - static_cast<int32_t>(SharedLiveFeed::kCapacity)) {
        run.ended = true;
        run.feed->close_run(run.owner);
        return;
    }
    run.feed->take_for(run.owner, run.buffer);
    if (run.buffer.empty()) return;
    const int64_t ticks = current_transport_ticks();
    int64_t micros;
    if (!time_.latest_microseconds_due(ticks, micros)) micros = ticks <= 0 ? 0 : ticks_to_micros(ticks);
    insert_shared_live(run, micros);
}

void EngineCore::insert_shared_live(SharedLiveRun& run, int64_t timelineMicros)
{
    for (const SharedLiveFeed::Item& item : run.buffer)
        run.view->insert(timelineMicros, item);   // never full: the capacity test ends the intake first
    run.buffer.clear();
}

// "we'd be inserting midi-in events into the playback queue"): the preserving loops, each
// pass after the Pause shift. A key is placed at the newest generation's current source time, so it is due at once
// and is admitted right after every song event already due: behind the kept queue (and behind a pending Seek or the
// Pause it led to), ahead of song events not yet due. A tail that admits no more source (a gate's end) leaves the
// keys waiting in order: a later Seek's generation takes them, else MIDI In's own engine when the run ends.
void EngineCore::absorb_shared_live_ordered(const PlaybackGeneration* tail)
{
    SharedLiveRun* run = t_shared_live_run_;
    if (run == nullptr || !run->ordered || run->ended) return;
    if (!run->opened) {
        run->feed->open_for(run->owner);
        run->opened = true;
        return;
    }
    if (tail == nullptr || tail->is_admission_closed()) return;
    if (run->view->live_count() > MergedLiveView::kCapacity - static_cast<int32_t>(SharedLiveFeed::kCapacity)) {
        run->ended = true;
        run->feed->close_run(run->owner);
        return;
    }
    run->feed->take_for(run->owner, run->buffer);
    if (run->buffer.empty()) return;
    const int64_t elapsed = max64(0, models::wrap_sub(now_stamp(), tail->source_clock_anchor_ticks));
    insert_shared_live(*run, models::wrap_add(tail->target_source_microseconds, ticks_to_micros(elapsed)));
}

// the worker, just before a preserved Seek closes the newest generation: the live events at or after
// its source cursor were not admitted by it.
void EngineCore::note_shared_live_closing(const PlaybackGeneration* tail)
{
    SharedLiveRun* run = t_shared_live_run_;
    if (run == nullptr || !run->ordered) return;
    run->closing_cursor = tail != nullptr ? tail->source_event_cursor : -1;
}

// the worker, adopting a preserved Seek's target (adopt_ordered_seek_target): the view starts again
// with the song alone, so the new generation's cursor (a song index) is a view position; live events the closed
// generation had not admitted go back to the front of the feed, in order, and join the new generation.
void EngineCore::begin_shared_live_epoch()
{
    SharedLiveRun* run = t_shared_live_run_;
    if (run == nullptr || !run->ordered || !run->opened) return;
    std::vector<SharedLiveFeed::Item> unadmitted;
    if (run->closing_cursor >= 0) run->view->collect_live_from(run->closing_cursor, unadmitted);
    run->closing_cursor = -1;
    run->view->begin_epoch();
    run->feed->put_front_for(run->owner, unadmitted);
}

// /6: the worker, when its loop has taken the song's last event but still works (a gate's pending
// releases). (review F4): the feed is held, not closed: a gate may still hold a played Note On, so keys
// pressed from now on wait (in order) until the worker leaves, then play on MIDI In's own engine after everything this
// run took. The run's view stays (events already taken in may still be sent, System Exclusive payloads included).
void EngineCore::end_shared_live_intake()
{
    SharedLiveRun* run = t_shared_live_run_;
    if (run == nullptr || run->ended) return;
    run->ended = true;
    if (run->opened) run->held = run->feed->hold_for(run->owner);
}

// (review F1): a control thread ending the run (stop, pause, seek, start) holds its feed; returns the
// run's owner (0 when no run shares).
SharedLiveFeed::Owner EngineCore::hold_shared_live_run(std::shared_ptr<SharedLiveFeed>& feed)
{
    SharedLiveFeed::Owner owner;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        feed = shared_run_feed_;
        owner = shared_current_owner_.load();
    }
    if (!feed || owner == 0 || !feed->hold_for(owner)) {
        feed.reset();
        return 0;
    }
    return owner;
}

// (review F1): the end of the hold. In Wait mode ("Wait so nothing is missed") the keys the stopped
// worker had taken but not sent (at or after the place a Wait-mode restart continues from) go to MIDI In's own engine
// first, in order, then what arrived meanwhile, then later keys (through the session's closer). The Drop modes discard
// them like the song's own unsent events (the transition silences what was sent). Never under sync_.
void EngineCore::finish_shared_live_run(const std::shared_ptr<SharedLiveFeed>& feed, SharedLiveFeed::Owner owner,
    bool workerStopped)
{
    if (!feed) return;
    std::vector<SharedLiveFeed::Item> unsent;
    if (workerStopped) {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (mode_ == ProcessingMode::Queue && shared_resume_position_ >= 0 && shared_run_view_)
            shared_run_view_->collect_live_from(shared_resume_position_, unsent);
    }
    feed->release_hold(owner, unsent);
    feed->close_run(owner);
    // (review N1): releases MIDI In (now off) gave back. When this stop kept the output's backlog (a Wait-mode
    // restart, no silence), the next start that keeps it sends them first; otherwise the stop silenced the output.
    std::vector<SharedLiveFeed::Item> back;
    feed->take_given_back(back);
    if (back.empty()) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (!output_backlog_kept_) return;
    for (SharedLiveFeed::Item& item : back) releases_after_kept_backlog_.push_back(std::move(item));
}

} // namespace engine
} // namespace midibn
