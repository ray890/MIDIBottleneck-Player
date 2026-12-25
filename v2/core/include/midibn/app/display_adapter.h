// Adaptive display rate: the shared feeder (no windows, no clock of its own, no threads), so it can be unit-tested.
//
// Source: project decision of 12-07 Design note: internal design notes
// ("Design": one rule, one set of numbers, one implementation; this header is its step 1; the Windows player uses it since step 2;
// the Linux player and its Synth and FM pages since step 3).
//
// display_tier.h is the decision rule. This header is everything around it that each frontend did by hand:
//   - the half-second measuring window with its three cost buckets (moving, statistics, fixed),
//   - the screen's rate and the rebuild of the ladder when it differs by more than 15 %,
//   - the rule's numbers for the PC's processor count (display_params_for_processors),
//   - "a new run of live updates starts at the top tier with 3 or more processors",
//   - the tier's rate as a cap on the frame rate, kept as an accumulating deadline,
//   - the text of the tier log line.
// It was written from the Windows player's code at an earlier commit (v2/frontends/win32/main_window.cpp: update_refresh_timer's
// new-run part, set_display_tier, adapt_display) and reproduces it step for step, in the clock's own ticks, so that Windows
// can switch to it with identical tier decisions (design note, order of work, step 2). Where the Linux player
// (v2/frontends/gtk/main_window.cpp on_tick, set_display_tier, adapt_display) or Android's Java copy (PlayerBridge.java
// RefreshPacing) differ today, a comment marked "Linux today" / "Android today" says how.
//
// Use, per live element set (one adapter per process is the design's aim):
//   DisplayAdapter a;  a.configure(options);          once
//   a.begin_run(now);                                 when live updates start (again)
//   per screen frame:  if (a.frame(now)) {            false = this frame is skipped by the tier's rate cap
//                          ... draw; a.add_cost(kind, ticks) for what was measured ...
//                          a.end_update(now, lagUs);  counts the update; closes the window when half a second has passed
//                      } else a.idle(now, lagUs);     (optional) lets a window close on a skipped frame too
//   a.tier(), a.half_statistics(), a.rate_hz(), a.rate_cap_hz() say what to draw and how often.
// A frontend whose frame source applies the cap itself (Windows' DisplayPacer::set_rate_limit) need not call frame().
// Nothing here needs more than Windows 98 SE / XP: plain integer and double arithmetic and snprintf.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>

#include "midibn/app/display_tier.h"

namespace midibn {
namespace app {

// What a measured time was spent on. All of them end in one of the rule's three buckets (DisplaySample).
enum class DisplayCost {
    Update,              // the whole live update, start to end (Windows: refresh_tick; includes StatisticsInUpdate)     -> moving
    StatisticsInUpdate,  // the part of Update spent setting the statistics block: moved from moving to statistics       -> statistics
    Moving,              // painting that follows the update rate, outside Update (Windows: timeline, companions)        -> moving
    Statistics,          // painting of the statistics block outside Update (Windows: paint_stats)                       -> statistics
    Fixed                // drawing that does not follow the update rate (Windows: paint_other; item B)    -> fixed
};

struct DisplayAdapterOptions {
    int64_t ticks_per_second = 1000000;  // unit of every `now` and cost given to the adapter (Windows: the QueryPerformanceCounter
                                         // frequency, so sums are converted to microseconds once per window, as Windows does)
    int processors = 0;                  // logical processors the player may use (0 = unknown: the tightest rule)
    int budget_permille = 0;             // test switch: > 0 replaces the budget (Windows --display-budget)
    int budget_scale_percent = 100;      // the platform's setting of the budget (display_budget_for_processors): 100 = the
                                         // interface thread alone (Windows, Linux); 200 = Android, which counts two threads
    int fixed_tier = -1;                 // test switch: >= 0 pins the tier (no adapting)
    bool adaptive = true;                // false: measure only, the tier never moves
    // test switch (off by default; Windows: environment variable MIDIBN_TEST_BEHIND_BACKOFF): drawing backs off for
    // playback behind whatever the processor count, as the 1-2 processor rule does (to measure that rule on a many-core PC).
    bool force_behind_backoff = false;
    // Where the screen's rate comes from. false (Windows): the frontend reports it with set_screen_rate (its pacer knows it), any
    // rate > 0 is believed. true (Linux today): the frames given to frame() are counted over each window; a count of 20 per
    // second or less is not believed (a window that was mostly idle).
    bool count_screen_rate = false;
    // Linux today: (Update - StatisticsInUpdate) is not let below 0 before the other moving cost is added. Windows does not clamp.
    bool clamp_update_cost = false;
    // Linux today (kept so that its switch to the adapter changes nothing): frame() skips a frame that comes sooner
    // than 85 % of the tier's period after the last update, instead of the accumulating deadline.
    bool cap_from_last_update = false;
    // Linux today: begin_run keeps the tier whatever the processor count (no "a new run starts at the top").
    bool keep_tier_on_new_run = false;
};

// One tier change, for the log (Windows --display-log / the Linux self-test print these).
struct DisplayTierChange {
    double seconds = 0.0;   // since the first run began
    int from = 0, to = 0;
    int rate = 0;           // updates per second of the new tier
    bool half_statistics = false;
    char why[96] = {};
};

// The tier log line both desktop players write. Windows today: with the time ("t=1.50s tier 0->1 rate=60 half_stats=1 (why)\n");
// Linux today: the same without the "t=...s " part (withTime = false).
inline int format_display_tier_line(char* out, size_t size, const DisplayTierChange& c, bool withTime = true)
{
    if (withTime)
        return std::snprintf(out, size, "t=%.2fs tier %d->%d rate=%d half_stats=%d (%s)\n", c.seconds, c.from, c.to, c.rate,
            c.half_statistics ? 1 : 0, c.why);
    return std::snprintf(out, size, "tier %d->%d rate=%d half_stats=%d (%s)\n", c.from, c.to, c.rate, c.half_statistics ? 1 : 0, c.why);
}

class DisplayAdapter {
public:
    void configure(const DisplayAdapterOptions& options)
    {
        options_ = options;
        if (options_.ticks_per_second <= 0) options_.ticks_per_second = 1000000;
    }

    // The screen's (or timer's) rate as the frontend knows it now; 0 = not known yet. Windows reads its pacer before every
    // end_update: the rate can only be read after a few frames (main_window.cpp adapt_display).
    void set_screen_rate(int hz) { reported_hz_ = hz; }

    // A new run of live updates: the measuring window starts afresh. With 1 or 2 processors the tier is kept (a PC that needed it
    // before will need it again; it steps back up by itself). With 3 or more a new run starts at the top tier (018
    // design item C; project decision: the adaptive refresh is for drawing so expensive it may affect MIDI, mostly on weak
    // single-core PCs). As on Windows the rule only applies once the ladder exists (after the first update).
    // Linux today: the window starts afresh too, but the tier is always kept (keep_tier_on_new_run). Android today keeps the tier.
    void begin_run(int64_t now)
    {
        if (first_run_ == 0) { first_run_ = now; tier_since_ = now; }
        window_start_ = now;
        window_ = Window();
        due_ = 0;
        last_frame_ = 0;
        last_update_ = 0;
        if (!options_.keep_tier_on_new_run && processors_ >= 3 && ladder_.count > 0 && state_.tier != 0 && options_.fixed_tier < 0 && options_.adaptive) {
            set_tier(0, now, "a new run of live updates starts at the top");
            state_ = DisplayTierState();
        }
    }

    // One screen frame at `now`. Returns whether a live update should be drawn on it. The tier's rate is a cap kept as an
    // accumulating deadline (design note: "the rate cap as an accumulating deadline (the Java onFrame logic,
    // PlayerBridge.java:274-283)"): each update moves the deadline on by one period of the cap, so a 90 Hz screen capped at 60
    // averages 60 updates per second (frames 1, 2, skip, 1, 2, skip ...), where a plain "not sooner than a period after the last
    // update" would give 45. A frame is taken when it comes no more than half a frame before the deadline; a deadline more than
    // one period in the past (a stall, a new run) starts again from this frame.
    // Linux today (cap_from_last_update): skips a frame that comes sooner than 85 % of the period after the last update (not
    // accumulating: 45 on a 90 Hz screen capped at 60). Windows today: the cap is applied by DisplayPacer
    // (set_rate_limit(rate_cap_hz())), not here.
    bool frame(int64_t now)
    {
        ensure_ladder(now);
        ++window_.frames;
        const int64_t second = options_.ticks_per_second;
        if (options_.cap_from_last_update) {
            const int rate = display_tier_rate(ladder_, state_.tier, native_hz_);
            const int64_t interval = second / (rate > 1 ? rate : 1);
            if (last_update_ != 0 && now - last_update_ < interval * 85 / 100) { ++cap_skipped_; return false; }
            last_update_ = now;
            return true;
        }
        if (frame_ticks_ <= 0) frame_ticks_ = second / (native_hz_ > 0 ? native_hz_ : 60);
        if (last_frame_ != 0) {   // the frame period, smoothed; a late or doubled frame does not move it (Android today, the same)
            const int64_t interval = now - last_frame_;
            if (interval * 2 > frame_ticks_ && interval * 2 < frame_ticks_ * 3) frame_ticks_ = (frame_ticks_ * 7 + interval) / 8;
        }
        last_frame_ = now;
        bool run = true;
        const int cap = ladder_.rate_hz[state_.tier];
        if (cap > 0 && frame_ticks_ * cap < second) {
            const int64_t period = second / cap;
            if (due_ == 0 || now - due_ > period) due_ = now;
            if (now < due_ - frame_ticks_ / 2) run = false;
            else due_ += period;
        }
        else due_ = 0;
        if (!run) ++cap_skipped_;
        return run;
    }

    // Time measured for the update in progress or for painting since the last one, in the clock's ticks.
    void add_cost(DisplayCost kind, int64_t ticks)
    {
        switch (kind) {
        case DisplayCost::Update: window_.update += ticks; break;
        case DisplayCost::StatisticsInUpdate: window_.statistics_in_update += ticks; break;
        case DisplayCost::Moving: window_.moving += ticks; break;
        case DisplayCost::Statistics: window_.statistics += ticks; break;
        case DisplayCost::Fixed: window_.fixed += ticks; break;
        }
    }

    // The end of one live update. `lagUs` is the engine's current lag (how late the last event went out), read by the rule only
    // when a window closes and only with 1 or 2 processors; `forceBehind` is the Windows test switch that pretends playback is
    // behind. Returns true when the tier changed (then last_change() and rate_cap_hz() are new; Windows passes the cap to its
    // pacer only then, also not after a ladder rebuild that lowered the tier's number).
    bool end_update(int64_t now, int64_t lagUs, bool forceBehind = false)
    {
        ++window_.updates;
        return close_window(now, lagUs, forceBehind);
    }

    // A frame on which no update was drawn: lets a window close without counting an update (Linux today calls adapt_display on
    // the frames its cap skips; Windows has no such call).
    bool idle(int64_t now, int64_t lagUs, bool forceBehind = false) { return close_window(now, lagUs, forceBehind); }

    // Whether an end_update (or idle) at `now` would read `lagUs`: a window closes on it and the rule backs off for playback
    // behind (1 or 2 processors; before the first update the rule is not chosen yet, so yes). Windows asks this so that it reads
    // the engine's state once per window as before, not on every update; a frontend may also pass the lag every time.
    bool lag_wanted(int64_t now) const
    {
        if (options_.fixed_tier >= 0 || !options_.adaptive) return false;
        if (now - window_start_ < options_.ticks_per_second / 2) return false;
        return ladder_.count == 0 || params_.behind_backoff;
    }

    // Whether an end_update (or idle) at `now` closes the half-second measuring window (Android reads its drawing
    // thread's processor time once per window, at the update that closes it, so every window holds exactly its own share).
    bool window_due(int64_t now) const { return now - window_start_ >= options_.ticks_per_second / 2; }

    int tier() const { return state_.tier; }
    // Draw half of the statistics block on this update, the other half on the next (which half is the frontend's own counter).
    bool half_statistics() const { return ladder_.count > 0 && ladder_.half_statistics[state_.tier]; }
    // Updates per second now (before the first update: the reported screen's rate, or 60).
    int rate_hz() const
    {
        if (ladder_.count > 0) return display_tier_rate(ladder_, state_.tier, native_hz_);
        return !options_.count_screen_rate && reported_hz_ > 0 ? reported_hz_ : 60;
    }
    int rate_cap_hz() const { return ladder_.count > 0 ? ladder_.rate_hz[state_.tier] : 0; }                              // 0 = the screen's own rate
    int native_hz() const { return native_hz_; }
    int processors() const { return processors_; }
    const DisplayLadder& ladder() const { return ladder_; }
    const DisplayTierParams& params() const { return params_; }
    const DisplayTierState& state() const { return state_; }
    int tier_changes() const { return changes_; }
    const DisplayTierChange& last_change() const { return last_change_; }
    int windows() const { return windows_; }                         // windows closed so far
    const DisplaySample& last_sample() const { return last_sample_; }  // what the last closed window measured (as given to the rule)
    int64_t cap_skipped() const { return cap_skipped_; }
    // Ticks spent in a tier so far (for the end-of-run report; Windows' display_tier_ms).
    int64_t tier_ticks(int tier, int64_t now) const
    {
        if (tier < 0 || tier >= DisplayLadder::MaxTiers) return 0;
        return tier_time_[tier] + (tier == state_.tier && tier_since_ != 0 ? now - tier_since_ : 0);
    }

private:
    struct Window {
        int64_t updates = 0, frames = 0;
        int64_t update = 0, statistics_in_update = 0, moving = 0, statistics = 0, fixed = 0;   // ticks
    };

    // First update: the ladder for the screen's rate and the rule for the PC's processors (Windows: adapt_display's first part).
    // Linux today: always starts from 60 (its rate is counted) and logs the fixed tier even when it is tier 0.
    void ensure_ladder(int64_t now)
    {
        if (ladder_.count != 0) return;
        native_hz_ = !options_.count_screen_rate && reported_hz_ > 0 ? reported_hz_ : 60;
        ladder_ = make_display_ladder(native_hz_);
        params_ = display_params_for_processors(options_.processors, options_.budget_scale_percent);   // the 018 design's rule (items A and C)
        processors_ = options_.processors;
        if (options_.budget_permille > 0) params_.budget = options_.budget_permille / 1000.0;
        if (options_.force_behind_backoff) params_.behind_backoff = true;   // test switch
        if (first_run_ == 0) first_run_ = now;
        if (tier_since_ == 0) tier_since_ = now;
        if (options_.fixed_tier >= 0)
            set_tier(options_.fixed_tier < ladder_.count - 1 ? options_.fixed_tier : ladder_.count - 1, now, "fixed by test switch");
    }

    bool set_tier(int tier, int64_t now, const char* why)
    {
        if (tier == state_.tier && tier_since_ != 0 && ladder_.count > 0) return false;
        if (tier_since_ != 0) tier_time_[state_.tier] += now - tier_since_;
        last_change_ = DisplayTierChange();
        last_change_.seconds = first_run_ ? static_cast<double>(now - first_run_) / static_cast<double>(options_.ticks_per_second) : 0.0;
        last_change_.from = state_.tier;
        last_change_.to = tier;
        last_change_.rate = display_tier_rate(ladder_, tier, native_hz_);
        last_change_.half_statistics = ladder_.half_statistics[tier];
        std::snprintf(last_change_.why, sizeof(last_change_.why), "%s", why);
        ++changes_;
        state_.tier = tier;
        tier_since_ = now;
        return true;
    }

    // Once per half second of live updates: turn what the interface thread spent drawing into a tier (display_tier.h).
    bool close_window(int64_t now, int64_t lagUs, bool forceBehind)
    {
        const int changesBefore = changes_;
        ensure_ladder(now);
        const int64_t second = options_.ticks_per_second;
        if (now - window_start_ < second / 2) return changes_ != changesBefore;
        const Window w = window_;
        window_ = Window();
        const int64_t windowTicks = now - window_start_;
        window_start_ = now;
        if (options_.fixed_tier >= 0 || !options_.adaptive) return changes_ != changesBefore;
        // The screen's rate: rebuild the ladder when it differs by more than 15 % (both desktop players; Android today smooths
        // its frame period instead and never rebuilds).
        const int native = options_.count_screen_rate
            ? static_cast<int>(std::lround(w.frames * 1000000.0 / static_cast<double>(windowTicks * 1000000 / second > 1 ? windowTicks * 1000000 / second : 1)))
            : reported_hz_;
        if (native > (options_.count_screen_rate ? 20 : 0) && (native * 100 > native_hz_ * 115 || native * 115 < native_hz_ * 100)) {
            native_hz_ = native;
            ladder_ = make_display_ladder(native);
            frame_ticks_ = 0;   // frame() starts again from the new rate (its smoothing never follows a jump to another one)
            if (state_.tier >= ladder_.count) state_.tier = ladder_.count - 1;
        }
        DisplaySample sample;
        sample.window_us = windowTicks * 1000000 / second;
        sample.updates = static_cast<int>(w.updates);
        sample.statistics_us = (w.statistics_in_update + w.statistics) * 1000000 / second;
        // (018 design, item B): what follows the update rate (the update, the timeline, the companions it refreshes) is
        // scaled when a rung is predicted; what repaints only when it changes is kept as it is (fixed).
        int64_t updateOnly = w.update - w.statistics_in_update;
        if (options_.clamp_update_cost && updateOnly < 0) updateOnly = 0;
        sample.moving_us = (updateOnly + w.moving) * 1000000 / second;
        sample.fixed_us = w.fixed * 1000000 / second;
        // Playback behind: read once per window; only counts where the rule backs off for it (1 or 2 processors).
        const bool behind = (params_.behind_backoff && lagUs >= params_.behind_lag_us) || forceBehind;
        sample.behind = behind;
        last_sample_ = sample;
        ++windows_;
        DisplayTierState next = next_display_tier(ladder_, native_hz_, state_, sample, params_);
        if (next.tier != state_.tier) {
            char why[96];
            std::snprintf(why, sizeof(why), behind ? "playback behind, drawing %.1f%%" : "drawing %.1f%% of the interface thread",
                100.0 * display_busy_share(sample));
            const int tier = next.tier;
            next.tier = state_.tier;
            state_ = next;
            set_tier(tier, now, why);
            state_.tier = tier;
        }
        else state_ = next;
        return changes_ != changesBefore;
    }

    DisplayAdapterOptions options_;
    DisplayLadder ladder_;
    DisplayTierParams params_;
    DisplayTierState state_;
    Window window_;
    DisplaySample last_sample_;
    DisplayTierChange last_change_;
    int native_hz_ = 60;
    int reported_hz_ = 0;
    int processors_ = 0;
    int changes_ = 0;
    int windows_ = 0;
    int64_t first_run_ = 0;      // when the first run began (0 = not yet), for the log line's time
    int64_t tier_since_ = 0;
    int64_t tier_time_[DisplayLadder::MaxTiers] = {};
    int64_t window_start_ = 0;
    int64_t frame_ticks_ = 0;    // smoothed frame period (rate cap)
    int64_t last_frame_ = 0;
    int64_t last_update_ = 0;    // cap_from_last_update: the frame of the last update (0 = none in this run)
    int64_t due_ = 0;            // the rate cap's deadline (0 = none)
    int64_t cap_skipped_ = 0;
};

} // namespace app
} // namespace midibn
