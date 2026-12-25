// Playback engine value types (Milestone 5, Group D): v1 Model.cs
// ProcessingMode, PlaybackState, PlaybackSnapshot; ServiceDurationCalculator.cs
// ServiceDurationSettings; the error value that stands for a .NET exception;
// the song as the engine sees it (v1 MidiSong); and v1's transport time
// conversion (PlaybackEngine.MicrosecondsToTicks / TicksToMicroseconds).
#pragma once

#include "midibn/channel_index.h"
#include "midibn/event_store.h"
#include "midibn/models/model_base.h"
#include "midibn/models/ordered_admission.h"
#include "midibn/models/rate.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#include <intrin.h>
#endif

namespace midibn {
struct Song;

namespace engine {

using models::OverflowPolicy;
using models::ServiceDurationMode;

// v1 Model.cs ProcessingMode (the order is part of the API).
enum class ProcessingMode : int32_t {
    Queue = 0,
    Drop,
    PerNoteIntervalGate,
    DelayedNoteOff,
    NoteAttackLimit,
    OutputRateLimit
};

// v1 Model.cs PlaybackState.
enum class PlaybackState : int32_t { Stopped = 0, Playing, Paused, Completed };

const char* processing_mode_name(ProcessingMode mode);
const char* playback_state_name(PlaybackState state);

// A .NET exception as v1 would raise it: the exception type name (as
// Exception.GetType().Name), its Message, and the first inner exception
// (InnerException), when there is one. Every public engine operation that
// throws in v1 returns this instead (ok() when v1 does not throw).
struct EngineError {
    std::string type;
    std::string message;
    std::string inner_type;
    std::string inner_message;

    bool ok() const { return type.empty(); }
    static EngineError none() { return EngineError(); }
    static EngineError make(const char* typeName, const std::string& text)
    {
        EngineError error;
        error.type = typeName;
        error.message = text;
        return error;
    }
};

// v1 ServiceDurationSettings: published as one immutable object; the
// worker compares object identity (v1 Object.ReferenceEquals), so a
// replacement with equal values still restarts the service phase.
struct ServiceDurationSettings {
    ServiceDurationMode mode;
    int64_t processing_microseconds;
    int64_t midi_bitrate;
    int64_t events_per_second;

    ServiceDurationSettings(ServiceDurationMode m, int64_t processing, int64_t bitrate, int64_t eps)
        : mode(m), processing_microseconds(processing), midi_bitrate(bitrate), events_per_second(eps) {}
    models::ServiceDurationClock create_clock() const
    { return models::ServiceDurationClock(mode, processing_microseconds, midi_bitrate, events_per_second); }
    bool is_immediate() const
    {
        return (mode == ServiceDurationMode::ProcessingTime && processing_microseconds == 0) ||
            (mode == ServiceDurationMode::EventsPerSecond && events_per_second == 0);
    }
};

// v1 Model.cs PlaybackSnapshot (same fields, same values).
struct PlaybackSnapshot {
    PlaybackState state = PlaybackState::Stopped;
    int64_t processing_microseconds = 0;
    int64_t queue_length = 0;
    int64_t outstanding_events = 0;
    int64_t maximum_queue_length = 0;
    bool queue_age_limit_enabled = false;
    int64_t queue_age_limit_microseconds = 0;
    int64_t queue_age_microseconds = 0;
    int64_t maximum_queue_age_microseconds = 0;
    int64_t processed_events = 0;
    // goes up by one at every statistics reset (Play, Seek, load, Reset), so a reader that adds figures
    // of its own (MIDI In's own engine, shared mode) knows when to start them again from zero.
    uint64_t statistics_epoch = 0;
    int64_t dropped_events = 0;
    int64_t gate_filtered_events = 0;
    int64_t musical_limit_rejected_attacks = 0;
    int64_t musical_limit_suppressed_releases = 0;
    int64_t output_rate_rejected_attacks = 0;
    int64_t output_rate_suppressed_releases = 0;
    int64_t output_rate_rejected_other_messages = 0;
    int64_t output_rate_safety_soft_excess = 0;
    int64_t output_rate_safety_bypass_messages = 0;
    bool virtual_queue_active = false;
    int64_t virtual_queue_length = 0;
    int64_t virtual_outstanding_events = 0;
    int64_t virtual_maximum_queue_length = 0;
    int64_t playback_microseconds = 0;
    int64_t intended_timeline_microseconds = 0;
    int64_t last_dispatched_timeline_microseconds = 0;
    int64_t effective_speed_frontier_microseconds = 0;
    int64_t current_lag_microseconds = 0;
    int64_t maximum_lag_microseconds = 0;
    ServiceDurationMode service_duration_mode = ServiceDurationMode::ProcessingTime;
    int64_t midi_bitrate = 0;
    int64_t events_per_second = 0;
    bool simulate_slowdown = false;
    bool queue_length_limit_enabled = false;
    int32_t queue_length_limit = 0;
    OverflowPolicy overflow_policy = OverflowPolicy::DropNewest;
    ProcessingMode processing_mode = ProcessingMode::Queue;
};

// The song as v1's engine uses MidiSong: its event reader (the compact
// store, or the immutable track-routed view), its duration, file path, and
// the whole-state chase and source-value indexes built over that same event
// sequence. Compare by identity (v1 compares MidiSong references).
//
// SysEx payloads are read from `payload_store` at the event's source index
// (a routed view keeps source events' indices; generated routing events are
// never SysEx).
// MIDI In (DD-231): where the SysEx payload of a live event is read from (a live event has no compact store).
class LivePayloadSource {
public:
    virtual ~LivePayloadSource() {}
    // Copies `length` bytes of the payload of the event at `source_index` (length = the event's data_length).
    virtual void copy_payload(int32_t source_index, uint8_t* destination, size_t length) const = 0;
};

struct PlaybackSong {
    models::EventSource events;
    const EventStore* payload_store = nullptr;
    const LivePayloadSource* live_payloads = nullptr;   // MIDI In only; null for every song
    int64_t duration_us = 0;
    std::string file_path;                         // UTF-8 (v1 MidiSong.FilePath)
    const ChaseIndex* chase_index = nullptr;       // over `events`
    const SourceValueIndex* source_values = nullptr;  // over `events`

    // Owned indexes when they had to be built for a derived view (v1 builds
    // them lazily from MidiSong.EventStore).
    std::shared_ptr<ChaseIndex> owned_chase_index;
    std::shared_ptr<SourceValueIndex> owned_source_values;
    std::shared_ptr<const void> keep_alive;        // keeps the source data alive

    // v1 ChannelSourceValueIndex.TryGetLatest over `events`.
    bool try_get_latest_source_value(int channel, ChannelAttribute attribute, int64_t position_us, int& value) const;
};

// The loaded song's own store and indexes. `song` must outlive the result
// unless `keep_alive` owns it.
std::shared_ptr<PlaybackSong> make_playback_song(const Song& song, const std::string& filePathUtf8,
    std::shared_ptr<const void> keepAlive = nullptr);
// A derived view (e.g. routing::TrackRoutedEventStore) over `song`'s store:
// builds the chase and source-value indexes over the view, as v1 does.
std::shared_ptr<PlaybackSong> make_playback_song(const Song& song, const models::EventViewStore& view,
    const std::string& filePathUtf8, std::shared_ptr<const void> keepAlive = nullptr);

// v1 PlaybackEngine.MicrosecondsToTicks / TicksToMicroseconds for one clock
// frequency: the split quotient/remainder formula under `checked` (overflow
// throws models::ModelException OverflowException), and v1's decimal branch
// for a frequency above Int64.MaxValue / 1,000,000.
class TimeConversion {
public:
    explicit TimeConversion(int64_t frequency) : frequency_(frequency) { prepare_reciprocal(); }
    int64_t frequency() const { return frequency_; }
    // (TRACE-3 change 7): frequency() / N for the engine's fixed intervals, divided once here instead of
    // at every use (a 32-bit build's 64-bit division is a library call). The frequency never changes after
    // construction, so each is the same integer the division at the use gave.
    int64_t frequency_over_60() const { return over_60_; }       // a 60th of a second
    int64_t frequency_over_100() const { return over_100_; }     // 10 ms
    int64_t frequency_over_125() const { return over_125_; }     // 8 ms
    int64_t frequency_over_500000() const { return over_500000_; }   // 2 microseconds
    int64_t microseconds_to_ticks(int64_t microseconds) const;
    // the engine's burst converts once per send group. For 0 <= ticks <= fast_limit_ the result is
    // floor(ticks * 1e6 / frequency), which is what the split formula below gives there (q * 1e6 + floor(r * 1e6 / f)
    // = floor((q * f + r) * 1e6 / f) for ticks >= 0, and no step can overflow below the limit); the divisions by the
    // fixed frequency are done as an exact multiply-high and shift (Granlund and Montgomery 1994, section 4: exact for
    // every 64-bit dividend), so the result is the same for every input. Other inputs take the former code.
    int64_t ticks_to_microseconds(int64_t ticks) const
    {
        if (static_cast<uint64_t>(ticks) <= fast_limit_) {
            const uint64_t n = static_cast<uint64_t>(ticks);
            switch (fast_kind_) {
            case kScaleUp: return static_cast<int64_t>(n * scale_up_);              // frequency divides 1e6
            case kScaleDown: return static_cast<int64_t>(by_frequency_over_million_.divide(n));   // 1e6 divides f
            case kSplit: {
                const uint64_t q = by_frequency_.divide(n);
                const uint64_t r = n - q * static_cast<uint64_t>(frequency_);
                return static_cast<int64_t>(q * 1000000u + by_frequency_.divide(r * 1000000u));
            }
            default: break;
            }
        }
        return ticks_to_microseconds_general(ticks);
    }
    // The former conversion (every input; the fast form above must equal it). Public for the self-tests.
    int64_t ticks_to_microseconds_general(int64_t ticks) const;
    // The largest non-negative `microseconds` with microseconds_to_ticks(microseconds) <= ticks, so that "is this
    // event due" is one comparison of the event's time with a number computed once, instead of a conversion (two
    // multiplications and a division) for every event. Returns false, and the caller converts each event as before,
    // when the answer is not available in 64-bit arithmetic (negative ticks, a huge tick count, or the decimal
    // branch of a very fast clock).
    bool latest_microseconds_due(int64_t ticks, int64_t& microseconds) const
    {
        const int64_t scale = 1000000;
        if (frequency_ > models::kInt64Max / scale || ticks < 0 || ticks >= models::kInt64Max / scale - 1) return false;
        // microseconds_to_ticks(m) is floor(m * frequency / 1e6) for m >= 0, which is <= ticks exactly when
        // m * frequency <= (ticks + 1) * 1e6 - 1.
        // the dividend is non-negative here, so the exact multiply-high divider (below; exact for every
        // dividend below 2^64) gives the same quotient as the division.
        const int64_t dividend = (ticks + 1) * scale - 1;
        microseconds = due_divider_ready_ ? static_cast<int64_t>(by_frequency_due_.divide(static_cast<uint64_t>(dividend)))
                                          : dividend / frequency_;
        return true;
    }

    // Exact unsigned division by a fixed divisor d >= 1 (Granlund and Montgomery 1994, figure 4.1; Hacker's Delight
    // 10-8): for d not a power of two, with l = ceil(log2 d) and m = floor(2^64 (2^l - d) / d) + 1,
    // n / d = (t + ((n - t) >> 1)) >> (l - 1), t = (m n) >> 64, for every n < 2^64. A power of two is a shift.
    struct Divider {
        uint64_t multiplier = 0;   // 0: a power of two (shift only)
        int shift = 0;
        void prepare(uint64_t divisor);
        uint64_t divide(uint64_t n) const
        {
            if (multiplier == 0) return n >> shift;
            const uint64_t t = multiply_high(multiplier, n);
            return (t + ((n - t) >> 1)) >> shift;
        }
    };
    static uint64_t multiply_high(uint64_t a, uint64_t b)   // (a x b) >> 64
    {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
        return __umulh(a, b);
#elif defined(__SIZEOF_INT128__)
        return static_cast<uint64_t>((static_cast<unsigned __int128>(a) * b) >> 64);
#else
        const uint64_t aLo = a & 0xFFFFFFFFu, aHi = a >> 32, bLo = b & 0xFFFFFFFFu, bHi = b >> 32;
        const uint64_t p0 = aLo * bLo, p1 = aLo * bHi, p2 = aHi * bLo, p3 = aHi * bHi;
        const uint64_t middle = (p0 >> 32) + (p1 & 0xFFFFFFFFu) + (p2 & 0xFFFFFFFFu);
        return p3 + (p1 >> 32) + (p2 >> 32) + (middle >> 32);
#endif
    }

private:
    enum FastKind : int { kNone = 0, kScaleUp, kScaleDown, kSplit };
    void prepare_reciprocal();
    int64_t frequency_;
    int fast_kind_ = kNone;
    uint64_t fast_limit_ = 0;   // the largest ticks the fast form takes (kNone: the former code takes every input)
    uint64_t scale_up_ = 0;
    Divider by_frequency_;
    Divider by_frequency_over_million_;
    Divider by_frequency_due_;          // latest_microseconds_due's division (multiplier 0, shift 0 unset)
    bool due_divider_ready_ = false;
    int64_t over_60_ = 0, over_100_ = 0, over_125_ = 0, over_500000_ = 0;   // frequency_ / N, set once
};

// v1 PlaybackEngine.SaturatingAddTicks.
inline int64_t saturating_add_ticks(int64_t left, int64_t right)
{
    if (right <= 0) return left;
    return left > models::kInt64Max - right ? models::kInt64Max : left + right;
}

// v1 Ordered*Adapter / OrderedFiniteAdmissionCore.DispatchDueClockTicks.
int64_t dispatch_due_clock_ticks(const models::OrderedPlaybackGenerationQueue& generations,
    const models::OutputWorkItem& item, const TimeConversion& time);

} // namespace engine
} // namespace midibn
