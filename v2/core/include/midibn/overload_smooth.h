// overload that sounds like smooth backpressure, not batched): header-only, no platform code.
//
// 1. SmoothLag: the TEST-ONLY "evenly later" catch-up for the built-in synths' message scheduling (off by default; the user decides
//    after Trial 20). Without it, messages that reach the sound thread after their place are all handed over in the next block, so
//    notes meant to be apart sound together ("stacked") and the song then jumps back to time. With it, the first late message sets a
//    lag; the messages after it keep their written spacing on the timeline shifted by that lag, and the lag shrinks by `pct` % of the
//    sound made (the song plays pct % faster than written until it is back on time). Never more than max_us; beyond that the old
//    behaviour (late, stacked) applies. Nothing is dropped or reordered by it.
// 2. GapModel: dropouts ("sound gaps") estimated from the render callbacks alone: each callback's sound is queued after the sound
//    already queued; a callback that ends after that queued sound ran out is a gap of that length.
// 3. batch_stats: how note-ons group into sound blocks (from the timing log's note records).
#pragma once
#include <cstdint>

namespace midibn { namespace smooth {

struct SmoothLag {
    int pct = 0;             // 0 = off; 1..100 = catch-up speed (% of the sound made)
    int64_t max_us = 0;      // the largest lag (microseconds)
    int64_t lag_us = 0;      // the current lag (microseconds), 0 when on time
    uint64_t raised = 0;     // times a late message raised the lag (for the log)
    int64_t lag_peak_us = 0; // the largest lag reached
    int64_t step_us = 0;     // how much the lag shrank at the start of this block
    bool on() const { return pct > 0 && max_us > 0; }
    void configure(int percent, int max_ms)
    {
        pct = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        max_us = max_ms <= 0 ? 0 : static_cast<int64_t>(max_ms > 5000 ? 5000 : max_ms) * 1000;
        if (!on()) lag_us = 0;
    }
    // Once per block of sound, before its messages: the lag shrinks by pct % of the block.
    void block(int64_t block_us)
    {
        step_us = 0;
        if (!on()) { lag_us = 0; return; }
        if (lag_us > 0) { const int64_t before = lag_us; lag_us -= block_us * pct / 100; if (lag_us < 0) lag_us = 0; step_us = before - lag_us; }
    }
    // A due message: place = where it should sound (no lag), now = the start of the block it would go into, slack = how late a
    // message may be before it counts as late (half a block). Returns the place to use (place + lag, with the lag raised when the
    // message would otherwise be late).
    int64_t shifted(int64_t place, int64_t now, int64_t slack)
    {
        if (!on()) return place;
        // a message the shrink itself moved into the past (by at most this block's step) is the catch-up working, not
        // a new delay: it goes now. Before, it raised the lag again at every block, so with messages closer together than a block
        // the song played at about half speed while "catching up" and the lag grew to max_us instead of shrinking.
        if (place + lag_us < now - slack - step_us) {
            int64_t want = now - place;
            if (want > max_us) want = max_us;
            if (want > lag_us) { lag_us = want; ++raised; if (lag_us > lag_peak_us) lag_peak_us = lag_us; }
        }
        return place + lag_us;
    }
};

struct GapModel {
    int64_t end_us = -1;     // when the sound queued so far runs out (-1 = nothing queued yet)
    uint64_t gaps = 0;       // callbacks that ended after the queued sound ran out
    int64_t gap_us = 0;      // their total length
    int64_t gap_max_us = 0;
    // One render callback: it ended at done_us and made sound_us of sound. tolerance_us: shorter gaps are not counted (clock steps).
    void callback(int64_t done_us, int64_t sound_us, int64_t tolerance_us)
    {
        if (end_us < 0 || done_us <= end_us) { end_us = (end_us < 0 ? done_us : end_us) + sound_us; return; }
        const int64_t g = done_us - end_us;
        if (g > tolerance_us) { ++gaps; gap_us += g; if (g > gap_max_us) gap_max_us = g; }
        end_us = done_us + sound_us;   // the device starts again with this callback's sound
    }
    // The device reported it had run dry although the model saw no gap (its clock runs slower than ours): start again from now.
    void resync(int64_t now_us, int64_t queued_us) { end_us = now_us + queued_us; }
};

struct BatchStats {
    uint32_t blocks = 0;        // sound blocks with at least one note-on
    uint32_t max_notes = 0;     // the most note-ons in one block
    uint32_t mixed_blocks = 0;  // blocks whose note-ons were meant to be more than one block apart
    uint32_t mixed_notes = 0;   // note-ons in such blocks that were meant for a later block than the block's first note
    int64_t widest_us = 0;      // the widest written spread of note-ons that sounded in one block
};
// sounded[i] = the start of the block note i sounded in, place[i] = where it should have sounded, in order of sounding; block_us =
// one sound block. Notes with the same sounded time are one block.
inline BatchStats batch_stats(const int64_t* sounded, const int64_t* place, uint32_t n, int64_t block_us)
{
    BatchStats b;
    uint32_t i = 0;
    while (i < n) {
        uint32_t j = i;
        int64_t lo = place[i], hi = place[i];
        while (j < n && sounded[j] == sounded[i]) { if (place[j] < lo) lo = place[j]; if (place[j] > hi) hi = place[j]; ++j; }
        const uint32_t k = j - i;
        ++b.blocks;
        if (k > b.max_notes) b.max_notes = k;
        if (hi - lo > b.widest_us) b.widest_us = hi - lo;
        if (hi - lo > block_us) {
            ++b.mixed_blocks;
            for (uint32_t m = i; m < j; ++m) if (place[m] - lo > block_us) ++b.mixed_notes;
        }
        i = j;
    }
    return b;
}

}} // namespace midibn::smooth
