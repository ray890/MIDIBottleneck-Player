// Compact immutable MIDI event storage. v1's store used 40-byte records
// (CompactMidiEventRecord); v2 stores 10 bytes per event (24 before an earlier change, 16 before an earlier change, 14 before
// and 14 still with the build switch MIDIBN_STORED_MICROS) (improvement
// DD-003, v2/docs/DIFFERENCES_FROM_V1.md) in 2,048-record segments and keeps long
// SysEx payloads in 1 MiB byte segments. No per-event objects.
//
// What a stored event is, in 10 bytes (columns of a RecordGroup):
//   tick        4   absolute tick, as an offset from the tick of its segment's first record
//   (micros)        not stored: the intended time is computed from the tick and the song's tempo map (TempoTimes) with
//                   the merge's own arithmetic, so it is the time the merge computed; with MIDIBN_STORED_MICROS (for
//                   timing comparisons) 4 more bytes store it as an offset likewise (provisional records: 0)
//   word        4   the message word: a status code in the low byte and 3 bytes after it (see RecordMessage)
//   track       2   SMF track numbers are 16 bits
// Kind, channel, SysEx terminator, long flag and length (the metadata v1 kept in separate fields, and the 16-byte
// form in 2 bytes of its own) all follow from the status code. A long SysEx finds its payload through the table,
// which holds the end offset of each long payload (its start is the previous end).
//
// Callers read events through EventStore::records[i], which returns the wide
// decoded EventRecord by value (the shape of v1's record), so code written
// against the 40-byte layout keeps working unchanged.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "midibn/tempo_clock.h"

#ifndef MIDIBN_STORED_MICROS
#define MIDIBN_STORED_MICROS 0   // 1: 14-byte events that store their times, for timing comparisons
#endif

namespace midibn {

enum class EventKind : uint8_t {
    NoteOff = 0,
    NoteOn,
    PolyphonicAftertouch,
    ControlChange,
    ProgramChange,
    ChannelAftertouch,
    PitchBend,
    SystemExclusive,
    SystemMessage
};

const char* event_kind_name(EventKind kind);

// An event as callers see it (the v1 record shape), decoded from the stored form on every read.
struct EventRecord {
    int64_t tick = 0;
    int64_t micros = 0;
    int64_t payload_offset = -1;  // offset in the long-payload store; -1 for inline messages
    int32_t track = 0;
    int32_t payload_length = 0;   // stored message length in bytes
    uint32_t packed = 0;          // inline bytes, little-endian; 0 for long payloads
    uint16_t metadata = 0;        // kind (low 4 bits) | (channel + 1) << 4
    uint8_t status = 0;
    uint8_t reserved = 0;

    EventKind kind() const { return static_cast<EventKind>(metadata & 0x0F); }
    int channel() const { return ((metadata >> 4) & 0x1F) - 1; }
};

// The message part of an event: what the loader writes (as part of a TimedRecord) and what message_at decodes.
//   packed     the message bytes (status, data 1, data 2) of every message of up to 3 bytes, SysEx included (an F0
//              SysEx: F0 and up to 2 bytes; an F7 SysEx: up to 3 bytes after the F7); for a long SysEx (4 bytes or
//              more) the number of its entry in the long-payload table
//   track      SMF track number
//   metadata   kind, channel, SysEx terminator, long flag, inline length
struct RecordMessage {
    uint32_t packed;
    uint16_t track;
    uint16_t metadata;

    // metadata layout: bits 0-3 kind, 4-8 channel + 1, 9 SysEx F7 (else F0),
    // 10 long payload (packed = table index), 11-12 inline message length.
    static constexpr uint16_t kKindMask = 0x000F;
    static constexpr int kChannelShift = 4;
    static constexpr uint16_t kChannelMask = 0x01F0;
    static constexpr uint16_t kSysExEscape = 0x0200;
    static constexpr uint16_t kLongPayload = 0x0400;
    static constexpr int kLengthShift = 11;

    EventKind kind() const { return static_cast<EventKind>(metadata & kKindMask); }
    int channel() const { return ((metadata >> kChannelShift) & 0x1F) - 1; }
    bool is_long() const { return (metadata & kLongPayload) != 0; }
    int inline_length() const { return (metadata >> kLengthShift) & 3; }
    uint8_t status() const
    {
        return kind() == EventKind::SystemExclusive ? static_cast<uint8_t>((metadata & kSysExEscape) ? 0xF7 : 0xF0)
                                                    : static_cast<uint8_t>(packed & 0xFF);
    }
    static constexpr uint16_t make_metadata(EventKind kind, int channel, int inline_length, bool long_payload, bool sysex_escape)
    {
        return static_cast<uint16_t>((static_cast<int>(kind) & kKindMask) | ((channel + 1) << kChannelShift) |
            (sysex_escape ? kSysExEscape : 0) | (long_payload ? kLongPayload : 0) | (inline_length << kLengthShift));
    }

    // The stored message word. Its low byte, the status code, gives the metadata (kWordMetadata):
    //   0x80-0xEF, 0xF1-0xFE  a channel or system message: the word is `packed` (status, data 1, data 2); the length
    //                         is the status's (the loader stores no other: an incomplete message is dropped or read
    //                         with its missing bytes as zeros, keeping its full length)
    //   0x10-0x17             an inline SysEx: bit 2 F7 (else F0), bits 0-1 its length; `packed` in the 3 bytes above
    //   0xF0, 0xF7            a long SysEx: the 3 bytes above hold its table number relative to the first long
    //                         event of its segment (RecordSegments::set_long_number)
    // Every message the loader makes has such a word; storable() says whether `this` does.
    static constexpr uint32_t kInlineSysExCode = 0x10;
    uint32_t stored_word() const
    {
        if (is_long()) return (metadata & kSysExEscape) ? 0xF7u : 0xF0u;
        if (kind() == EventKind::SystemExclusive)
            return kInlineSysExCode | ((metadata & kSysExEscape) ? 4u : 0u) | static_cast<uint32_t>(inline_length()) |
                (packed << 8);
        return packed;
    }
    // The message of a stored word; a long event's `packed` is still relative to its segment's first long number.
    static RecordMessage from_word(uint32_t word, uint16_t track);
    bool storable() const;
};
static_assert(sizeof(RecordMessage) == 8, "RecordMessage must stay 8 bytes");

namespace detail {
constexpr uint16_t word_metadata(int code)
{
    using M = RecordMessage;
    if (code >= 0x10 && code <= 0x17) return M::make_metadata(EventKind::SystemExclusive, -1, code & 3, false, (code & 4) != 0);
    if (code == 0xF0 || code == 0xF7) return M::make_metadata(EventKind::SystemExclusive, -1, 0, true, code == 0xF7);
    if (code >= 0x80 && code < 0xF0) {
        const int high = code & 0xF0;
        return M::make_metadata(static_cast<EventKind>((high - 0x80) >> 4), code & 0x0F, high == 0xC0 || high == 0xD0 ? 2 : 3,
            false, false);
    }
    if (code == 0xF1 || code == 0xF3) return M::make_metadata(EventKind::SystemMessage, -1, 2, false, false);
    if (code == 0xF2) return M::make_metadata(EventKind::SystemMessage, -1, 3, false, false);
    if (code == 0xF6 || (code >= 0xF8 && code <= 0xFE)) return M::make_metadata(EventKind::SystemMessage, -1, 1, false, false);
    return 0;   // never stored
}
struct WordMetadataTable {
    uint16_t value[256];
};
constexpr WordMetadataTable make_word_metadata_table()
{
    WordMetadataTable table{};
    for (int code = 0; code < 256; ++code) table.value[code] = word_metadata(code);
    return table;
}
inline constexpr WordMetadataTable kWordMetadata = make_word_metadata_table();
} // namespace detail

MIDIBN_HOT_INLINE RecordMessage RecordMessage::from_word(uint32_t word, uint16_t track)
{
    RecordMessage m;
    const uint32_t code = word & 0xFF;
    m.metadata = detail::kWordMetadata.value[code];
    m.track = track;
    m.packed = code < 0x80 || (m.metadata & kLongPayload) != 0 ? word >> 8 : word;
    return m;
}

inline bool RecordMessage::storable() const
{
    const RecordMessage back = from_word(stored_word(), track);
    return back.metadata == metadata && (is_long() || ((packed >> 24) == 0 && back.packed == packed));
}

// An event with its full times: what the loader writes (append, place) and what timed_at reads back.
struct TimedRecord : RecordMessage {
    int64_t tick;
    int64_t micros;
};

// The stored form (14 bytes per event): 32 records in columns. The times are 32-bit offsets from the first
// record of the record's segment (RecordSegments keeps that record's full times per segment). A segment whose times do
// not fit in 32-bit offsets (a span over 4,294,967,295 ticks or about 71.6 minutes, or a time below the segment's first
// one) keeps the full times of all its records in a side table instead, and its records' offsets are 0. Read times only
// through tick_at / micros_at / timed_at and messages through message_at. Columns of 32 records (not of a whole
// segment) keep a list's partly filled last segment a short copy of its first records (trim_last_segment).
// without MIDIBN_STORED_MICROS there is no micros column (10 bytes per event); only ticks decide whether a
// segment is wide.
struct RecordGroup {
    static constexpr int kShift = 5;
    static constexpr int kSize = 1 << kShift;   // 32
    uint32_t tick_offset[kSize];
#if MIDIBN_STORED_MICROS
    uint32_t micros_offset[kSize];
#endif
    uint32_t word[kSize];
    uint16_t track[kSize];
};
constexpr int kStoredEventBytes = MIDIBN_STORED_MICROS ? 14 : 10;
static_assert(sizeof(RecordGroup) == kStoredEventBytes * RecordGroup::kSize, "a stored event must stay 10 (14) bytes");

// Fixed-size segments of stored records (28 KB each), each with the full times of its first record (see RecordGroup).
// A list's first segment has a block of its own; later ones are carved 57 at a time out of 1.56 MB blocks: blocks
// that large are mapped straight from the system by the Windows heap, so allocating and releasing the records of a
// big song costs one quick call per block. (With one heap block per 48 KB segment, releasing a song of 484 million
// events, 236,000 blocks, took 15 to 28 s, and about 10 minutes after a parse on several threads: nearly all of it
// searching the heap's free lists.)
// A partly filled last segment is moved to its own exact-size "tail" by trim_last_segment().
//
// The loader's merge reuses memory instead of freeing it: at its start each per-track list hands its blocks to the
// song's store (hand_blocks_to), and each segment the merge has consumed becomes one of the store's next segments
// (pass_on_consumed_through); only the tails are freed. So the merge allocates almost nothing and frees almost nothing.
class RecordSegments {
public:
    static constexpr int kSegmentShift = 11;
    static constexpr int kSegmentCapacity = 1 << kSegmentShift;  // 2,048
    static constexpr int kSegmentGroups = kSegmentCapacity / RecordGroup::kSize;   // 64
    static constexpr int kGroupSegments = MIDIBN_STORED_MICROS ? 57 : 79;
                                                // 79 x 20 KB = 1,580 KB per block (57 x 28 KB with 14-byte records,
                                                // 49 x 32 KB with 16-byte ones, 33 x 48 KB with 24-byte ones): just
                                                // under 25 x 64 KB, the system's allocation unit, so little address
                                                // space is left unused

    void append(const TimedRecord& record) { append_word(record.tick, record.micros, record.stored_word(), record.track); }
    // As append, for an event whose stored message word (RecordMessage::stored_word) is known: a channel or system
    // message's bytes, or the word of another list. (`micros` counts only with MIDIBN_STORED_MICROS, here and below.)
    void append_word(int64_t tick, int64_t micros, uint32_t word, uint16_t track)
    {
        const int offset = static_cast<int>(count_ & (kSegmentCapacity - 1));
        const size_t segment = static_cast<size_t>(count_ >> kSegmentShift);
        if (offset == 0 && segment == segments_.size()) add_segment();   // (a segment may already be reserved)
        place_word(count_, tick, micros, word, track);
        ++count_;
    }
    int64_t count() const { return count_; }
    // A record's message (a long event's `packed`: its table number).
    MIDIBN_HOT_INLINE RecordMessage message_at(int64_t index) const
    {
        const size_t segment = static_cast<size_t>(index >> kSegmentShift);
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        const RecordGroup& group = segments_[segment][offset >> RecordGroup::kShift];
        const int k = offset & (RecordGroup::kSize - 1);
        RecordMessage m = RecordMessage::from_word(group.word[k], group.track[k]);
        if (m.is_long()) m.packed += static_cast<uint32_t>(times_[segment].long_base);
        return m;
    }
    // A record's stored message word alone (RecordMessage::stored_word): the burst's cheapest read.
    MIDIBN_HOT_INLINE uint32_t word_at(int64_t index) const
    {
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        return segments_[static_cast<size_t>(index >> kSegmentShift)][offset >> RecordGroup::kShift].word[offset & (RecordGroup::kSize - 1)];
    }
    // A record's times: its segment's first times plus its offsets (a wide segment: its side table).
    MIDIBN_HOT_INLINE int64_t tick_at(int64_t index) const
    {
        const size_t segment = static_cast<size_t>(index >> kSegmentShift);
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        const SegmentTimes& times = times_[segment];
        return times.wide != nullptr ? times.wide[offset].tick
            : times.tick + segments_[segment][offset >> RecordGroup::kShift].tick_offset[offset & (RecordGroup::kSize - 1)];
    }
#if MIDIBN_STORED_MICROS
    int64_t micros_at(int64_t index) const
    {
        const size_t segment = static_cast<size_t>(index >> kSegmentShift);
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        const SegmentTimes& times = times_[segment];
        return times.wide != nullptr ? times.wide[offset].micros
            : times.micros + segments_[segment][offset >> RecordGroup::kShift].micros_offset[offset & (RecordGroup::kSize - 1)];
    }
    TimedRecord timed_at(int64_t index) const
    {
        TimedRecord record;
        static_cast<RecordMessage&>(record) = message_at(index);
        record.tick = tick_at(index);
        record.micros = micros_at(index);
        return record;
    }
    uint32_t stored_micros_offset(int64_t index) const
    {
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        return segments_[static_cast<size_t>(index >> kSegmentShift)][offset >> RecordGroup::kShift].micros_offset[offset & (RecordGroup::kSize - 1)];
    }
#endif
    // The stored 32-bit time offsets (self-tests only: read times with tick_at / micros_at).
    uint32_t stored_tick_offset(int64_t index) const
    {
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        return segments_[static_cast<size_t>(index >> kSegmentShift)][offset >> RecordGroup::kShift].tick_offset[offset & (RecordGroup::kSize - 1)];
    }
    // Whether the segment holding record `index` keeps full times in a side table (self-tests only).
    bool is_wide(int64_t index) const { return times_[static_cast<size_t>(index >> kSegmentShift)].wide != nullptr; }
    // Where the segment holding record `index` is (self-tests only).
    const void* segment_memory(int64_t index) const { return segments_[static_cast<size_t>(index >> kSegmentShift)]; }
    // Writes `record` at reserved position `index` (see reserve_slots). The record at the start of a segment sets the
    // segment's first times, so a segment's records are written in order from its start. Writes nothing and returns
    // false if the times do not fit the segment's 32-bit offsets (or the segment is already wide); allocates nothing,
    // so the parallel merge's threads may call it, each for segments only it writes. A long event's table number is
    // not written here (its `packed` is ignored): set_long_number gives it.
    bool try_place(int64_t index, const TimedRecord& record)
    { return try_place_word(index, record.tick, record.micros, record.stored_word(), record.track); }
    // As try_place, for an event whose stored message word is known (a long event's: its table number is not used).
    bool try_place_word(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track)
    {
        const size_t segment = static_cast<size_t>(index >> kSegmentShift);
        const int offset = static_cast<int>(index & (kSegmentCapacity - 1));
        SegmentTimes& times = times_[segment];
        if (offset == 0) {
            times.tick = tick;
#if MIDIBN_STORED_MICROS
            times.micros = micros;
#endif
            times.wide = nullptr;
            times.long_base = -1;
        }
#if MIDIBN_STORED_MICROS
        if (times.wide != nullptr || !fits(tick, times.tick) || !fits(micros, times.micros)) return false;
#else
        static_cast<void>(micros);   // (not stored)
        if (times.wide != nullptr || !fits(tick, times.tick)) return false;
#endif
        RecordGroup& group = segments_[segment][offset >> RecordGroup::kShift];
        const int k = offset & (RecordGroup::kSize - 1);
        group.tick_offset[k] = static_cast<uint32_t>(static_cast<uint64_t>(tick) - static_cast<uint64_t>(times.tick));
#if MIDIBN_STORED_MICROS
        group.micros_offset[k] = static_cast<uint32_t>(static_cast<uint64_t>(micros) - static_cast<uint64_t>(times.micros));
#endif
        group.word[k] = word;
        group.track[k] = track;
        return true;
    }
    // As try_place, but a segment whose times do not fit becomes wide (one thread only: it may allocate).
    void place(int64_t index, const TimedRecord& record)
    { place_word(index, record.tick, record.micros, record.stored_word(), record.track); }
    void place_word(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track)
    {
        if (!try_place_word(index, tick, micros, word, track)) place_wide(index, tick, micros, word, track);
    }
    // Gives the long event at `index` (already written) its table number. A segment's long events get their numbers in
    // order (the first one sets the segment's base), so each is stored relative to that base in 24 bits.
    void set_long_number(int64_t index, int64_t number);
    // Moves the unused end of the last block out of the way and the partly filled last segment into its own tail;
    // nothing may be appended to a partly filled segment afterwards.
    void trim_last_segment();
    size_t segment_count() const { return segments_.size(); }

    // Makes `owner` own this list's blocks (the tail stays here); the records stay readable through this list.
    void hand_blocks_to(RecordSegments& owner);
    // Room for `count` more reusable segments, so that passing them on cannot fail.
    void reserve_reuse(size_t count) { spare_.reserve(spare_.size() + count); }
    // After hand_blocks_to(owner), called for each consumed record in order: once `index` is the last record of its
    // segment, the segment's memory becomes one of `owner`'s next segments (a tail is freed instead).
    void pass_on_consumed_through(int64_t index, RecordSegments& owner)
    {
        if ((index & (kSegmentCapacity - 1)) == kSegmentCapacity - 1 || index == count_ - 1) pass_on_segment_of(index, owner);
    }
    // Full segments held in blocks (what pass_on_consumed_through can hand on).
    size_t full_segment_count() const { return static_cast<size_t>(count_ >> kSegmentShift); }

    // The loader's parallel merge writes records at known positions before they are counted: reserve_slots(n) makes
    // positions below n writable (segments are taken as append() would take them: handed-on ones first), try_place
    // and place write them, and set_count(n) then counts the records written below n. append() continues after them.
    void reserve_slots(int64_t count)
    {
        while (static_cast<int64_t>(segments_.size()) << kSegmentShift < count) add_segment();
    }
    void set_count(int64_t count) { count_ = count; }
    // At the end of the loader's merge: frees the handed-on segments nobody took (the parallel merge leaves about one
    // wave of them). Only whole blocks can be freed, so the records in a block that is partly spare are first moved
    // into spare segments of blocks that stay, as far as those reach. Returns the segments freed; out of memory for
    // its bookkeeping, it frees nothing (the song is unchanged either way).
    int64_t release_spare();
    // The loader's split parse of a long track: appends `part`'s records after this list's, taking over
    // its memory (no copy). This list must hold whole segments only and be trimmed (or empty); `part` must be trimmed
    // and have no handed-on segments. `part` is left empty.
    void adopt(RecordSegments& part);

private:
    struct Block {
        std::unique_ptr<RecordGroup[]> memory;
        int segments;   // its size in segments
    };
    struct TimePair {
        int64_t tick;
#if MIDIBN_STORED_MICROS
        int64_t micros;
#endif
    };
    // Per segment: the full times of its first record, or (wide) a side table with every record's full times; and the
    // table number of its first long event (-1: none yet).
    struct SegmentTimes {
        int64_t tick = 0;
#if MIDIBN_STORED_MICROS
        int64_t micros = 0;
#endif
        TimePair* wide = nullptr;
        int64_t long_base = -1;
    };
    static bool fits(int64_t value, int64_t base)
    { return value >= base && static_cast<uint64_t>(value) - static_cast<uint64_t>(base) <= UINT32_MAX; }
    void place_wide(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track);
    void add_segment();
    void pass_on_segment_of(int64_t index, RecordSegments& owner);
    std::vector<RecordGroup*> segments_;                 // where each segment starts
    std::vector<Block> blocks_;                          // the owners of the segments (and of reused ones)
    std::unique_ptr<RecordGroup[]> tail_;                  // the partly filled last segment, after trimming
    std::vector<RecordGroup*> spare_;                      // consumed segments handed on for reuse
    std::vector<SegmentTimes> times_;                      // per segment (as segments_): its times
    std::vector<std::unique_ptr<TimePair[]>> wide_;        // the side tables of wide segments
    int64_t count_ = 0;
    int group_left_ = 0;                                   // segments not yet used in the newest block
    int group_size_ = 0;                                   // segments in the newest block
    size_t group_index_ = SIZE_MAX;                        // the newest block in blocks_ (SIZE_MAX: none to trim)
};

class PayloadSegments {
public:
    static constexpr int64_t kSegmentSize = 1024 * 1024;

    void append(uint8_t value);
    void append(const uint8_t* data, size_t count);
    // Appends a copy of every byte of `other` (the loader's split parse joining a long track's parts).
    void append(const PayloadSegments& other);
    int64_t length() const { return length_; }
    uint8_t at(int64_t offset) const
    { return segments_[static_cast<size_t>(offset / kSegmentSize)][offset % kSegmentSize]; }
    void copy_to(int64_t offset, uint8_t* destination, size_t count) const;
    void release_before(int64_t offset_exclusive);
    void trim_last_segment();

private:
    std::vector<std::unique_ptr<uint8_t[]>> segments_;
    int64_t length_ = 0;
    int64_t last_size_ = kSegmentSize;
};

// The stored events plus the long-payload table.
class EventRecords {
public:
    int64_t count() const { return segments_.count(); }
    // Decoded copy of event `index` (the v1 record shape).
    EventRecord operator[](int64_t index) const { return decode(index); }
    // The message part of event `index`, for code that wants the cheapest read.
    MIDIBN_HOT_INLINE RecordMessage message_at(int64_t index) const { return segments_.message_at(index); }
    // The stored message word of event `index` (see RecordMessage::stored_word).
    MIDIBN_HOT_INLINE uint32_t word_at(int64_t index) const { return segments_.word_at(index); }
    // An event's times: read them here, never from the stored form (whose layout keeps them in part per segment).
    int64_t tick_at(int64_t index) const { return segments_.tick_at(index); }
#if MIDIBN_STORED_MICROS
    int64_t micros_at(int64_t index) const { return segments_.micros_at(index); }
    TimedRecord timed_at(int64_t index) const { return segments_.timed_at(index); }
#else
    // the time of the event's tick in the tempo map (two multiplies, no division or state; see TempoTimes).
    MIDIBN_HOT_INLINE int64_t micros_at(int64_t index) const { return tempo_.micros_at(segments_.tick_at(index)); }
    TimedRecord timed_at(int64_t index) const
    {
        TimedRecord record;
        static_cast<RecordMessage&>(record) = segments_.message_at(index);
        record.tick = segments_.tick_at(index);
        record.micros = tempo_.micros_at(record.tick);
        return record;
    }
#endif
    // The first event whose time is at least `micros` (count() if none): a binary search on ticks after the tempo map
    // turns the time into a tick (with stored times: a binary search on them). Events are in time order.
    int64_t lower_bound_micros(int64_t micros) const;
    // The song's tempo map, which gives the events' times (the loader sets it before its merge; a list without one
    // gives every event time 0, as the provisional times of a per-track list were).
    void set_tempo_times(TempoTimes times) { tempo_ = std::move(times); }
    const TempoTimes& tempo_times() const { return tempo_; }
    // Whether event `index` is in a wide segment (self-tests only).
    bool is_wide(int64_t index) const { return segments_.is_wide(index); }
    // Start and length of the payload of a long event (its table entry).
    void long_extent(const RecordMessage& record, int64_t& offset, int32_t& length) const
    { long_number_extent(record.packed, offset, length); }
    void long_number_extent(uint32_t number, int64_t& offset, int32_t& length) const
    {
        const size_t k = number;
        offset = k == 0 ? 0 : long_ends_[k - 1];
        length = static_cast<int32_t>(long_ends_[k] - offset);
    }

    // Appends an inline event (its message bytes are in `record.packed`).
    void append(const TimedRecord& record) { segments_.append(record); }
    // As append, for an inline event whose stored message word is known (see RecordSegments::append_word).
    void append_word(int64_t tick, int64_t micros, uint32_t word, uint16_t track) { segments_.append_word(tick, micros, word, track); }
    // Appends a long event whose payload ends at `payload_end` in the payload store.
    void append_long(const TimedRecord& record, int64_t payload_end)
    {
        const int64_t number = long_base_ + static_cast<int64_t>(long_ends_.size());
        long_ends_.push_back(payload_end);
        segments_.append(record);
        segments_.set_long_number(segments_.count() - 1, number);
    }
    int64_t long_event_count() const { return static_cast<int64_t>(long_ends_.size()); }
    void trim();
    size_t segment_count() const { return segments_.segment_count(); }
    // The loader's merge (see RecordSegments): the store takes over a per-track list's memory segment by segment.
    void hand_blocks_to(EventRecords& owner) { segments_.hand_blocks_to(owner.segments_); }
    void reserve_reuse(size_t count) { segments_.reserve_reuse(count); }
    void pass_on_consumed_through(int64_t index, EventRecords& owner)
    { segments_.pass_on_consumed_through(index, owner.segments_); }
    size_t full_segment_count() const { return segments_.full_segment_count(); }
    // The loader's parallel merge (see RecordSegments::reserve_slots); a long event written into a slot gets its
    // table entry with set_long. try_place and place: see RecordSegments.
    void reserve_slots(int64_t count) { segments_.reserve_slots(count); }
    bool try_place(int64_t index, const TimedRecord& record) { return segments_.try_place(index, record); }
    void place(int64_t index, const TimedRecord& record) { segments_.place(index, record); }
    bool try_place_word(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track)
    { return segments_.try_place_word(index, tick, micros, word, track); }
    void place_word(int64_t index, int64_t tick, int64_t micros, uint32_t word, uint16_t track)
    { segments_.place_word(index, tick, micros, word, track); }
    void set_count(int64_t count) { segments_.set_count(count); }
    // The parallel merge's long events: the record at `index` (already counted) gets the next table entry, its payload
    // ending at `payload_end` in the payload store; called in the records' order, as append_long would be.
    void set_long(int64_t index, int64_t payload_end)
    {
        long_ends_.push_back(payload_end);
        segments_.set_long_number(index, static_cast<int64_t>(long_ends_.size()) - 1);
    }
    int64_t release_spare() { return segments_.release_spare(); }
    // The loader's split parse of a long track. A part of a track is parsed into a list of its own whose
    // long events are numbered from `long_base` on (the long events of the track before the part); adopt() then
    // appends the part's records after this list's (see RecordSegments::adopt) and its table entries, each payload end
    // moved by `payload_base` (the track's payload bytes before the part).
    void set_long_base(int64_t long_base) { long_base_ = long_base; }
    void adopt(EventRecords& part, int64_t payload_base);

private:
    EventRecord decode(int64_t index) const;

    RecordSegments segments_;
    TempoTimes tempo_;
    std::vector<int64_t> long_ends_;
    int64_t long_base_ = 0;   // only a split parse's part list numbers its long events from more than 0
};

// The final immutable song store.
struct EventStore {
    EventRecords records;
    PayloadSegments payloads;

    int64_t count() const { return records.count(); }
    // Returns the stored byte at `index` of event `event` (v1 GetDataByte).
    uint8_t data_byte(int64_t event, int index) const
    {
        const RecordMessage r = records.message_at(event);
        if (!r.is_long()) return static_cast<uint8_t>(r.packed >> (index * 8));
        int64_t offset;
        int32_t length;
        records.long_extent(r, offset, length);
        return payloads.at(offset + index);
    }
};

inline EventRecord EventRecords::decode(int64_t index) const
{
    const RecordMessage stored = segments_.message_at(index);
    EventRecord r;
    r.tick = segments_.tick_at(index);
    r.micros = micros_at(index);
    r.track = stored.track;
    r.metadata = static_cast<uint16_t>(stored.metadata & (RecordMessage::kKindMask | RecordMessage::kChannelMask));
    r.status = stored.status();
    if (stored.is_long()) {
        int64_t offset;
        int32_t length;
        long_extent(stored, offset, length);
        r.payload_offset = offset;
        r.payload_length = length;
        r.packed = 0;
    }
    else {
        r.payload_offset = -1;
        r.payload_length = stored.inline_length();
        r.packed = stored.packed;
    }
    return r;
}

} // namespace midibn

