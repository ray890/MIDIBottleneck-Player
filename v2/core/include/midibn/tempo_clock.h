// Event time from ticks and tempo changes, in exact integer arithmetic
// (improvement DD-002, v2/docs/DIFFERENCES_FROM_V1.md).
//
// The time of a tick is
//     round_half_up( sum over tempo segments of (ticks in the segment x tempo) / ppqn )
// microseconds, where the tempo is microseconds per quarter note and ppqn the file's
// ticks per quarter note. The sum is kept as whole microseconds plus a remainder in
// units of 1/ppqn microsecond, so nothing is ever rounded until the final answer, and
// the answer is the correctly rounded value of the true time.
//
// v1 accumulated the same sum in .NET `decimal`, which rounds every non-terminating
// quotient (such as 1/3 microsecond) to 28 digits. When the true time lies exactly
// halfway between two whole microseconds, that rounding noise decides which way v1
// rounds, so v1 is occasionally one microsecond low (see the decimal-halfway
// fixture). In every other case the two results are identical.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#include <intrin.h>
#endif

// the stored-event reads (message_at, tick_at, micros_at) are a few instructions each, but MSVC kept
// message_at and micros_at out of line in the engine's burst (profile 12-06, 170M: 8.7 % and 5.3 % of samples as
// separate functions). Forced inline there.
#ifndef MIDIBN_HOT_INLINE
#if defined(_MSC_VER)
#define MIDIBN_HOT_INLINE __forceinline
#elif defined(__GNUC__)
#define MIDIBN_HOT_INLINE inline __attribute__((always_inline))
#else
#define MIDIBN_HOT_INLINE inline
#endif
#endif

namespace midibn {

struct TempoRecord {
    int64_t tick;
    int32_t tempo;  // microseconds per quarter note, > 0
    int32_t track;
    int32_t order;
};

// Converts non-decreasing ticks to microseconds. `changes` must be sorted by
// (tick, track, order) and outlive the clock.
class TempoClock {
public:
    TempoClock(const std::vector<TempoRecord>& changes, int ppqn);

    // Returns false when the time does not fit an Int64 (v1: OverflowException).
    bool time_at(int64_t tick, int64_t& micros)
    {
        if (cached_ && tick == cached_tick_) {   // the usual case in a dense file: many events on one tick
            micros = cached_micros_;
            return cached_ok_;
        }
        return compute(tick, micros);
    }

private:
    bool compute(int64_t tick, int64_t& micros);
    // Moves the cursor (the exact time at cursor_tick_) forward to `tick` at the current tempo.
    void advance_cursor(int64_t tick);

    struct Wide {  // unsigned 128-bit
        uint64_t hi;
        uint64_t lo;
    };

    const std::vector<TempoRecord>& changes_;
    uint32_t ppqn_;
    size_t next_ = 0;
    int64_t previous_tick_ = 0;
    int32_t tempo_ = 500000;
    Wide whole_ = { 0, 0 };    // whole microseconds up to previous_tick_
    uint32_t remainder_ = 0;   // plus remainder_ / ppqn microseconds
    // DD-056: the exact time at the last tick asked for, so the next (usually close) tick is one small step from it
    // instead of a long multiplication and division from the start of the tempo segment. Never earlier than previous_tick_.
    int64_t cursor_tick_ = 0;
    Wide cursor_whole_ = { 0, 0 };
    uint32_t cursor_remainder_ = 0;
    bool cached_ = false;
    int64_t cached_tick_ = 0;
    int64_t cached_micros_ = 0;
    bool cached_ok_ = true;
};

// The time of any tick, in any order (stage 4 of the smaller records): the stored events keep only their
// ticks, and their times are computed here. For every tick it gives exactly what TempoClock gives: the map keeps the
// exact time (whole microseconds and remainder) at the start of each tempo segment, folded as TempoClock folds them,
// and a time is that start plus (ticks since it x tempo + remainder) / ppqn, rounded half up, in the same arithmetic.
// a time costs no state and no division. Rounding half up folds into one floor,
//     whole + floor((remainder + d x tempo) / ppqn) + (2 x new remainder >= ppqn)  ==  whole + floor(n / (2 ppqn)),
//     n = 2 x (remainder + d x tempo) + ppqn   (d: ticks since the segment start),
// and n / (2 ppqn) is one multiply-high by m = ceil(2^64 / (2 ppqn)), exact for every n < 2^(64 - l) with
// 2^l >= 2 ppqn (Granlund and Montgomery, 1994, theorem 4.2 with N + l = 64). Each segment keeps how many ticks from its
// start stay inside that bound, inside the segment and below INT64_MAX ("span"); a tick past it (a time near the end of
// the Int64 range, or n of 2^48 and more at ppqn 32767) takes the exact 128-bit step from the segment start instead.
// The segment of the last tick asked for is a shared hint (any thread may move it; it is only a starting guess), so
// ticks read in order, by any number of readers, find their segment with one comparison.
// 32-bit builds: the multiply-high takes four 32 x 32 multiplies there, so each thread also keeps the
// last tick it asked for and its time (a dense file has many events on one tick). 64-bit builds compute it again: there
// the computation costs about what the memo's check would.
#ifndef MIDIBN_TEMPO_MEMO
#if UINTPTR_MAX == 0xFFFFFFFFu
#define MIDIBN_TEMPO_MEMO 1
#else
#define MIDIBN_TEMPO_MEMO 0
#endif
#endif
struct TempoMemo {   // trivial: the per-thread variable needs no constructor (the XP builds have no thread-safe init)
    uint64_t owner;  // the TempoTimes's id (0: none)
    int64_t tick;
    int64_t micros;
};
#if MIDIBN_TEMPO_MEMO
extern thread_local TempoMemo t_tempo_memo;
#endif

class TempoTimes {
public:
    // No tempo map: every time is 0 (a per-track list before the merge; its records' times are provisional).
    TempoTimes();
    // `changes` sorted as TempoClock wants them (by tick, track, order); ppqn > 0. Copies what it needs.
    TempoTimes(const std::vector<TempoRecord>& changes, int ppqn);
    TempoTimes(const TempoTimes& other)
        : segments_(other.segments_), ppqn_(other.ppqn_), magic_(other.magic_), id_(other.id_) { hint_.store(segments_.data(), std::memory_order_relaxed); }
    // Moving takes one memory block (the moved-from object becomes a default map, tempo 0 and a new id, so that it stays safe
    // to use), so it can fail and is not noexcept: with noexcept, a load that ran out of memory here ended the
    // program. The block is taken first; when that fails, nothing has changed.
    TempoTimes(TempoTimes&& other) : TempoTimes() { swap(other); }
    TempoTimes& operator=(const TempoTimes& other)
    {
        segments_ = other.segments_;
        ppqn_ = other.ppqn_;
        magic_ = other.magic_;
        id_ = other.id_;
        hint_.store(segments_.data(), std::memory_order_relaxed);
        return *this;
    }
    TempoTimes& operator=(TempoTimes&& other)
    {
        if (this == &other) return *this;
        TempoTimes fresh;
        swap(other);
        other.swap(fresh);
        return *this;
    }

    // As TempoClock::time_at (tick >= 0); false when the time does not fit an Int64 (micros: 0).
    bool time_at(int64_t tick, int64_t& micros) const;
    MIDIBN_HOT_INLINE int64_t micros_at(int64_t tick) const
    {
#if MIDIBN_TEMPO_MEMO
        TempoMemo& memo = t_tempo_memo;
        if (memo.tick == tick && memo.owner == id_) return memo.micros;   // dense files: many events on one tick
#endif
        const Segment& s = *hint_.load(std::memory_order_relaxed);
        const uint64_t d = static_cast<uint64_t>(tick) - static_cast<uint64_t>(s.tick);
        const int64_t micros = d < s.span ? fast(s, d)   // the usual case: one comparison, two multiplies, no division
                                          : micros_elsewhere(tick);
#if MIDIBN_TEMPO_MEMO
        memo.owner = id_;
        memo.tick = tick;
        memo.micros = micros;
#endif
        return micros;
    }
    // The first tick (>= 0) whose time is at least `micros` (a time too large for an Int64 counts as later than any).
    // Times never decrease as ticks grow, so the events at or after a time are those at or after this tick. False when
    // no tick up to INT64_MAX reaches `micros`.
    bool first_tick_at_or_after(int64_t micros, int64_t& tick) const;
    size_t segment_count() const { return segments_.size(); }

private:
    void swap(TempoTimes& other)   // cannot fail
    {
        segments_.swap(other.segments_);
        std::swap(ppqn_, other.ppqn_);
        std::swap(magic_, other.magic_);
        std::swap(id_, other.id_);
        hint_.store(segments_.data(), std::memory_order_relaxed);
        other.hint_.store(other.segments_.data(), std::memory_order_relaxed);
    }
    static constexpr uint64_t kTooLarge = ~0ull;   // whole: the time at the segment start does not fit an Int64
    struct Segment {
        int64_t tick;        // where the tempo starts (strictly increasing; the first at 0)
        uint64_t whole;      // the exact time there: whole microseconds (kTooLarge: the rounded time is over INT64_MAX,
                             // so is every later one; otherwise the 128-bit sum's high half is 0)
        uint32_t remainder;  // plus remainder / ppqn microseconds
        uint32_t tempo;      // microseconds per quarter note from here on
        int64_t micros;      // the rounded time there (INT64_MAX: too large), for searches by time
        uint64_t span;       // ticks from `tick` that fast() computes exactly (0: none; at most 2^32)
    };

    static uint64_t multiply_high(uint64_t a, uint64_t b)   // (a x b) >> 64
    {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
        return __umulh(a, b);
#elif defined(__SIZEOF_INT128__)
        return static_cast<uint64_t>((static_cast<unsigned __int128>(a) * b) >> 64);
#else   // 32-bit builds: four 32 x 32 multiplies, no library call
        const uint32_t a0 = static_cast<uint32_t>(a), a1 = static_cast<uint32_t>(a >> 32);
        const uint32_t b0 = static_cast<uint32_t>(b), b1 = static_cast<uint32_t>(b >> 32);
        const uint64_t p00 = static_cast<uint64_t>(a0) * b0, p01 = static_cast<uint64_t>(a0) * b1;
        const uint64_t p10 = static_cast<uint64_t>(a1) * b0, p11 = static_cast<uint64_t>(a1) * b1;
        const uint64_t middle = (p00 >> 32) + static_cast<uint32_t>(p01) + static_cast<uint32_t>(p10);
        return p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
#endif
    }
    // The time `d` ticks (< segment.span) after the segment start: whole + floor(n / (2 ppqn)) (see above).
    int64_t fast(const Segment& s, uint64_t d) const
    {
        // d < 2^32 inside the span: d x tempo is one 32 x 32 multiply (a 32-bit build makes no library call)
        const uint64_t product = static_cast<uint64_t>(static_cast<uint32_t>(d)) * s.tempo;
        const uint64_t n = ((product + s.remainder) << 1) + ppqn_;
        return static_cast<int64_t>(s.whole + multiply_high(n, magic_));
    }
    int64_t micros_elsewhere(int64_t tick) const;   // not in the hint's span: find the segment, move the hint
    // The time of `tick` (>= segment.tick) from the segment's start in 128-bit arithmetic (as TempoClock).
    bool evaluate(const Segment& segment, int64_t tick, int64_t& micros) const;
    size_t find(int64_t tick) const;   // the segment holding `tick` (the hint's segment or the next one first)
    void set_spans();

    std::vector<Segment> segments_;
    uint32_t ppqn_;
    uint64_t magic_ = 0;   // ceil(2^64 / (2 ppqn))
    uint64_t id_;          // never reused (unlike an address): tells the 32-bit builds' per-thread memo which map it holds
    mutable std::atomic<const Segment*> hint_{ nullptr };   // a segment (relaxed: only a guess, checked before use)
};

} // namespace midibn
