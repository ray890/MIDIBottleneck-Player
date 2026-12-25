// sound gaps for an output whose system gives no count of its own (OpenSL ES; AAudio has getXRunCount).
//
// Why not the buffer queue: Android's OpenSL ES calls the player's "buffer done" callback on the same thread that then takes sound
// from the queue, before it takes it, and the player refills the queue inside that callback. So the queue the player owns never
// runs empty: when the player is too slow, Android's own track buffer behind it runs dry instead, and the mixer plays silence for a
// step of its cycle (20 ms on the G6). OpenSL ES tells nothing about that, but the play position it reports (frames the mixer has
// taken, in milliseconds) stops moving while it happens.
//
// So this counter looks at the position against the clock. "Lag" = clock time minus position: steady while the sound flows (it
// wobbles by up to one mixer step because the position moves in steps), and it grows by the length of every gap. The looks are
// grouped into windows of kWindowUs; the lowest lag of a window, taken only from looks where the position had just moved, is the
// window's floor. A gap is counted when the lower of the last two floors is higher than the floor before them by more than the
// rise limit (two floors, so that one floor that is high by chance, its looks all late in the mixer's step, is not a gap). The
// rise limit is kRiseUs, or three fifths of the mixer step where that is longer (the step: the smallest move of the position seen
// in this window and the one before), so the wobble is not a gap and a gap of one whole step mostly is. After a count, that window's
// floor is the level the next windows are compared with (the next one alone), so one rise is counted once even when the gap fell
// inside a window and raised its floor only partly, while sound that keeps stuttering still counts once per window. A slow drift between the
// two clocks never adds up, because each window is compared with the ones just before. A position that stands still for kStillUs
// counts as a gap at once; the floors then start afresh, so its rise when the sound comes back is not counted again. Before the
// position first moves, and for kSettleUs after, nothing is counted (the output starting is not a gap). A position that goes back
// starts afresh.
//
// Simulated (tests/synth_tests.cpp and the draft): no gap in hours of steady sound with looks every 25 ms or at
// random, mixer steps of 10 to 40 ms up to 3 ms late, clocks 300 ppm apart; about 9 of 10 single one-step gaps of a 20 or 40 ms
// mixer found. Limits (said in the help text): at most one gap per window is counted, so a burst of short gaps counts lower than
// AAudio would, a single short gap can be missed (on a 10 ms mixer, one missed step mostly is), and a gap is seen up to three
// windows late. Pure and single-threaded (the caller serialises the looks).
#pragma once

#include <cstdint>

namespace midibn {
namespace android {

class PlayheadGapCounter {
public:
    static const int64_t kWindowUs = 200000;   // looks grouped into windows of 0.2 s
    static const int64_t kRiseUs = 13000;      // the smallest rise limit: a floor 13 ms above the last one is a gap
    static const int64_t kStillUs = 150000;    // the position standing still for 0.15 s is a gap while it lasts
    static const int64_t kSettleUs = 500000;   // after the position first moves, 0.5 s only sets the floor

    void reset() { *this = PlayheadGapCounter(); }

    // One look at the output: now_us = a steady clock in microseconds, position_ms = what the system says it has played so far.
    // Returns true when a new gap was recognised by this look.
    bool observe(int64_t now_us, int64_t position_ms)
    {
        if (position_ms <= 0 || (have_last_ && position_ms < last_pos_)) {   // not started yet, or started again from 0
            const long long kept = gaps_;
            reset();
            gaps_ = kept;
            if (position_ms > 0) start(now_us, position_ms);
            return false;
        }
        if (!have_last_) { start(now_us, position_ms); return false; }
        bool counted = false;
        const bool settled = now_us - first_move_us_ >= kSettleUs;
        if (position_ms != last_pos_) {
            const int64_t lag = now_us - position_ms * 1000;
            if (!have_window_min_ || lag < window_min_) { window_min_ = lag; have_window_min_ = true; }
            const int64_t step_us = (position_ms - last_pos_) * 1000;
            if (step_now_us_ == 0 || step_us < step_now_us_) step_now_us_ = step_us;
            last_move_us_ = now_us;
            still_counted_ = false;   // a stand-still is over when the position moves again
        } else if (!still_counted_ && settled && now_us - last_move_us_ >= kStillUs) {
            // counted now; the floor starts afresh after it, so the rise this stand-still leaves is not counted a second time
            ++gaps_; still_counted_ = true; counted = true;
            floors_ = 0; have_window_min_ = false; just_counted_ = false;
        }
        if (now_us - window_start_us_ >= kWindowUs) {
            if (have_window_min_ && settled) {   // (windows while the output starts set no floor)
                // the lower of this floor and the one before, against the floor before those: a floor that is only high by chance
                // (its looks all came late in the mixer's step) is not a gap unless the next one is too
                bool rose = false;
                if (floors_ >= 2) {
                    // right after a count, the floor before is the new level itself (see below), so this floor alone is compared
                    const int64_t now_floor = (just_counted_ || window_min_ < floor_1_) ? window_min_ : floor_1_;
                    if (now_floor - floor_2_ > rise_limit_us()) { ++gaps_; counted = true; rose = true; }
                }
                if (rose) {
                    // one rise is counted once: this window's floor (after the gap) becomes the level the next window is compared
                    // with, so a gap that only partly raised the floor of the window it fell in is not counted again a window later
                    floor_2_ = floor_1_ = window_min_;
                } else {
                    floor_2_ = floor_1_; floor_1_ = window_min_;
                }
                just_counted_ = rose;
                if (floors_ < 2) ++floors_;
            }
            step_before_us_ = step_now_us_;
            step_now_us_ = 0;
            window_start_us_ = now_us;
            have_window_min_ = false;
        }
        last_pos_ = position_ms;
        return counted;
    }

    long long gaps() const { return gaps_; }

    // The rise of the floor that counts as a gap now (tests and the measurement log).
    int64_t rise_limit_us() const
    {
        int64_t step = step_now_us_;
        if (step == 0 || (step_before_us_ != 0 && step_before_us_ < step)) step = step_before_us_;
        const int64_t part = step * 3 / 5;
        return part > kRiseUs ? part : kRiseUs;
    }

private:
    void start(int64_t now_us, int64_t position_ms)
    {
        have_last_ = true;
        last_pos_ = position_ms;
        first_move_us_ = last_move_us_ = window_start_us_ = now_us;
    }

    long long gaps_ = 0;
    bool have_last_ = false;
    int64_t last_pos_ = 0;
    int64_t first_move_us_ = 0, last_move_us_ = 0;
    int64_t window_start_us_ = 0;
    int64_t window_min_ = 0;
    bool have_window_min_ = false;
    int64_t floor_1_ = 0, floor_2_ = 0;   // the floors of the last two windows that had one
    int floors_ = 0;                      // how many of those are set (0 to 2)
    bool just_counted_ = false;           // the last window's floor rise was counted (both floors are then that window's)
    bool still_counted_ = false;
    int64_t step_now_us_ = 0, step_before_us_ = 0;   // the smallest move of the position in this window and the one before (0 = none)
};

} // namespace android
} // namespace midibn
