// The "hold sending" gate of the Android player.
//
// The BASSMIDI Synth companion reports BUSY in its status message. The Java side decides (BusyHold.java: the rule is written
// there) and tells this gate "hold sending for at most N ms from now" or "release". The engine's output thread calls wait()
// before each burst of sends (RoutedOutput::begin_send_batch); while a hold is on it sleeps in slices of 2 ms, so the events
// that are not sent stay in the player's own queue and its Queue and Lag figures show it. The wait ends when the hold is
// released, or when its deadline has passed (then sending goes on; Java arms the next hold only after BUSY cleared once).
// Counters: how many waits happened, how long the output thread really waited in total (ms), how many ended by the deadline.
//
// Header only, no JNI, no dependency on the engine (the native route tests can include it).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

namespace midibn {
namespace android {

class BusyHold {
public:
    static BusyHold& get()
    {
        static BusyHold instance;   // (a function-local static: one instance in the library, however many files include this)
        return instance;
    }

    // From Java (any thread): hold sending until `ms` milliseconds from now; 0 or less releases at once.
    void hold_for(int64_t ms)
    {
        until_.store(ms <= 0 ? 0 : now_ns() + ms * 1000000, std::memory_order_release);
    }

    // The engine's output thread, before a burst. Returns after the hold ended (at once when none is on).
    void wait()
    {
        int64_t until = until_.load(std::memory_order_acquire);
        if (until <= 0) return;
        const int64_t start = now_ns();
        if (start >= until) return;
        for (;;) {
            until = until_.load(std::memory_order_acquire);
            const int64_t now = now_ns();
            if (until <= 0) { finish(start, now, false); return; }        // released
            if (now >= until) { finish(start, now, true); return; }       // the deadline
            const int64_t left = until - now;
            std::this_thread::sleep_for(std::chrono::nanoseconds(left < 2000000 ? left : 2000000));
        }
    }

    int64_t waits() const { return waits_.load(std::memory_order_relaxed); }
    int64_t held_ms() const { return held_ns_.load(std::memory_order_relaxed) / 1000000; }
    int64_t deadlines() const { return deadlines_.load(std::memory_order_relaxed); }

private:
    BusyHold() : until_(0), waits_(0), held_ns_(0), deadlines_(0) {}

    static int64_t now_ns()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void finish(int64_t start, int64_t now, bool deadline)
    {
        waits_.fetch_add(1, std::memory_order_relaxed);
        held_ns_.fetch_add(now - start, std::memory_order_relaxed);
        if (deadline) deadlines_.fetch_add(1, std::memory_order_relaxed);
    }

    std::atomic<int64_t> until_;      // steady-clock ns; 0 = no hold
    std::atomic<int64_t> waits_;
    std::atomic<int64_t> held_ns_;
    std::atomic<int64_t> deadlines_;
};

} // namespace android
} // namespace midibn
