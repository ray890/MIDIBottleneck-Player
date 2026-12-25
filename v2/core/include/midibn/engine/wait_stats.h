// (test only): the engine's wait path measured, for the Windows 98 "two processor-use levels" check (optim/PENT2LVL.md).
// Off by default: only the player's --spare-count switch turns it on. Off, the engine's waits do one relaxed atomic load and nothing else.
// On, each wait of EngineCore::wait_until / wait_until_stopwatch is timed with the engine clock (ticks of QueryPerformanceCounter on Windows):
//   waits           waits made (every call of the timed wait);
//   timer_waits     waits that ran to their end (the timer fired) and so went on to the last-moment loop;
//   wake_err        sum over those of (time the wait really took - time asked for), signed ticks: negative = the timer woke early;
//   early_max       most the timer woke before the time asked for (ticks, 0 or more); late_max the most it woke after;
//   spins / spin_total / spin_max   last-moment loops entered, their total and longest time (ticks).
// Counters are only added to by the engine's playback thread(s) and read once at exit by the report.
#pragma once
#include <atomic>
#include <cstdint>

namespace midibn { namespace engine {

struct WaitStats {
    std::atomic<bool> on{false};
    std::atomic<int64_t> waits{0}, timer_waits{0}, wake_err{0}, early_max{0}, late_max{0}, spins{0}, spin_total{0}, spin_max{0};
};
inline WaitStats g_wait_stats;

inline void wait_stats_add(std::atomic<int64_t>& a, int64_t v) { a.fetch_add(v, std::memory_order_relaxed); }
inline void wait_stats_max(std::atomic<int64_t>& a, int64_t v)
{
    int64_t cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

}} // namespace midibn::engine
