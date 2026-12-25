// v1 PlaybackEngine.Ordered.cs: the preserve-on-Pause/Seek ("ordered")
// processing modes over ordered playback generations, including the
// Output-paced timeline paths.
#include "engine_internal.h"

namespace midibn {
namespace engine {

using models::EventView;
using models::kInt32Max;
using models::kInt64Max;
using models::max64;
using models::min64;
using models::OutputWorkItem;
using models::OutputWorkItemKind;
using models::PlaybackGeneration;
using models::ServiceDurationClock;

namespace {

const int32_t kMaximumLiveGenerations = 256 + 1;  // v1 MaximumPendingPreservedSeeks + 1

bool is_boundary_work(const OutputWorkItem& item)
{
    return item.kind == OutputWorkItemKind::ProtectedSeekMarker || item.kind == OutputWorkItemKind::ForcedOrChaseMidi;
}

} // namespace

models::CaptureDecision EngineCore::capture_decision()
{
    return [this](const EventView& e) { return capture_ordered_finite_decision(e); };
}

models::CaptureDecision EngineCore::preview_decision()
{
    return [this](const EventView& e) { return preview_ordered_finite_decision(e); };
}

// ---------------------------------------------------------------- unlimited Queue

// a playback-preserving Pause releases a full output's waiting send, and the message comes back refused. The Wait
// loop keeps it; so do the other preserving loops, here: a lost note end would leave its note sounding. It
// waits out the Pause and sends the message again. False: the run is over. `sendStarted` moves on by the wait, and so does the
// message's own due time (kNoPacedEventTicks stays).
template <class Queue>
bool EngineCore::dispatch_ordered_kept(const OutputWorkItem& item, Queue& queue, SharedLiveRun* sharedRun, int64_t& sendStarted, int64_t* dueStamp)
{
    while (!dispatch_ordered_work_item(item, true)) {
        const int64_t pauseStarted = now_stamp();
        if (!wait_while_paused(sharedRun)) return false;
        const int64_t paused = max64(0, models::wrap_sub(now_stamp(), pauseStarted));
        queue.shift_source_clock_anchors(paused);
        sendStarted = saturating_add_ticks(sendStarted, paused);
        if (dueStamp != nullptr && *dueStamp != kNoPacedEventTicks) *dueStamp = saturating_add_ticks(*dueStamp, paused);
    }
    return true;
}

void EngineCore::run_ordered_unlimited_queue_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    OrderedUnlimitedQueueAdapter adapter(events_, kMaximumLiveGenerations);
    int64_t clockNow = now_stamp();
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t targetMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, ticks_to_micros(baseTicks));
    adapter.start(targetMicroseconds, startIndex, prefix, clockNow, 0);

    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    OutputWorkItem inService;
    bool hasInService = false;
    int64_t completionStamp = kInt64Max;
    // as run_queue_mode, a restart that continues with the events still waiting starts
    // their simulated service at the restart clock, so the simulated slow output keeps its pace.
    int64_t lastCompletionStamp = resume_service_from_clock_.exchange(0) != 0 ? clockNow : 0;
    bool serviceHold = false;
    int64_t pacedServiceTicks = 0;
    int64_t pacedDueStamp = kNoPacedEventTicks;   // the item in service's due clock stamp

    // (review waitrestart P3-4 (a)): the place a Wait-mode restart continues from, published as
    // run_queue_mode (the classic loop) does: the song event in service (also one that came back refused), else the
    // first one not yet sent. Only changes take the lock.
    int32_t publishedResume = -2;
    auto publishResume = [&]() {
        const int32_t index = ordered_unlimited_resume_index(adapter, hasInService ? &inService : nullptr);
        if (index == publishedResume) return;
        publishedResume = index;
        publish_resume_event_index(index);
    };
    // A send that fails (throws) was not made: a restart continues at that item.
    auto dispatchKept = [&](const OutputWorkItem& item) -> bool {
        try {
            return dispatch_ordered_work_item(item, true);
        }
        catch (...) {
            publishedResume = ordered_unlimited_resume_index(adapter, &item);
            publish_resume_event_index(publishedResume);
            throw;
        }
    };
    publishResume();

    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) {
            int64_t pausedTicks = max64(0, models::wrap_sub(now_stamp(), pauseStarted));
            adapter.shift_source_clock_anchors(pausedTicks);
            if (hasInService && completionStamp < kInt64Max) completionStamp = saturating_add_ticks(completionStamp, pausedTicks);
            if (hasInService && pacedDueStamp != kNoPacedEventTicks) pacedDueStamp = saturating_add_ticks(pacedDueStamp, pausedTicks);
            if (lastCompletionStamp != 0) lastCompletionStamp = saturating_add_ticks(lastCompletionStamp, pausedTicks);
            if (hasInService && output_paced_timeline()) serviceHold = begin_output_paced_hold(paced_event_ticks(inService.midi_event));
        }
        absorb_shared_live_ordered(adapter.tail());   // keys join the queue at its tail (after the Pause shift)

        int64_t now = now_stamp();
        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (!controlBoundary && (!output_paced_timeline() || !hasInService)) {
            admit_ordered_unlimited_due(adapter, now);
            append_ordered_seek_requests(adapter, now);
            admit_ordered_unlimited_due(adapter, now);
        }
        else if (!hasInService && adapter.pending_work_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }
        publish_ordered_unlimited_pressure(adapter, hasInService);
        publishResume();

        if (hasInService && completionStamp <= now) {
            int64_t sendStarted = now_stamp();
            if (!dispatchKept(inService)) {
                // Stop or Pause released the output's wait and the message came back refused: it stays in
                // service (sent when playing goes on; a restart continues at it). Its hold begins again after a Pause.
                // (Stop and Pause leave the Playing state first, so the next pass waits or ends: no busy loop.)
                end_output_paced_hold(serviceHold);
                serviceHold = false;
                publishResume();
                continue;
            }
            int64_t sendTicks = max64(0, models::wrap_sub(now_stamp(), sendStarted));
            end_output_paced_hold(serviceHold);
            serviceHold = false;
            if (output_paced_timeline())
                adapter.shift_source_clock_anchors(
                    output_paced_slip_ticks(saturating_add_ticks(pacedServiceTicks, sendTicks), pacedDueStamp));
            hasInService = false;
            lastCompletionStamp = completionStamp;
            publishResume();
            continue;
        }

        if (!hasInService) {
            OutputWorkItem next;
            if (adapter.try_peek(next)) {
                if (is_boundary_work(next) || simulate_slowdown_.load() == 0) {
                    adapter.try_dequeue(next);
                    publish_ordered_unlimited_pressure(adapter, true);
                    int64_t sendStarted = now_stamp();
                    if (!dispatchKept(next)) {
                        // refused on release (see above): kept as the item in service, due at once, with no
                        // simulated service time of its own (it is sent immediately when playing goes on).
                        inService = next;
                        hasInService = true;
                        completionStamp = sendStarted;
                        pacedServiceTicks = 0;
                        pacedDueStamp = kNoPacedEventTicks;
                        serviceHold = false;
                        publishResume();
                        continue;
                    }
                    if (output_paced_timeline())
                        adapter.shift_source_clock_anchors(output_paced_slip_ticks(max64(0, models::wrap_sub(now_stamp(), sendStarted)),
                            output_paced_allowance_ticks() > 0 && !is_boundary_work(next) ? adapter.dispatch_due_clock_ticks(next, time_)
                                                                                         : kNoPacedEventTicks));
                    publishResume();
                    continue;
                }

                adapter.try_dequeue(inService);
                hasInService = true;
                update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                int64_t dueStamp = adapter.dispatch_due_clock_ticks(inService, time_);
                int64_t startStamp = max64(dueStamp, lastCompletionStamp);
                pacedServiceTicks = micros_to_ticks(serviceClock.next_microseconds(inService.midi_event));
                completionStamp = saturating_add_ticks(startStamp, pacedServiceTicks);
                serviceHold = begin_output_paced_hold(paced_event_ticks(inService.midi_event));
                pacedDueStamp = dueStamp;
                publish_ordered_unlimited_pressure(adapter, true);
                continue;
            }
        }

        PlaybackGeneration* tail = adapter.tail();
        if (!hasInService && adapter.pending_work_count() == 0 && tail != nullptr && !tail->is_admission_closed() &&
            tail->source_event_cursor >= event_count() && finish_ordered_run())
            return;

        int64_t targetStamp = hasInService ? completionStamp : kInt64Max;
        tail = adapter.tail();
        // while a live boundary holds admission, the next source event is not a reason to wake (it may
        // already be due: waking for it would poll the clock until the work in service completes).
        // the same while the Output-paced timeline holds admission for the message in service (a
        // simulated service longer than the gap to the next message polled the clock for the rest of the service).
        if (!controlBoundary && !(output_paced_timeline() && hasInService) && tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
            int64_t deltaUs = max64(0, models::wrap_sub(event_micros(tail->source_event_cursor),
                tail->target_source_microseconds));
            targetStamp = min64(targetStamp, saturating_add_ticks(tail->source_clock_anchor_ticks, micros_to_ticks(deltaUs)));
        }
        if (targetStamp == kInt64Max) targetStamp = models::wrap_add(now, time_.frequency_over_100());
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

// ---------------------------------------------------------------- finite queue (Drop)

void EngineCore::run_ordered_finite_queue_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    models::OrderedFiniteAdmissionCore core(events_, kMaximumLiveGenerations);
    int64_t clockNow = now_stamp();
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t startMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, startMicroseconds);
    core.start(startMicroseconds, startIndex, &prefix, clockNow, 0);
    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    OutputWorkItem inService;
    bool hasInService = false;
    int64_t completionStamp = kInt64Max;
    int64_t lastCompletionStamp = 0;
    bool serviceHold = false;
    int64_t pacedServiceTicks = 0;
    int64_t pacedDueStamp = kNoPacedEventTicks;   // the item in service's due clock stamp

    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) {
            int64_t pausedTicks = max64(0, models::wrap_sub(now_stamp(), pauseStarted));
            core.shift_source_clock_anchors(pausedTicks);
            if (hasInService && completionStamp < kInt64Max) completionStamp = saturating_add_ticks(completionStamp, pausedTicks);
            if (hasInService && pacedDueStamp != kNoPacedEventTicks) pacedDueStamp = saturating_add_ticks(pacedDueStamp, pausedTicks);
            if (lastCompletionStamp != 0) lastCompletionStamp = saturating_add_ticks(lastCompletionStamp, pausedTicks);
            if (hasInService && output_paced_timeline()) serviceHold = begin_output_paced_hold(paced_event_ticks(inService.midi_event));
        }
        absorb_shared_live_ordered(core.tail());   // keys join the queue at its tail (after the Pause shift)

        int64_t now = now_stamp();
        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (!controlBoundary && (!output_paced_timeline() || !hasInService)) {
            admit_ordered_finite_due(core, now);
            append_ordered_finite_seek_requests(core, now);
            admit_ordered_finite_due(core, now);
        }
        else if (!hasInService && core.pending_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }
        repair_and_publish_ordered_finite_pressure(core, hasInService);

        if (hasInService && completionStamp <= now) {
            int64_t sendStarted = now_stamp();
            const int64_t sendAsked = sendStarted;
            if (!dispatch_ordered_kept(inService, core, loopSharedRun, sendStarted, &pacedDueStamp)) return;
            // a Pause waited out inside the send is no service time: without this the messages behind this one were
            // served as if the simulated output had worked on through the Pause, and went out in one burst.
            completionStamp = saturating_add_ticks(completionStamp, models::wrap_sub(sendStarted, sendAsked));
            int64_t sendTicks = max64(0, models::wrap_sub(now_stamp(), sendStarted));
            end_output_paced_hold(serviceHold);
            serviceHold = false;
            if (output_paced_timeline())
                core.shift_source_clock_anchors(
                    output_paced_slip_ticks(saturating_add_ticks(pacedServiceTicks, sendTicks), pacedDueStamp));
            core.complete_dispatch();
            hasInService = false;
            lastCompletionStamp = completionStamp;
            continue;
        }

        if (!hasInService) {
            OutputWorkItem next;
            if (core.try_peek_dispatch(next)) {
                if (!core.try_begin_dispatch(inService))
                    raise("InvalidOperationException", "Ordered finite dispatch lost its head item.");
                hasInService = true;
                if (is_boundary_work(inService) || simulate_slowdown_.load() == 0) {
                    int64_t sendStarted = now_stamp();
                    const int64_t sendAsked = sendStarted;
                    if (!dispatch_ordered_kept(inService, core, loopSharedRun, sendStarted)) return;
                    if (lastCompletionStamp != 0)   // as above
                        lastCompletionStamp = saturating_add_ticks(lastCompletionStamp, models::wrap_sub(sendStarted, sendAsked));
                    if (output_paced_timeline())
                        core.shift_source_clock_anchors(output_paced_slip_ticks(max64(0, models::wrap_sub(now_stamp(), sendStarted)),
                            output_paced_allowance_ticks() > 0 && !is_boundary_work(inService) ? engine::dispatch_due_clock_ticks(core.generations(), inService, time_)
                                                                                              : kNoPacedEventTicks));
                    core.complete_dispatch();
                    hasInService = false;
                    continue;
                }
                update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                int64_t dueStamp = dispatch_due_clock_ticks(core.generations(), inService, time_);
                int64_t startStamp = max64(dueStamp, lastCompletionStamp);
                pacedServiceTicks = micros_to_ticks(serviceClock.next_microseconds(inService.midi_event));
                completionStamp = saturating_add_ticks(startStamp, pacedServiceTicks);
                serviceHold = begin_output_paced_hold(paced_event_ticks(inService.midi_event));
                pacedDueStamp = dueStamp;
                repair_and_publish_ordered_finite_pressure(core, true);
                continue;
            }
        }

        PlaybackGeneration* tail = core.tail();
        if (!hasInService && core.pending_count() == 0 && tail != nullptr && !tail->is_admission_closed() &&
            tail->source_event_cursor >= event_count() && finish_ordered_run()) return;

        int64_t targetStamp = hasInService ? completionStamp : kInt64Max;
        // as in the unlimited loop, a held admission does not wake the loop for a due source event
        // also the Output-paced timeline's hold for the message in service).
        if (!controlBoundary && !(output_paced_timeline() && hasInService) && tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
            int64_t deltaUs = max64(0, models::wrap_sub(event_micros(tail->source_event_cursor),
                tail->target_source_microseconds));
            targetStamp = min64(targetStamp, saturating_add_ticks(tail->source_clock_anchor_ticks, micros_to_ticks(deltaUs)));
        }
        if (targetStamp == kInt64Max) targetStamp = models::wrap_add(now, time_.frequency_over_100());
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

// ---------------------------------------------------------------- forward-only virtual queue

void EngineCore::run_ordered_virtual_forward_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    OrderedVirtualForwardAdapter adapter(events_, kMaximumLiveGenerations);
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t startMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, startMicroseconds);
    int64_t anchor = now_stamp();
    int32_t capacity = queue_length_limit_.load();
    adapter.start(startMicroseconds, startIndex, prefix, anchor, 0, capacity < 1 ? 1 : capacity);
    uint32_t serviceGeneration = settings_generation();   // read before the object (update_service_clock)
    std::shared_ptr<const ServiceDurationSettings> serviceSettings = settings();
    ServiceDurationClock serviceClock = serviceSettings->create_clock();
    int64_t reportedDrops = 0;

    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) adapter.shift_source_clock_anchors(max64(0, models::wrap_sub(now_stamp(), pauseStarted)));
        absorb_shared_live_ordered(adapter.tail());   // keys join the queue at its tail (after the Pause shift)

        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (controlBoundary && adapter.pending_boundary_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }

        OutputWorkItem boundary;
        if (adapter.try_begin_boundary_dispatch(boundary)) {
            int64_t sendStarted = now_stamp();
            if (!dispatch_ordered_kept(boundary, adapter, loopSharedRun, sendStarted)) return;
            if (output_paced_timeline())
                adapter.shift_source_clock_anchors(max64(0, models::wrap_sub(now_stamp(), sendStarted)));
            adapter.complete_boundary_dispatch();
            publish_ordered_virtual_pressure(adapter);
            continue;
        }

        int64_t now = now_stamp();
        PlaybackGeneration* tail = adapter.tail();
        if (!controlBoundary && adapter.can_admit_tail_source() && tail != nullptr &&
            tail->source_event_cursor < event_count()) {
            EventView midiEvent = event_at(tail->source_event_cursor);
            int64_t deltaUs = max64(0, models::wrap_sub(midiEvent.micros, tail->target_source_microseconds));
            int64_t dueStamp = saturating_add_ticks(tail->source_clock_anchor_ticks, micros_to_ticks(deltaUs));
            if (dueStamp <= now) {
                int64_t logicalNow = models::wrap_add(tail->target_source_microseconds,
                    ticks_to_micros(max64(0, models::wrap_sub(now, tail->source_clock_anchor_ticks))));
                adapter.advance_virtual_time(logicalNow);
                bool filtered = should_filter_ordered_source(tail->source_event_cursor, midiEvent);
                update_service_clock(serviceClock, serviceSettings, serviceGeneration);
                ServiceDurationClock admittedClock = serviceClock;
                int64_t service = admittedClock.next_microseconds(midiEvent);
                OrderedVirtualAdmissionResult result = adapter.admit_next_source(midiEvent, filtered, service,
                    overflow_policy());
                if (result.accepted()) {
                    serviceClock = admittedClock;
                    int64_t sendStarted = now;
                    if (!dispatch_ordered_kept(result.work_item, adapter, loopSharedRun, sendStarted)) return;
                }
                if (adapter.dropped_events() > reportedDrops) {
                    int64_t delta = adapter.dropped_events() - reportedDrops;
                    record_ordered_finite_drops(static_cast<int32_t>(delta < kInt32Max ? delta : kInt32Max));
                    reportedDrops = adapter.dropped_events();
                }
                publish_ordered_virtual_pressure(adapter);
                continue;
            }
        }

        PreservedSeekRequest request;
        if (!controlBoundary && adapter.can_admit_tail_source() && try_take_one_preserved_seek_request(request)) {
            channel_overrides_.mark_all_forced_pending();
            std::vector<EventView> seekPrefix = capture_ordered_generation_prefix(request.target_event_index,
                request.target_microseconds);
            int32_t seekCapacity = queue_length_limit_.load();
            note_shared_live_closing(adapter.tail());   //
            if (!adapter.try_append_seek(request.target_microseconds, request.target_event_index, seekPrefix, now, 0,
                    seekCapacity < 1 ? 1 : seekCapacity))
                raise("InvalidOperationException", "Too many ordered playback generations are pending.");
            adopt_ordered_seek_target(request);
            continue;
        }

        tail = adapter.tail();
        if (adapter.pending_boundary_count() == 0 && adapter.can_admit_tail_source() && tail != nullptr &&
            tail->source_event_cursor >= event_count() && finish_ordered_run()) return;

        int64_t targetStamp = models::wrap_add(now, time_.frequency_over_100());
        if (tail != nullptr && adapter.can_admit_tail_source() && tail->source_event_cursor < event_count()) {
            int64_t nextMicros = event_micros(tail->source_event_cursor);
            targetStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
                micros_to_ticks(max64(0, models::wrap_sub(nextMicros, tail->target_source_microseconds))));
        }
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

// ---------------------------------------------------------------- musical gates

void EngineCore::run_ordered_musical_gate_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    int64_t interval = processing_microseconds();
    OrderedMusicalGateAdapter adapter(events_, kMaximumLiveGenerations, mode_, interval,
        scale_note_interval_by_traffic(), interval_polyphony_limit_enabled(), interval_polyphony_limit());
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t startMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, startMicroseconds);
    adapter.start(startMicroseconds, startIndex, prefix, now_stamp(), 0);
    bool hasInService = false;
    OutputWorkItem inService;
    int64_t reportedFiltered = 0;

    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) adapter.shift_source_clock_anchors(max64(0, models::wrap_sub(now_stamp(), pauseStarted)));
        absorb_shared_live_ordered(adapter.tail());   // keys join the queue at its tail (after the Pause shift)

        int64_t now = now_stamp();
        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (!controlBoundary) {
            admit_ordered_gate_due(adapter, now);
            append_ordered_gate_seek_requests(adapter, now);
            admit_ordered_gate_due(adapter, now);
        }
        else if (!hasInService && adapter.pending_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }
        if (adapter.filtered_events() > reportedFiltered) {
            add_gate_filtered(adapter.filtered_events() - reportedFiltered);
            reportedFiltered = adapter.filtered_events();
        }
        publish_ordered_gate_pressure(adapter, hasInService);

        if (!hasInService) {
            OutputWorkItem next;
            if (adapter.try_peek_dispatch(next)) {
                int64_t dueStamp = is_boundary_work(next) ? now : adapter.dispatch_due_clock_ticks(next, time_);
                if (dueStamp <= now) {
                    if (!adapter.try_begin_dispatch(inService))
                        raise("InvalidOperationException", "Ordered gate dispatch lost its head item.");
                    hasInService = true;
                    int64_t sendStarted = now_stamp();
                    if (!dispatch_ordered_kept(inService, adapter, loopSharedRun, sendStarted, &dueStamp)) return;
                    if (output_paced_timeline())
                        adapter.shift_source_clock_anchors(output_paced_slip_ticks(max64(0, models::wrap_sub(now_stamp(), sendStarted)),
                            is_boundary_work(inService) ? kNoPacedEventTicks : dueStamp));
                    adapter.complete_dispatch();
                    hasInService = false;
                    {
                        std::lock_guard<std::recursive_mutex> lock(sync_);
                        effective_speed_frontier_microseconds_ = max64(effective_speed_frontier_microseconds_,
                            inService.logical_output_microseconds);
                    }
                    continue;
                }
            }
        }

        PlaybackGeneration* tail = adapter.tail();
        if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor >= event_count() &&
            !adapter.tail_source_complete()) {
            int64_t duration;
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                duration = song_ ? scaled_duration(song_->duration_us) : 0;
            }
            adapter.complete_tail_source(max64(tail->target_source_microseconds, duration));
            continue;
        }
        if (!hasInService && adapter.pending_count() == 0 && adapter.tail_source_complete() &&
            finish_ordered_run()) return;

        int64_t targetStamp = models::wrap_add(now, time_.frequency_over_100());
        OutputWorkItem pending;
        if (adapter.try_peek_dispatch(pending) && !is_boundary_work(pending))
            targetStamp = adapter.dispatch_due_clock_ticks(pending, time_);
        else if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
            int64_t nextMicros = event_micros(tail->source_event_cursor);
            targetStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
                micros_to_ticks(max64(0, models::wrap_sub(nextMicros, tail->target_source_microseconds))));
            // or the gate's own next boundary, as the ordinary loops: a held note no longer waits for the song.
            targetStamp = min64(targetStamp, adapter.next_boundary_due_clock_ticks(time_));
        }
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

void EngineCore::admit_ordered_gate_due(OrderedMusicalGateAdapter& adapter, int64_t nowStamp)
{
    PlaybackGeneration* tail = adapter.tail();
    while (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
        int64_t sourceMicros = event_micros(tail->source_event_cursor);
        int64_t dueStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
            micros_to_ticks(max64(0, models::wrap_sub(sourceMicros, tail->target_source_microseconds))));
        if (dueStamp > nowStamp) break;
        adapter.admit_next_source_unit(capture_decision());
        tail = adapter.tail();
    }
    adapter.resolve_due_boundaries(nowStamp, time_);   //
}

void EngineCore::append_ordered_gate_seek_requests(OrderedMusicalGateAdapter& adapter, int64_t nowStamp)
{
    while (true) {
        PreservedSeekRequest request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (preserved_seek_requests_.empty()) return;
            request = preserved_seek_requests_.front();
            preserved_seek_requests_.pop_front();
            resolve_preserved_seek_request(request);
        }
        admit_ordered_gate_due(adapter, nowStamp);
        PlaybackGeneration* closing = adapter.tail();
        if (closing == nullptr) raise("InvalidOperationException", "Playback lost track of its internal queue while seeking. Stop and start playback again.");
        int64_t closingNow = models::wrap_add(closing->target_source_microseconds,
            ticks_to_micros(max64(0, models::wrap_sub(nowStamp, closing->source_clock_anchor_ticks))));
        channel_overrides_.mark_all_forced_pending();
        std::vector<EventView> prefix = capture_ordered_generation_prefix(request.target_event_index,
            request.target_microseconds);
        note_shared_live_closing(adapter.tail());   //
        if (!adapter.try_append_seek(closingNow, request.target_microseconds, request.target_event_index, prefix,
                nowStamp, 0))
            raise("InvalidOperationException", "Too many ordered playback generations are pending.");
        adopt_ordered_seek_target(request);
        admit_ordered_gate_due(adapter, nowStamp);
    }
}

void EngineCore::publish_ordered_gate_pressure(OrderedMusicalGateAdapter& adapter, bool hasInService)
{
    // The snapshot adds the source events that are already due but not yet admitted (from the next source event
    // on) to the admitted work, and takes the age from the oldest waiting item. v1 never published the next source
    // event, so it counted from event 0 (or from an earlier run's value) and reported a wrong queue length,
    // outstanding count and age (register entry DD-009).
    PlaybackGeneration* tail = adapter.tail();
    int32_t nextSource = tail != nullptr ? tail->source_event_cursor : event_count();
    if (nextSource > event_count()) nextSource = event_count();
    OutputWorkItem head;
    int64_t oldestDue = adapter.pending_count() > 0 && adapter.try_peek_dispatch(head) ? head.logical_output_microseconds
                                                                                        : kInt64Max;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    has_published_structural_due_work_ = true;
    queue_length_ = adapter.pending_count();
    outstanding_events_ = queue_length_ + (hasInService ? 1 : 0);
    published_structural_next_arrival_ = nextSource;
    published_structural_oldest_due_microseconds_ = oldestDue;
    published_structural_pending_ = adapter.pending_count();
    published_structural_in_service_ = hasInService;
    if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
}

// ---------------------------------------------------------------- note start rate

void EngineCore::run_ordered_note_attack_mode(platform::Waiter& waiter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    OrderedNoteAttackAdapter adapter(events_, kMaximumLiveGenerations, events_per_second());
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t startMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, startMicroseconds);
    adapter.start(startMicroseconds, startIndex, prefix, now_stamp());
    int64_t reportedRejected = 0;
    int64_t reportedSuppressed = 0;

    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) adapter.shift_source_clock_anchors(max64(0, models::wrap_sub(now_stamp(), pauseStarted)));
        absorb_shared_live_ordered(adapter.tail());   // keys join the queue at its tail (after the Pause shift)
        int64_t now = now_stamp();
        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (!controlBoundary) {
            admit_ordered_note_attack_due(adapter, now);
            append_ordered_note_attack_seeks(adapter, now);
            admit_ordered_note_attack_due(adapter, now);
        }
        else if (adapter.pending_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }
        if (adapter.rejected_attacks() > reportedRejected || adapter.suppressed_releases() > reportedSuppressed) {
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                musical_limit_rejected_attacks_ += adapter.rejected_attacks() - reportedRejected;
                musical_limit_suppressed_releases_ += adapter.suppressed_releases() - reportedSuppressed;
            }
            reportedRejected = adapter.rejected_attacks();
            reportedSuppressed = adapter.suppressed_releases();
        }

        OutputWorkItem next;
        if (adapter.try_peek_dispatch(next)) {
            int64_t dueStamp = is_boundary_work(next) ? now : adapter.dispatch_due_clock_ticks(next, time_);
            if (dueStamp <= now) {
                OutputWorkItem item;
                if (!adapter.try_begin_dispatch(item))
                    raise("InvalidOperationException", "Ordered note-attack dispatch lost its head item.");
                int64_t sendStarted = now_stamp();
                if (!dispatch_ordered_kept(item, adapter, loopSharedRun, sendStarted, &dueStamp)) return;
                if (output_paced_timeline())
                    adapter.shift_source_clock_anchors(output_paced_slip_ticks(max64(0, models::wrap_sub(now_stamp(), sendStarted)),
                        is_boundary_work(item) ? kNoPacedEventTicks : dueStamp));
                adapter.complete_dispatch();
                continue;
            }
        }

        PlaybackGeneration* tail = adapter.tail();
        if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor >= event_count() &&
            !adapter.tail_source_complete()) {
            adapter.complete_tail_source();
            continue;
        }
        if (adapter.pending_count() == 0 && adapter.tail_source_complete() && finish_ordered_run()) return;

        int64_t targetStamp = models::wrap_add(now, time_.frequency_over_100());
        if (adapter.try_peek_dispatch(next) && !is_boundary_work(next))
            targetStamp = adapter.dispatch_due_clock_ticks(next, time_);
        else if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
            int64_t sourceMicros = event_micros(tail->source_event_cursor);
            targetStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
                micros_to_ticks(max64(0, models::wrap_sub(sourceMicros, tail->target_source_microseconds))));
        }
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

void EngineCore::admit_ordered_note_attack_due(OrderedNoteAttackAdapter& adapter, int64_t nowStamp)
{
    PlaybackGeneration* tail = adapter.tail();
    while (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
        int64_t sourceMicros = event_micros(tail->source_event_cursor);
        int64_t dueStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
            micros_to_ticks(max64(0, models::wrap_sub(sourceMicros, tail->target_source_microseconds))));
        if (dueStamp > nowStamp) break;
        adapter.admit_next_source_tick(capture_decision());
        tail = adapter.tail();
    }
}

void EngineCore::append_ordered_note_attack_seeks(OrderedNoteAttackAdapter& adapter, int64_t nowStamp)
{
    while (true) {
        PreservedSeekRequest request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (preserved_seek_requests_.empty()) return;
            request = preserved_seek_requests_.front();
            preserved_seek_requests_.pop_front();
            resolve_preserved_seek_request(request);
        }
        admit_ordered_note_attack_due(adapter, nowStamp);
        channel_overrides_.mark_all_forced_pending();
        std::vector<EventView> prefix = capture_ordered_generation_prefix(request.target_event_index,
            request.target_microseconds);
        note_shared_live_closing(adapter.tail());   //
        if (!adapter.try_append_seek(request.target_microseconds, request.target_event_index, prefix, nowStamp))
            raise("InvalidOperationException", "Too many ordered playback generations are pending.");
        adopt_ordered_seek_target(request);
        admit_ordered_note_attack_due(adapter, nowStamp);
    }
}

// ---------------------------------------------------------------- output rate

void EngineCore::run_ordered_output_rate_mode(platform::Waiter& waiter)
{
    OrderedOutputRateAdapter adapter(events_, kMaximumLiveGenerations, events_per_second(), 1000000);
    int64_t baseTicks;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        baseTicks = transport_base_ticks_;
    }
    int64_t startMicroseconds = ticks_to_micros(baseTicks);
    int32_t startIndex = start_event_index_;
    std::vector<EventView> prefix = capture_ordered_generation_prefix(startIndex, startMicroseconds);
    adapter.start(startMicroseconds, startIndex, prefix, now_stamp());
    active_output_rate_gate_.store(adapter.gate());
    try {
        run_ordered_output_rate_body(waiter, adapter);
    }
    catch (...) {
        models::OutputRateGate* expected = adapter.gate();
        active_output_rate_gate_.compare_exchange_strong(expected, nullptr);
        throw;
    }
    models::OutputRateGate* expected = adapter.gate();
    active_output_rate_gate_.compare_exchange_strong(expected, nullptr);
}

void EngineCore::run_ordered_output_rate_body(platform::Waiter& waiter, OrderedOutputRateAdapter& adapter)
{
    SharedLiveRun* const loopSharedRun = t_shared_live_run_;   // read once for the loop (wait_while_paused)
    int64_t reportedRejected = 0;
    int64_t reportedSuppressed = 0;
    int64_t reportedOther = 0;
    while (is_active()) {
        int32_t wakeGeneration = wake_generation();
        int64_t pauseStarted = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (state_ == PlaybackState::Paused) pauseStarted = now_stamp();
        }
        if (!wait_while_paused(loopSharedRun, &pauseStarted)) return;
        if (pauseStarted != 0) adapter.shift_source_clock_anchors(max64(0, models::wrap_sub(now_stamp(), pauseStarted)));
        absorb_shared_live_ordered(adapter.tail());   // keys join the queue at its tail (after the Pause shift)
        int64_t now = now_stamp();
        bool controlBoundary = has_pending_ordered_live_control_boundary();
        if (!controlBoundary) {
            admit_ordered_output_rate_due(adapter, now);
            append_ordered_output_rate_seeks(adapter, now);
            admit_ordered_output_rate_due(adapter, now);
        }
        else if (adapter.pending_count() == 0) {
            apply_ordered_live_control_boundary();
            continue;
        }
        if (adapter.rejected_attacks() > reportedRejected || adapter.suppressed_releases() > reportedSuppressed ||
            adapter.rejected_other_messages() > reportedOther) {
            {
                std::lock_guard<std::recursive_mutex> lock(sync_);
                output_rate_rejected_attacks_ += adapter.rejected_attacks() - reportedRejected;
                output_rate_suppressed_releases_ += adapter.suppressed_releases() - reportedSuppressed;
                output_rate_rejected_other_messages_ += adapter.rejected_other_messages() - reportedOther;
            }
            reportedRejected = adapter.rejected_attacks();
            reportedSuppressed = adapter.suppressed_releases();
            reportedOther = adapter.rejected_other_messages();
        }

        OutputWorkItem next;
        if (adapter.try_peek_dispatch(next)) {
            int64_t dueStamp = is_boundary_work(next) ? now : adapter.dispatch_due_clock_ticks(next, time_);
            if (dueStamp <= now) {
                OutputWorkItem item;
                if (!adapter.try_begin_dispatch(item))
                    raise("InvalidOperationException", "Ordered output-rate dispatch lost its head item.");
                int64_t sendStarted = now_stamp();
                if (!dispatch_ordered_kept(item, adapter, loopSharedRun, sendStarted, &dueStamp)) return;
                if (output_paced_timeline())
                    adapter.shift_source_clock_anchors(output_paced_slip_ticks(max64(0, models::wrap_sub(now_stamp(), sendStarted)),
                        is_boundary_work(item) ? kNoPacedEventTicks : dueStamp));
                adapter.complete_dispatch();
                continue;
            }
        }

        PlaybackGeneration* tail = adapter.tail();
        if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor >= event_count() &&
            !adapter.tail_source_complete()) {
            adapter.complete_tail_source();
            continue;
        }
        if (adapter.pending_count() == 0 && adapter.tail_source_complete() && finish_ordered_run()) return;

        int64_t targetStamp = models::wrap_add(now, time_.frequency_over_100());
        if (adapter.try_peek_dispatch(next) && !is_boundary_work(next))
            targetStamp = adapter.dispatch_due_clock_ticks(next, time_);
        else if (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
            int64_t sourceMicros = event_micros(tail->source_event_cursor);
            targetStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
                micros_to_ticks(max64(0, models::wrap_sub(sourceMicros, tail->target_source_microseconds))));
        }
        wait_until_stopwatch(waiter, targetStamp, wakeGeneration);
    }
}

void EngineCore::admit_ordered_output_rate_due(OrderedOutputRateAdapter& adapter, int64_t nowStamp)
{
    PlaybackGeneration* tail = adapter.tail();
    while (adapter.pending_count() == 0 && tail != nullptr && !tail->is_admission_closed() &&
        tail->source_event_cursor < event_count()) {
        int64_t sourceMicros = event_micros(tail->source_event_cursor);
        int64_t dueStamp = saturating_add_ticks(tail->source_clock_anchor_ticks,
            micros_to_ticks(max64(0, models::wrap_sub(sourceMicros, tail->target_source_microseconds))));
        if (dueStamp > nowStamp) break;
        adapter.admit_next_source_tick(ticks_to_micros(nowStamp), capture_decision());
        tail = adapter.tail();
    }
}

void EngineCore::append_ordered_output_rate_seeks(OrderedOutputRateAdapter& adapter, int64_t nowStamp)
{
    while (true) {
        PreservedSeekRequest request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (preserved_seek_requests_.empty()) return;
            request = preserved_seek_requests_.front();
            preserved_seek_requests_.pop_front();
            resolve_preserved_seek_request(request);
        }
        admit_ordered_output_rate_due(adapter, nowStamp);
        channel_overrides_.mark_all_forced_pending();
        std::vector<EventView> prefix = capture_ordered_generation_prefix(request.target_event_index,
            request.target_microseconds);
        note_shared_live_closing(adapter.tail());   //
        if (!adapter.try_append_seek(request.target_microseconds, request.target_event_index, prefix, nowStamp))
            raise("InvalidOperationException", "Too many ordered output-rate generations are pending.");
        adopt_ordered_seek_target(request);
    }
}

// ---------------------------------------------------------------- shared ordered helpers

bool EngineCore::has_pending_ordered_live_control_boundary()
{
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (!channel_control_requests_.empty()) return true;
    }
    if (unsent_silences_.load() != 0) return true;   
    // the clean start requested by the output's "ready" (rechase_output) is a boundary too.
    if (ordered_clean_start_pending()) return true;
    return forced_value_can_go_out();   //
}

// A clean start (baseline and chase) requested while playing: by the output's "ready" (rechase_output) or again by a
// clear (finish_ordered_finite_clear). While a playback-preserving Seek waits, the Seek's own prefix takes it
// (capture_ordered_generation_prefix), as the classic loops leave the chase to a pending Seek.
bool EngineCore::ordered_clean_start_pending()
{
    if (pending_baseline_mask_.load() < 0) return false;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    return preserved_seek_requests_.empty();
}

void EngineCore::apply_ordered_live_control_boundary()
{
    // The classic loops' order: channel controls, then the baseline and the state chase, then the forced values.
    apply_pending_channel_controls();
    if (!has_preserved_seek_request()) apply_pending_state_chase();
    apply_pending_overrides();
}

// a preserving loop has nothing left. The last look for a waiting Seek and the mark that this worker is finished are
// one step under sync_: a Seek or Pause just before is served by the loop, one just after stops the worker and starts a new one.
// Between the two a Seek used to be accepted and lost, and a Pause left no worker to continue with.
bool EngineCore::finish_ordered_run()
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (state_ == PlaybackState::Paused || !preserved_seek_requests_.empty()) return false;
    if (state_ == PlaybackState::Playing && channel_work_waits_locked()) return false;   // the loop does it first
    if (state_ == PlaybackState::Playing && thread_ && thread_->is_current()) worker_finished_ = true;
    return true;
}

bool EngineCore::try_take_one_preserved_seek_request(PreservedSeekRequest& request)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (preserved_seek_requests_.empty()) return false;
    request = preserved_seek_requests_.front();
    preserved_seek_requests_.pop_front();
    resolve_preserved_seek_request(request);
    return true;
}

void EngineCore::publish_ordered_virtual_pressure(const OrderedVirtualForwardAdapter& adapter)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    has_published_queue_ = true;
    queue_length_ = 0;
    outstanding_events_ = adapter.pending_boundary_count();
    virtual_queue_length_ = max64(0, static_cast<int64_t>(adapter.virtual_occupancy()) - 1);
    virtual_outstanding_events_ = adapter.virtual_occupancy();
    virtual_maximum_queue_length_ = max64(virtual_maximum_queue_length_, adapter.maximum_occupancy());
}

void EngineCore::admit_ordered_finite_due(models::OrderedFiniteAdmissionCore& core, int64_t nowStamp)
{
    // a clean start requested again by a clear is sent before any later song event.
    if (ordered_clean_start_pending()) return;
    PlaybackGeneration* tail = core.tail();
    while (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
        EventView midiEvent = event_at(tail->source_event_cursor);
        int64_t deltaUs = max64(0, models::wrap_sub(midiEvent.micros, tail->target_source_microseconds));
        if (saturating_add_ticks(tail->source_clock_anchor_ticks, micros_to_ticks(deltaUs)) > nowStamp) break;
        bool filtered = should_filter_ordered_source(tail->source_event_cursor, midiEvent);
        OverflowPolicy policy = overflow_policy();
        // with "Queue age limit" on, the waiting time is the only limit (the window shows no count),
        // as in the classic Drop loop; the age repair (repair_and_publish_ordered_finite_pressure) enforces it.
        int32_t limit = queue_age_limit_enabled_.load() != 0 ? kInt32Max : queue_length_limit_.load();
        int32_t capacity = limit < 1 ? 1 : limit;
        // the clean start, the chase and the forced values queued for a start or a Seek do not
        // count towards the limit (the classic loops send them outside the queue).
        if (capacity < kInt32Max) {
            int64_t widened = static_cast<int64_t>(capacity) + ordered_finite_prefix_work(core);
            capacity = widened > kInt32Max ? kInt32Max : static_cast<int32_t>(widened);
        }
        if (policy == OverflowPolicy::ClearBufferAndCatchUp && core.is_at_or_above_capacity(capacity) && !filtered) {
            models::OrderedFiniteClearResult cleared = core.clear_open_tail_and_catch_up(midiEvent.micros,
                capture_decision());
            finish_ordered_finite_clear(cleared);
            // What the clear asks to be sent again goes out before any later song event (the loop's live boundary).
            if (ordered_clean_start_pending()) break;
            tail = core.tail();
            continue;
        }
        models::OrderedFiniteAdmissionResult result = core.admit_next_source(midiEvent, filtered, capacity, policy);
        int32_t dropped = static_cast<int32_t>(result.evicted.size());
        for (const OutputWorkItem& item : result.evicted) record_ordered_finite_item_dropped(item);
        // A rejected event is a dropped event, including a NoteOff that is suppressed because its NoteOn was dropped
        // (the classic Drop path counts it; v1's ordered path did not, register entry DD-008).
        if (result.disposition == models::OrderedFiniteAdmissionDisposition::Rejected)
            dropped++;
        if (result.disposition == models::OrderedFiniteAdmissionDisposition::Rejected &&
            channel_monitoring_enabled_.load() != 0)
            channel_state_.record_dropped(midiEvent);
        record_ordered_finite_drops(dropped);
        tail = core.tail();
    }
}

void EngineCore::append_ordered_finite_seek_requests(models::OrderedFiniteAdmissionCore& core, int64_t nowStamp)
{
    while (true) {
        PreservedSeekRequest request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (preserved_seek_requests_.empty()) return;
            request = preserved_seek_requests_.front();
            preserved_seek_requests_.pop_front();
            resolve_preserved_seek_request(request);
        }
        admit_ordered_finite_due(core, nowStamp);
        channel_overrides_.mark_all_forced_pending();
        std::vector<EventView> prefix = capture_ordered_generation_prefix(request.target_event_index,
            request.target_microseconds);
        note_shared_live_closing(core.tail());   //
        if (!core.try_append_seek(request.target_microseconds, request.target_event_index, &prefix, nowStamp, 0))
            raise("InvalidOperationException", "Too many ordered playback generations are pending.");
        adopt_ordered_seek_target(request);
        admit_ordered_finite_due(core, nowStamp);
    }
}

void EngineCore::repair_and_publish_ordered_finite_pressure(models::OrderedFiniteAdmissionCore& core,
    bool hasInService)
{
    PlaybackGeneration* tail = core.tail();
    int64_t logicalNow = tail == nullptr ? 0 : models::wrap_add(tail->target_source_microseconds,
        ticks_to_micros(max64(0, models::wrap_sub(now_stamp(), tail->source_clock_anchor_ticks))));
    if (queue_age_limit_enabled_.load() != 0) {
        OverflowPolicy policy = overflow_policy();
        models::OrderedFiniteAgeRepairResult repair = core.repair_waiting_time_pressure(logicalNow,
            queue_age_limit_microseconds_.load(), policy, capture_decision());
        for (const OutputWorkItem& item : repair.evicted) record_ordered_finite_item_dropped(item);
        record_ordered_finite_drops(static_cast<int32_t>(repair.evicted.size()));
        if (repair.has_clear_result) finish_ordered_finite_clear(repair.clear_result);
    }
    models::OrderedFinitePressureSnapshot pressure = core.measure_due_pressure(logicalNow, preview_decision());
    std::lock_guard<std::recursive_mutex> lock(sync_);
    has_published_queue_ = true;
    published_in_service_ = hasInService;
    queue_length_ = core.pending_count();
    outstanding_events_ = pressure.total_due_count;
    queue_age_microseconds_ = pressure.current_age_microseconds;
    if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
    if (queue_age_microseconds_ > maximum_queue_age_microseconds_) maximum_queue_age_microseconds_ = queue_age_microseconds_;
}

models::OrderedFiniteCapturedDecision EngineCore::capture_ordered_finite_decision(const EventView& midiEvent)
{
    models::OrderedFiniteCapturedDecision decision;
    decision.captured_event = midiEvent;
    decision.source_filtered = should_filter_ordered_source(midiEvent.event_index(), midiEvent);
    return decision;
}

models::OrderedFiniteCapturedDecision EngineCore::preview_ordered_finite_decision(const EventView& midiEvent)
{
    ChannelAttribute attribute;
    int32_t forcedValue;
    models::OrderedFiniteCapturedDecision decision;
    decision.captured_event = midiEvent;
    decision.source_filtered = channel_routing_.should_filter(midiEvent) ||
        channel_overrides_.should_suppress(midiEvent, attribute, forcedValue);
    return decision;
}

void EngineCore::record_ordered_finite_drops(int32_t count)
{
    if (count <= 0) return;
    std::lock_guard<std::recursive_mutex> lock(sync_);
    dropped_events_ = dropped_events_ > kInt64Max - count ? kInt64Max : dropped_events_ + count;
}

// the forced-or-chase work still waiting at the front of each generation (the prefix of a start
// or a Seek, see capture_ordered_generation_prefix), plus the item in service when it is such work.
int32_t EngineCore::ordered_finite_prefix_work(const models::OrderedFiniteAdmissionCore& core)
{
    int32_t count = core.has_in_service() && core.in_service().kind == OutputWorkItemKind::ForcedOrChaseMidi ? 1 : 0;
    for (const std::unique_ptr<PlaybackGeneration>& generation : core.generations().generations()) {
        for (const OutputWorkItem& item : generation->admitted()) {
            if (item.kind != OutputWorkItemKind::ForcedOrChaseMidi) break;
            if (count < kInt32Max) count++;
        }
    }
    return count;
}

// the Channels window's per-channel Dropped count for a song event the ordered queue dropped,
// as the classic Drop loop records it.
void EngineCore::record_ordered_finite_item_dropped(const OutputWorkItem& item)
{
    if (channel_monitoring_enabled_.load() == 0) return;
    if (item.kind == OutputWorkItemKind::ForcedOrChaseMidi || item.kind == OutputWorkItemKind::ProtectedSeekMarker) return;
    if (item.has_midi_event) channel_state_.record_dropped(item.midi_event);
    else if (item.source_event_index >= 0) channel_state_.record_dropped(event_at(item.source_event_index));
}

// After a "Clear buffer and jump to realtime" of the ordered finite queue (by the count limit or the age limit).
// as the classic Drop loop does after its clear, the forced values are marked to be sent again (the panic
// switches Sustain off) and the channel record forgets the silenced keys; song events dropped are counted per
// channel. A cleared prefix of a start or a Seek (its baseline, chase and forced values) is not a drop: it is
// requested again, at the place the clear jumped to, and sent at the next live boundary, after the work still in
// service and before any song event admitted later.
void EngineCore::finish_ordered_finite_clear(const models::OrderedFiniteClearResult& cleared)
{
    const bool trackChannels = channel_monitoring_enabled_.load() != 0;
    int32_t prefixCleared = 0;
    int32_t baselineChannels = 0;
    bool chaseCleared = false;
    for (const OutputWorkItem& item : cleared.cleared_work) {
        if (item.kind != OutputWorkItemKind::ForcedOrChaseMidi) {
            record_ordered_finite_item_dropped(item);
            continue;
        }
        prefixCleared++;
        const EventView& m = item.midi_event;
        const int channel = m.channel();
        ChannelAttribute attribute;
        int32_t value;
        if (channel < 0 || channel > 15) continue;
        if (ChannelOverrideState::try_classify(m, attribute, value) && channel_overrides_.get_value(channel, attribute) == value)
            continue;   // a forced value: sent again with all forced values (below)
        // also when the clear falls inside the channel's clean start, its reset sent but not yet the rest of it
        const int32_t underWay = clean_start_under_way_mask_.load();
        if ((underWay > 0 && (underWay & (1 << channel)) != 0) ||
            ((m.status() & 0xF0u) == 0xB0u && m.data_length > 1 && (m.data_byte(1) == 121 || m.data_byte(1) == 123)))
            baselineChannels |= 1 << channel;
        else
            chaseCleared = true;
    }
    if (trackChannels) {
        for (int32_t index = cleared.first_skipped_source_event_index; index < cleared.source_event_cursor_after; ++index) {
            EventView skipped = event_at(index);
            if (index != cleared.kept_source_event_index && !preview_ordered_finite_decision(skipped).source_filtered) channel_state_.record_dropped(skipped);
        }
    }
    record_ordered_finite_drops(cleared.dropped_events() - prefixCleared);
    if (cleared.requires_safety_reset()) {
        output_->panic();  // v1: try { _output.Panic(); } catch { }
        channel_overrides_.mark_all_forced_pending();
        if (trackChannels) {
            channel_state_.panic_direct();
            publish_channel_state(true);
        }
    }
    if (prefixCleared > 0) {
        channel_overrides_.mark_all_forced_pending();
        if (baselineChannels != 0 || chaseCleared) {
            // A baseline mask of 0 asks for the chase alone (apply_pending_state_chase sends no baseline for it).
            std::lock_guard<std::recursive_mutex> lock(sync_);
            const int32_t current = pending_baseline_mask_.load();
            pending_baseline_mask_.store((current < 0 ? 0 : current) | baselineChannels);
            pending_state_chase_forced_.store(1);
            pending_state_chase_event_index_.store(cleared.source_event_cursor_after > 0 ? song_index_of(cleared.source_event_cursor_after) : -1);
        }
    }
}

// Called by the worker when it takes a playback-preserving Seek request. With a tempo scale in use, the part after
// the target must play at the scale that is set now, exactly as after a plain Seek, so the target is placed on a map
// that starts again as one segment at that scale (adopt_ordered_seek_target starts it, after the work that was due
// before the Seek has been admitted on the old map). Without a tempo scale nothing changes: the request keeps the
// target and event index it was given.
void EngineCore::resolve_preserved_seek_request(PreservedSeekRequest& request)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    if (!time_map_.active() || !song_) {
        request.resolved_percent = 100;
        return;
    }
    int32_t percent = tempo_scale_percent_.load();
    request.resolved_percent = percent;
    request.target_microseconds = models::TimeMap::to_timeline_from_start(request.target_song_microseconds, percent);
    request.target_event_index = find_first_event_at_or_after(*song_, request.target_song_microseconds);
}

void EngineCore::adopt_ordered_seek_target(const PreservedSeekRequest& request)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    // The map starts again (the worker is the only reader and is the caller; the controller's changes wait on sync_).
    // A change of the scale made since the request was placed becomes a segment at the target.
    time_map_.reset(request.resolved_percent);
    int32_t scale = tempo_scale_percent_.load();
    if (scale != request.resolved_percent && !time_map_.append_at_timeline(request.target_microseconds, scale))
        tempo_scale_percent_.store(time_map_.percent());
    begin_shared_live_epoch();   // the new generation reads the song from the target
    start_event_index_ = request.target_event_index;
    transport_base_ticks_ = micros_to_ticks(request.target_microseconds);
    run_start_stamp_ = now_stamp();
    pending_state_chase_event_index_.store(-1);
    effective_speed_frontier_microseconds_ = request.target_microseconds;
    if (request.generation == preserved_seek_generation_) intended_timeline_override_microseconds_ = -1;
    ++taken_seeks_unplayed_;   // until its marker is sent (dispatch_ordered_work_item)
    taken_seek_song_microseconds_ = request.target_song_microseconds;
    taken_seek_event_index_ = request.target_event_index;
}

void EngineCore::admit_ordered_unlimited_due(OrderedUnlimitedQueueAdapter& adapter, int64_t nowStamp)
{
    PlaybackGeneration* tail = adapter.tail();
    while (tail != nullptr && !tail->is_admission_closed() && tail->source_event_cursor < event_count()) {
        EventView midiEvent = event_at(tail->source_event_cursor);
        int64_t deltaUs = max64(0, models::wrap_sub(midiEvent.micros, tail->target_source_microseconds));
        int64_t dueStamp = saturating_add_ticks(tail->source_clock_anchor_ticks, micros_to_ticks(deltaUs));
        if (dueStamp > nowStamp) break;
        bool filtered = should_filter_ordered_source(tail->source_event_cursor, midiEvent);
        if (!adapter.try_admit_next(midiEvent, filtered))
            raise("InvalidOperationException", "The ordered Queue generation could not admit due source work.");
    }
}

void EngineCore::append_ordered_seek_requests(OrderedUnlimitedQueueAdapter& adapter, int64_t nowStamp)
{
    while (true) {
        PreservedSeekRequest request;
        {
            std::lock_guard<std::recursive_mutex> lock(sync_);
            if (preserved_seek_requests_.empty()) return;
            request = preserved_seek_requests_.front();
            preserved_seek_requests_.pop_front();
            resolve_preserved_seek_request(request);
        }
        // Close the target generation only after admitting everything that
        // became due before this request was observed.
        admit_ordered_unlimited_due(adapter, nowStamp);
        channel_overrides_.mark_all_forced_pending();
        std::vector<EventView> prefix = capture_ordered_generation_prefix(request.target_event_index,
            request.target_microseconds);
        note_shared_live_closing(adapter.tail());   //
        if (!adapter.try_append_seek(request.target_microseconds, request.target_event_index, prefix, nowStamp, 0))
            raise("InvalidOperationException", "Too many ordered playback generations are pending.");
        adopt_ordered_seek_target(request);
        admit_ordered_unlimited_due(adapter, nowStamp);
    }
}

std::vector<EventView> EngineCore::capture_ordered_generation_prefix(int32_t targetEventIndex,
    int64_t targetMicroseconds)
{
    std::vector<EventView> prefix;
    std::shared_ptr<const PlaybackSong> song;
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        song = song_;
    }
    if (!song) return prefix;
    // DD-280): the clean start of a new output or a new song on a device kept open, and of an
    // output's "ready" not yet applied, as apply_pending_state_chase does in the classic loops: the baseline of the
    // requested channels, then the chase (forced for a new output whatever the chase option says). This prefix
    // carries the chase of the start or Seek, so a chase left requested by the start is taken here, never sent again
    // at a later boundary.
    pending_state_chase_event_index_.store(-1);
    const int32_t baselineMask = pending_baseline_mask_.exchange(-1);
    const bool forcedChase = pending_state_chase_forced_.exchange(0) != 0;
    if (baselineMask > 0) {   // under way until this prefix's messages are sent (dispatch_ordered_work_item)
        clean_start_under_way_mask_.store(baselineMask);
        clean_start_under_way_forced_.store(forcedChase ? 1 : 0);
    }
    const bool chaseDue = targetEventIndex > 0 && (chase_midi_state_on_play_seek_.load() != 0 || forcedChase);
    if (chaseDue) prefix = chase_messages(*song, targetEventIndex, targetMicroseconds);
    if (baselineMask >= 0) {
        std::vector<EventView> baseline = baseline_messages(*song, static_cast<uint16_t>(baselineMask),
            chaseDue ? targetEventIndex : 0, prefix);
        baseline.insert(baseline.end(), prefix.begin(), prefix.end());
        prefix.swap(baseline);
    }
    for (int channel = 0; channel < 16; ++channel) {
        int32_t mask = channel_overrides_.take_pending_mask(channel);
        if (!channel_routing_.is_enabled(channel)) {
            channel_overrides_.requeue(channel, mask);
            continue;
        }
        while (mask != 0) {
            int32_t bit = mask & -mask;
            int attributeIndex = 0;
            for (int32_t scan = bit; (scan >>= 1) != 0;) attributeIndex++;
            mask &= ~bit;
            ChannelAttribute attribute = static_cast<ChannelAttribute>(attributeIndex);
            int32_t value = channel_overrides_.get_value(channel, attribute);
            if (value == ChannelOverrideState::kAutoValue) continue;
            prefix.push_back(ChannelOverrideState::create_message(channel, attribute, value, -1, targetMicroseconds));
        }
    }
    return prefix;
}

bool EngineCore::should_filter_ordered_source(int32_t, const EventView& midiEvent)
{
    if (channel_routing_.should_filter(midiEvent)) {
        channel_routing_.record_filtered(midiEvent.channel());
        uses_pre_admission_filter_accounting_.store(1);
        return true;
    }
    ChannelAttribute attribute;
    int32_t forcedValue;
    if (!channel_overrides_.should_suppress(midiEvent, attribute, forcedValue)) return false;
    channel_overrides_.record_suppressed(midiEvent.channel());
    uses_pre_admission_filter_accounting_.store(1);
    return true;
}

// `keepRefusedOnRelease` (only the ordered Wait loop): returns false, with nothing recorded or counted,
// when the message came back refused because Stop or Pause released the output's wait; the loop keeps the item and
// sends it again when playing goes on (or a restart continues at it). As does in the classic Wait loop.
bool EngineCore::dispatch_ordered_work_item(const OutputWorkItem& item, bool keepRefusedOnRelease)
{
    // the forced values that came back refused right after a song reset belong straight after it, so they
    // go before this item; the live-control boundary waits for an empty queue, and a late worker (a busy PC) has already
    // taken the channel's next song message in with the reset.
    if (forced_resend_before_next_item_ && dispatch_suspended_.load() == 0) {   // not while the Pause still holds the output
        forced_resend_before_next_item_ = false;
        apply_pending_overrides();
        if (dispatch_suspended_.load() != 0) forced_resend_before_next_item_ = true;   // a Pause came in between
    }
    if (item.kind == OutputWorkItemKind::ProtectedSeekMarker) {
        if (!dispatch_protected_all_notes_off(keepRefusedOnRelease)) return false;
        std::lock_guard<std::recursive_mutex> lock(sync_);
        if (taken_seeks_unplayed_ > 0 && is_active()) --taken_seeks_unplayed_;   // the older messages are out; its own follow
        return true;
    }
    EventView midiEvent = item.has_midi_event ? item.midi_event : event_at(item.source_event_index);
    // a generation's prefix goes out before its first song event, so a clean start is all sent by now.
    if (item.kind != OutputWorkItemKind::ForcedOrChaseMidi && clean_start_under_way_mask_.load(std::memory_order_relaxed) > 0 &&
        is_active())
        clean_start_sent();
    if (item.kind == OutputWorkItemKind::ForcedOrChaseMidi) {
        bool trackChannels = channel_monitoring_enabled_.load() != 0;
        send_rate_counted_essential_event(midiEvent);
        if (keepRefusedOnRelease && last_send_refused_on_release()) return false;
        ChannelAttribute attribute;
        int32_t value;
        bool forced = ChannelOverrideState::try_classify(midiEvent, attribute, value) && midiEvent.channel() >= 0 &&
            channel_overrides_.get_value(midiEvent.channel(), attribute) == value;
        if (trackChannels) {
            if (forced) channel_state_.record_override_applied(midiEvent.channel(), attribute, value);
            else channel_state_.record_successful(midiEvent);
            publish_channel_state(true);
        }
        return true;
    }

    // a channel muted (or a value forced) during a Pause that keeps the queue: what the loop had already taken in is
    // left out, as in the ordinary loops. While playing, such a change waits for the queue, so nothing else is met here.
    if (filter_admitted_ && should_filter_ordered_source(item.source_event_index, midiEvent))
        return true;

    int64_t providerStart;
    int64_t providerEnd;
    send_scheduled_event(midiEvent, channel_monitoring_enabled_.load() != 0, providerStart, providerEnd);
    if (keepRefusedOnRelease && last_send_refused_on_release()) { undo_refused_rule(); return false; }
    int64_t actualUs = ticks_to_micros(current_transport_ticks());
    int64_t lag = max64(0, models::wrap_sub(actualUs, item.logical_output_microseconds));
    {
        std::lock_guard<std::recursive_mutex> lock(sync_);
        processed_events_++;
        last_dispatched_microseconds_ = item.logical_output_microseconds;
        current_lag_microseconds_ = lag;
        if (lag > maximum_lag_microseconds_) maximum_lag_microseconds_ = lag;
    }
    publish_channel_state(false);
    // (DD-434): straight after a song's reset all controllers, before the next song event.
    if (channel_overrides_.any_changes()) { count_rewritten(); send_forced_after_song_reset(midiEvent); }
    return true;
}

// the first song event the ordered Wait loop has not sent: `inService` (taken from the queue, not sent or
// refused) when it is a song event, else the first song event still queued, else the next one not yet admitted. Only
// while one playback generation is live: with a preserved seek in the queue (or its All Notes Off marker in service)
// the place is the seek target's time, so -1 (the restart then continues from the time, as before).
int32_t EngineCore::ordered_unlimited_resume_index(const OrderedUnlimitedQueueAdapter& adapter,
    const OutputWorkItem* inService) const
{
    if (adapter.live_generation_count() != 1) return -1;
    if (inService != nullptr) {
        if (inService->kind == OutputWorkItemKind::SourceMidi) return inService->source_event_index;
        if (inService->kind == OutputWorkItemKind::ProtectedSeekMarker) return -1;
    }
    const PlaybackGeneration* generation = adapter.tail();
    if (generation == nullptr) return -1;
    for (const OutputWorkItem& item : generation->admitted())
        if (item.kind == OutputWorkItemKind::SourceMidi) return item.source_event_index;
    return generation->source_event_cursor;
}

void EngineCore::publish_ordered_unlimited_pressure(const OrderedUnlimitedQueueAdapter& adapter, bool inService)
{
    std::lock_guard<std::recursive_mutex> lock(sync_);
    has_published_queue_ = true;
    published_in_service_ = inService;
    queue_length_ = adapter.pending_work_count();
    outstanding_events_ = queue_length_ + (inService ? 1 : 0);
    if (outstanding_events_ > maximum_queue_length_) maximum_queue_length_ = outstanding_events_;
}

} // namespace engine
} // namespace midibn
