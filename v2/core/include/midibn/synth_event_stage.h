// The synth event buffer as one integrated synth uses it (register DD-331; reworked in an earlier change): the
// SynthEventBuffer (midibn/synth_event_buffer.h) in front of the synth's own timed queue, plus whoever empties it, the
// settings, and the reset / panic markers. Used by the desktop integrated synths: Sonivox on Windows and Linux, and the
// private Windows BASSMIDI build.
//
//   player's output thread --push()--> [event buffer: size, when full] --consumer--> sink() = the synth's own queue
//
// When the synth takes messages ("Steady event intake", the user's name for it):
//   Immediately       the event thread takes messages as soon as they arrive (the default).
//   Once per block    the audio thread takes what waits at the start of every audio block.
//   Steadily          the event thread takes at most (size - 1) messages every N microseconds (0.5 to 50 ms) by a precise
//                     timer: a constant ceiling of (size - 1) / N, whatever the sound device does.
// How a taken message is placed in time (EventTiming):
//   Even     the message keeps the moment the buffer accepted it, so a slowed passage plays evenly stretched.
//   Bursts   the message is applied at the moment it is taken, so a slowed passage plays in bursts at the take rhythm.
//
// Threads: push(), discard_pending() and push_panic() on the player's output thread (one producer; request_panic() from any thread
// only notes a wish that the producer or the consumer carries out); on_audio_block() on
// the audio thread; apply(), start(), stop() on any other thread (the window, open/close); statistics from any thread.
// The sink, the reset and the panic callbacks run on the consumer: the event thread, or the audio thread in "once per block"
// mode, never both at once (a change of the intake hands over cleanly, see apply()).
#pragma once

#include "midibn/synth_event_buffer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace output {

enum class IntakeMode : uint8_t { Immediately = 0, PerBlock = 1, Steady = 2 };
enum class EventTiming : uint8_t { Even = 0, Bursts = 1 };

// the default of "Keep each audio block on time", one constant for every built-in synth page (Windows,
// Linux, Android's native settings; Android's Java side has SynthHooks.KEEP_BLOCK_DEFAULT, compared by a host test). The user's
// decision: on if a measurement on the Sony shows that it does not hold back ordinary songs, else off.
static constexpr bool kKeepBlockOnTimeDefault = true;

struct EventBufferSettings {
    static constexpr uint32_t kDefaultSize = 4096;     // OmniMIDI's default too
    static constexpr uint32_t kDefaultWaitLimitMs = 2000;
    static constexpr uint32_t kStepMinUs = 500;        // "steadily, every [ ] ms": 0.5 to 50 ms
    static constexpr uint32_t kStepMaxUs = 50000;
    static constexpr uint32_t kStepDefaultUs = 1000;
    uint32_t size = kDefaultSize;
    WhenFull when_full = WhenFull::DropOldest;     // the user's decision of 2026-11-09: Drop oldest events is the default
    // (P1-5, project decision of 11-09 settings review item 2): any time from kWaitLimitMinMs to kWaitLimitMaxMs, as on
    // Android (the list 0.5 s, 1 s, 2 s (default), 5 s, 10 s, or Custom...), or 0 = no limit (the tick box beside the list).
    static constexpr uint32_t kWaitLimitMinMs = 50;
    static constexpr uint32_t kWaitLimitMaxMs = 10000;
    uint32_t wait_limit_ms = kDefaultWaitLimitMs;
    IntakeMode intake = IntakeMode::Immediately;
    uint32_t intake_step_us = kStepDefaultUs;      // used when intake is Steady
    EventTiming timing = EventTiming::Even;        // Even is the default (the user's answer 19, 2026-11-03, after the measurements)
    // "Keep each audio block on time" (project decision of 11-18: with every "When full"
    // choice, default kKeepBlockOnTimeDefault): the built-in synthesizer (Sonivox) hands messages over in each audio block only while
    // the hand-over time so far plus the previous block's measured mixing time still fits in the block (in Wait the song slows down;
    // in the Drop choices the rule drops what does not fit). The Sonivox outputs pass it to the synth (follow_queue_rule); BASSMIDI
    // has no such per-block hand-over yet and ignores it.
    bool keep_block_on_time = kKeepBlockOnTimeDefault;
    // project decision):
    // "Per-block time limit in Wait" (provisional name), used only with When full = Wait while "Keep each audio block on time" is
    // off: each audio block of the built-in synthesizer (Sonivox) stops handing messages over at the Drop choices' time limit; the
    // rest waits for the next block, in order, nothing is dropped. BASSMIDI has no per-block hand-over and ignores it.
    bool wait_block_limit = false;
    // (project decision of 12-13; the earlier change's prototype made visible): "Lateness limit" (PROVISIONAL name), used only with the
    // Drop choices, in the place of the Wait limit: a message more than this many milliseconds late is dropped instead of played.
    // 0 = no lateness limit (the tick box beside the list unticked), the default: the prototype's default, so nothing changes for
    // anyone who does not set it (the lead's choice). Any time from kLateDropMinMs to kLateDropMaxMs (the synth's own maximum).
    // The Sonivox outputs pass it to the synth (follow_queue_rule); BASSMIDI ignores it.
    static constexpr uint32_t kLateDropMinMs = 10;
    static constexpr uint32_t kLateDropMaxMs = 10000;
    static constexpr uint32_t kLateDropTickMs = 200;   // what ticking the box gives when no time was set before
    uint32_t late_drop_ms = 0;
    bool operator==(const EventBufferSettings& o) const
    {
        return size == o.size && when_full == o.when_full && wait_limit_ms == o.wait_limit_ms && intake == o.intake &&
            intake_step_us == o.intake_step_us && timing == o.timing && keep_block_on_time == o.keep_block_on_time &&
            wait_block_limit == o.wait_block_limit && late_drop_ms == o.late_drop_ms;
    }
    bool operator!=(const EventBufferSettings& o) const { return !(*this == o); }
};

// A wait limit brought into its range: 0 stays 0 (no limit); anything else becomes 50 ms to 10 s.
inline uint32_t clamp_wait_limit_ms(uint32_t ms)
{
    if (ms == 0) return 0;
    return std::max(EventBufferSettings::kWaitLimitMinMs, std::min(ms, EventBufferSettings::kWaitLimitMaxMs));
}
// a lateness limit brought into its range: 0 stays 0 (off); anything else becomes 10 ms to 10 s.
inline uint32_t clamp_late_drop_ms(uint32_t ms)
{
    if (ms == 0) return 0;
    return std::max(EventBufferSettings::kLateDropMinMs, std::min(ms, EventBufferSettings::kLateDropMaxMs));
}
// the lateness limits the Synth pages list (the word table's LatenessLimit choices; "Custom..." follows them,
// and "off" is the tick box beside the list).
inline const uint32_t* late_drop_list_ms() { static const uint32_t c[5] = { 50, 100, 200, 500, 1000 }; return c; }
static constexpr int kLateDropListCount = 5;
inline int late_drop_list_index(uint32_t ms)
{
    if (ms == 0) return -1;
    for (int k = 0; k < kLateDropListCount; ++k) if (late_drop_list_ms()[k] == ms) return k;
    return kLateDropListCount;
}
// (P1-5): the wait limits the player's Synth pages list, in their order (the shared word table's WaitLimit
// choices, as on Android; "Custom..." follows them, and "no limit" is the tick box beside the list).
inline const uint32_t* wait_limit_list_ms() { static const uint32_t c[5] = { 500, 1000, 2000, 5000, 10000 }; return c; }
static constexpr int kWaitLimitListCount = 5;
// The list position of a limit: 0 to 4, or kWaitLimitListCount ("Custom...") for any other time; -1 for no limit.
inline int wait_limit_list_index(uint32_t ms)
{
    if (ms == 0) return -1;
    for (int k = 0; k < kWaitLimitListCount; ++k) if (wait_limit_list_ms()[k] == ms) return k;
    return kWaitLimitListCount;
}
// A limit as the list writes it, as Android does: "no limit", "500 ms", "2 s", "3.5 s".
inline std::string wait_limit_name(uint32_t ms)
{
    if (ms == 0) return "no limit";
    char b[32];
    if (ms < 1000) std::snprintf(b, sizeof b, "%u ms", ms);
    else if (ms % 1000 == 0) std::snprintf(b, sizeof b, "%u s", ms / 1000);
    else if (ms % 100 == 0) std::snprintf(b, sizeof b, "%.1f s", ms / 1000.0);
    else std::snprintf(b, sizeof b, "%.3f s", ms / 1000.0);
    return b;
}
// OmniMIDI's way of counting: size N holds N-1 waiting messages. Size 1 holds one, like size 2, and behaves exactly like it
// (project decision of 11-20; OmniMIDI's own size 1 is a mailbox that never waits).
inline uint32_t event_buffer_holds(uint32_t size) { return size >= 2 ? size - 1 : 1; }

// The ceiling line of the panel, for example "At most 4,095 events every 2 ms = about 2.0 million per second."
inline std::string describe_intake_ceiling(const EventBufferSettings& s)
{
    char b[160];
    const uint32_t holds = event_buffer_holds(s.size);
    const char* events = holds == 1 ? "event" : "events";   // (look review): "At most 1 event" at size 2
    if (s.intake == IntakeMode::Steady) {
        const double per_s = static_cast<double>(holds) * 1e6 / static_cast<double>(s.intake_step_us);
        char step[32];
        if (s.intake_step_us % 1000 == 0) std::snprintf(step, sizeof step, "%u ms", s.intake_step_us / 1000);
        else std::snprintf(step, sizeof step, "%.2f ms", s.intake_step_us / 1000.0);
        if (per_s >= 1e6) std::snprintf(b, sizeof b, "At most %s %s every %s = about %.1f million per second.", group_digits(holds).c_str(), events, step, per_s / 1e6);
        else std::snprintf(b, sizeof b, "At most %s %s every %s = about %s per second.", group_digits(holds).c_str(), events, step, group_digits(static_cast<uint64_t>(per_s + 0.5)).c_str());
        return b;
    }
    if (s.intake == IntakeMode::PerBlock) {
        std::snprintf(b, sizeof b, "At most %s %s every audio block (the rate follows the sound device's block length).", group_digits(holds).c_str(), events);
        return b;
    }
    return "Events are taken as soon as they arrive: no ceiling.";
}

// The settings in a synth's settings file (synth.ini), under `prefix` ("sonivox.", "bassmidi."). Ini: the synths' IniFile
// (get_int / set_int / erase_prefix), one copy per platform.
template <class Ini> void save_event_buffer_settings(Ini& ini, const std::string& prefix, const EventBufferSettings& s)
{
    ini.set_int(prefix + "event_buffer_size", static_cast<int>(s.size));
    ini.set_int(prefix + "event_buffer_full", static_cast<int>(s.when_full));
    ini.set_int(prefix + "event_buffer_wait_limit_ms", static_cast<int>(s.wait_limit_ms));
    ini.set_int(prefix + "event_buffer_intake", static_cast<int>(s.intake));
    ini.set_int(prefix + "event_buffer_step_us", static_cast<int>(s.intake_step_us));
    ini.set_int(prefix + "event_buffer_timing", static_cast<int>(s.timing));
    // written as 1 or 0, so an "off" stays off whatever the default (no key = the default)
    ini.set_int(prefix + "event_buffer_keep_block", s.keep_block_on_time ? 1 : 0);
    // The keys of the earlier versions are read once (load_event_buffer_settings) and then dropped.
    ini.erase_prefix(prefix + "event_buffer_wait");
    ini.erase_prefix(prefix + "event_buffer_audio_thread");
    ini.erase_prefix(prefix + "event_buffer_omnimidi_timing");
    // erase_prefix("..._wait") also matches "..._wait_limit_ms" (and the earlier change's "..._wait_block_limit"): written after it.
    ini.set_int(prefix + "event_buffer_wait_limit_ms", static_cast<int>(s.wait_limit_ms));
    ini.set_int(prefix + "event_buffer_wait_block_limit", s.wait_block_limit ? 1 : 0);   // written as 1 or 0
    ini.set_int(prefix + "event_buffer_late_drop_ms", static_cast<int>(s.late_drop_ms));   // 0 = off
}
template <class Ini> EventBufferSettings load_event_buffer_settings(const Ini& ini, const std::string& prefix)
{
    EventBufferSettings s;
    const int most = static_cast<int>(std::min<uint32_t>(max_event_buffer_size(), 0x7FFFFFFFu));
    s.size = static_cast<uint32_t>(ini.get_int(prefix + "event_buffer_size", static_cast<int>(EventBufferSettings::kDefaultSize), 1, most));
    const std::string full_key = prefix + "event_buffer_full";
    if (!ini.get(full_key).empty()) {   // a damaged or unknown saved number falls back to the default (Drop oldest events), not Drop newest events
        const int v = ini.get_int(full_key, static_cast<int>(WhenFull::DropOldest), -1000000, 1000000);
        s.when_full = (v >= 0 && v <= 4) ? static_cast<WhenFull>(v) : WhenFull::DropOldest;
    }
    else if (!ini.get(prefix + "event_buffer_wait").empty())   // an earlier version's key (Wait on/off); with neither key, the default
        s.when_full = ini.get_int(prefix + "event_buffer_wait", 0, 0, 1) ? WhenFull::Wait : WhenFull::Drop;
    const int limit = ini.get_int(prefix + "event_buffer_wait_limit_ms", static_cast<int>(EventBufferSettings::kDefaultWaitLimitMs), 0, 3600000);
    s.wait_limit_ms = clamp_wait_limit_ms(static_cast<uint32_t>(limit));   // (P1-5): any time from 50 ms to 10 s, or 0 = no limit
    s.keep_block_on_time = ini.get_int(prefix + "event_buffer_keep_block", kKeepBlockOnTimeDefault ? 1 : 0, 0, 1) != 0;   // no key = the default
    s.wait_block_limit = ini.get_int(prefix + "event_buffer_wait_block_limit", 0, 0, 1) != 0;   // no key = off
    s.late_drop_ms = clamp_late_drop_ms(static_cast<uint32_t>(ini.get_int(prefix + "event_buffer_late_drop_ms", 0, 0, 3600000)));   // no key = off
    const std::string intake_key = prefix + "event_buffer_intake";
    if (!ini.get(intake_key).empty()) {
        s.intake = static_cast<IntakeMode>(ini.get_int(intake_key, 0, 0, 2));
    } else if (ini.get_int(prefix + "event_buffer_audio_thread", 0, 0, 1)) {
        s.intake = IntakeMode::PerBlock;
    } else if (ini.get_int(prefix + "event_buffer_omnimidi_timing", 0, 0, 1)) {
        s.intake = IntakeMode::Steady;                      // the old "Imitate OmniMIDI's timing" is "steadily, every 1 ms"
        s.intake_step_us = 1000;
    }
    s.intake_step_us = static_cast<uint32_t>(ini.get_int(prefix + "event_buffer_step_us", static_cast<int>(s.intake_step_us),
        static_cast<int>(EventBufferSettings::kStepMinUs), static_cast<int>(EventBufferSettings::kStepMaxUs)));
    s.timing = ini.get_int(prefix + "event_buffer_timing", 0, 0, 1) ? EventTiming::Bursts : EventTiming::Even;
    return s;
}

// the short messages an integrated synth output collects between the player's begin_send_batch and
// end_send_batch (at most kMax), handed to the event buffer with one push_batch: one clock reading, one lock ("Drop oldest") and
// at most one wake-up of the event thread per group instead of per message. Sending thread only.
struct ShortMessageGroup {
    static const size_t kMax = 64;
    size_t count = 0;
    uint8_t bytes[kMax][3] = {};
    SynthEventBuffer::BatchMessage msgs[kMax] = {};
    // Adds one message (1-3 bytes); true = the group is full now and must be handed over.
    bool add(const uint8_t* b, size_t n)
    {
        uint8_t* d = bytes[count];
        d[0] = b[0]; d[1] = n > 1 ? b[1] : 0; d[2] = n > 2 ? b[2] : 0;
        msgs[count].data = d;
        msgs[count].length = n;
        return ++count == kMax;
    }
    // keeps messages first..count-1 (moved to the front, order kept).
    void keep_from(size_t first)
    {
        size_t n = 0;
        for (size_t k = first; k < count; ++k, ++n) {
            if (n != k) { bytes[n][0] = bytes[k][0]; bytes[n][1] = bytes[k][1]; bytes[n][2] = bytes[k][2]; }
            msgs[n].data = bytes[n];
            msgs[n].length = msgs[k].length;
        }
        count = n;
    }
};

// The time stamp of the message the consumer is handing to the synth right now, on that thread only (0 = none). For a
// synth whose own queue stamps messages with its own clock when they arrive (Sonivox): its clock returns this value while
// it is set, so the message keeps the moment the stage chose (event_time_us).
inline uint64_t& consumer_stamp_us()
{
    static thread_local uint64_t stamp = 0;
    return stamp;
}

inline uint64_t steady_now_us() { return precise_clock_us(); }

// A 32-bit stamp of `clock` widened back to the clock's 64 bits (the stamp is at most 2^32 us, about 71 minutes, old).
inline uint64_t widen_stamp(uint32_t ts32, uint64_t now)
{
    return now - static_cast<uint32_t>(static_cast<uint32_t>(now) - ts32);
}

class SynthEventStage {
public:
    // Hands one message to the synth's own queue. Returns false when that queue has no room now: the message stays in the
    // event buffer and is offered again (nothing is lost behind the user-visible buffer; the buffer's "when full" rule
    // decides what happens to newer messages meanwhile).
    using Sink = std::function<bool(const BufferedEvent&)>;
    using Action = std::function<void()>;
    enum Marker : uint32_t { kResetMarker = 1, kPanicMarker = 2 };

    explicit SynthEventStage(uint32_t initial_size = EventBufferSettings::kDefaultSize) : buffer_(event_buffer_holds(initial_size))
    {
        settings_.size = initial_size;
        apply_to_buffer(settings_);
        // (review fable-wait F7): a release refused by the Wait limit leaves no note sounding: every note is released in
        // its place (the same repair the lost sound device already had), on every platform that uses this stage.
        buffer_.set_timeout_release_marker(kPanicMarker);
    }
    ~SynthEventStage() { stop(); }
    SynthEventStage(const SynthEventStage&) = delete;
    SynthEventStage& operator=(const SynthEventStage&) = delete;

    // ---- settings (any thread but the audio and producer threads; take effect at once, also while playing) --------------
    // The size is limited as max_event_buffer_size() says; a bigger one is cut to it. False (and `error` set) when the
    // memory could not be had: the earlier size stays.
    bool apply(const EventBufferSettings& wanted, std::string* error = nullptr)
    {
        std::lock_guard<std::mutex> lock(control_);
        EventBufferSettings s = wanted;
        s.size = std::max<uint32_t>(1, std::min(s.size, max_event_buffer_size()));
        s.intake_step_us = std::max(EventBufferSettings::kStepMinUs, std::min(s.intake_step_us, EventBufferSettings::kStepMaxUs));
        s.wait_limit_ms = clamp_wait_limit_ms(s.wait_limit_ms);   // (P1-5)
        s.late_drop_ms = clamp_late_drop_ms(s.late_drop_ms);      //
        bool ok = true;
        if (!buffer_.set_capacity(event_buffer_holds(s.size))) {
            ok = false;
            s.size = settings_.size;
            if (error) *error = "There is not enough free memory for that size, so the earlier size stays.";
        }
        const bool intake_changed = (s.intake == IntakeMode::PerBlock) != (settings_.intake == IntakeMode::PerBlock);
        settings_ = s;
        apply_to_buffer(s);
        if (started_ && intake_changed) hand_over_locked();
        return ok;
    }
    EventBufferSettings settings() const
    {
        std::lock_guard<std::mutex> lock(control_);
        return settings_;
    }
    // The clock used for the stamps (microseconds; the synth's own clock). Set before start().
    void set_clock(std::function<uint64_t()> clock) { clock_ = std::move(clock); }

    // ---- open / close ----------------------------------------------------------------------------------------------------
    // Empties the buffer, zeroes its statistics and starts the chosen consumer. `reset` runs at the reset marker (the
    // player's reset: clear the synth's own queue), `panic` at the panic marker (all notes off, sent to the synth's queue).
    void start(Sink sink, Action reset, Action panic)
    {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
        sink_ = std::move(sink);
        reset_ = std::move(reset);
        panic_ = std::move(panic);
        buffer_.reset_all();
        synth_full_ = 0;
        panic_wanted_.store(false);
        buffer_.resume_waits();
        started_ = true;
        hand_over_locked();
    }
    // Releases a waiting sender at once (its message is refused and counted as "stopped while waiting"), stops the event
    // thread and ends the audio thread's part. What is still waiting is dropped with the synth.
    void stop()
    {
        std::lock_guard<std::mutex> lock(control_);
        stop_locked();
    }
    // Stop and Pause: a sender waiting in the buffer (also with "no limit") comes back at once with its message refused.
    // Playing again: resume_waiting().
    void release_waiting_sender() { buffer_.abort_waits(); }
    void resume_waiting() { buffer_.resume_waits(); }
    bool started() const { return started_.load(); }
    // The consumer that empties the buffer now (the setting may differ for an instant during a hand-over).
    bool event_thread_running() const { return pump_.joinable(); }
    bool audio_thread_drains() const { return audio_drains_.load(); }

    // ---- producer (the player's output thread) ---------------------------------------------------------------------------
    PushResult push(const uint8_t* data, size_t length, uint32_t source = 0)
    {
        place_wanted_panic();   // a "Stop all sound" pressed before this message comes before it
        const PushResult r = buffer_.push_stamped([this] { return static_cast<uint32_t>(now()); }, data, length, source);
        place_wanted_panic();   // ... and one pressed while this message waited for room comes right after it
        return r;
    }
    // many short messages at once (see SynthEventBuffer::push_batch_stamped): one clock reading and one publish for the lot.
    // Returns how many were accepted; the rest were refused and counted by the buffer.
    // `stopped_at` as in SynthEventBuffer::push_batch_stamped (a Wait batch cut where Stop or Pause released the wait).
    // `panic_first` false (a group the integrated synth output collected over the last few sends): a "Stop all
    // sound" asked for meanwhile usually comes after the whole group, so it also silences what the player sent just before the press
    // (the consumer may also place it itself after draining, before the group arrives: then the old order, harmless).
    size_t push_batch(const SynthEventBuffer::BatchMessage* msgs, size_t count, size_t* bytes_accepted = nullptr, size_t* stopped_at = nullptr,
        bool panic_first = true)
    {
        if (panic_first) place_wanted_panic();
        const size_t n = buffer_.push_batch_stamped([this] { return static_cast<uint32_t>(now()); }, msgs, count, bytes_accepted, stopped_at);
        place_wanted_panic();
        return n;
    }
    // a message the producer dropped itself (see SynthEventBuffer::count_dropped), counted under Dropped.
    void count_dropped() { buffer_.count_dropped(); }
    // The player's reset: everything not yet handed to the synth is skipped (counted), then the synth's own queue is
    // cleared at that place. Never waits, never dropped.
    void discard_pending()
    {
        buffer_.discard_pending();
        push_marker(kResetMarker);
    }
    // All notes off (the player's panic) as one in-band marker: it never waits and is never dropped, even with a full buffer
    // in Wait mode at size 1 or 2 (a Stop is never slowed down by its own all-notes-off).
    bool push_panic() { panic_wanted_.store(false, std::memory_order_relaxed); return push_marker(kPanicMarker); }

    // "Stop all sound" in the synth's own window (any thread, never waits). The buffer has ONE writer, the
    // player's sending thread; the window used to push the panic marker beside it, and with Wait, Drop newest events and Drop
    // newest notes accepted messages were lost and the sender could hang. Now the request is only noted, and the all-notes-off
    // is placed at one point of the message order by whoever comes first: the sender, at its next push (before that message,
    // or right after a message that was waiting for room), or the consumer once everything sent so far has been handed over
    // (the player is idle). Costs the sender one plain load per message.
    void request_panic() { panic_wanted_.store(true, std::memory_order_release); buffer_.poke_consumer(); }   // an idle pump applies it at once

    // ---- consumer helpers (call from the sink) ------------------------------------------------------------------------------
    // The moment (in the stage's clock, microseconds) the synth should apply the message it is being handed: the moment the
    // buffer accepted it (Even), or the moment of this take (Bursts).
    uint64_t event_time_us(const BufferedEvent& ev) const
    {
        if (bursts_.load(std::memory_order_relaxed)) return take_us_;
        // no clock reading per message: the stamp is widened from the reading made when this take began (a take only
        // hands over messages that were already there). Only for a stamp at most 10 minutes before that reading: one that seems to
        // lie after it is either a moment newer or more than an hour old (the app was frozen), and only the clock tells which.
        const uint32_t age = static_cast<uint32_t>(near_us_) - ev.ts_us;
        if (near_us_ != 0 && age < kNearUs) return near_us_ - age;
        near_us_ = now();
        return widen_stamp(ev.ts_us, near_us_);
    }

    // ---- audio thread ------------------------------------------------------------------------------------------------------
    // At the start of every audio block, before the synth renders. In "once per block" mode this takes what was waiting
    // when it was called (at most "size" messages: the OmniMIDI rule); otherwise it does nothing.
    void on_audio_block()
    {
        audio_busy_.store(true, std::memory_order_seq_cst);
        if (audio_drains_.load(std::memory_order_seq_cst)) {
            near_us_ = take_us_ = now();
            buffer_.drain_while([this](const BufferedEvent& ev) { return consume(ev); });
            take_wanted_panic();
        }
        audio_busy_.store(false, std::memory_order_release);
    }

    // ---- statistics (any thread) -----------------------------------------------------------------------------------------
    SynthEventBufferStats stats() const { return buffer_.stats(); }
    // clears every figure the statistics show; safe while playing (see SynthEventBuffer::reset_statistics_live).
    void reset_statistics_live() { buffer_.reset_statistics_live(); synth_full_.store(0, std::memory_order_relaxed); }
    // Times the consumer found the synth's own queue full and kept the message in the event buffer.
    uint64_t synth_queue_full_holds() const { return synth_full_.load(); }
    // The plain-language statistics lines (fill, dropped because full, time the player waited, waits that hit the limit).
    std::vector<std::string> describe_lines() const
    {
        const SynthEventBufferStats s = stats();
        const EventBufferSettings set = settings();
        std::vector<std::string> out;
        std::string intake = set.intake == IntakeMode::PerBlock ? "once per audio block" : set.intake == IntakeMode::Steady
            ? "steadily, every " + ms(set.intake_step_us) : "immediately";
        std::string a = "Event buffer (size " + group_digits(set.size) + "): " + group_digits(s.fill) + " of " + group_digits(s.size) + " waiting (most " +
            group_digits(s.peak_fill) + ")    When full: " +
            lower(when_full_name(set.when_full)) +
            "    Take events: " + intake + "    Timing: " + (set.timing == EventTiming::Bursts ? "bursts" : "even");
        out.push_back(a);
        std::string b = "Dropped because the buffer was full: " + group_digits(s.dropped);
        if (s.dropped_oldest || drops_oldest(set.when_full)) b += "    Oldest dropped: " + group_digits(s.dropped_oldest);
        if (s.kept_releases || set.when_full == WhenFull::KeepNoteOffs) b += "    Note-offs kept in the reserve: " + group_digits(s.kept_releases);
        b += "    The player waited: " + group_digits(s.waited) + (s.waited == 1 ? " time" : " times") + ", " + ms(s.wait_total_us) + " in all (longest " +
            ms(s.wait_max_us) + ")";
        if (set.wait_limit_ms) b += std::string("    Waits that hit the ") + wait_limit_name(set.wait_limit_ms) + " limit: " + group_digits(s.timed_out);
        if (s.aborted) b += "    Released by Stop: " + group_digits(s.aborted);
        if (s.invalid) b += "    Refused (empty or too long): " + group_digits(s.invalid);
        if (s.discarded) b += "    Skipped at reset: " + group_digits(s.discarded);
        out.push_back(b);
        out.push_back(describe_intake_ceiling(set));
        return out;
    }

    // Tests.
    SynthEventBuffer& buffer() { return buffer_; }
    bool panic_requested() const { return panic_wanted_.load(std::memory_order_acquire); }   // asked for, not yet placed

private:
    uint64_t now() const { return clock_ ? clock_() : steady_now_us(); }

    // Size N holds N-1 waiting messages (OmniMIDI's way); sizes 1 and 2 both hold one waiting message (the strongest
    // slowdown) and follow the chosen "When full" rule like every other size: Wait waits, the Drop rules drop (user
    // decision 11-20; before, size 1 was OmniMIDI's mailbox that never waited).
    static uint32_t holds(uint32_t size) { return event_buffer_holds(size); }
    void apply_to_buffer(const EventBufferSettings& s)
    {
        buffer_.set_size(holds(s.size));
        buffer_.set_when_full(s.when_full);
        buffer_.set_max_wait_ms(s.wait_limit_ms);
        bursts_.store(s.timing == EventTiming::Bursts);
        intake_.store(static_cast<uint8_t>(s.intake));
        step_us_.store(s.intake_step_us);
        buffer_.set_spin_us(s.intake == IntakeMode::Steady && s.intake_step_us <= 2500 ? s.intake_step_us : 0);
        buffer_.poke_consumer();   // an idle pump notices a new intake at once, as with its old 1 ms look
    }

    // False only when even the marker slots are taken (nobody empties the buffer).
    bool push_marker(uint32_t code) { return buffer_.push_marker(code); }

    // producer: places a wanted "Stop all sound" as the panic marker (the writer's own push).
    // when even the marker places are taken (the consumer is stalled), the wish is kept and tried again at the
    // next message, or applied by the consumer once the buffer is empty: a press is never forgotten.
    void place_wanted_panic()
    {
        if (buffer_.take_unplaced_timeout_marker()) panic_wanted_.store(true, std::memory_order_release);   // (F7)
        if (panic_wanted_.load(std::memory_order_relaxed) && panic_wanted_.exchange(false, std::memory_order_acq_rel) &&
            !push_marker(kPanicMarker))
            panic_wanted_.store(true, std::memory_order_release);
    }
    // consumer: when everything pushed so far has been handed over, a wanted "Stop all sound" is applied
    // here, between the messages already handed to the synth and any that come later. Never while messages wait (the
    // sender then places it in their order).
    void take_wanted_panic()
    {
        // (F7): a timeout release marker that found no place (pushed straight to the buffer, e.g. the synth app's pump)
        if (buffer_.empty() && buffer_.take_unplaced_timeout_marker()) panic_wanted_.store(true, std::memory_order_release);
        if (!panic_wanted_.load(std::memory_order_acquire) || !buffer_.empty()) return;
        if (panic_wanted_.exchange(false, std::memory_order_acq_rel) && panic_) panic_();
    }

    // Consumer: one message or marker. False = keep it (the synth's queue is full).
    bool consume(const BufferedEvent& ev)
    {
        if (ev.length == 0) {
            if (ev.marker == kResetMarker) { if (reset_) reset_(); }
            else if (ev.marker == kPanicMarker) { if (panic_) panic_(); }
            return true;
        }
        if (!sink_ || sink_(ev)) return true;
        synth_full_.fetch_add(1, std::memory_order_relaxed);
        refused_ = true;
        return false;
    }

    // control_ held. Starts the consumer the settings ask for and makes sure the other one is not running.
    void hand_over_locked()
    {
        if (settings_.intake == IntakeMode::PerBlock) {
            stop_pump_locked();
            audio_drains_.store(true, std::memory_order_seq_cst);
        } else {
            end_audio_part();
            start_pump_locked();
        }
    }

    // The audio thread may be inside on_audio_block(): after this returns it is not, and it will not drain again.
    void end_audio_part()
    {
        audio_drains_.store(false, std::memory_order_seq_cst);
        while (audio_busy_.load(std::memory_order_seq_cst)) std::this_thread::yield();
    }

    void start_pump_locked()
    {
        if (pump_.joinable()) return;
        pump_run_.store(true);
        buffer_.wake_consumer(false);
        pump_ = std::thread([this] {
            uint64_t next = precise_clock_us();
            while (pump_run_.load(std::memory_order_relaxed)) {
                refused_ = false;
                if (intake_.load(std::memory_order_relaxed) == static_cast<uint8_t>(IntakeMode::Steady)) {
                    // Steadily: one take of at most `size - 1` messages every step, by a precise timer.
                    const uint64_t step = step_us_.load(std::memory_order_relaxed);
                    near_us_ = take_us_ = now();
                    buffer_.drain_while([this](const BufferedEvent& ev) { return consume(ev); }, buffer_.size());
                    take_wanted_panic();
                    const uint64_t cur = precise_clock_us();
                    next += step;
                    if (cur > next + 8 * step) next = cur;   // far behind (a stalled machine): no catch-up burst
                    // Sleep in slices of at most 10 ms so that Stop and a change of the intake are noticed soon.
                    while (pump_run_.load(std::memory_order_relaxed) && precise_clock_us() < next &&
                           intake_.load(std::memory_order_relaxed) == static_cast<uint8_t>(IntakeMode::Steady))
                        precise_wait_until_us(std::min(next, precise_clock_us() + 10000));
                    continue;
                }
                near_us_ = take_us_ = now();
                buffer_.drain_while([this](const BufferedEvent& ev) { return consume(ev); });
                take_wanted_panic();
                if (refused_) {
                    // The synth's own queue is full: it empties as the audio plays; look again shortly.
                    std::this_thread::sleep_for(std::chrono::microseconds(500));
                } else if (buffer_.empty()) {
                    // every way the pump gets work rings it (a message or marker pushed, Stop, a "Stop all sound"
                    // wish via poke_consumer), so this timeout is only a safety net. It was 1 ms: an open synth's idle pump woke
                    // 1,000 times a second (about 5 % of a phone core with the player idle, 12-06).
                    buffer_.wait_for_data(kIdleWaitUs);
                }
                next = precise_clock_us();
            }
        });
    }

    void stop_pump_locked()
    {
        if (!pump_.joinable()) return;
        pump_run_.store(false);
        buffer_.wake_consumer(true);
        pump_.join();
        buffer_.wake_consumer(false);
    }

    void stop_locked()
    {
        if (!started_) return;
        buffer_.abort_waits();
        stop_pump_locked();
        end_audio_part();
        started_ = false;
    }

    static std::string lower(const char* t)
    {
        std::string s = t;
        if (!s.empty() && s[0] >= 'A' && s[0] <= 'Z') s[0] = static_cast<char>(s[0] - 'A' + 'a');
        return s;
    }
    static std::string ms(uint64_t us)
    {
        char b[32];
        if (us < 10000) std::snprintf(b, sizeof b, "%.1f ms", static_cast<double>(us) / 1000.0);
        else if (us < 10000000) std::snprintf(b, sizeof b, "%.0f ms", static_cast<double>(us) / 1000.0);
        else std::snprintf(b, sizeof b, "%.1f s", static_cast<double>(us) / 1000000.0);
        return b;
    }

    SynthEventBuffer buffer_;
    mutable std::mutex control_;
    EventBufferSettings settings_;
    std::function<uint64_t()> clock_;
    Sink sink_;
    Action reset_, panic_;
    std::atomic<bool> started_{false};
    std::atomic<bool> audio_drains_{false}, audio_busy_{false};
    std::atomic<bool> pump_run_{false};
    static constexpr uint32_t kIdleWaitUs = 100000;   // the idle pump's safety-net timeout (see start_pump_locked)
    std::atomic<bool> panic_wanted_{false};   // "Stop all sound" pressed, not yet placed (see request_panic)
    std::atomic<bool> bursts_{false};
    std::atomic<uint8_t> intake_{0};
    std::atomic<uint32_t> step_us_{1000};
    uint64_t take_us_ = 0;   // consumer only: the moment of the take in progress
    enum : uint32_t { kNearUs = 600000000u };   // 10 minutes; the 32-bit stamps come round every 71
    mutable uint64_t near_us_ = 0;   // consumer only: a clock reading of this take (event_time_us)
    bool refused_ = false;   // consumer only: the last drain left a message for the synth's full queue
    std::thread pump_;
    std::atomic<uint64_t> synth_full_{0};
};

} // namespace output
} // namespace midibn
