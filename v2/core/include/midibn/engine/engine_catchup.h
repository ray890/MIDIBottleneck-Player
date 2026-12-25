// TEST-ONLY, off by default. The playback engine's "evenly later" catch-up for Wait mode, the
// engine-level counterpart of the built-in synths' SmoothLag (midibn/overload_smooth.h), so it applies to every output,
// MIDI Out included.
//
// Without it, when the sender falls behind (a stall: a window paint, a slow driver call), every message that became due
// meanwhile is sent in one burst, back to back, and the song then jumps back to time. With it, the first message found
// late by more than `kSlackUs` sets a lag; the engine then sends each message at its written place plus that lag, so the
// messages after the stall keep their written spacing, and the lag shrinks by `pct` % of the elapsed playing time (the song
// plays pct % faster than written until it is back on time). The lag never exceeds max; beyond it the old behaviour (a
// burst) applies. Nothing is dropped or reordered by it. Used only by Wait mode (run_queue_mode) when no simulated service
// time is set; the Drop modes are unchanged.
//
// All times are in the engine's transport ticks (the clock's frequency per second).
#pragma once
#include <cstdint>

namespace midibn {
namespace engine {

struct EngineCatchup {
    static constexpr int64_t kSlackUs = 2000;   // lateness under this is normal wake-up jitter, not a stall (own judgement)
    int pct = 0;              // 0 = off; 1..100 = catch-up speed (% of the elapsed playing time)
    int64_t max_ticks = 0;    // the largest lag
    int64_t slack_ticks = 0;  // see kSlackUs
    int64_t lag_ticks = 0;    // the current lag, 0 when on time
    int64_t last_now = 0;     // the transport time of the previous update
    bool started = false;
    uint64_t raised = 0;      // times a late message raised the lag
    int64_t lag_peak_ticks = 0;

    bool on() const { return pct > 0 && max_ticks > 0; }
    void configure(int percent, int max_ms, int64_t frequency)
    {
        pct = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        const int64_t ms = max_ms <= 0 ? 0 : (max_ms > 5000 ? 5000 : max_ms);
        max_ticks = ms * frequency / 1000;
        slack_ticks = kSlackUs * frequency / 1000000;
        lag_ticks = 0;
        started = false;
    }
    // Once per pass of the sender: the lag shrinks by pct % of the transport time since the last pass. A transport that
    // went backwards (a restart or seek in the same worker) ends the lag.
    void update(int64_t now)
    {
        if (!on()) { lag_ticks = 0; return; }
        if (!started || now < last_now) { started = true; last_now = now; lag_ticks = 0; return; }
        if (lag_ticks > 0) {
            lag_ticks -= (now - last_now) * pct / 100;
            if (lag_ticks < 0) lag_ticks = 0;
        }
        last_now = now;
    }
    // The transport time messages are compared with: now minus the lag.
    int64_t admit_time(int64_t now) const { return now - lag_ticks; }
    // The first message not yet admitted is at `place`. When it is late by more than the slack against the current lag,
    // the lag is raised to its whole lateness (at most max), so it is admitted alone and the ones after it keep their
    // spacing. Returns true when the lag was raised.
    bool note_first_due(int64_t place, int64_t now)
    {
        if (!on() || place >= admit_time(now) - slack_ticks) return false;
        int64_t want = now - place;
        if (want > max_ticks) want = max_ticks;
        if (want <= lag_ticks) return false;
        lag_ticks = want;
        ++raised;
        if (lag_ticks > lag_peak_ticks) lag_peak_ticks = lag_ticks;
        return true;
    }
    // The transport time at which a message written at `place` becomes due, taking the shrinking lag into account (the
    // sender's wait target). With lag L at now, admit(x) = x - max(0, L - (x - now) * pct / 100).
    int64_t due_time(int64_t place, int64_t now) const
    {
        if (!on() || lag_ticks <= 0) return place;
        const int64_t frozen = place + lag_ticks - now;          // ticks until due if the lag stayed as it is
        if (frozen <= 0) return now;
        const int64_t x = (frozen * 100 + (100 + pct) - 1) / (100 + pct);   // rounded up: never early
        const int64_t zero = (lag_ticks * 100 + pct - 1) / pct;               // ticks until the lag reaches 0
        return x <= zero ? now + x : place;
    }
};

// The process-wide test setting (command-line switch --engine-catchup PCT[,MAX_MS]; default off). Read by each new Wait-mode
// worker when it starts. Defined in engine_worker.cpp.
void set_test_engine_catchup(int percent, int max_ms);
// (command-line switch --one-clock-read; default off): EngineCore::set_test_one_clock_read. Defined in
// engine_worker.cpp.
void set_test_one_clock_read(bool on);
int test_engine_catchup_percent();
int test_engine_catchup_max_ms();

} // namespace engine
} // namespace midibn
