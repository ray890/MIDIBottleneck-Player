// Live channel state used by the playback engine (Milestone 5, Group D):
// ports of v1 ChannelStateTracker.cs (MidiChannelSnapshot,
// ChannelPlaybackSnapshot, ChannelStateTracker), the live part of
// ChannelOverrides.cs (ChannelOverrideState) and ChannelRoutingState.cs.
// v1's Volatile/Interlocked fields are std::atomic; its `lock (_changeSync)`
// is a std::mutex. v1's ChannelStateTracker has no lock (it relies on the
// engine's ordering); this port adds a private leaf mutex so concurrent
// access is defined behaviour in C++ (no observable difference).
#pragma once

#include "midibn/channel_index.h"
#include "midibn/models/model_base.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace midibn {
namespace engine {

// A rule for one value of one channel (Channels window: scale, shift, keep between). It changes the values the song
// sends on their way to the output. In this order: scale by a percentage of the
// distance from the value's centre (0; 64 for Pan), rounded towards the centre; add the shift; keep the result between
// `low` and `high`; keep it inside the value's own range. The default changes nothing: no rule.
struct ChannelRule {
    static constexpr int16_t kNoLow = INT16_MIN;
    static constexpr int16_t kNoHigh = INT16_MAX;
    static constexpr int kMaximumPercent = 200;
    int16_t percent = 100;
    int16_t shift = 0;
    int16_t low = kNoLow;
    int16_t high = kNoHigh;

    bool active() const { return percent != 100 || shift != 0 || low != kNoLow || high != kNoHigh; }
    bool operator==(const ChannelRule& o) const
    { return percent == o.percent && shift == o.shift && low == o.low && high == o.high; }
    bool operator!=(const ChannelRule& o) const { return !(*this == o); }
    int32_t apply(ChannelAttribute attribute, int32_t value) const;
    // Every value the Channels window forces except Sustain, which is only on or off.
    static bool supports(ChannelAttribute attribute)
    { return attribute != ChannelAttribute::Sustain && static_cast<int>(attribute) >= 0 && static_cast<int>(attribute) < 9; }
};

// A rule that changes the song's NOTES on one channel (opt-in, off by default, never remembered: DD-326). `velocity` has
// the form of the other rules; a note start stays a note start (1 to 127). `key_shift` moves the notes by semitones; a
// note moved past key 0 or 127 is left out together with its release. The default changes nothing.
struct ChannelNoteRule {
    static constexpr int kMaximumKeyShift = 48;
    ChannelRule velocity;
    int16_t key_shift = 0;

    bool active() const { return key_shift != 0 || velocity.active(); }
    bool operator==(const ChannelNoteRule& o) const { return key_shift == o.key_shift && velocity == o.velocity; }
    bool operator!=(const ChannelNoteRule& o) const { return !(*this == o); }
    int32_t apply_velocity(int32_t value) const;   // of a note start (1 to 127)
};

// v1 MidiChannelSnapshot.
struct MidiChannelSnapshot {
    int32_t channel = 0;
    int32_t keys_down = 0;
    int32_t peak_keys_down = 0;
    int64_t sent_events = 0;
    int64_t dropped_events = 0;
    int64_t override_suppressed_events = 0;
    int64_t muted_filtered_events = 0;
    bool enabled = false;
    int32_t bank_msb = 0;
    int32_t bank_lsb = 0;
    int32_t program = 0;
    int32_t volume = 0;
    int32_t expression = 0;
    int32_t pan = 0;
    int32_t sustain = 0;
    int32_t pitch_bend = 0;
    int32_t channel_pressure = 0;
    int64_t last_dispatched_microseconds = 0;
    int32_t historical_attribute_mask = 0;
    bool last_position_historical = false;
    int32_t forced_attribute_mask = 0;
    int32_t pending_forced_attribute_mask = 0;
    int32_t forced_bank_msb = 0;
    int32_t forced_bank_lsb = 0;
    int32_t forced_program = 0;
    int32_t forced_volume = 0;
    int32_t forced_expression = 0;
    int32_t forced_pan = 0;
    int32_t forced_sustain = 0;
    int32_t forced_pitch_bend = 0;
    int32_t forced_aftertouch = 0;
    int32_t rule_attribute_mask = 0;            // which values have a rule (bit per ChannelAttribute)
    int64_t rewritten_events = 0;               // song messages sent with another value because of a rule
    std::array<ChannelRule, 9> rules;           // by ChannelAttribute
    ChannelNoteRule note_rule;
    int64_t left_out_events = 0;                // note messages left out: a key shift moved them off the keyboard
};

// v1 ChannelPlaybackSnapshot (16 channels).
struct ChannelPlaybackSnapshot {
    std::array<MidiChannelSnapshot, 16> channels;

    static std::shared_ptr<ChannelPlaybackSnapshot> empty();
    static MidiChannelSnapshot unknown(int channel);
    std::shared_ptr<ChannelPlaybackSnapshot> with_statistics_reset() const;
};

// v1 ChannelStateTracker.
class ChannelStateTracker {
public:
    // One successfully sent message, reduced to exactly what record_successful reads from it (register entry DD-092):
    // the channel the view reports (-1: not a channel message), its status byte, data bytes 1 and 2 (0 when the
    // message is shorter) and its intended time. The engine's immediate burst collects these for a group of sends and
    // records them under one lock (record_successful_batch) instead of locking the tracker once per message.
    struct SentRecord {
        int64_t micros;
        int32_t channel;
        uint8_t status;
        uint8_t first;
        uint8_t second;
    };
    static SentRecord sent_record(const models::EventView& midiEvent)
    {
        SentRecord r;
        r.micros = midiEvent.micros;
        r.channel = midiEvent.channel();
        r.status = midiEvent.status();
        r.first = midiEvent.data_length > 1 ? midiEvent.data_byte(1) : 0;
        r.second = midiEvent.data_length > 2 ? midiEvent.data_byte(2) : 0;
        return r;
    }
    // The same fields straight from a stored short message (not long, not SysEx), as EventView::from_store builds them.
    // `micros` is the event's stored time (EventRecords::micros_at): read times there, never from the stored form.
    static SentRecord sent_record(const RecordMessage& record, int64_t micros)
    {
        SentRecord r;
        const int length = record.inline_length();
        r.micros = micros;
        r.channel = record.channel();
        r.status = record.status();
        r.first = length > 1 ? static_cast<uint8_t>(record.packed >> 8) : 0;
        r.second = length > 2 ? static_cast<uint8_t>(record.packed >> 16) : 0;
        return r;
    }

    ChannelStateTracker();

    void request_full_reset() { requested_full_reset_.fetch_add(1); }
    void request_statistics_reset() { requested_statistics_reset_.fetch_add(1); }
    void reset_all_direct();
    void pause_boundary_direct();
    void seek_boundary_direct();
    void stop_boundary_direct() { reset_all_direct(); }
    void panic_direct();
    void silence_channel_direct(int channel);
    void mark_attribute_historical_direct(int channel, ChannelAttribute attribute);
    void record_manual_chase_applied(int channel, ChannelAttribute attribute, int value)
    { record_override_applied(channel, attribute, value); }
    void record_monitor_state_chase_applied(const models::EventView& midiEvent);
    void record_successful(const models::EventView& midiEvent);
    // record_successful for `count` sends in order, under one lock (DD-092).
    void record_successful_batch(const SentRecord* records, int count);
    void record_override_applied(int channel, ChannelAttribute attribute, int value);
    void record_dropped(const models::EventView& midiEvent);
    std::shared_ptr<ChannelPlaybackSnapshot> create_snapshot();

private:
    void reset_all_locked();
    void apply_requests();
    void apply_successful_locked(const SentRecord& sent);
    void note_on(int channel, int key, MidiChannelSnapshot& state);
    void note_off(int channel, int key, MidiChannelSnapshot& state);
    void apply_controller(int channel, int controller, int value, MidiChannelSnapshot& state);
    void clear_channel_keys(int channel, MidiChannelSnapshot& state);
    static void clear_historical(MidiChannelSnapshot& state, ChannelAttribute attribute);
    static int known_attribute_mask(const MidiChannelSnapshot& state);

    std::mutex mutex_;
    std::array<MidiChannelSnapshot, 16> channels_;
    std::array<int32_t, 16 * 128> key_occurrences_;
    std::atomic<int32_t> requested_full_reset_;
    int32_t applied_full_reset_ = 0;
    std::atomic<int32_t> requested_statistics_reset_;
    int32_t applied_statistics_reset_ = 0;
};

// v1 ChannelOverrideState (live forced channel values).
class ChannelOverrideState {
public:
    static constexpr int kAttributeCount = 9;
    static constexpr int32_t kAutoValue = INT32_MIN;

    ChannelOverrideState();

    bool any_overrides() const { return any_overrides_.load() != 0; }
    // ---- rules (scale, shift, keep between). A forced value wins over a rule on the same value.
    bool any_rules() const { return any_rules_.load() != 0; }
    // A forced value or a rule is on: what has to be looked at after a send (a song's reset, the rewritten count).
    bool any_changes() const { return any_changes_.load() != 0; }
    ChannelRule rule(int channel, ChannelAttribute attribute) const;
    // Throws models::ModelException (ArgumentOutOfRangeException) for a channel, value or rule that is not possible.
    bool set_rule(int channel, ChannelAttribute attribute, ChannelRule rule);
    // Applies the rules to one short message (status, data 1, data 2 from the low byte up); the same word when no
    // rule changes it.
    uint32_t rewrite(uint32_t packed) const;
    void record_rewritten(int channel);
    // ---- the note rule (velocity, key shift). Off everywhere: any_rules() is false and none of this runs.
    static constexpr uint32_t kLeftOut = 0;
    ChannelNoteRule note_rule(int channel) const;
    // `notesMaySound`: playing goes on, so notes may sound that were started before the shift: a release without a
    // known start then keeps its own key.
    bool set_note_rule(int channel, ChannelNoteRule rule, bool notesMaySound);
    // One note start, release or key pressure as it is to be sent, or kLeftOut. Keeps, for every key, where its sounding
    // notes were sent: a release goes to the key its note was started on, also after the rule changed or went off. The
    // newest start is released first, so a song that leaves releases out never holds back a later one.
    // `kept`: this message changed what is kept, so undo_last_note() belongs to it and to no other.
    uint32_t change_note(uint32_t packed, bool& kept);
    // The message of the last change_note was refused by the output and will be sent again (only when that one had `kept`).
    void undo_last_note();
    // The output was silenced and the song goes on elsewhere (Seek, Stop, a channel switched off): `channel`, or all (-1).
    void forget_notes(int channel);
    // After the last moved note was released with the rule off: back to no work per note.
    void settle_notes();
    void record_left_out(int channel);
    // Wait mode: values with a rule whose sending after a song's reset came back refused (Stop or Pause released the
    // output). They are sent when playing goes on, like the waiting forced values.
    void keep_refused_rules(int channel, int32_t mask);
    int32_t take_refused_rules(int channel);
    // What the output must hold after a song's reset all controllers: the forced value, else the reset value as the
    // rule changes it, else kAutoValue.
    int32_t value_after_song_reset(int channel, ChannelAttribute attribute) const;
    // Which message kinds of `channel` (0..15) an override can suppress (0: none; see should_suppress).
    int32_t status_mask(int channel) const { return status_masks_[static_cast<size_t>(channel)].load(); }
    int32_t filter_generation() const { return static_cast<int32_t>(filter_generation_.load()); }
    bool has_pending_output();
    int32_t pending_mask(int channel);   // only looks
    int32_t get_value(int channel, ChannelAttribute attribute) const;
    // v1 SetValue; throws models::ModelException (ArgumentOutOfRangeException) as v1.
    bool set_value(int channel, ChannelAttribute attribute, int32_t value);
    void clear();
    void reset_statistics();
    void mark_all_forced_pending();
    void mark_channel_forced_pending(int channel);
    int32_t take_pending_mask(int channel);
    void requeue(int channel, int32_t mask);
    bool should_suppress(const models::EventView& midiEvent, ChannelAttribute& attribute, int32_t& forcedValue) const;
    // project decision): a song's "reset all controllers" is no longer suppressed; the
    // forced values it undoes on the device (bit per ChannelAttribute: Expression, Pan, Sustain, Pitch bend,
    // Aftertouch forced to something other than the reset value) are sent again straight after it. 0 when `midiEvent`
    // is not a reset all controllers or nothing forced on its channel conflicts with it. A value with a rule counts the
    // same way: the reset is the song setting it to the reset value, which the rule changes.
    int32_t forced_after_song_reset_mask(const models::EventView& midiEvent) const;
    void record_suppressed(int channel);
    void apply_to_snapshot(ChannelPlaybackSnapshot& snapshot);
    // The forced values as the chase index reads them.
    ChannelOverrideValues values_snapshot() const;

    // v1 CreateMessage / CreateControllerMessage: a generated MidiEvent seen
    // through a MidiEventView with event index `eventIndex` (0 when v1
    // converts the MidiEvent implicitly, -1 for MidiEventView.FromEvent(e, -1)).
    static models::EventView create_message(int channel, ChannelAttribute attribute, int32_t value,
        int32_t eventIndex, int64_t micros = 0);
    static models::EventView create_controller_message(int channel, int controller, int value,
        int32_t eventIndex, int64_t micros = 0);
    static bool try_classify(const models::EventView& midiEvent, ChannelAttribute& attribute, int32_t& value);
    static int32_t minimum(ChannelAttribute attribute);
    static int32_t maximum(ChannelAttribute attribute);

private:
    static int index(int channel, ChannelAttribute attribute)
    { return channel * kAttributeCount + static_cast<int>(attribute); }
    bool conflicts_with_reset(int channel, ChannelAttribute attribute, int32_t resetValue, int32_t& forcedValue) const;
    void recalculate_any_overrides_locked();

    std::array<std::atomic<int32_t>, 16 * kAttributeCount> values_;
    std::array<int32_t, 16> pending_masks_;
    std::array<std::atomic<int32_t>, 16> status_masks_;
    std::array<std::atomic<int64_t>, 16> suppressed_;
    std::array<std::atomic<uint64_t>, 16 * kAttributeCount> rules_;   // a ChannelRule's four numbers in one word
    std::array<std::atomic<int32_t>, 16> rule_masks_;
    std::array<std::atomic<int64_t>, 16> rewritten_;
    // Where the sounding notes of one channel went, for each song key: runs of starts sent to the same key (-1: left out).
    struct NoteRun { int16_t sent; int32_t count; };
    struct SoundingNotes {
        std::array<std::vector<NoteRun>, 128> keys;
        int64_t moved = 0;     // starts sent to another key than the song's, or left out
        bool older = false;    // notes may sound that were started before this was kept
    };
    void push_note(SoundingNotes& notes, int key, int sent);
    void pop_note(SoundingNotes& notes, int key);
    void update_any_locked();
    std::array<ChannelNoteRule, 16> note_rules_;                    // change_sync_
    std::array<std::unique_ptr<SoundingNotes>, 16> sounding_;       // change_sync_; only while a shift is on or moved notes sound
    struct { int channel = 0, key = 0, sent = 0, kind = 0; } last_note_;   // kind 1: a start, 2: a release
    std::atomic<int32_t> note_channels_;                            // bit per channel: a note rule, or moved notes sound
    std::atomic<int32_t> notes_settled_;
    std::array<std::atomic<int64_t>, 16> left_out_;
    std::array<int32_t, 16> rule_resend_masks_{};
    std::atomic<int32_t> any_rules_;
    std::atomic<int32_t> any_changes_;
    mutable std::mutex change_sync_;
    std::atomic<int32_t> any_overrides_;
    std::atomic<uint32_t> filter_generation_;
};

// v1 ChannelRoutingState (disabled channels).
class ChannelRoutingState {
public:
    ChannelRoutingState();

    bool any_disabled() const { return disabled_mask_.load() != 0; }
    int32_t disabled_mask() const { return disabled_mask_.load(); }
    int32_t filter_generation() const { return static_cast<int32_t>(filter_generation_.load()); }
    // v1 IsEnabled / SetEnabled / DisableGeneration throw
    // ArgumentOutOfRangeException("channel") outside 0..15.
    bool is_enabled(int channel) const;
    bool set_enabled(int channel, bool enabled);
    bool should_filter(const models::EventView& midiEvent) const;
    int32_t disable_generation(int channel) const;
    void record_filtered(int channel);
    void apply_to_snapshot(ChannelPlaybackSnapshot& snapshot) const;
    void reset_statistics();
    void clear();
    ChannelRouting routing_snapshot() const;

private:
    std::array<std::atomic<int64_t>, 16> muted_filtered_;
    std::array<std::atomic<uint32_t>, 16> disable_generation_;
    std::atomic<int32_t> disabled_mask_;
    std::atomic<uint32_t> filter_generation_;
};

} // namespace engine
} // namespace midibn
