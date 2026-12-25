// v1 PlaybackEngine.cs: the worker (PlaybackWorker) and the classic
// (non-preserving) processing modes: Queue, Drop (finite queue and the
// forward-only virtual queue), Per-note interval gate, Delayed NoteOff, Note
// start rate gate and Output rate gate, with their dispatch helpers.
//
// v1's Drop mode also writes a DropTraceRecorder trace when one is attached
// (traceEnabled). Production never attaches one (MainForm never calls
// SetDropTrace), so traceEnabled is always false here: the trace-only
// branches and their bookkeeping (cluster size, consecutive drops, busy-until
// estimates, maximum buffer occupancy) are not ported, and every branch v1
// selects with traceEnabled == false is.
#include "engine_internal.h"
#include "midibn/engine/send_timing_probe.h"   //
#include "midibn/engine/engine_catchup.h"   // (test-only, off by default)

#include <chrono>
#include <thread>   // test delay (std::this_thread); MSVC pulled it in indirectly, g++ does not

namespace midibn {
namespace engine {

using models::CompleteNoteEventKind;
using models::CompleteNoteTracker;
using models::EventView;
using models::kInt32Max;
using models::kInt64Max;
using models::max64;
using models::min64;
using models::PendingMidiQueue;
using models::ServiceDurationClock;

namespace {

// tests only (EngineCore::set_test_exit_release_delay_ms); 0, the default, adds nothing.
std::atomic<int32_t> g_testExitReleaseDelayMs{0};

int32_t wrap_add32(int32_t a, int32_t b)
{
    return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

} // namespace

// ---------------------------------------------------------------- worker

void EngineCore::playback_worker()
{
    EngineError failure;
    bool hasFailure = false;
    bool completed = false;
    SharedLiveRun sharedRun;   
    // this run's own sends are covered by the generation its start raised; see send_to_output.
    struct WorkerMark {
        explicit WorkerMark(const EngineCore* core) { t_worker_core_ = core; }
        ~WorkerMark() { t_worker_core_ = nullptr; }
    } workerMark(this);
    // an earlier worker may still be inside its final reset (it runs after the stopping call returned); no
    // output call of this run goes before it. A run stopped meanwhile leaves without sending anything.
    wait_for_finishing_workers();
    bool wanted;
    bool ordered;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        wanted = thread_ && thread_->is_current() && (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused);
        ordered = worker_ordered_;   // decided when this run was started, for the Seek too
        filter_admitted_ = false;   //
    }
    if (wanted) hasFailure = !capture([&] {
        platform::PlatformError waiterError;
        std::unique_ptr<platform::Waiter> waiter = services_.create_waiter(*wake_, waiterError);
        if (!waiter) raise(waiterError.type.c_str(), waiterError.message);
        struct WaiterMark {   // wait_while_paused reaches this run's waiter (cleared when this block is left; no pause wait runs after the waiter's reset below)
            explicit WaiterMark(platform::Waiter* w) { set_worker_waiter(w); }
            ~WaiterMark() { set_worker_waiter(nullptr); }
        } waiterMark(waiter.get());
        ProcessingMode mode = mode_;
        // a classic-loop run over the merged view takes MIDI In's keys (see absorb_shared_live).
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (shared_live_feed_ && shared_view_ && events_.views == shared_view_.get() &&
                thread_ && thread_->is_current()) {
                sharedRun.feed = shared_live_feed_;
                sharedRun.view = shared_view_;
                sharedRun.owner = ++shared_owner_counter_;
                sharedRun.ordered = ordered;   // the preserving loops take keys too
                shared_current_owner_.store(sharedRun.owner);
                shared_run_feed_ = sharedRun.feed;   //
                shared_run_view_ = sharedRun.view;
                shared_resume_position_ = -1;
                set_shared_live_run(&sharedRun);
            }
        }
        if (ordered) {
            if (mode == ProcessingMode::Queue) run_ordered_unlimited_queue_mode(*waiter);
            else if (!virtual_forward_drop_active_) {
                if (mode == ProcessingMode::Drop) run_ordered_finite_queue_mode(*waiter);
                else if (mode == ProcessingMode::PerNoteIntervalGate || mode == ProcessingMode::DelayedNoteOff)
                    run_ordered_musical_gate_mode(*waiter);
                else if (mode == ProcessingMode::OutputRateLimit) run_ordered_output_rate_mode(*waiter);
                else run_ordered_note_attack_mode(*waiter);
            }
            else run_ordered_virtual_forward_mode(*waiter);
        }
        else {
            if (mode == ProcessingMode::Queue) run_queue_mode(*waiter);
            else if (mode == ProcessingMode::Drop) run_drop_mode(*waiter);
            else if (mode == ProcessingMode::PerNoteIntervalGate) run_per_note_interval_gate(*waiter);
            else if (mode == ProcessingMode::DelayedNoteOff) run_delayed_note_off(*waiter);
            else if (mode == ProcessingMode::OutputRateLimit) run_output_rate_limit(*waiter);
            else run_note_attack_limit(*waiter);
            // "Preserve" switched on during this run keeps the run at a Pause; when that Pause came during the
            // song's last message, the rate gates' loops ended while paused and Play then waited for ever. The end comes at Play.
            // as every loop at its start: what was asked for during that Pause still goes out.
            auto afterPause = [&] {
                apply_pending_channel_controls();
                apply_pending_state_chase();
                apply_pending_overrides();
            };
            if (filter_rest_of_batch_ && is_playing()) afterPause();   // the loop itself waited out the Pause at the last message
            for (;;) {
                {
                    std::lock_guard<std::recursive_mutex> lock(sync_);
                    if (state_ != PlaybackState::Paused || !(thread_ && thread_->is_current())) {
                        // As finish_ordered_run: from here a Pause or Seek starts a new run.
                        const bool over = state_ == PlaybackState::Playing && thread_ && thread_->is_current();
                        if (!over || !channel_work_waits_locked()) {   // what was asked for since the loop's last look
                            if (over) worker_finished_ = true;
                            break;
                        }
                    }
                }
                if (!wait_while_paused(nullptr)) break;
                afterPause();
            }
        }
        waiter.reset();  // v1 `using` disposes the waiter here
        std::lock_guard<std::recursive_mutex> lock(sync_);
        completed = state_ == PlaybackState::Playing && song_ != nullptr;
        if (completed && thread_ && thread_->is_current()) worker_finished_ = true;   //
    }, failure);
    // this run takes no more keys; what had not been taken goes to MIDI In's own engine.
    set_shared_live_run(nullptr);
    if (sharedRun.opened) {
        if (sharedRun.held) {   // the gate's tail is sent; what waited follows, in order
            std::vector<SharedLiveFeed::Item> none;
            sharedRun.feed->release_hold(sharedRun.owner, none);
        }
        sharedRun.feed->close_run(sharedRun.owner);   // refused while a control thread holds it (it closes)
    }

    if (hasFailure) {
        if (output_ != nullptr) output_->panic();  // v1: try { _output.Panic(); } catch { }
        if (channel_monitoring_enabled_.load() != 0) {
            channel_state_.panic_direct();
            publish_channel_state(true);
        }
    }

    platform::MidiOutput* finalSilenceOutput = nullptr;
    // the final reset owns its output until it returns, as reset_output_off_thread does. The
    // stopping call waits only for the exit point below, not for the reset; a start with another output meanwhile
    // replaces output_owner_, and when the caller has let go too, the output was destroyed while this reset still ran.
    std::shared_ptr<platform::MidiOutput> finalSilenceOwner;
    uint64_t finalSilenceGeneration = 0;
    // the channel controls this run did not reach are retired at its exit point (as before, after the
    // reset below). Those submitted after it (a mute or override during a slow final reset, when Stop has returned) are
    // run after the reset, as with no worker; before this they were cancelled ("Playback ended ...") and lost.
    std::vector<ControlRequestPtr> exitRetiredControls;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (thread_ && thread_->is_current()) {
            // a run stopped while it still waited for an earlier reset reached nothing: a mute made during that
            // reset stays queued (this used to lose it).
            // at the song's end nothing is retired: the last step below does what came after the run's last look.
            if (wanted && !completed) exitRetiredControls = drain_unreached_controls_locked();
            // a stop that times out after this point silences the output itself (see stop_worker_for_transition).
            worker_exit_silence_checked_ = true;
            if (silence_when_worker_exits_) {
                // a run that never started sending (stopped while it waited for an earlier final reset)
                // has nothing of its own to silence; that earlier reset does it.
                if (wanted) {
                    finalSilenceOutput = output_;
                    finalSilenceOwner = output_owner_;
                }
                silence_when_worker_exits_ = false;
            }
            if (finalSilenceOutput != nullptr) {   // counted before the stopping call can see this worker has left
                std::lock_guard<std::mutex> exitLock(exit_mutex_);
                if (finishing_workers_++ == 0)
                    final_reset_started_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count() | 1);
                resetting_devices_.push_back(finalSilenceOutput->sends_to());   //
                absorb_other_sends_locked(finalSilenceOutput);   // MIDI In's sends so far: this reset covers them
                silenced_generation_ = send_generation_;   // a later stop with no worker need not reset again
                finalSilenceGeneration = send_generation_;
            }
        }
    }
    // the run's sends are over; what this thread sends from here (the earlier change's late controls, after the
    // final reset) is a direct send and makes the next stop reset again.
    t_worker_core_ = nullptr;
    {   // the stopping call waits for this point, not for the reset below
        std::lock_guard<std::mutex> exitLock(exit_mutex_);
    }
    exit_cv_.notify_all();
    // when this worker ran a final reset, the front end is woken as its very last step (after thread_ is
    // released below, so has_live_worker() is already false then): a Play pressed during the reset starts at once. Before
    // this, nothing woke it and that Play waited for an unrelated event (m2-after-ss: 30 s "Stopped").
    // also when no final reset ran, if the front end asked (worker_past_exit_point(): a Play pressed after
    // the exit point but before thread_ is released waits for this wake instead of being refused).
    struct WakeAtExit {
        EngineCore* core = nullptr;
        bool always = false;
        bool released = false;   // this worker released thread_ (an older run's exit leaves the flag to the current one)
        ~WakeAtExit()
        {
            std::function<void()> handler;
            {
                std::lock_guard<std::recursive_mutex> lock(core->sync_);
                const bool wanted = always || (released && core->exit_wake_wanted_);
                if (released) core->exit_wake_wanted_ = false;
                if (wanted) handler = core->final_reset_finished_;
            }
            if (handler) handler();
        }
    } wakeAtExit;
    wakeAtExit.core = this;
    bool hasFinalSilenceFailure = false;
    int64_t silenceTook = 0;
    EngineError finalSilenceFailure;
    if (finalSilenceOutput != nullptr) {
        wakeAtExit.always = true;
        const platform::MidiOutput* const finalSilenceDevice = finalSilenceOutput->sends_to();
        platform::OutputStatus status;
        {
            std::lock_guard<std::timed_mutex> order(final_reset_order_);   // one final reset at a time
            const auto resetStarted = std::chrono::steady_clock::now();
            status = platform::reset_and_silence(finalSilenceOutput);
            silenceTook = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - resetStarted).count();
        }
        device_reset_over(finalSilenceDevice);   // with a newer run gone too, nobody else would run what waited
        finalSilenceOwner.reset();   // the reset is over: the output may go now (before the count below wakes a waiting close)
        if (!status.ok()) {
            hasFinalSilenceFailure = true;
            finalSilenceFailure = output_error(status);
        }
        {
            std::lock_guard<std::mutex> exitLock(exit_mutex_);
            if (!status.ok() && silenced_generation_ == finalSilenceGeneration) silenced_generation_ = 0;
            // a synth given up long after the Stop came back (its reset has a time limit of 12 s): nobody waits for the
            // answer any more, so it is kept for the front end, which tells the user what to do. A failure within the wait before a
            // run is called stuck stays as it was (an unplugged device answers at once).
            if (!status.ok() && silenceTook >= kLateResetFailureMilliseconds) {
                has_late_reset_failure_ = true;
                late_reset_failure_ = status.inner.empty() ? status.message : status.inner;
            }
            if (--finishing_workers_ == 0) final_reset_started_ms_.store(0);
        }
        exit_cv_.notify_all();
    }

    std::vector<ControlRequestPtr> abandonedControls;
    std::vector<ControlRequestPtr> lateControls;   // run here after the reset, completed after the publish
    std::vector<EngineError> lateErrors;
    std::vector<OverrideFailure> lateOverrideFailures;   //
    if (const int32_t delayMs = g_testExitReleaseDelayMs.load(std::memory_order_relaxed))   // tests only
        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
    {
        std::unique_lock<std::recursive_mutex> lock(sync_);
        if (!(thread_ && thread_->is_current())) {
            // A later run owns the queue now; what this run retired at its exit point still ends here (outside sync_).
            lock.unlock();
            complete_retired_channel_controls(exitRetiredControls, EngineError::make("OperationCanceledException",
                "Playback ended before the channel-control request reached the output boundary."));
            return;
        }
        if (hasFinalSilenceFailure) {
            has_worker_exit_silence_failure_ = true;
            worker_exit_silence_failure_ = finalSilenceFailure;
        }
        if (hasFailure) last_run_output_failed_ = true;
        if (end_taken_over_) completed = false;   // the end was told by this run and again by the next
        if (hasFailure || completed) {
            if (state_ == PlaybackState::Playing) freeze_transport_locked();
            state_ = !hasFailure ? PlaybackState::Completed : PlaybackState::Stopped;
            preserved_seek_requests_.clear();
            intended_timeline_override_microseconds_ = -1;
        }
        if (pause_acknowledged_generation_ != pause_request_generation_) {   // a Pause during a failed run's exit
            pause_acknowledged_generation_ = pause_request_generation_;
            pause_acknowledged_->set();
        }
        thread_.reset();
        wakeAtExit.released = true;   //
        queue_length_ = 0;
        outstanding_events_ = 0;
        current_lag_microseconds_ = 0;
        abandonedControls = exitRetiredControls;
        std::vector<ControlRequestPtr> submittedAfterExit;
        // never in the middle of another run's reset: device_reset_over sends them after it (thread_ is gone).
        if (hasFailure || !output_being_reset_locked()) submittedAfterExit = drain_channel_control_requests_locked();
        if (hasFailure) abandonedControls.insert(abandonedControls.end(), submittedAfterExit.begin(), submittedAfterExit.end());
        else {
            // thread_ is gone, so a control submitted from now on runs at once; these run first, under the same lock,
            // as submit_channel_control's immediate path does. A Channels-monitor chase needs a running song: retired.
            for (const ControlRequestPtr& request : submittedAfterExit) {
                if (request->kind == ChannelControlKind::MonitorStateChase) {
                    abandonedControls.push_back(request);
                    continue;
                }
                EngineError error;
                capture([&] {
                    execute_channel_control(*request);
                    if (request->kind == ChannelControlKind::SetEnabled && request->value != 0) apply_pending_overrides();
                }, error);
                lateControls.push_back(request);
                lateErrors.push_back(error);
            }
            if (!output_being_reset_locked()) lateOverrideFailures = send_overrides_after_reset_locked();   
            // a forced value set after the run's last look
            if (completed && forced_value_can_go_out() && !output_being_reset_locked()) {
                EngineError error;
                capture([&] { apply_pending_overrides(); }, error);   // it stays waiting for the next Play
            }
        }
    }
    publish_channel_state(true);
    complete_retired_channel_controls(abandonedControls, hasFailure ? failure
        : EngineError::make("OperationCanceledException",
            "Playback ended before the channel-control request reached the output boundary."));
    for (size_t i = 0; i < lateControls.size(); ++i) lateControls[i]->complete(lateErrors[i]);
    report_override_failures(lateOverrideFailures);

    std::function<void(const EngineError&)> failedHandler;
    std::function<void()> endedHandler;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        failedHandler = playback_failed_;
        endedHandler = playback_ended_;
    }
    if (hasFailure) {
        if (failedHandler) failedHandler(failure);
    }
    else if (completed) {
        if (endedHandler) endedHandler();
    }
}

bool EngineCore::has_preserved_seek_request()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return !preserved_seek_requests_.empty();
}

// the place a Wait-mode restart continues from. While a preserved seek is pending the place is the
// seek target, not this worker's backlog, so -1 (the restart then uses the time). Under sync_, like the seek request.
void EngineCore::publish_resume_event_index(int32_t index)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    // the next run starts with the song alone, so the place is the song's index.
    resume_event_index_.store(preserved_seek_requests_.empty() ? song_index_of(index) : -1, std::memory_order_release);
    if (shared_live_run() != nullptr) shared_resume_position_ = index;   // (review F1): the place in the run's view
}

// with `keepRefusedOnRelease` (the ordered Wait loop), returns false when a message came back refused
// because Stop or Pause released the output's wait; the caller sends the whole marker again (All Notes Off twice on a
// channel is harmless; missing it would leave notes sounding).
bool EngineCore::dispatch_protected_all_notes_off(bool keepRefusedOnRelease)
{
    bool trackChannels = channel_monitoring_enabled_.load() != 0;
    bool delivered = true;
    for (int channel = 0; channel < 16; ++channel) {
        if (!is_active()) return delivered;
        EventView view = ChannelOverrideState::create_controller_message(channel, 123, 0, -1);
        send_protected_event(view);
        if (keepRefusedOnRelease && last_send_refused_on_release()) {
            delivered = false;
            continue;
        }
        if (trackChannels) channel_state_.record_successful(view);
    }
    if (delivered) channel_overrides_.forget_notes(-1);   // a Seek that keeps the queue: the song goes on elsewhere
    if (trackChannels) publish_channel_state(true);
    return delivered;
}

// ---------------------------------------------------------------- Queue

void EngineCore::run_queue_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    const bool oneClockRead = test_one_clock_read();   // test switch (off: kNoClockStamp, as before)
    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    ServiceDurationClock beforeCurrentService = serviceClock;
    int32_t nextArrival = start_event_index_;
    int32_t nextProcess = start_event_index_;
    int32_t inService = -1;
    int64_t completionTicks = 0;
    int64_t completionStamp = kInt64Max;
    bool serviceHold = false;
    // a restart that continues with the events still waiting starts their simulated service at the
    // restart clock, so the simulated slow output keeps its pace instead of sending the whole simulated lag at once.
    int64_t lastCompletionTicks = resume_service_from_clock_.exchange(0) != 0 ? current_transport_ticks() : 0;
    int64_t eligiblePending = 0;
    FilteredSourceEvents filtered;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t overrideGeneration = channel_overrides_.filter_generation();
    if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);
    // the test-only "evenly later" catch-up (off unless --engine-catchup; then only while sends are immediate).
    EngineCatchup catchup;
    catchup.configure(test_engine_catchup_percent(), test_engine_catchup_max_ms(), time_.frequency());
    bool catchOn = false;
    auto admitTime = [&](int64_t at) -> int64_t {
        if (!catchOn) return at;
        catchup.update(at);
        if (nextArrival < event_count()) catchup.note_first_due(event_ticks(nextArrival), at);
        return catchup.admit_time(at);
    };

    // where a restart in Wait mode must continue (the event in service, else the first not yet taken).
    // Published before the first wait, so a new worker that is still paused (after a Pause or a seek) never leaves the
    // place of an earlier worker behind; only changes take the lock.
    int32_t publishedResume = -2;
    auto publishResume = [&](int32_t index) {
        if (index == publishedResume) return;
        publishedResume = index;
        publish_resume_event_index(index);
    };
    publishResume(nextProcess);

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        int64_t pauseStarted = 0;
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0 && inService >= 0)
            resume_output_paced_service_hold(pauseStarted, completionTicks, serviceHold, completionStamp, paced_event_ticks(inService));
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowStamp = kNoClockStamp;
        int64_t now = oneClockRead ? current_transport_ticks_and_stamp(nowStamp) : current_transport_ticks();

        publishResume(inService >= 0 ? inService : nextProcess);
        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        int32_t currentOverrideGeneration = channel_overrides_.filter_generation();
        if (currentRoutingGeneration != routingGeneration || currentOverrideGeneration != overrideGeneration) {
            if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);
            retire_unlimited_filtered_backlog(nextProcess, nextArrival, filtered, eligiblePending, inService,
                completionTicks, lastCompletionTicks, now, serviceClock, beforeCurrentService);
            if (inService < 0 && serviceHold) {
                end_output_paced_hold(serviceHold);
                serviceHold = false;
                completionStamp = kInt64Max;
            }
            else if (inService >= 0 && !serviceHold && completionTicks < kInt64Max)
                start_output_paced_service_hold(max64(0, models::wrap_sub(completionTicks, now)), serviceHold,
                    completionStamp, paced_event_ticks(inService));
            routingGeneration = currentRoutingGeneration;
            overrideGeneration = currentOverrideGeneration;
        }

        catchOn = catchup.on() && (simulate_slowdown_.load() == 0 || serviceClock.is_immediate());
        int32_t due = seekPending ? nextArrival : find_first_event_after_transport(nextArrival, admitTime(now));
        admit_unlimited_range(nextArrival, due, filtered, eligiblePending);
        nextArrival = due;
        publish_unlimited_queue(nextProcess, eligiblePending, inService >= 0);

        if (inService >= 0 && (output_paced_timeline() ? completionStamp <= now_stamp() : completionTicks <= now)) {
            if (!dispatch_unless_refused_on_release(inService)) {
                // Stop or Pause released the output's wait and the message came back refused, so it
                // stays in service: a Pause that keeps this worker sends it when playing goes on, a restart continues
                // here. (Stop and Pause leave the Playing state first, so the next pass waits or ends: no busy loop.)
                publishResume(inService);
                continue;
            }
            end_output_paced_hold(serviceHold);
            serviceHold = false;
            inService = -1;
            publishResume(nextProcess);
            lastCompletionTicks = completionTicks;
            completionStamp = kInt64Max;
            continue;
        }

        if (inService < 0 && eligiblePending > 0) {
            update_service_clock(serviceClock, serviceSettings, serviceGeneration);
            if (simulate_slowdown_.load() == 0 || serviceClock.is_immediate()) {
                publish_unlimited_queue(nextProcess, max64(0, eligiblePending - 1), true);
                try {
                    dispatch_immediate_filtered_range(nextProcess, nextArrival, now, filtered, eligiblePending,
                        serviceSettings, false, true, nowStamp);
                }
                catch (...) {
                    // the burst moves past an event before sending it; the failed one is not sent,
                    // the ones before it are, so a later restart continues at the failed one (none sent twice).
                    publishResume(nextProcess - 1);
                    throw;
                }
                publishResume(nextProcess);
                int64_t afterDispatch = current_transport_ticks();
                due = find_first_event_after_transport(nextArrival, admitTime(afterDispatch));
                admit_unlimited_range(nextArrival, due, filtered, eligiblePending);
                nextArrival = due;
                publish_unlimited_queue(nextProcess, eligiblePending, false);
                continue;
            }
            inService = take_next_eligible(nextProcess, nextArrival, filtered);
            if (inService < 0) {
                eligiblePending = 0;
                continue;
            }
            eligiblePending--;
            publishResume(inService);
            int64_t startTicks = max64(event_ticks(inService), lastCompletionTicks);
            update_service_clock(serviceClock, serviceSettings, serviceGeneration);
            beforeCurrentService = serviceClock;
            int64_t serviceTicks = micros_to_ticks(serviceClock.next_microseconds(event_at(inService)));
            completionTicks = models::checked_add(startTicks, serviceTicks);
            serviceHold = begin_output_paced_hold(paced_event_ticks(inService));
            completionStamp = serviceHold ? saturating_add_ticks(now_stamp(), serviceTicks) : kInt64Max;
            publish_unlimited_queue(nextProcess, eligiblePending, true);
            continue;
        }

        if ((seekPending || nextArrival >= event_count()) && inService < 0 && eligiblePending == 0) return;

        if (inService >= 0 && serviceHold) {
            int64_t first = current_transport_ticks();
            int64_t second = current_transport_ticks();
            publish_channel_state_before_wait(first, second);
            wait_until_stopwatch(waiter, completionStamp, iterationWakeGeneration);
            continue;
        }
        int64_t target = inService >= 0 ? completionTicks : kInt64Max;
        if (nextArrival < event_count())
            target = min64(target, catchOn ? catchup.due_time(event_ticks(nextArrival), now) : event_ticks(nextArrival));
        if (inService < 0 && eligiblePending == 0) set_current_lag(catchOn ? ticks_to_micros(catchup.lag_ticks) : 0);
        publish_channel_state_before_wait(target, now);
        wait_until(waiter, target, iterationWakeGeneration);
    }
}

// ---------------------------------------------------------------- Drop

void EngineCore::run_drop_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    const bool oneClockRead = test_one_clock_read();   // test switch (off: kNoClockStamp, as before)
    if (virtual_forward_drop_active_) {
        run_virtual_forward_drop_mode(waiter);
        return;
    }
    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    ServiceDurationClock beforeCurrentService = serviceClock;
    int32_t nextArrival = start_event_index_;
    int32_t inService = -1;
    int64_t completionTicks = kInt64Max;
    int64_t completionStamp = kInt64Max;
    bool serviceHold = false;
    bool ageLimited = queue_age_limit_enabled_.load() != 0;
    const OverflowPolicy queuePolicy = overflow_policy();  // read once (DD-040; v1 read the setting twice)
    bool noteIndex = queuePolicy == OverflowPolicy::DropOldestCompleteNote ||
        queuePolicy == OverflowPolicy::DropBackgroundNotes;
    PendingMidiQueue pending(ageLimited ? kInt32Max : 1, noteIndex);
    CompleteNoteTracker completeNotes;
    FilteredSourceEvents filtered;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t overrideGeneration = channel_overrides_.filter_generation();
    bool admittingExternalBacklog = false;
    int64_t externalBacklogServiceStart = 0;
    int32_t musicalFairnessCursor = 0;
    if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        int64_t pauseStarted = 0;
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0 && inService >= 0)
            resume_output_paced_service_hold(pauseStarted, completionTicks, serviceHold, completionStamp, paced_event_ticks(inService));
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowStamp = kNoClockStamp;
        int64_t now = oneClockRead ? current_transport_ticks_and_stamp(nowStamp) : current_transport_ticks();
        publish_drop_queue(nextArrival, pending, inService >= 0, ticks_to_micros(now));

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        int32_t currentOverrideGeneration = channel_overrides_.filter_generation();
        if (currentRoutingGeneration != routingGeneration || currentOverrideGeneration != overrideGeneration) {
            if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);
            retire_drop_filtered_backlog(filtered, pending, completeNotes, inService, completionTicks, now, serviceClock,
                beforeCurrentService);
            if (inService < 0 && serviceHold) {
                end_output_paced_hold(serviceHold);
                serviceHold = false;
                completionStamp = kInt64Max;
            }
            else if (inService >= 0 && !serviceHold && completionTicks < kInt64Max)
                start_output_paced_service_hold(max64(0, models::wrap_sub(completionTicks, now)), serviceHold,
                    completionStamp, paced_event_ticks(inService));
            routingGeneration = currentRoutingGeneration;
            overrideGeneration = currentOverrideGeneration;
        }
        int64_t arrivalTicks = !seekPending && nextArrival < event_count() ? event_ticks(nextArrival) : kInt64Max;

        if (admittingExternalBacklog && arrivalTicks > now) {
            admittingExternalBacklog = false;
            if (inService < 0 && pending.count() > 0) {
                inService = pending.dequeue();
                update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                beforeCurrentService = serviceClock;
                int64_t serviceStart = simulate_slowdown_.load() == 0 ? now : externalBacklogServiceStart;
                int64_t serviceTicks = micros_to_ticks(next_playback_service_microseconds(serviceClock, event_at(inService)));
                completionTicks = models::checked_add(serviceStart, serviceTicks);
                start_output_paced_service_hold(serviceTicks, serviceHold, completionStamp, paced_event_ticks(inService));
            }
            update_queue(pending.count(), inService >= 0);
        }

        bool serviceComplete = inService >= 0 && (serviceHold
            ? arrivalTicks > now && completionStamp <= now_stamp()
            : completionTicks <= arrivalTicks && completionTicks <= now);
        if (serviceComplete) {
            int64_t completedAt = completionTicks;
            int64_t providerSendStart;
            int64_t providerSendEnd;
            dispatch(inService, now, providerSendStart, providerSendEnd);
            const bool heldWithAllowance = serviceHold && output_paced_allowance_ticks() > 0;
            end_output_paced_hold(serviceHold);
            serviceHold = false;
            completionStamp = kInt64Max;
            now = oneClockRead ? current_transport_ticks_and_stamp(nowStamp) : current_transport_ticks();
            // with an allowance the queue seldom runs empty, and the times the song stood still added up in this
            // completion time: the waiting-time limit saw messages as ever later and dropped nearly all of a song that waited.
            // Not the earlier of the two: late wake-ups would then let messages go out long after the limit. The pace of
            // the simulated output is completionStamp's, not this time's.
            if (heldWithAllowance) completedAt = now;
            inService = -1;
            completionTicks = kInt64Max;
            if (!seekPending && nextArrival < event_count() && event_ticks(nextArrival) > providerSendStart &&
                event_ticks(nextArrival) <= providerSendEnd) {
                // A synchronous provider call allowed later source arrivals to
                // become overdue; admit that range through the finite queue first.
                admittingExternalBacklog = true;
                externalBacklogServiceStart = completedAt;
            }
            if (!seekPending && ageLimited && pending.count() > 0) {
                int64_t logicalNowMicroseconds = ticks_to_micros(completedAt);
                int64_t ageLimit = queue_age_limit_microseconds_.load();
                OverflowPolicy completionPolicy = overflow_policy();
                {
                    std::lock_guard<std::recursive_mutex> lock(sync_);
                    int64_t observedAge = max64(0, models::wrap_sub(logicalNowMicroseconds,
                        event_micros(pending.oldest_event_index())));
                    if (observedAge > maximum_queue_age_microseconds_) maximum_queue_age_microseconds_ = observedAge;
                }
                if (completionPolicy == OverflowPolicy::DropOldest) {
                    while (queue_age_exceeded(pending, logicalNowMicroseconds, ageLimit)) {
                        int32_t evicted = pending.dequeue();
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(evicted);
                    }
                }
                else if (completionPolicy == OverflowPolicy::DropOldestCompleteNote) {
                    while (queue_age_exceeded(pending, logicalNowMicroseconds, ageLimit)) {
                        int32_t evictedAttack;
                        int32_t evictedRelease;
                        if (!pending.try_evict_oldest_complete_note_at_head(evictedAttack, evictedRelease)) break;
                        if (evictedRelease < 0) completeNotes.mark_unsent_attack_evicted(evictedAttack);
                        int32_t discarded = evictedRelease >= 0 ? 2 : 1;
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_ += discarded;
                        }
                        record_channel_drop(evictedAttack);
                        if (evictedRelease >= 0) record_channel_drop(evictedRelease);
                    }
                }
                else if (completionPolicy == OverflowPolicy::ClearBufferAndCatchUp &&
                    queue_age_exceeded(pending, logicalNowMicroseconds, ageLimit)) {
                    int32_t clearedCount = pending.count();
                    bool trackChannels = channel_monitoring_enabled_.load() != 0;
                    std::vector<int32_t> pendingIndices = pending.event_indices();
                    for (int32_t pendingIndex : pendingIndices)
                        if (trackChannels) channel_state_.record_dropped(event_at(pendingIndex));
                    pending.clear();
                    int32_t catchUp = find_first_event_after_transport(nextArrival, completedAt);
                    int32_t skippedDrops = 0;
                    for (int32_t skipped = nextArrival; skipped < catchUp; ++skipped) {
                        if (has_active_source_filters() && mark_new_source_filtered(skipped, filtered)) {
                            EventView filteredEvent = event_at(skipped);
                            CompleteNoteEventKind filteredKind = CompleteNoteTracker::classify(filteredEvent);
                            if (filteredKind == CompleteNoteEventKind::NoteOn)
                                completeNotes.record_filtered_note_on(filteredEvent, skipped);
                            else if (filteredKind == CompleteNoteEventKind::NoteOff)
                                completeNotes.take_note_off(filteredEvent);
                            continue;
                        }
                        skippedDrops++;
                        if (trackChannels) channel_state_.record_dropped(event_at(skipped));
                    }
                    clearedCount = wrap_add32(clearedCount, skippedDrops);
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        dropped_events_ += clearedCount;
                    }
                    nextArrival = catchUp;
                    update_queue(0, false);
                    set_current_lag(0);
                    output_->panic();  // v1: try { _output.Panic(); } catch { }
                    channel_overrides_.mark_all_forced_pending();
                    if (trackChannels) {
                        channel_state_.panic_direct();
                        publish_channel_state(true);
                    }
                    continue;
                }
            }
            if (!admittingExternalBacklog && pending.count() > 0) {
                inService = pending.dequeue();
                // Backlogged service begins at the preceding logical completion.
                int64_t serviceStart = completedAt;
                update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                beforeCurrentService = serviceClock;
                int64_t serviceTicks = micros_to_ticks(next_playback_service_microseconds(serviceClock, event_at(inService)));
                completionTicks = models::checked_add(serviceStart, serviceTicks);
                start_output_paced_service_hold(serviceTicks, serviceHold, completionStamp, paced_event_ticks(inService));
            }
            update_queue(pending.count(), inService >= 0);
            continue;
        }

        if (nextArrival < event_count() && arrivalTicks <= now) {
            if (has_active_source_filters() && mark_new_source_filtered(nextArrival, filtered)) {
                EventView filteredEvent = event_at(nextArrival);
                CompleteNoteEventKind filteredKind = CompleteNoteTracker::classify(filteredEvent);
                if (filteredKind == CompleteNoteEventKind::NoteOn)
                    completeNotes.record_filtered_note_on(filteredEvent, nextArrival);
                else if (filteredKind == CompleteNoteEventKind::NoteOff)
                    completeNotes.take_note_off(filteredEvent);
                nextArrival++;
                update_queue(pending.count(), inService >= 0);
                continue;
            }
            update_service_clock(serviceClock, serviceSettings, serviceGeneration);
            if (!admittingExternalBacklog && inService < 0 && pending.count() == 0 &&
                (simulate_slowdown_.load() == 0 || serviceClock.is_immediate())) {
                int32_t dueEnd = nextArrival + 1;
                int32_t dueLimit = event_count() < wrap_add32(nextArrival, 2048) ? event_count()
                                                                                 : wrap_add32(nextArrival, 2048);
                int64_t latestDue;
                if (time_.latest_microseconds_due(now, latestDue)) {
                    dueEnd = find_due_end(dueEnd, dueLimit, latestDue);   // DD-066 (not one by one)
                }
                else {
                    while (dueEnd < dueLimit && event_ticks(dueEnd) <= now) dueEnd++;
                }
                publish_drop_queue(nextArrival + 1, 0, true);
                if (has_active_source_filters()) {
                    int64_t eligibleImmediate = static_cast<int64_t>(dueEnd) - nextArrival;
                    dispatch_immediate_filtered_range(nextArrival, dueEnd, now, filtered, eligibleImmediate,
                        serviceSettings, true, false, nowStamp);
                }
                else {
                    dispatch_immediate_range(nextArrival, dueEnd, now, serviceSettings, nowStamp);
                }
                int64_t afterImmediate = current_transport_ticks();
                if (nextArrival < event_count() && event_ticks(nextArrival) <= afterImmediate &&
                    models::wrap_sub(afterImmediate, now) >= time_.frequency_over_125()) {
                    admittingExternalBacklog = true;
                    externalBacklogServiceStart = now;
                }
                publish_drop_queue(nextArrival, 0, false);
                continue;
            }

            EventView incomingEvent = event_at(nextArrival);
            CompleteNoteEventKind noteKind = CompleteNoteTracker::classify(incomingEvent);
            OverflowPolicy overflowPolicy = overflow_policy();
            pending.set_note_index_enabled(overflowPolicy == OverflowPolicy::DropOldestCompleteNote ||
                overflowPolicy == OverflowPolicy::DropBackgroundNotes);
            CompleteNoteTracker::NoteOffMatch noteMatch;
            if (noteKind == CompleteNoteEventKind::NoteOff) noteMatch = completeNotes.take_note_off(incomingEvent);
            else noteMatch.attack_index = -1;
            if (noteMatch.filtered) {
                channel_routing_.record_filtered(incomingEvent.channel());
                uses_pre_admission_filter_accounting_.store(1);
                nextArrival++;
                update_queue(pending.count(), inService >= 0);
                continue;
            }
            if (noteMatch.suppress || ((overflowPolicy == OverflowPolicy::DropOldestCompleteNote ||
                overflowPolicy == OverflowPolicy::DropBackgroundNotes) &&
                noteKind == CompleteNoteEventKind::NoteOff && noteMatch.attack_index >= 0 && !noteMatch.accepted)) {
                {
                    std::lock_guard<std::recursive_mutex> lock(sync_);
                    dropped_events_++;
                }
                record_channel_drop(nextArrival);
                nextArrival++;
                update_queue(pending.count(), inService >= 0);
                continue;
            }

            PendingMidiQueue::Entry incomingEntry;
            incomingEntry.event_index = nextArrival;
            incomingEntry.paired_attack_index = noteMatch.attack_index;
            incomingEntry.is_note_on = noteKind == CompleteNoteEventKind::NoteOn;
            incomingEntry.is_note_off = noteKind == CompleteNoteEventKind::NoteOff;
            int64_t arrivalMicroseconds = admittingExternalBacklog ? ticks_to_micros(now) : incomingEvent.micros;
            int64_t ageLimit = queue_age_limit_microseconds_.load();
            bool ageEvictionStalled = false;
            if (ageLimited && overflowPolicy == OverflowPolicy::DropOldest) {
                while (queue_age_exceeded(pending, arrivalMicroseconds, ageLimit)) {
                    int32_t evicted = pending.dequeue();
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        dropped_events_++;
                    }
                    record_channel_drop(evicted);
                }
            }
            else if (ageLimited && overflowPolicy == OverflowPolicy::DropOldestCompleteNote) {
                while (queue_age_exceeded(pending, arrivalMicroseconds, ageLimit)) {
                    int32_t previousOldest = pending.oldest_event_index();
                    int32_t evictedAttack;
                    int32_t evictedRelease;
                    if (!pending.try_evict_oldest_complete_note_at_head(evictedAttack, evictedRelease)) {
                        ageEvictionStalled = true;
                        break;
                    }
                    if (evictedRelease < 0) completeNotes.mark_unsent_attack_evicted(evictedAttack);
                    int32_t discarded = evictedRelease >= 0 ? 2 : 1;
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        dropped_events_ += discarded;
                    }
                    record_channel_drop(evictedAttack);
                    if (evictedRelease >= 0) record_channel_drop(evictedRelease);
                    // A later removable note cannot repair a protected overdue head.
                    if (pending.count() > 0 && pending.oldest_event_index() == previousOldest) {
                        ageEvictionStalled = true;
                        break;
                    }
                }
            }
            int32_t outstanding = pending.count() + (inService >= 0 ? 1 : 0);
            int32_t bufferCapacity = ageLimited ? kInt32Max : queue_length_limit_.load();
            bool ageExceeded = ageLimited && queue_age_exceeded(pending, arrivalMicroseconds, ageLimit);
            bool protectedTraffic = noteKind == CompleteNoteEventKind::NoteOff ||
                CompleteNoteTracker::is_safety_control(incomingEvent);
            bool safetyAdmission = overflowPolicy == OverflowPolicy::DropIncomingCompleteNotes &&
                noteKind != CompleteNoteEventKind::NoteOn;
            if (((!ageLimited && outstanding < bufferCapacity) || (ageLimited && !ageExceeded)) || safetyAdmission) {
                int32_t acceptedIndex = nextArrival;
                if (inService < 0 && !admittingExternalBacklog) {
                    inService = acceptedIndex;
                    int64_t serviceStart = arrivalTicks;
                    update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                    beforeCurrentService = serviceClock;
                    int64_t serviceTicks = micros_to_ticks(next_playback_service_microseconds(serviceClock,
                        event_at(inService)));
                    completionTicks = models::checked_add(serviceStart, serviceTicks);
                    start_output_paced_service_hold(serviceTicks, serviceHold, completionStamp, paced_event_ticks(inService));
                }
                else {
                    pending.enqueue(incomingEntry);
                }
                if (noteKind == CompleteNoteEventKind::NoteOn)
                    completeNotes.record_note_on(incomingEvent, acceptedIndex, true, false);
                update_queue(pending.count(), inService >= 0);
            }
            else {
                if (overflowPolicy == OverflowPolicy::DropOldest && pending.count() > 0) {
                    EventView oldestEvent = event_at(pending.oldest_event_index());
                    bool oldestProtected = CompleteNoteTracker::classify(oldestEvent) == CompleteNoteEventKind::NoteOff ||
                        CompleteNoteTracker::is_safety_control(oldestEvent);
                    if (!oldestProtected) {
                        int32_t evicted = pending.dequeue();
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(evicted);
                        pending.enqueue(incomingEntry);
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, true, false);
                    }
                    else if (protectedTraffic) {
                        // A protected head cannot be removed safely: admit the
                        // arriving release/safety message as soft-limit traffic.
                        pending.enqueue(incomingEntry);
                    }
                    else {
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, false, false);
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(nextArrival);
                    }
                    update_queue(pending.count(), inService >= 0);
                }
                else if (overflowPolicy == OverflowPolicy::DropOldestCompleteNote) {
                    int32_t evictedAttack = -1;
                    int32_t evictedRelease = -1;
                    bool evicted = !ageEvictionStalled &&
                        pending.try_evict_oldest_complete_note(evictedAttack, evictedRelease);
                    if (evicted) {
                        if (evictedRelease < 0) completeNotes.mark_unsent_attack_evicted(evictedAttack);
                        int32_t discarded = evictedRelease >= 0 ? 2 : 1;
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_ += discarded;
                        }
                        record_channel_drop(evictedAttack);
                        if (evictedRelease >= 0) record_channel_drop(evictedRelease);
                    }
                    bool ownAttackEvicted = evicted && noteKind == CompleteNoteEventKind::NoteOff &&
                        noteMatch.attack_index == evictedAttack;
                    if (ownAttackEvicted || (!evicted && !protectedTraffic)) {
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, false, true);
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(nextArrival);
                    }
                    else {
                        pending.enqueue(incomingEntry);
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, true, false);
                    }
                    update_queue(pending.count(), inService >= 0);
                }
                else if (overflowPolicy == OverflowPolicy::DropBackgroundNotes) {
                    int32_t evictedAttack = 0;
                    int32_t evictedRelease = 0;
                    bool evicted = pending.try_evict_least_important_complete_note(events_, musicalFairnessCursor,
                        evictedAttack, evictedRelease);
                    if (evicted) {
                        if (evictedRelease < 0) completeNotes.mark_unsent_attack_evicted(evictedAttack);
                        int32_t discarded = evictedRelease >= 0 ? 2 : 1;
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_ += discarded;
                        }
                        record_channel_drop(evictedAttack);
                        if (evictedRelease >= 0) record_channel_drop(evictedRelease);
                    }
                    bool ownAttackEvicted = evicted && noteKind == CompleteNoteEventKind::NoteOff &&
                        noteMatch.attack_index == evictedAttack;
                    if (ownAttackEvicted || (!evicted && noteKind == CompleteNoteEventKind::NoteOn)) {
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, false, true);
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(nextArrival);
                    }
                    else {
                        pending.enqueue(incomingEntry);
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, true, false);
                    }
                    update_queue(pending.count(), inService >= 0);
                }
                else if (overflowPolicy == OverflowPolicy::ClearBufferAndCatchUp) {
                    // A live capacity decrease never retracts the event already in
                    // service. Clear only pending/source work.
                    int32_t clearedCount = pending.count();
                    bool trackChannels = channel_monitoring_enabled_.load() != 0;
                    // a note's start in service is still sent after the clear, so its end is not discarded
                    // with the rest (the note would sound on): the first end of that key stays in the queue.
                    bool wantsRelease = inService >= 0 &&
                        CompleteNoteTracker::classify(event_at(inService)) == CompleteNoteEventKind::NoteOn;
                    bool releaseKept = false;
                    PendingMidiQueue::Entry keptRelease;
                    auto endsServiceNote = [&](const EventView& e) {
                        const EventView attack = event_at(inService);
                        return CompleteNoteTracker::classify(e) == CompleteNoteEventKind::NoteOff &&
                            e.channel() == attack.channel() && e.data_byte(1) == attack.data_byte(1);
                    };
                    while (pending.count() > 0) {
                        const PendingMidiQueue::Entry entry = pending.dequeue_entry();
                        if (wantsRelease && endsServiceNote(event_at(entry.event_index))) {
                            keptRelease = entry;
                            releaseKept = true;
                            wantsRelease = false;
                            clearedCount--;
                        }
                        else if (trackChannels) channel_state_.record_dropped(event_at(entry.event_index));
                    }
                    pending.clear();

                    // DD-041: a skipped event of a muted channel (or one that a forced override replaces) is filtered,
                    // not dropped, exactly as in the waiting-time Clear buffer above (v1 counted it as dropped here).
                    int32_t catchUp = find_first_event_after_transport(nextArrival, now);
                    int32_t skippedDrops = 0;
                    for (int32_t skipped = nextArrival; skipped < catchUp; ++skipped) {
                        if (has_active_source_filters() && mark_new_source_filtered(skipped, filtered)) {
                            EventView filteredEvent = event_at(skipped);
                            CompleteNoteEventKind filteredKind = CompleteNoteTracker::classify(filteredEvent);
                            if (filteredKind == CompleteNoteEventKind::NoteOn)
                                completeNotes.record_filtered_note_on(filteredEvent, skipped);
                            else if (filteredKind == CompleteNoteEventKind::NoteOff)
                                completeNotes.take_note_off(filteredEvent);
                            continue;
                        }
                        if (wantsRelease && endsServiceNote(event_at(skipped))) {
                            keptRelease.event_index = skipped;
                            keptRelease.paired_attack_index = skipped == nextArrival ? noteMatch.attack_index :   // taken above
                                completeNotes.take_note_off(event_at(skipped)).attack_index;
                            keptRelease.is_note_on = false;
                            keptRelease.is_note_off = true;
                            releaseKept = true;
                            wantsRelease = false;
                            continue;
                        }
                        skippedDrops++;
                        if (trackChannels) channel_state_.record_dropped(event_at(skipped));
                    }
                    clearedCount = wrap_add32(clearedCount, skippedDrops);
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        dropped_events_ += clearedCount;
                    }
                    nextArrival = catchUp;
                    if (releaseKept) pending.enqueue(keptRelease);
                    update_queue(pending.count(), inService >= 0);
                    set_current_lag(0);
                    output_->panic();  // v1: try { _output.Panic(); } catch { }
                    channel_overrides_.mark_all_forced_pending();
                    if (trackChannels) {
                        channel_state_.panic_direct();
                        publish_channel_state(true);
                    }
                    continue;
                }
                else if (overflowPolicy == OverflowPolicy::DropIncomingCompleteNotes &&
                    noteKind == CompleteNoteEventKind::NoteOn) {
                    completeNotes.record_note_on(incomingEvent, nextArrival, false, true);
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        dropped_events_++;
                    }
                    record_channel_drop(nextArrival);
                }
                else {
                    if (protectedTraffic) {
                        pending.enqueue(incomingEntry);
                        update_queue(pending.count(), inService >= 0);
                    }
                    else {
                        if (noteKind == CompleteNoteEventKind::NoteOn)
                            completeNotes.record_note_on(incomingEvent, nextArrival, false, false);
                        {
                            std::lock_guard<std::recursive_mutex> lock(sync_);
                            dropped_events_++;
                        }
                        record_channel_drop(nextArrival);
                    }
                }
            }
            nextArrival++;
            continue;
        }

        if ((seekPending || nextArrival >= event_count()) && inService < 0 && pending.count() == 0) return;

        if (inService >= 0 && serviceHold && arrivalTicks > now) {
            publish_channel_state_before_wait(now, now);
            wait_until_stopwatch(waiter, completionStamp, iterationWakeGeneration);
            continue;
        }
        int64_t target = min64(arrivalTicks, completionTicks);
        if (inService < 0) set_current_lag(0);
        publish_channel_state_before_wait(target, now);
        wait_until(waiter, target, iterationWakeGeneration);
    }
}

void EngineCore::run_virtual_forward_drop_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    int32_t nextArrival = start_event_index_;
    int32_t bufferCapacity = queue_length_limit_.load();
    models::ForwardDropQueue virtualQueue(bufferCapacity);
    CompleteNoteTracker completeNotes;
    FilteredSourceEvents filtered;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t overrideGeneration = channel_overrides_.filter_generation();
    if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        if (!wait_while_paused(loopSharedRun)) return;
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowTicks = current_transport_ticks();
        publish_drop_queue(nextArrival, 0, false);

        if (seekPending) return;

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        int32_t currentOverrideGeneration = channel_overrides_.filter_generation();
        if (currentRoutingGeneration != routingGeneration || currentOverrideGeneration != overrideGeneration) {
            routingGeneration = currentRoutingGeneration;
            overrideGeneration = currentOverrideGeneration;
            if (has_active_source_filters()) uses_pre_admission_filter_accounting_.store(1);
        }

        if (nextArrival < event_count() && event_ticks(nextArrival) <= nowTicks) {
            int32_t eventIndex = nextArrival++;
            EventView incomingEvent = event_at(eventIndex);
            int64_t arrival = incomingEvent.micros;
            virtualQueue.advance(arrival);
            publish_virtual_queue(virtualQueue);

            if (has_active_source_filters() && mark_new_source_filtered(eventIndex, filtered)) continue;

            CompleteNoteEventKind noteKind = CompleteNoteTracker::classify(incomingEvent);
            if (noteKind == CompleteNoteEventKind::NoteOff && completeNotes.should_suppress_note_off(incomingEvent)) {
                record_virtual_drop(eventIndex);
                continue;
            }

            OverflowPolicy policy = overflow_policy();
            if (policy != OverflowPolicy::DropNewest && policy != OverflowPolicy::DropIncomingCompleteNotes)
                raise("InvalidOperationException", "The selected overflow policy requires Simulate slowdown because it would retract MIDI that the forward-only model has already sent.");
            bool safetyAdmission = policy == OverflowPolicy::DropIncomingCompleteNotes &&
                noteKind != CompleteNoteEventKind::NoteOn;
            update_service_clock(serviceClock, serviceSettings, serviceGeneration);
            ServiceDurationClock admittedClock = serviceClock;
            int64_t service = admittedClock.next_microseconds(incomingEvent);
            bool accepted = virtualQueue.try_admit(arrival, service, safetyAdmission);
            if (!accepted) {
                if (noteKind == CompleteNoteEventKind::NoteOn)
                    completeNotes.record_note_on(incomingEvent, false, policy == OverflowPolicy::DropIncomingCompleteNotes);
                record_virtual_drop(eventIndex);
                publish_virtual_queue(virtualQueue);
                continue;
            }

            serviceClock = admittedClock;

            if (noteKind == CompleteNoteEventKind::NoteOn) completeNotes.record_note_on(incomingEvent, true, false);
            publish_virtual_queue(virtualQueue);
            publish_drop_queue(nextArrival, 0, true);
            dispatch(eventIndex, nowTicks);
            publish_drop_queue(nextArrival, 0, false);
            continue;
        }

        int64_t nowMicroseconds = ticks_to_micros(nowTicks);
        virtualQueue.advance(nowMicroseconds);
        publish_virtual_queue(virtualQueue);
        if (nextArrival >= event_count()) return;
        set_current_lag(0);
        int64_t target = event_ticks(nextArrival);
        publish_channel_state_before_wait(target, nowTicks);
        wait_until(waiter, target, iterationWakeGeneration);
    }
}

void EngineCore::record_virtual_drop(int32_t eventIndex)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        dropped_events_++;
    }
    record_channel_drop(eventIndex);
}

void EngineCore::publish_virtual_queue(const models::ForwardDropQueue& queue)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    virtual_queue_length_ = max64(0, static_cast<int64_t>(queue.occupancy()) - 1);
    virtual_outstanding_events_ = queue.occupancy();
    virtual_maximum_queue_length_ = max64(virtual_maximum_queue_length_, queue.occupancy());
}

// ---------------------------------------------------------------- Per-note interval gate

void EngineCore::run_per_note_interval_gate(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    int64_t interval = processing_microseconds();
    int32_t intervalLimit = interval_polyphony_limit_enabled() ? interval_polyphony_limit()
                                                               : kDefaultIntervalPolyphonyLimit;
    std::unique_ptr<models::PerNoteIntervalGate> gatePointer(new models::PerNoteIntervalGate(interval,
        interval_polyphony_limit_enabled(), intervalLimit));
    models::PerNoteIntervalGate& gate = *gatePointer;
    models::AdaptiveNoteIntervalClock adaptive(interval, scale_note_interval_by_traffic());
    std::vector<EventView> boundaryEvents(128);
    int32_t nextArrival = start_event_index_;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t disableGenerations[16];
    for (int channel = 0; channel < 16; ++channel) disableGenerations[channel] = channel_routing_.disable_generation(channel);
    FilteredSourceEvents sourceFilters;
    bool sourceCompleted = false;

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        if (!wait_while_paused(loopSharedRun)) return;
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowMicroseconds = ticks_to_micros(current_transport_ticks());

        if (seekPending && !sourceCompleted) {
            gate.complete_source(nowMicroseconds);
            add_gate_filtered(gate.take_filtered_event_count());
            sourceCompleted = true;
            end_shared_live_intake();   // the gate takes no more source events; later keys play on MIDI In's own engine
        }

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        if (currentRoutingGeneration != routingGeneration) {
            for (int channel = 0; channel < 16; ++channel) {
                int32_t disabledAt = channel_routing_.disable_generation(channel);
                if (disabledAt == disableGenerations[channel]) continue;
                disableGenerations[channel] = disabledAt;
                int32_t retired = gate.retire_channel(channel, nowMicroseconds);
                for (int32_t index = 0; index < retired; ++index) channel_routing_.record_filtered(channel);
            }
            routingGeneration = currentRoutingGeneration;
            publish_channel_state(true);
        }

        bool didWork = false;
        int32_t examined = 0;
        int64_t batchStarted = now_stamp();
        while (is_playing() && dispatch_suspended_.load() == 0) {
            int64_t localBoundary = gate.next_boundary_microseconds();
            int64_t nextSource = !seekPending && nextArrival < event_count() ? event_micros(nextArrival) : kInt64Max;
            adaptive.complete_if_closed(localBoundary, nextSource);
            int64_t nextBoundary = adaptive.effective_boundary(localBoundary);
            int64_t nextAction = min64(nextBoundary, nextSource);
            if (nextAction > nowMicroseconds) break;

            // Source events exactly on a boundary are admitted before that
            // boundary is resolved; one absolute tick is admitted together.
            if (nextSource <= nextBoundary) {
                int64_t sourceTick = event_at(nextArrival).tick;
                gate.begin_source_tick(sourceTick);
                while (nextArrival < event_count() && event_at(nextArrival).tick == sourceTick) {
                    int32_t eventIndex = nextArrival++;
                    examined++;
                    if (has_active_source_filters() && mark_new_source_filtered(eventIndex, sourceFilters)) continue;
                    EventView midiEvent = event_at(eventIndex);
                    models::PerNoteGateAdmission admission = gate.admit(midiEvent);
                    if (admission == models::PerNoteGateAdmission::NotNote) {
                        publish_structural_due_work(nextArrival, 0, kInt64Max, true, midiEvent.micros,
                            gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                        dispatch_midi_event(midiEvent);
                        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max,
                            gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                    }
                    if (should_retire_worker_at_dispatch_boundary()) return;
                }
                gate.end_source_tick();
                add_gate_filtered(gate.take_filtered_event_count());
            }
            else {
                int32_t count = gate.emit_boundary(nextBoundary, boundaryEvents.data(),
                    static_cast<int32_t>(boundaryEvents.size()));
                adaptive.record_boundary_pass(nextBoundary, count);
                add_gate_filtered(gate.take_filtered_event_count());
                for (int32_t index = 0; index < count; ++index) {
                    // A native send may have been blocked while a transport
                    // boundary was requested; do not emit the rest of the batch.
                    if (should_retire_worker_at_dispatch_boundary()) return;
                    publish_structural_due_work(nextArrival, count - index - 1, nextBoundary, true, nextBoundary,
                        gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                    dispatch_midi_event(boundaryEvents[static_cast<size_t>(index)]);
                    publish_structural_due_work(nextArrival, count - index - 1, nextBoundary, false, kInt64Max,
                        gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                }
                advance_gate_effective_speed_frontier(nextBoundary);
                examined += count > 1 ? count : 1;
            }
            didWork = true;
            nowMicroseconds = ticks_to_micros(current_transport_ticks());
            if (examined >= 2048 || models::wrap_sub(now_stamp(), batchStarted) >= time_.frequency_over_125()) break;
        }

        int64_t nextSourceAfterWork = !seekPending && nextArrival < event_count() ? event_micros(nextArrival) : kInt64Max;
        adaptive.complete_if_closed(gate.next_boundary_microseconds(), nextSourceAfterWork);
        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max, gate.next_boundary_microseconds(),
            gate.next_boundary_output_count());
        if (!seekPending && nextArrival >= event_count() && !sourceCompleted) {
            std::shared_ptr<const PlaybackSong> song;
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                song = song_;
            }
            gate.complete_source(!song ? nowMicroseconds : scaled_duration(song->duration_us));
            add_gate_filtered(gate.take_filtered_event_count());
            sourceCompleted = true;
            end_shared_live_intake();   // the gate takes no more source events; later keys play on MIDI In's own engine
        }
        if ((seekPending || nextArrival >= event_count()) && !gate.has_pending_transitions()) return;

        int64_t targetMicroseconds = adaptive.effective_boundary(gate.next_boundary_microseconds());
        if (!seekPending && nextArrival < event_count())
            targetMicroseconds = min64(targetMicroseconds, event_micros(nextArrival));
        int64_t nowTicks = current_transport_ticks();
        int64_t targetTicks = micros_to_ticks(targetMicroseconds);
        publish_channel_state_before_wait(targetTicks, nowTicks);
        if (!didWork || targetTicks > nowTicks) wait_until(waiter, targetTicks, iterationWakeGeneration);
    }
}

// ---------------------------------------------------------------- Delayed NoteOff

void EngineCore::run_delayed_note_off(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    int64_t interval = processing_microseconds();
    int32_t intervalLimit = interval_polyphony_limit_enabled() ? interval_polyphony_limit()
                                                               : kDefaultIntervalPolyphonyLimit;
    std::unique_ptr<models::DelayedNoteOffGate> gatePointer(new models::DelayedNoteOffGate(interval,
        interval_polyphony_limit_enabled(), intervalLimit));
    models::DelayedNoteOffGate& gate = *gatePointer;
    models::AdaptiveNoteIntervalClock adaptive(interval, scale_note_interval_by_traffic());
    std::vector<EventView> boundaryEvents;
    boundaryEvents.reserve(128);
    int32_t nextArrival = start_event_index_;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t disableGenerations[16];
    for (int channel = 0; channel < 16; ++channel) disableGenerations[channel] = channel_routing_.disable_generation(channel);
    FilteredSourceEvents sourceFilters;
    bool sourceCompleted = false;

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        if (!wait_while_paused(loopSharedRun)) return;
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowMicroseconds = ticks_to_micros(current_transport_ticks());

        if (seekPending && !sourceCompleted) {
            gate.complete_source(nowMicroseconds);
            sourceCompleted = true;
            end_shared_live_intake();   // the gate takes no more source events; later keys play on MIDI In's own engine
        }

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        if (currentRoutingGeneration != routingGeneration) {
            for (int channel = 0; channel < 16; ++channel) {
                int32_t disabledAt = channel_routing_.disable_generation(channel);
                if (disabledAt == disableGenerations[channel]) continue;
                disableGenerations[channel] = disabledAt;
                int32_t retired = gate.retire_channel(channel, nowMicroseconds);
                for (int32_t index = 0; index < retired; ++index) channel_routing_.record_filtered(channel);
            }
            routingGeneration = currentRoutingGeneration;
            publish_channel_state(true);
        }

        bool didWork = false;
        int32_t examined = 0;
        int64_t batchStarted = now_stamp();
        while (is_playing() && dispatch_suspended_.load() == 0) {
            int64_t localBoundary = gate.next_boundary_microseconds();
            int64_t nextSource = !seekPending && nextArrival < event_count() ? event_micros(nextArrival) : kInt64Max;
            adaptive.complete_if_closed(localBoundary, nextSource);
            int64_t nextBoundary = adaptive.effective_boundary(localBoundary);
            int64_t nextAction = min64(nextBoundary, nextSource);
            if (nextAction > nowMicroseconds) break;

            // D-boundary releases win exact-time ties; recovery candidates at
            // the exact R boundary are admitted first.
            bool sourcePrecedesRecovery = nextArrival < event_count() &&
                gate.source_precedes_boundary(event_at(nextArrival), nextBoundary);
            if (nextBoundary < nextSource || (nextBoundary == nextSource && !sourcePrecedesRecovery)) {
                int32_t count = gate.emit_boundary(nextBoundary, boundaryEvents);
                adaptive.record_boundary_pass(nextBoundary, count);
                add_gate_filtered(gate.take_filtered_event_count());
                for (int32_t index = 0; index < count; ++index) {
                    if (should_retire_worker_at_dispatch_boundary()) return;
                    publish_structural_due_work(nextArrival, count - index - 1, nextBoundary, true, nextBoundary,
                        gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                    dispatch_midi_event(boundaryEvents[static_cast<size_t>(index)]);
                    publish_structural_due_work(nextArrival, count - index - 1, nextBoundary, false, kInt64Max,
                        gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                }
                advance_gate_effective_speed_frontier(nextBoundary);
                examined += count > 1 ? count : 1;
            }
            else {
                int32_t eventIndex = nextArrival++;
                examined++;
                if (!has_active_source_filters() || !mark_new_source_filtered(eventIndex, sourceFilters)) {
                    EventView midiEvent = event_at(eventIndex);
                    models::DelayedNoteOffAdmission admission = gate.admit(midiEvent);
                    if (admission == models::DelayedNoteOffAdmission::NotNote) {
                        publish_structural_due_work(nextArrival, 0, kInt64Max, true, midiEvent.micros,
                            gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                        dispatch_midi_event(midiEvent);
                        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max,
                            gate.next_boundary_microseconds(), gate.next_boundary_output_count());
                        if (models::DelayedNoteOffGate::is_note_terminating_control(midiEvent))
                            add_gate_filtered(gate.retire_channel(midiEvent.channel(), midiEvent.micros));
                    }
                }
                if (should_retire_worker_at_dispatch_boundary()) return;
                add_gate_filtered(gate.take_filtered_event_count());
            }
            didWork = true;
            nowMicroseconds = ticks_to_micros(current_transport_ticks());
            if (examined >= 2048 || models::wrap_sub(now_stamp(), batchStarted) >= time_.frequency_over_125()) break;
        }

        int64_t nextSourceAfterWork = !seekPending && nextArrival < event_count() ? event_micros(nextArrival) : kInt64Max;
        adaptive.complete_if_closed(gate.next_boundary_microseconds(), nextSourceAfterWork);
        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max, gate.next_boundary_microseconds(),
            gate.next_boundary_output_count());
        if (!seekPending && nextArrival >= event_count() && !sourceCompleted) {
            std::shared_ptr<const PlaybackSong> song;
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                song = song_;
            }
            gate.complete_source(!song ? nowMicroseconds : scaled_duration(song->duration_us));
            add_gate_filtered(gate.take_filtered_event_count());
            sourceCompleted = true;
            end_shared_live_intake();   // the gate takes no more source events; later keys play on MIDI In's own engine
        }
        if ((seekPending || nextArrival >= event_count()) && !gate.has_pending_transitions()) return;

        int64_t targetMicroseconds = adaptive.effective_boundary(gate.next_boundary_microseconds());
        if (!seekPending && nextArrival < event_count())
            targetMicroseconds = min64(targetMicroseconds, event_micros(nextArrival));
        int64_t nowTicks = current_transport_ticks();
        int64_t targetTicks = micros_to_ticks(targetMicroseconds);
        publish_channel_state_before_wait(targetTicks, nowTicks);
        if (!didWork || targetTicks > nowTicks) wait_until(waiter, targetTicks, iterationWakeGeneration);
    }
}

// ---------------------------------------------------------------- Note start rate gate

void EngineCore::run_note_attack_limit(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    std::unique_ptr<models::MusicalAttackRateLimiter> limiterPointer(
        new models::MusicalAttackRateLimiter(events_per_second()));
    models::MusicalAttackRateLimiter& limiter = *limiterPointer;
    std::vector<EventView> emissions;
    emissions.reserve(128);
    int32_t nextArrival = start_event_index_;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t disableGenerations[16];
    for (int channel = 0; channel < 16; ++channel) disableGenerations[channel] = channel_routing_.disable_generation(channel);
    FilteredSourceEvents sourceFilters;

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        if (!wait_while_paused(loopSharedRun)) return;
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowMicroseconds = ticks_to_micros(current_transport_ticks());

        if (seekPending) return;

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        if (currentRoutingGeneration != routingGeneration) {
            for (int channel = 0; channel < 16; ++channel) {
                int32_t disabledAt = channel_routing_.disable_generation(channel);
                if (disabledAt == disableGenerations[channel]) continue;
                disableGenerations[channel] = disabledAt;
                limiter.retire_channel(channel);
            }
            routingGeneration = currentRoutingGeneration;
            publish_channel_state(true);
        }

        bool didWork = false;
        int32_t examined = 0;
        int64_t batchStarted = now_stamp();
        while (nextArrival < event_count() && is_playing() && dispatch_suspended_.load() == 0 &&
            event_micros(nextArrival) <= nowMicroseconds) {
            int64_t sourceTick = event_at(nextArrival).tick;
            int64_t sourceTime = event_micros(nextArrival);
            limiter.begin_source_tick(sourceTick);
            while (nextArrival < event_count() && event_at(nextArrival).tick == sourceTick) {
                int32_t eventIndex = nextArrival++;
                examined++;
                if (has_active_source_filters() && mark_new_source_filtered(eventIndex, sourceFilters)) continue;
                limiter.admit(event_at(eventIndex));
            }
            int32_t count = limiter.end_source_tick(emissions);
            int64_t rejected = limiter.take_rejected_attacks();
            int64_t suppressed = limiter.take_suppressed_releases();
            add_musical_limit_exclusions(rejected, suppressed);
            for (int32_t index = 0; index < count; ++index) {
                if (should_retire_worker_at_dispatch_boundary()) return;
                publish_structural_due_work(nextArrival, count - index - 1, sourceTime, true, sourceTime, kInt64Max, 0);
                dispatch_midi_event(emissions[static_cast<size_t>(index)]);
                publish_structural_due_work(nextArrival, count - index - 1, sourceTime, false, kInt64Max, kInt64Max, 0);
            }
            advance_gate_effective_speed_frontier(sourceTime);
            didWork = true;
            nowMicroseconds = ticks_to_micros(current_transport_ticks());
            if (examined >= 2048 || models::wrap_sub(now_stamp(), batchStarted) >= time_.frequency_over_125()) break;
        }
        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max, kInt64Max, 0);
        if (nextArrival >= event_count()) {
            limiter.complete_source();
            return;
        }
        int64_t nowTicks = current_transport_ticks();
        int64_t targetTicks = micros_to_ticks(event_micros(nextArrival));
        publish_channel_state_before_wait(targetTicks, nowTicks);
        if (!didWork || targetTicks > nowTicks) wait_until(waiter, targetTicks, iterationWakeGeneration);
    }
}

// ---------------------------------------------------------------- Output rate gate

void EngineCore::run_output_rate_limit(platform::Waiter& waiter)
{
    std::unique_ptr<models::OutputRateGate> gate(new models::OutputRateGate(events_per_second(), 1000000));
    active_output_rate_gate_.store(gate.get());
    try {
        run_output_rate_limit_body(waiter, *gate);
    }
    catch (...) {
        models::OutputRateGate* expected = gate.get();
        active_output_rate_gate_.compare_exchange_strong(expected, nullptr);
        throw;
    }
    models::OutputRateGate* expected = gate.get();
    active_output_rate_gate_.compare_exchange_strong(expected, nullptr);
}

void EngineCore::run_output_rate_limit_body(platform::Waiter& waiter, models::OutputRateGate& gate)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    std::vector<EventView> emissions;
    emissions.reserve(128);
    int32_t nextArrival = start_event_index_;
    int32_t routingGeneration = channel_routing_.filter_generation();
    int32_t disableGenerations[16];
    for (int channel = 0; channel < 16; ++channel) disableGenerations[channel] = channel_routing_.disable_generation(channel);
    FilteredSourceEvents sourceFilters;

    while (is_active()) {
        int32_t iterationWakeGeneration = wake_generation();
        apply_pending_channel_controls();
        if (!wait_while_paused(loopSharedRun)) return;
        bool seekPending = has_preserved_seek_request();
        if (!seekPending) apply_pending_state_chase();
        apply_pending_overrides();
        int64_t nowMicroseconds = ticks_to_micros(current_transport_ticks());

        if (seekPending) return;

        int32_t currentRoutingGeneration = channel_routing_.filter_generation();
        if (currentRoutingGeneration != routingGeneration) {
            for (int channel = 0; channel < 16; ++channel) {
                int32_t disabledAt = channel_routing_.disable_generation(channel);
                if (disabledAt == disableGenerations[channel]) continue;
                disableGenerations[channel] = disabledAt;
                gate.retire_channel(channel);
            }
            routingGeneration = currentRoutingGeneration;
            publish_channel_state(true);
        }

        bool didWork = false;
        int32_t examined = 0;
        int64_t batchStarted = now_stamp();
        while (nextArrival < event_count() && is_playing() && dispatch_suspended_.load() == 0 &&
            event_micros(nextArrival) <= nowMicroseconds) {
            int64_t sourceTick = event_at(nextArrival).tick;
            int64_t sourceTime = event_micros(nextArrival);
            gate.begin_source_tick(sourceTick);
            while (nextArrival < event_count() && event_at(nextArrival).tick == sourceTick) {
                int32_t eventIndex = nextArrival++;
                examined++;
                if (has_active_source_filters() && mark_new_source_filtered(eventIndex, sourceFilters)) continue;
                gate.admit(event_at(eventIndex));
            }
            int32_t count = gate.end_source_tick(emissions, ticks_to_micros(now_stamp()));
            int64_t rejected = gate.take_rejected_attacks();
            int64_t suppressed = gate.take_suppressed_releases();
            int64_t other = gate.take_rejected_other_messages();
            add_output_rate_exclusions(rejected, suppressed, other);
            for (int32_t index = 0; index < count; ++index) {
                if (should_retire_worker_at_dispatch_boundary()) return;
                publish_structural_due_work(nextArrival, count - index - 1, sourceTime, true, sourceTime, kInt64Max, 0);
                dispatch_midi_event(emissions[static_cast<size_t>(index)]);
                publish_structural_due_work(nextArrival, count - index - 1, sourceTime, false, kInt64Max, kInt64Max, 0);
            }
            advance_gate_effective_speed_frontier(sourceTime);
            didWork = true;
            nowMicroseconds = ticks_to_micros(current_transport_ticks());
            if (examined >= 2048 || models::wrap_sub(now_stamp(), batchStarted) >= time_.frequency_over_125()) break;
        }
        publish_structural_due_work(nextArrival, 0, kInt64Max, false, kInt64Max, kInt64Max, 0);
        if (nextArrival >= event_count()) {
            gate.complete_source();
            int64_t rejected = gate.take_rejected_attacks();
            int64_t suppressed = gate.take_suppressed_releases();
            int64_t other = gate.take_rejected_other_messages();
            add_output_rate_exclusions(rejected, suppressed, other);
            return;
        }
        int64_t nowTicks = current_transport_ticks();
        int64_t targetTicks = micros_to_ticks(event_micros(nextArrival));
        publish_channel_state_before_wait(targetTicks, nowTicks);
        if (!didWork || targetTicks > nowTicks) wait_until(waiter, targetTicks, iterationWakeGeneration);
    }
}

void EngineCore::add_musical_limit_exclusions(int64_t rejectedAttacks, int64_t suppressedReleases)
{
    if (rejectedAttacks == 0 && suppressedReleases == 0) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    musical_limit_rejected_attacks_ += rejectedAttacks;
    musical_limit_suppressed_releases_ += suppressedReleases;
}

void EngineCore::add_output_rate_exclusions(int64_t rejectedAttacks, int64_t suppressedReleases,
    int64_t rejectedOtherMessages)
{
    if (rejectedAttacks == 0 && suppressedReleases == 0 && rejectedOtherMessages == 0) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    output_rate_rejected_attacks_ += rejectedAttacks;
    output_rate_suppressed_releases_ += suppressedReleases;
    output_rate_rejected_other_messages_ += rejectedOtherMessages;
}

void EngineCore::add_gate_filtered(int64_t count)
{
    if (count == 0) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    gate_filtered_events_ += count;
}

void EngineCore::advance_gate_effective_speed_frontier(int64_t sourceMicroseconds)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    int64_t duration = !song_ ? sourceMicroseconds : scaled_duration(song_->duration_us);
    int64_t resolved = min64(sourceMicroseconds, duration);
    if (resolved > effective_speed_frontier_microseconds_) effective_speed_frontier_microseconds_ = resolved;
}

// ---------------------------------------------------------------- dispatch

void EngineCore::dispatch(int32_t eventIndex, int64_t actualTransportTicks)
{
    int64_t providerSendStart;
    int64_t providerSendEnd;
    dispatch(eventIndex, actualTransportTicks, providerSendStart, providerSendEnd);
}

void EngineCore::dispatch(int32_t eventIndex, int64_t, int64_t& providerSendStart, int64_t& providerSendEnd)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        published_in_service_event_ = eventIndex;
    }
    dispatch_midi_event(event_at(eventIndex), providerSendStart, providerSendEnd);
}

void EngineCore::dispatch_midi_event(const EventView& midiEvent)
{
    int64_t providerSendStart;
    int64_t providerSendEnd;
    dispatch_midi_event(midiEvent, providerSendStart, providerSendEnd);
}

void EngineCore::dispatch_midi_event(const EventView& midiEvent, int64_t& providerSendStart, int64_t& providerSendEnd)
{
    // "Preserve playback queue" switched on since this run began: its Pause keeps this loop and what waits in it. A
    // message a full output gave back unsent at that Pause is sent when playing goes on (Drop and the gates lost it).
    const int gateChannel = gate_forgets_silenced_notes() ? midiEvent.channel() : -1;
    const int32_t disabledBefore = gateChannel >= 0 ? channel_routing_.disable_generation(gateChannel) : 0;
    for (;;) {
        if (filter_rest_of_batch_ && channel_routing_.should_filter(midiEvent)) {
            channel_routing_.record_filtered(midiEvent.channel());
            providerSendStart = providerSendEnd = current_transport_ticks();
            return;
        }
        send_scheduled_event(midiEvent, channel_monitoring_enabled_.load() != 0, providerSendStart, providerSendEnd);
        if (!preserve_playback_queue_on_pause_seek() || !last_send_refused_on_release()) break;
        undo_refused_rule();   // sent again below: its rule is applied anew
        if (!wait_out_preserved_pause()) break;
        // switched off and on during the Pause: the gate forgets this note, so its end is this silencing.
        if (gateChannel >= 0 && channel_routing_.disable_generation(gateChannel) != disabledBefore)
            unsent_silences_.fetch_or(1 << gateChannel);
    }
    count_dispatched(midiEvent);
    if (channel_overrides_.any_changes()) { count_rewritten(); send_forced_after_song_reset(midiEvent); }
}

// Wait mode's event in service. A message that came back refused because Stop or Pause released the
// output's wait is not sent, so it is not counted either (it is sent, and counted, when playing goes on or at a restart).
bool EngineCore::dispatch_unless_refused_on_release(int32_t eventIndex)
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        published_in_service_event_ = eventIndex;
    }
    const EventView& midiEvent = event_at(eventIndex);
    int64_t providerSendStart;
    int64_t providerSendEnd;
    send_scheduled_event(midiEvent, channel_monitoring_enabled_.load() != 0, providerSendStart, providerSendEnd);
    if (last_send_refused_on_release()) { undo_refused_rule(); return false; }
    count_dispatched(midiEvent);
    if (channel_overrides_.any_changes()) { count_rewritten(); send_forced_after_song_reset(midiEvent); }
    return true;
}

void EngineCore::count_dispatched(const EventView& midiEvent)
{
    int64_t actualUs = ticks_to_micros(current_transport_ticks());
    int64_t lag = max64(0, models::wrap_sub(actualUs, midiEvent.micros));
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        processed_events_++;
        last_dispatched_microseconds_ = midiEvent.micros;
        current_lag_microseconds_ = lag;
        if (lag > maximum_lag_microseconds_) maximum_lag_microseconds_ = lag;
    }
    publish_channel_state(false);
}

void EngineCore::dispatch_immediate_range(int32_t& nextIndex, int32_t endExclusive, int64_t transportAtBatchStart,
    const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, int64_t stampAtTransport)
{
    dispatch_immediate_burst(nextIndex, endExclusive, transportAtBatchStart, nullptr, nullptr, serviceSettings, false,
        false, stampAtTransport);
}

void EngineCore::dispatch_immediate_filtered_range(int32_t& nextIndex, int32_t endExclusive,
    int64_t transportAtBatchStart, FilteredSourceEvents& filtered, int64_t& eligiblePending,
    const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, bool classifySourceAtDispatch,
    bool keepRefusedOnRelease, int64_t stampAtTransport)
{
    dispatch_immediate_burst(nextIndex, endExclusive, transportAtBatchStart, &filtered, &eligiblePending,
        serviceSettings, classifySourceAtDispatch, keepRefusedOnRelease, stampAtTransport);
}

bool EngineCore::last_send_refused_on_release()
{
    return dispatch_suspended_.load() != 0 && output_ != nullptr && output_->take_refused_on_release();
}

// Sends the events that are already due, back to back (register entry DD-065). Per event the loop does only what
// must happen per event: the stop/settings checks, the filter check, one relaxed store of the event being sent (the
// published "in service" state), and the send itself. The clock is read once per group of up to 16 events, not once
// per event: after each group the loop computes the lag (current: of the group's last event; maximum: of its first,
// the oldest, both measured at the end of the group, so never smaller than with a read per event and larger by at
// most the group's duration), and decides the size of the next group from how long this one took. A group is meant
// to last about 2 microseconds: a fast output gives groups of 16, a slow device (tens of microseconds per call) gives
// groups of one, which is exactly the former per-event behaviour (the lock-step harness's outputs take 320
// microseconds of virtual time per message, so there every group is one event). The burst still ends after 2048
// events or 8 ms.
namespace {
std::atomic<int32_t> g_testSendGroupMax{EngineCore::kDefaultSendGroupMax};
}

void EngineCore::set_test_pause_restart_delay_ms(int32_t value)
{
    test_pause_restart_delay_ms_.store(value < 0 ? 0 : (value > 5000 ? 5000 : value), std::memory_order_relaxed);
}

void EngineCore::set_test_exit_release_delay_ms(int32_t value)
{
    g_testExitReleaseDelayMs.store(value < 0 ? 0 : (value > 5000 ? 5000 : value), std::memory_order_relaxed);
}

// the test-only engine catch-up setting (engine_catchup.h); 0 = off, the default.
namespace {
std::atomic<int32_t> g_testCatchupPercent{0};
std::atomic<int32_t> g_testCatchupMaxMs{1000};
}

void set_test_engine_catchup(int percent, int max_ms)
{
    g_testCatchupPercent.store(percent < 0 ? 0 : percent > 100 ? 100 : percent, std::memory_order_relaxed);
    g_testCatchupMaxMs.store(max_ms < 0 ? 0 : max_ms > 5000 ? 5000 : max_ms, std::memory_order_relaxed);
}
int test_engine_catchup_percent() { return g_testCatchupPercent.load(std::memory_order_relaxed); }
int test_engine_catchup_max_ms() { return g_testCatchupMaxMs.load(std::memory_order_relaxed); }

void EngineCore::set_test_send_group_max(int32_t value)
{
    g_testSendGroupMax.store(value < 1 ? 1 : (value > kSendGroupMaxLimit ? kSendGroupMaxLimit : value),
        std::memory_order_relaxed);
}

int32_t EngineCore::test_send_group_max()
{
    return g_testSendGroupMax.load(std::memory_order_relaxed);
}

static std::atomic<bool> g_testOneClockRead{ false };   // test switch, off unless set
// Tests only: bursts that started at the song clock's reading. Written by the burst with a plain 32-bit load and store
// (no locked instruction; exact while one engine sends at a time, as in the tests), only with the switch on.
static std::atomic<int32_t> g_testOneClockReadsReused{ 0 };

void EngineCore::set_test_one_clock_read(bool on)
{
    g_testOneClockRead.store(on, std::memory_order_relaxed);
}

bool EngineCore::test_one_clock_read()
{
    return g_testOneClockRead.load(std::memory_order_relaxed);
}

int32_t EngineCore::test_one_clock_reads_reused()
{
    return g_testOneClockReadsReused.load(std::memory_order_relaxed);
}

void set_test_one_clock_read(bool on) { EngineCore::set_test_one_clock_read(on); }

void EngineCore::dispatch_immediate_burst(int32_t& nextIndex, int32_t endExclusive, int64_t transportAtBatchStart,
    FilteredSourceEvents* filtered, int64_t* eligiblePending,
    const std::shared_ptr<const ServiceDurationSettings>& serviceSettings, bool classifySourceAtDispatch,
    bool keepRefusedOnRelease, int64_t stampAtTransport)
{
    const int32_t chunkSize = 2048;
    const int32_t maximumGroup = test_send_group_max();   // 16 unless a measuring tool or test changed it
    // (test switch; the caller passes a stamp only with it on): the stopwatch starts at the clock reading
    // the song clock (transportAtBatchStart) was taken at, instead of a second reading here. Its consequences, all
    // within the time between that reading and this point (the worker's bookkeeping, microseconds): the lag figures
    // count from the song clock's own reading (before, they left that time out); the 8 ms limit counts from it (a
    // burst ends that much sooner at most); the first group's time includes it (the next group's size can come out
    // smaller, never larger). Not with the Output-paced timeline on: there the first group's time is held back from
    // the song clock, and that bookkeeping time would be held back with it at every burst. Such a burst reads as
    // before and is paced as before. A burst that reused the stamp counts as one that started with pacing off, also if
    // pacing is switched on during it: its messages then take their own holds, as in any such burst.
    const bool reusedStamp = stampAtTransport != kNoClockStamp && output_paced_timeline_.load() == 0;
    int64_t stopwatchAtBatchStart = reusedStamp ? stampAtTransport : now_stamp();
    if (reusedStamp) g_testOneClockReadsReused.store(g_testOneClockReadsReused.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (nextIndex >= endExclusive || dispatch_suspended_.load() != 0) return;
    // Drop asks only at a Pause that keeps this loop (Preserve switched on during the song); with it off a refusal is a drop.
    auto keepRefused = [&] { return keepRefusedOnRelease || (dispatch_suspended_.load() != 0 && preserve_playback_queue_on_pause_seek()); };
    // the 98 MIDI Out timing log's probe (send_timing_probe.h); null unless --midiout-log installed it.
    SendDueProbe dueProbe = g_send_due_probe.load(std::memory_order_relaxed);
    int64_t dueOffset = 0;
    if (dueProbe != nullptr && !send_due_offset(dueOffset)) dueProbe = nullptr;
    const int64_t burstLimitTicks = time_.frequency_over_125();                         // 8 ms
    const int64_t groupBudgetTicks = max64(1, time_.frequency_over_500000());           // about 2 microseconds
    int32_t examined = 0;
    int32_t sent = 0;
    int64_t lastTimeline = 0;
    int64_t currentLag = 0;
    int64_t maximumLag = 0;
    bool trackChannels = channel_monitoring_enabled_.load() != 0;
    // Channel rules look at each message (send_burst_event); without them nothing below does.
    burst_ruled_ = channel_overrides_.any_rules();
    rewritten_channel_ = -1;
    left_out_ = false;
    bool inlineSends = !trackChannels && !burst_ruled_;
    // Without an observer or a derived (routed) event view, an event is sent straight from its stored form; otherwise
    // it is decoded to an EventView first, as before. Channel monitoring no longer forces the decoded form: what the
    // monitor records is taken from the stored form too (DD-092).
    const bool direct = !send_observer_ && events_.is_compact();
    // With channel monitoring on, the group's sends are recorded together when the group closes: one tracker lock per
    // group instead of one per message, and the monitor's publication check uses the group's clock reading instead of
    // reading the clock before every send (DD-092). A group holds at most `maximumGroup` sends.
    ChannelStateTracker::SentRecord sentRecords[kSendGroupMaxLimit];
    int32_t sentRecordCount = 0;
    uint32_t settingsGeneration = settings_generation() - 1;   // the first event compares the pointers itself
    bool burstOpen = false;
    int32_t groupLimit = 1;
    int32_t inGroup = 0;
    int64_t groupFirstTimeline = 0;
    // the group's first and last sends; their intended times are read when the group closes (all a
    // group's sends but these two need no time, unless channel monitoring records them).
    int32_t groupFirstIndex = 0;
    int32_t lastIndex = 0;
    int64_t previousStamp = stopwatchAtBatchStart;
    // (project decision of 12-10: the Output-paced timeline "is slower enabled than disabled, setting an allowance makes
    // it much furthermore slower, although I expected the performance of the alternative timeline mode to be identical
    // to the main timeline mode"; sendwhy-1210.md Q-C: a hold around every message cost 2 locks and 2 clock readings
    // per message and switched the inline send off). A group of more than one message (so an output that takes each
    // within about 2 microseconds) is paced once, when it closes: its channel messages take no hold; then the song
    // clock is held back by what the group took (None), or by the part of that by which its last message is later
    // than the allowance, which is nothing, and costs nothing, while the output keeps up. A group of one message of a
    // slow or blocking output keeps the hold around the message, so the clock stands still during a long call exactly
    // as before. A burst's first message is paced with its group, without a hold, when the last burst ended with the
    // output fast (burst_output_fast_); should that one message take long after all, the song is held back by its
    // time right after it instead of during it, and the following messages hold again. SysEx and forced values hold
    // on their own inside a group; what they held is not counted twice (the engine's sum of shifts tells).
    const bool paced = !reusedStamp && output_paced_timeline_.load() != 0;
    const int64_t pacedSlipAtBurstStart = paced ? output_paced_slip_total_.load(std::memory_order_relaxed) : 0;
    int64_t pacedSlipAtGroupStart = pacedSlipAtBurstStart;
    bool groupPaced = paced && burst_output_fast_;   // the current group is paced when it closes
    burst_group_paced_ = groupPaced;
    auto recordGroup = [&]() {
        if (sentRecordCount == 0) return;
        int32_t count = sentRecordCount;
        sentRecordCount = 0;
        channel_state_.record_successful_batch(sentRecords, count);
    };
    auto closeGroup = [&]() -> int64_t {
        // (called only with inGroup > 0: both indexes belong to this group)
        groupFirstTimeline = event_micros(groupFirstIndex);
        lastTimeline = groupFirstIndex == lastIndex ? groupFirstTimeline : event_micros(lastIndex);
        recordGroup();
        int64_t stamp = now_stamp();
        int64_t elapsedTicks = models::wrap_sub(stamp, stopwatchAtBatchStart);
        int64_t actualMicroseconds = ticks_to_micros(models::wrap_add(transportAtBatchStart, elapsedTicks));
        currentLag = max64(0, models::wrap_sub(actualMicroseconds, lastTimeline));
        int64_t oldestLag = max64(0, models::wrap_sub(actualMicroseconds, groupFirstTimeline));
        if (oldestLag > maximumLag) maximumLag = oldestLag;
        if (currentLag > maximumLag) maximumLag = currentLag;
        int64_t groupTicks = max64(1, models::wrap_sub(stamp, previousStamp));
        if (paced) {
            const int64_t total = output_paced_slip_total_.load(std::memory_order_relaxed);
            if (groupPaced) {
                // What the group took, less what holds inside it (a SysEx, a forced value) already held back.
                int64_t slip = max64(0, models::wrap_sub(models::wrap_sub(stamp, previousStamp), models::wrap_sub(total, pacedSlipAtGroupStart)));
                const int64_t allowance = slip > 0 ? output_paced_allowance_us_.load(std::memory_order_relaxed) : 0;
                if (allowance > 0) {
                    // An estimate without the lock of the song clock now: the burst's start plus the time since, less
                    // what this burst held back so far. It can be too high (a former slip's floor in the burst's start
                    // reading), hardly too low; the exact amount is worked out under the lock, and only when this says
                    // the allowance is exceeded.
                    const int64_t heldInBurst = models::wrap_sub(total, pacedSlipAtBurstStart);
                    const int64_t songMicroseconds = heldInBurst == 0 ? actualMicroseconds
                        : ticks_to_micros(models::wrap_sub(models::wrap_add(transportAtBatchStart, elapsedTicks), heldInBurst));
                    if (models::wrap_sub(models::wrap_sub(songMicroseconds, lastTimeline), allowance) <= 0) slip = 0;
                }
                if (slip > 0) {
                    apply_output_paced_group_slip(slip, allowance > 0 ? event_ticks(lastIndex) : kNoPacedEventTicks);
                    pacedSlipAtGroupStart = output_paced_slip_total_.load(std::memory_order_relaxed);
                }
                else pacedSlipAtGroupStart = total;
            }
            else pacedSlipAtGroupStart = total;
        }
        previousStamp = stamp;
        // both operands are non-negative and usually small, so a 32-bit division gives the same
        // quotient without the 64-bit one; a 32-bit build's 64-bit division is a library call.)
        const int64_t budget = static_cast<int64_t>(inGroup) * groupBudgetTicks;
        int64_t wanted = budget < groupTicks ? 0
            : (budget <= 0xFFFFFFFFll && groupTicks <= 0xFFFFFFFFll)
                ? static_cast<int64_t>(static_cast<uint32_t>(budget) / static_cast<uint32_t>(groupTicks))
                : budget / groupTicks;
        groupLimit = wanted < 1 ? 1 : (wanted > maximumGroup ? maximumGroup : static_cast<int32_t>(wanted));
        groupPaced = paced && groupLimit > 1;
        burst_group_paced_ = groupPaced;
        inGroup = 0;
        if (trackChannels) publish_channel_state_at(stamp, false);
        return elapsedTicks;
    };
    auto finish = [&] {
        if (sent > 0) burst_output_fast_ = groupLimit > 1;   // for the next burst's first message)
        if (sent > 0 || burstOpen) {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (sent > 0) {
                processed_events_ += sent;
                last_dispatched_microseconds_ = lastTimeline;
                current_lag_microseconds_ = currentLag;
                if (maximumLag > maximum_lag_microseconds_) maximum_lag_microseconds_ = maximumLag;
            }
            if (burstOpen) end_immediate_burst_locked();
        }
        publish_channel_state(false);
    };
    // DD-110: the output may guard its calls once for the whole burst (at most 2048 sends or 8 ms) instead of once
    // per message; the batch ends before the bookkeeping below, which takes the engine lock.
    bool batching = output_ != nullptr;
    if (batching) output_->begin_send_batch();
    // (option 1): an output that places messages by their due times (SVMS) gets them for this batch, with none
    // of the shortcuts below (they cannot carry a time). Not while the transport is held by output pacing (no due time then).
    burst_timed_ = batching && direct && output_->takes_due_times() && send_due_offset(burst_due_offset_);
    // asked right after the batch starts (an output that collects in a batch says null).
    burst_direct_entry_ = batching && direct && !burst_timed_ ? output_->direct_short_entry() : nullptr;
    // the second form (the direct WinMM output's driver call), only when the first said null.
    burst_direct_call_.function = nullptr;
    if (batching && direct && !burst_timed_ && burst_direct_entry_ == nullptr) ask_burst_direct_call();
    // the group hand-over, only for an output that asks for it and offered neither shortcut above, and
    // only when every message of the burst is sent from its stored form with nothing to decide per message here: no
    // filter decided at the send, no forced values (they follow a song's reset at once). Whether a message may go in
    // a group is decided again at each group (sendGroup below).
    const bool groupSends = batching && direct && !burst_timed_ && burst_direct_entry_ == nullptr && burst_direct_call_.function == nullptr &&
        !(filtered != nullptr && classifySourceAtDispatch) && output_->takes_short_groups();
    // Hands the messages from `eventIndex` on that would be this send group's next ones to the output in one call.
    // Returns 0 when this message goes the ordinary way (fewer than two to hand over, or the output took none),
    // otherwise how many the output finished: the caller counts those exactly as it counts single sends. `failed`:
    // the message after those failed (the status is in send_failure_).
    uint32_t groupWords[kSendGroupMaxLimit];
    uint32_t groupOffered = 0;   // the size of the group in the output's hands (for a call that throws)
    auto sendGroup = [&](int32_t eventIndex, uint32_t& processed, bool& failed) -> bool {
        // the MIDI Out timing probe is called after each single send only; with one active, send singly.
        if (dueProbe != nullptr) return false;
        int32_t room = groupLimit - inGroup;
        if (room > chunkSize - examined + 1) room = chunkSize - examined + 1;
        if (room > endExclusive - eventIndex) room = endExclusive - eventIndex;
        if (room < 2) return false;
        // The same conditions as the two shortcuts above, and no rate gate (it records the time of every send) and
        // no forced values and no channel rules.
        if (!(groupPaced || output_paced_timeline_.load() == 0) || behind_yield_on_.load(std::memory_order_relaxed) != 0 ||
            active_output_rate_gate_.load() != nullptr || channel_overrides_.any_changes()) return false;
        static const uint32_t kInlineMask[4] = { 0u, 0xFFu, 0xFFFFu, 0xFFFFFFu };
        const bool anyFiltered = filtered != nullptr && filtered->any();
        uint32_t count = 0;
        for (int32_t index = eventIndex; count < static_cast<uint32_t>(room); ++index) {
            // The group ends before a filtered event, a SysEx, a meta event or a message without data: the loop
            // handles each of those as it always did, after this group has been handed over.
            if (count != 0 && anyFiltered && filtered->contains(index)) break;
            const uint32_t word = events_.store->records.word_at(index);
            const uint32_t code = word & 0xFFu;
            if (code < 0x80u || code == 0xF0u || code == 0xF7u) break;
            const int length = (detail::kWordMetadata.value[code] >> RecordMessage::kLengthShift) & 3;
            if (length == 0) break;
            groupWords[count++] = word & kInlineMask[length];
        }
        if (count < 2) return false;
        groupOffered = count;
        failed = !output_->try_send_short_group(groupWords, count, processed, send_failure_);   // (may throw: `processed` is right then too)
        if (processed >= count) { processed = count; failed = false; }
        return processed != 0 || failed;
    };
    // Counts `count` finished messages from `first` on exactly as the loop below counts single sends.
    auto countGroup = [&](int32_t first, uint32_t count) {
        if (count == 0) return;
        const int32_t n = static_cast<int32_t>(count);
        if (trackChannels) {
            for (int32_t i = 0; i < n; ++i)
                sentRecords[sentRecordCount++] = ChannelStateTracker::sent_record(events_.store->records.message_at(first + i), events_.store->records.micros_at(first + i));
        }
        if (eligiblePending != nullptr && *eligiblePending > 0) *eligiblePending -= *eligiblePending < n ? *eligiblePending : n;
        if (inGroup == 0) groupFirstIndex = first;
        lastIndex = first + n - 1;
        sent += n;
        inGroup += n;
    };
    auto endBatch = [&] {
        burst_direct_entry_ = nullptr;
        burst_direct_call_.function = nullptr;
        burst_timed_ = false;
        burst_group_paced_ = false;   // (the local groupPaced still paces the group that is closed after the batch)
        if (!batching) return;
        batching = false;
        output_->end_send_batch();
    };
    try {
        while (nextIndex < endExclusive && examined < chunkSize) {
            // A native call can remain blocked while Stop, Seek, or Pause is
            // requested; observe that before every subsequent send.
            if (dispatch_suspended_.load() != 0) break;
            // A new settings object is noticed by its generation number; the pointer comparison confirms it.
            if (settings_generation() != settingsGeneration) {
                if (settings() != serviceSettings) break;
                settingsGeneration = settings_generation();
            }
            int32_t eventIndex = nextIndex++;
            examined++;
            if (filtered != nullptr) {
                if (classifySourceAtDispatch) {
                    if (mark_source_filtered(eventIndex, *filtered)) continue;
                }
                else if (filtered->any() && filtered->contains(eventIndex)) continue;
            }
            if (!burstOpen) {
                begin_immediate_burst(nextIndex, eventIndex);
                burstOpen = true;
            }
            else burst_event_.store(eventIndex, std::memory_order_relaxed);
            // the provider's entry point inline when send_burst_event would do only that (a channel or
            // system message, no paced hold, no yield, no channel record): the same message, without the call per message.
            bool sentInline = false;
            if (burst_direct_entry_ != nullptr && inlineSends) {
                const uint32_t word = events_.store->records.word_at(eventIndex);
                const uint32_t code = word & 0xFFu;
                if (code >= 0x80u && code != 0xF0u && code != 0xF7u && (groupPaced || output_paced_timeline_.load() == 0)
                    && behind_yield_on_.load(std::memory_order_relaxed) == 0) {
                    static const uint32_t kInlineMask[4] = { 0u, 0xFFu, 0xFFFFu, 0xFFFFFFu };
                    const int length = (detail::kWordMetadata.value[code] >> RecordMessage::kLengthShift) & 3;
                    if (length != 0) burst_direct_entry_(word & kInlineMask[length]);   // v1 returns before the send for a message without data
                    if (active_output_rate_gate_.load() != nullptr)
                        record_output_rate_dispatch(event_at(eventIndex), ticks_to_micros(now_stamp()), false);
                    sentInline = true;
                }
            }
            // the same for an output that gave the call form (direct WinMM): the driver's entry point inline;
            // a close asked for, a busy driver or an error take the output's ordinary route for that message.
            else if (burst_direct_call_.function != nullptr && inlineSends) {
                const uint32_t word = events_.store->records.word_at(eventIndex);
                const uint32_t code = word & 0xFFu;
                if (code >= 0x80u && code != 0xF0u && code != 0xF7u && (groupPaced || output_paced_timeline_.load() == 0)
                    && behind_yield_on_.load(std::memory_order_relaxed) == 0) {
                    static const uint32_t kInlineMask[4] = { 0u, 0xFFu, 0xFFFFu, 0xFFFFFFu };
                    const int length = (detail::kWordMetadata.value[code] >> RecordMessage::kLengthShift) & 3;
                    if (length != 0) send_by_direct_call(word & kInlineMask[length]);   // v1 returns before the send for a message without data
                    if (active_output_rate_gate_.load() != nullptr)
                        record_output_rate_dispatch(event_at(eventIndex), ticks_to_micros(now_stamp()), false);
                    sentInline = true;
                }
            }
            // this message and the ones that would follow it in this send group, in one call to an output
            // that takes groups. What the output finished is counted as the single sends below are; a message that came
            // back refused, failed or threw is treated as that single send would be.
            if (!sentInline && groupSends) {
                uint32_t done = 0;
                bool failed = false;
                bool grouped = false;
                groupOffered = 0;
                try { grouped = sendGroup(eventIndex, done, failed); }
                catch (...) {
                    // As a single send that throws: the messages before it are counted, the place is after it.
                    if (done >= groupOffered) done = groupOffered == 0 ? 0 : groupOffered - 1;
                    countGroup(eventIndex, done);
                    burst_event_.store(eventIndex + static_cast<int32_t>(done), std::memory_order_relaxed);
                    nextIndex = eventIndex + static_cast<int32_t>(done) + 1;
                    throw;
                }
                if (grouped) {
                    const int32_t n = static_cast<int32_t>(done);
                    if (!failed && keepRefused() && last_send_refused_on_release()) {
                        // as below: the last message the output looked at came back refused.
                        countGroup(eventIndex, done - 1);
                        nextIndex = eventIndex + n - 1;
                        burst_event_.store(nextIndex, std::memory_order_relaxed);
                        break;
                    }
                    countGroup(eventIndex, done);
                    if (failed) {
                        burst_event_.store(eventIndex + n, std::memory_order_relaxed);
                        nextIndex = eventIndex + n + 1;
                        check_output(send_failure_);   // throws, as after a single send that failed
                        countGroup(eventIndex + n, 1);
                    }
                    else {
                        burst_event_.store(eventIndex + n - 1, std::memory_order_relaxed);
                        nextIndex = eventIndex + n;
                    }
                    examined += nextIndex - (eventIndex + 1);
                    if (inGroup >= groupLimit && closeGroup() >= burstLimitTicks) break;
                    continue;
                }
            }
            if (!sentInline) send_burst_event(eventIndex, direct, trackChannels ? &sentRecords[sentRecordCount] : nullptr);
            if (keepRefused() && last_send_refused_on_release()) {
                // Stop or Pause released the output's wait and this message came back refused: it is
                // not sent (not recorded, still pending), and the published place stays on it for a restart.
                nextIndex = eventIndex;
                undo_refused_rule();
                break;
            }
            if (dueProbe != nullptr) dueProbe(micros_to_ticks(event_micros(eventIndex)) - dueOffset);   // (send_burst_event no longer returns the time)
            if (trackChannels && !left_out_) ++sentRecordCount;
            if (channel_overrides_.any_changes()) {
                count_rewritten();
                // A rule switched on during the burst applies from the next message.
                if (!burst_ruled_ && channel_overrides_.any_rules()) {
                    burst_ruled_ = true;
                    inlineSends = false;
                }
                // (DD-434): a song's reset all controllers is followed at once by the forced values it
                // undid; the group's records go to the channel monitor first, so it sees the reset before them.
                const EventView songEvent = event_at(eventIndex);
                if (channel_overrides_.forced_after_song_reset_mask(songEvent) != 0) {
                    recordGroup();
                    send_forced_after_song_reset(songEvent, false);
                }
            }
            if (eligiblePending != nullptr && *eligiblePending > 0) --*eligiblePending;
            if (inGroup == 0) groupFirstIndex = eventIndex;
            lastIndex = eventIndex;
            sent++;
            inGroup++;
            // Return to admission/publication after at most 2048 sends or 8 ms.
            if (inGroup >= groupLimit && closeGroup() >= burstLimitTicks) break;
        }
        endBatch();
        if (inGroup > 0) closeGroup();
    }
    catch (...) {
        endBatch();
        if (inGroup > 0) {
            try { closeGroup(); } catch (...) {}
        }
        finish();
        throw;
    }
    finish();
}

// One send of an immediate burst; returns the event's intended time. The direct form reads the stored record and
// builds the three message bytes without an EventView; the other form is the former send_scheduled_event.
void EngineCore::send_burst_event(int32_t eventIndex, bool direct, ChannelStateTracker::SentRecord* sent)
{
    if (direct) {
        // only the stored word is read. Its low byte (the status code) 0x80-0xFE other than F0 and F7 is a
        // channel or system message whose word is its bytes (RecordMessage::from_word): the cases the decoded form sent
        // here (not long, not SysEx); SysEx codes go the decoded way below. The track column and the long-payload base
        // are not read; the record is decoded only when channel monitoring wants it.
        const uint32_t word = events_.store->records.word_at(eventIndex);
        const uint32_t code = word & 0xFFu;
        if (code >= 0x80u && code != 0xF0u && code != 0xF7u) {
            // The same message bytes EventView::from_store builds: the first `length` bytes of the inline word.
            static const uint32_t kInlineMask[4] = { 0u, 0xFFu, 0xFFFFu, 0xFFFFFFu };
            const int length = (detail::kWordMetadata.value[code] >> RecordMessage::kLengthShift) & 3;
            uint32_t packed = word;
            if (burst_ruled_) {
                packed = rule_word(word);
                if (left_out_) return;   // off the keyboard: not sent; count_rewritten counts it
            }
            // no hold around a message of a group that is paced as a whole when it closes.)
            const bool pacedHold = !burst_group_paced_ && output_paced_timeline_.load() != 0 &&
                begin_output_paced_hold(paced_event_ticks(eventIndex));
            yield_if_behind(output_);
            if (length != 0) {   // v1 returns before the send for a message without data
                try {
                    // straight to the provider's entry point when the output gave one for this batch (KDMAPI).
                    if (burst_direct_entry_ != nullptr) burst_direct_entry_(packed & kInlineMask[length]);
                    // or with its due clock reading to an output that places it by that (SVMS).
                    else if (burst_timed_) {
                        if (!output_->try_send_short_due(packed & kInlineMask[length],
                                micros_to_ticks(event_micros(eventIndex)) - burst_due_offset_, send_failure_)) check_output(send_failure_);
                    }
                    // or to the driver's entry point with its fixed arguments (direct WinMM).
                    else if (burst_direct_call_.function != nullptr) send_by_direct_call(packed & kInlineMask[length]);
                    // The cheap form: a status with text is built only when the send fails.
                    else if (!output_->try_send_short(packed & kInlineMask[length], send_failure_)) check_output(send_failure_);
                }
                catch (...) {
                    if (pacedHold) end_output_paced_hold(true);
                    throw;
                }
            }
            if (pacedHold) end_output_paced_hold(true);
            if (active_output_rate_gate_.load() != nullptr)
                record_output_rate_dispatch(event_at(eventIndex), ticks_to_micros(now_stamp()), false);
            if (sent != nullptr) {
                *sent = ChannelStateTracker::sent_record(events_.store->records.message_at(eventIndex), events_.store->records.micros_at(eventIndex));
                if (packed != word) {   // the monitor shows what was sent
                    sent->first = static_cast<uint8_t>(packed >> 8);
                    if (length > 2) sent->second = static_cast<uint8_t>(packed >> 16);
                }
            }
            return;
        }
    }
    EventView midiEvent = event_at(eventIndex);
    send_scheduled_event(midiEvent, false);
    // a SysEx (or any other send this way) can leave a buffer to reclaim: ask the output again.
    if (burst_direct_entry_ != nullptr) burst_direct_entry_ = output_->direct_short_entry();
    // the same for the call form (the direct WinMM output says no while a SysEx buffer waits to be reclaimed).
    else if (burst_direct_call_.function != nullptr) ask_burst_direct_call();
    if (sent != nullptr) {
        *sent = ChannelStateTracker::sent_record(midiEvent);
        if (rewritten_channel_ >= 0) {   // the monitor shows what was sent
            sent->first = static_cast<uint8_t>(ruled_word_ >> 8);
            if (midiEvent.data_length > 2) sent->second = static_cast<uint8_t>(ruled_word_ >> 16);
        }
    }
}

// asks the output for the call form of the shortcut for the current send batch (function null = not offered).
void EngineCore::ask_burst_direct_call()
{
    platform::MidiOutput::DirectShortCall call;
    if (output_->direct_short_call(call) && call.function != nullptr && call.stop != nullptr) burst_direct_call_ = call;
    else burst_direct_call_.function = nullptr;
}

// one channel message by the output's entry point inside a send batch. The output's stop word is read
// before every call (a plain load), so a close asked for mid-batch is seen at the next message exactly as
// try_send_short sees it; any answer other than success is finished by the output (busy wait, statistics, error).
void EngineCore::send_by_direct_call(uint32_t packed)
{
    const platform::MidiOutput::DirectShortCall& call = burst_direct_call_;
    if ((call.stop->load(std::memory_order_acquire) & call.stopMask) != 0) {
        if (!output_->try_send_short(packed, send_failure_)) check_output(send_failure_);
        return;
    }
    const uint32_t answer = call.function(call.first, call.second, call.third, packed, 0);
    if (answer != 0 && !output_->finish_direct_short_call(packed, answer, send_failure_)) check_output(send_failure_);
}

int32_t EngineCore::find_due_end(int32_t from, int32_t limit, int64_t latestDue) const
{
    // Doubling steps from `from` while the probed event is due, then halving between the last due probe and the
    // first late one: about 2 x log2(n) time reads instead of n, the same answer as the scan (DD-066).
    int32_t low = from;    // every event before `low` is due
    int32_t high = limit;  // every event from `high` on is late (or past the limit)
    int32_t step = 1;
    while (low < high) {
        const int32_t probe = high - low <= step ? high - 1 : low + step - 1;
        if (event_micros(probe) > latestDue) { high = probe; break; }
        low = probe + 1;
        step <<= 1;
    }
    while (low < high) {
        const int32_t middle = low + ((high - low) / 2);
        if (event_micros(middle) <= latestDue) low = middle + 1;
        else high = middle;
    }
    return low;
}

void EngineCore::retire_drop_filtered_backlog(FilteredSourceEvents& filtered, PendingMidiQueue& pending,
    CompleteNoteTracker& completeNotes, int32_t& inService, int64_t& completionTicks, int64_t now,
    ServiceDurationClock& serviceClock, ServiceDurationClock& beforeCurrentService)
{
    bool changed = false;
    if (inService >= 0 && mark_source_filtered(inService, filtered)) {
        if (CompleteNoteTracker::classify(event_at(inService)) == CompleteNoteEventKind::NoteOn)
            completeNotes.mark_unsent_attack_filtered(inService);
        inService = -1;
        completionTicks = kInt64Max;
        serviceClock = beforeCurrentService;
        changed = true;
    }
    int32_t pendingCount = pending.count();
    for (int32_t i = 0; i < pendingCount; ++i) {
        PendingMidiQueue::Entry entry = pending.dequeue_entry();
        int32_t eventIndex = entry.event_index;
        if (mark_source_filtered(eventIndex, filtered)) {
            if (CompleteNoteTracker::classify(event_at(eventIndex)) == CompleteNoteEventKind::NoteOn)
                completeNotes.mark_unsent_attack_filtered(eventIndex);
            changed = true;
        }
        else pending.enqueue(entry);
    }
    if (inService < 0 && pending.count() > 0) {
        inService = pending.dequeue();
        beforeCurrentService = serviceClock;
        completionTicks = models::checked_add(now,
            micros_to_ticks(next_playback_service_microseconds(serviceClock, event_at(inService))));
    }
    if (changed) {
        update_queue(pending.count(), inService >= 0);
        publish_channel_state(true);
    }
}

void EngineCore::admit_unlimited_range(int32_t startInclusive, int32_t endExclusive, FilteredSourceEvents& filtered,
    int64_t& eligiblePending)
{
    if (startInclusive >= endExclusive) return;
    if (!has_active_source_filters()) {
        eligiblePending += static_cast<int64_t>(endExclusive) - startInclusive;
        return;
    }
    for (int32_t index = startInclusive; index < endExclusive; ++index)
        if (!mark_new_source_filtered(index, filtered)) eligiblePending++;
    publish_channel_state(false);
}

void EngineCore::retire_unlimited_filtered_backlog(int32_t nextProcess, int32_t nextArrival,
    FilteredSourceEvents& filtered, int64_t& eligiblePending, int32_t& inService, int64_t& completionTicks,
    int64_t& lastCompletionTicks, int64_t now, ServiceDurationClock& serviceClock,
    ServiceDurationClock& beforeCurrentService)
{
    bool changed = false;
    if (inService >= 0 && mark_source_filtered(inService, filtered)) {
        inService = -1;
        completionTicks = 0;
        lastCompletionTicks = now;
        serviceClock = beforeCurrentService;
        changed = true;
    }
    for (int32_t index = nextProcess; index < nextArrival; ++index) {
        if (filtered.contains(index)) continue;
        if (mark_source_filtered(index, filtered)) {
            if (eligiblePending > 0) eligiblePending--;
            changed = true;
        }
    }
    if (changed) publish_channel_state(true);
}

int32_t EngineCore::take_next_eligible(int32_t& nextProcess, int32_t nextArrival, FilteredSourceEvents& filtered)
{
    while (nextProcess < nextArrival) {
        int32_t candidate = nextProcess++;
        if (!filtered.contains(candidate)) return candidate;
    }
    return -1;
}

} // namespace engine
} // namespace midibn
