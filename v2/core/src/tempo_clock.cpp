#include "midibn/tempo_clock.h"


namespace midibn {
namespace {

// a x b as an unsigned 128-bit value (a < 2^64, b < 2^32), plus `addend`.
void multiply_add(uint64_t a, uint32_t b, uint32_t addend, uint64_t& hi, uint64_t& lo)
{
    const uint64_t low = (a & 0xFFFFFFFFull) * b;
    const uint64_t high = (a >> 32) * b;
    lo = low + (high << 32);
    hi = (high >> 32) + (lo < low ? 1 : 0);
    const uint64_t before = lo;
    lo += addend;
    if (lo < before) ++hi;
}

// (hi:lo) / divisor with the remainder; divisor < 2^32 and nonzero.
uint32_t divide_remainder(uint64_t hi, uint64_t lo, uint32_t divisor, uint64_t& quotient_hi, uint64_t& quotient_lo)
{
    if (hi == 0) {
        quotient_hi = 0;
        if ((lo >> 32) == 0) {  // the usual case: a 32-bit division
            const uint32_t small = static_cast<uint32_t>(lo);
            const uint32_t q = small / divisor;
            quotient_lo = q;
            return small - q * divisor;
        }
        quotient_lo = lo / divisor;
        return static_cast<uint32_t>(lo - quotient_lo * divisor);
    }
    quotient_hi = hi / divisor;
    uint64_t rest = hi - quotient_hi * divisor;
    uint64_t numerator = (rest << 32) | (lo >> 32);
    const uint64_t high_part = numerator / divisor;
    rest = numerator - high_part * divisor;
    numerator = (rest << 32) | (lo & 0xFFFFFFFFull);
    const uint64_t low_part = numerator / divisor;
    quotient_lo = (high_part << 32) | low_part;
    return static_cast<uint32_t>(numerator - low_part * divisor);
}

} // namespace

TempoClock::TempoClock(const std::vector<TempoRecord>& changes, int ppqn)
    : changes_(changes), ppqn_(static_cast<uint32_t>(ppqn))
{
}

void TempoClock::advance_cursor(int64_t tick)
{
    // The time of `tick` is the time at the cursor plus (ticks since the cursor x tempo + remainder) / ppqn; flooring
    // the sum in two steps gives the same whole microseconds and remainder as one step from the start of the segment.
    if (tick < cursor_tick_) {   // not a later tick: start again from the segment's start
        cursor_tick_ = previous_tick_;
        cursor_whole_ = whole_;
        cursor_remainder_ = remainder_;
    }
    uint64_t hi, lo, quotient_hi, quotient_lo;
    multiply_add(static_cast<uint64_t>(tick - cursor_tick_), static_cast<uint32_t>(tempo_), cursor_remainder_, hi, lo);
    cursor_remainder_ = divide_remainder(hi, lo, ppqn_, quotient_hi, quotient_lo);
    const uint64_t before = cursor_whole_.lo;
    cursor_whole_.lo += quotient_lo;
    cursor_whole_.hi += quotient_hi + (cursor_whole_.lo < before ? 1 : 0);
    cursor_tick_ = tick;
}

bool TempoClock::compute(int64_t tick, int64_t& micros)
{
    while (next_ < changes_.size() && changes_[next_].tick <= tick) {
        const TempoRecord& change = changes_[next_++];
        // Fold the finished segment into whole microseconds and a remainder.
        advance_cursor(change.tick);
        whole_ = cursor_whole_;
        remainder_ = cursor_remainder_;
        previous_tick_ = change.tick;
        tempo_ = change.tempo;
    }

    // Time of `tick` inside the current segment: whole + (ticks x tempo + remainder) / ppqn, rounded half up.
    advance_cursor(tick);
    uint64_t total_hi = cursor_whole_.hi;
    uint64_t total_lo = cursor_whole_.lo;
    if (static_cast<uint64_t>(cursor_remainder_) * 2 >= ppqn_) {
        if (++total_lo == 0) ++total_hi;
    }
    bool ok = total_hi == 0 && total_lo <= static_cast<uint64_t>(INT64_MAX);
    cached_ = true;
    cached_tick_ = tick;
    cached_ok_ = ok;
    cached_micros_ = ok ? static_cast<int64_t>(total_lo) : 0;
    micros = cached_micros_;
    return ok;
}

// ------------------------------------------------------------ TempoTimes

namespace {

// whole + (ticks x tempo + remainder) / ppqn: the new whole and remainder (TempoClock::advance_cursor's step).
inline void step(uint64_t& whole_hi, uint64_t& whole_lo, uint32_t& remainder, uint64_t ticks, uint32_t tempo, uint32_t ppqn)
{
    uint64_t hi, lo, quotient_hi, quotient_lo;
    multiply_add(ticks, tempo, remainder, hi, lo);
    remainder = divide_remainder(hi, lo, ppqn, quotient_hi, quotient_lo);
    const uint64_t before = whole_lo;
    whole_lo += quotient_lo;
    whole_hi += quotient_hi + (whole_lo < before ? 1 : 0);
}

// The rounded time (TempoClock::compute's last step): half a microsecond or more rounds up.
inline bool rounded(uint64_t whole_hi, uint64_t whole_lo, uint32_t remainder, uint32_t ppqn, int64_t& micros)
{
    uint64_t total_hi = whole_hi;
    uint64_t total_lo = whole_lo;
    if (static_cast<uint64_t>(remainder) * 2 >= ppqn) {
        if (++total_lo == 0) ++total_hi;
    }
    const bool ok = total_hi == 0 && total_lo <= static_cast<uint64_t>(INT64_MAX);
    micros = ok ? static_cast<int64_t>(total_lo) : 0;
    return ok;
}

} // namespace

namespace {
std::atomic<uint64_t> g_next_tempo_times_id{ 1 };
}
#if MIDIBN_TEMPO_MEMO
thread_local TempoMemo t_tempo_memo;
#endif

TempoTimes::TempoTimes() : ppqn_(1), id_(g_next_tempo_times_id.fetch_add(1))
{
    segments_.push_back(Segment{ 0, 0, 0, 0, 0, 0 });   // tempo 0: every tick at time 0
    set_spans();
}

TempoTimes::TempoTimes(const std::vector<TempoRecord>& changes, int ppqn)
    : ppqn_(static_cast<uint32_t>(ppqn)), id_(g_next_tempo_times_id.fetch_add(1))
{
    // The exact time at the last segment's start, unsigned 128-bit (ticks < 2^63 and tempos < 2^32 keep any sum
    // under 2^95, so it never wraps).
    uint64_t whole_hi = 0, whole_lo = 0;
    uint32_t remainder = 0;
    segments_.push_back(Segment{ 0, 0, 0, 500000, 0, 0 });
    for (const TempoRecord& change : changes) {
        Segment& last = segments_.back();
        if (change.tick == last.tick) {   // a later change on the same tick wins (TempoClock folds an empty segment)
            last.tempo = static_cast<uint32_t>(change.tempo);
            continue;
        }
        step(whole_hi, whole_lo, remainder, static_cast<uint64_t>(change.tick - last.tick), last.tempo, ppqn_);
        Segment next{ change.tick, whole_lo, remainder, static_cast<uint32_t>(change.tempo), 0, 0 };
        // Not representable: so is every later time (times never decrease and rounding half up keeps that order).
        if (!rounded(whole_hi, whole_lo, remainder, ppqn_, next.micros)) {
            next.micros = INT64_MAX;
            next.whole = kTooLarge;
        }
        segments_.push_back(next);
    }
    set_spans();
}

void TempoTimes::set_spans()
{
    const uint64_t divisor = 2ull * ppqn_;                   // 2 .. 2^32
    magic_ = ~0ull / divisor + 1;                            // ceil(2^64 / divisor), below 2^64
    int l = 1;
    while ((1ull << l) < divisor) ++l;                       // 2^l >= divisor, l <= 32
    const uint64_t exact = ~0ull >> l;                       // n up to 2^(64 - l) - 1: multiply_high is exact
    hint_.store(segments_.data(), std::memory_order_relaxed);
    for (size_t i = 0; i < segments_.size(); ++i) {
        Segment& s = segments_[i];
        s.span = 0;
        if (s.whole == kTooLarge) continue;
        const uint64_t end = i + 1 < segments_.size() ? static_cast<uint64_t>(segments_[i + 1].tick)
                                                      : static_cast<uint64_t>(INT64_MAX);
        // the largest n whose quotient q keeps whole + q <= INT64_MAX: q <= room <=> n <= room x divisor + divisor - 1
        const uint64_t room = static_cast<uint64_t>(INT64_MAX) - s.whole;
        const uint64_t limit = room >= exact / divisor ? exact : room * divisor + divisor - 1;
        // n = 2 (d x tempo + remainder) + ppqn <= limit  <=>  d x tempo + remainder <= (limit - ppqn) / 2
        if (limit < ppqn_) continue;
        const uint64_t most = (limit - ppqn_) / 2;
        if (most < s.remainder) continue;
        const uint64_t ticks = s.tempo == 0 ? ~0ull : (most - s.remainder) / s.tempo;   // the largest d
        const uint64_t inside = end - static_cast<uint64_t>(s.tick);
        s.span = ticks < inside ? ticks + 1 : inside;
        if (s.span > (1ull << 32)) s.span = 1ull << 32;   // d fits 32 bits: one 32 x 32 multiply
    }
}

bool TempoTimes::evaluate(const Segment& segment, int64_t tick, int64_t& micros) const
{
    if (segment.whole == kTooLarge) {
        micros = 0;
        return false;
    }
    uint64_t whole_hi = 0, whole_lo = segment.whole;
    uint32_t remainder = segment.remainder;
    step(whole_hi, whole_lo, remainder, static_cast<uint64_t>(tick - segment.tick), segment.tempo, ppqn_);
    return rounded(whole_hi, whole_lo, remainder, ppqn_, micros);
}

size_t TempoTimes::find(int64_t tick) const
{
    const size_t count = segments_.size();
    const size_t hint = static_cast<size_t>(hint_.load(std::memory_order_relaxed) - segments_.data());
    if (segments_[hint].tick <= tick) {   // in order: the hint's segment or the next one
        if (hint + 1 == count || tick < segments_[hint + 1].tick) return hint;
        if (hint + 2 == count || tick < segments_[hint + 2].tick) return hint + 1;
    }
    size_t low = 1, high = count;   // the first segment whose start is after `tick`
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (segments_[middle].tick <= tick) low = middle + 1;
        else high = middle;
    }
    return low - 1;
}

bool TempoTimes::time_at(int64_t tick, int64_t& micros) const
{
    const size_t i = find(tick);
    if (hint_.load(std::memory_order_relaxed) != &segments_[i]) hint_.store(&segments_[i], std::memory_order_relaxed);
    const Segment& s = segments_[i];
    const uint64_t d = static_cast<uint64_t>(tick) - static_cast<uint64_t>(s.tick);
    if (d < s.span) {
        micros = fast(s, d);
        return true;
    }
    return evaluate(s, tick, micros);
}

int64_t TempoTimes::micros_elsewhere(int64_t tick) const
{
    int64_t micros;
    // Not representable: INT64_MAX sorts after every time (as Segment::micros does), not a silent 0.
    if (!time_at(tick, micros)) return INT64_MAX;
    return micros;
}

bool TempoTimes::first_tick_at_or_after(int64_t micros, int64_t& tick) const
{
    tick = 0;
    if (micros <= 0) return true;   // tick 0 is at time 0
    // The last segment that starts before `micros` (the first one starts at 0); the answer is after its start and at
    // or before the next one's.
    size_t low = 1, high = segments_.size();
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (segments_[middle].micros < micros) low = middle + 1;
        else high = middle;
    }
    const Segment& s = segments_[low - 1];
    const bool bounded = low < segments_.size();
    int64_t first = s.tick + 1, last = bounded ? segments_[low].tick : INT64_MAX;   // the answer is in [first, last]
    if (!bounded) {
        int64_t end;
        if (evaluate(s, last, end) && end < micros) return false;
    }
    while (first < last) {
        const int64_t middle = first + (last - first) / 2;
        int64_t value;
        if (evaluate(s, middle, value) && value < micros) first = middle + 1;
        else last = middle;
    }
    tick = first;
    return true;
}

} // namespace midibn
