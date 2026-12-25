// The tight-backpressure gate of the Android player.
//
// Android's MIDI connection between two apps has a buffer of its own: a sender can write many messages before the receiving
// app's own backpressure (the BASSMIDI Synth companion in "Wait" mode) reaches it. To keep the backlog tight the player counts
// the messages it writes (sent) and the companion reports how many it has handed to BASSMIDI (applied, status message version
// 3). While   sent - applied - offset > limit   the player holds the next write (in slices of 0.5 ms). Java (SendGateControl)
// decides when this is on: only when the companion's event buffer is in Wait mode; in Drop mode the limit is 0 (counting only).
//
// Safety: a wait ends when release() is called (Stop, Pause, output change), when no new applied number has arrived for
// kStaleMs (the companion went silent), or after the maximum wait (then the write goes on and the timeout is counted). Counters:
// waits, milliseconds really waited, waits ended by the timeout, the largest backlog seen.
// the maximum wait follows the companion's own Wait limit (status version 6; 0 = no limit; kMaxWaitMs, 0.5 s, for an
// older companion), and release_until_resume() (the engine's Stop, Pause, seek, close) keeps every wait ended until resume(),
// so a gate with no time limit can never hold a seek or a stop.
//
// Header only; no JNI, no dependency on the engine (the host tests include it).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

namespace midibn {
namespace android {

class SendGate {
public:
    static const int64_t kStaleMs = 1000, kMaxWaitMs = 500;

    static SendGate& get()
    {
        static SendGate instance;   // one instance in the library, however many files include this
        return instance;
    }

    // The sender (engine thread), before it writes `messages` messages. Waits while the backlog is over the limit, then counts.
    void before_write(int64_t messages)
    {
        const int64_t limit = limit_.load(std::memory_order_acquire);
        if (limit > 0 && !released_.load(std::memory_order_acquire) && backlog() > limit) wait_for_room();
        const int64_t total = sent_.fetch_add(messages, std::memory_order_relaxed) + messages;
        if (armed_.load(std::memory_order_relaxed)) {
            const int64_t b = total - applied_.load(std::memory_order_relaxed) - offset_.load(std::memory_order_relaxed);
            int64_t peak = peak_.load(std::memory_order_relaxed);
            while (b > peak && !peak_.compare_exchange_weak(peak, b, std::memory_order_relaxed)) {}
        }
    }

    // From Java, with each status message of a version 3 companion: the number of messages handed to BASSMIDI.
    void set_applied(int64_t applied)
    {
        applied_.store(applied, std::memory_order_release);
        applied_ns_.store(now_ns(), std::memory_order_release);
    }

    // From Java: start following the companion. `limit` > 0 holds writes while the backlog is over it; 0 only counts (Drop
    // mode). The backlog is taken as 0 at this moment (offset = sent - applied). Re-arm after a companion restart.
    void arm(int64_t limit, int64_t applied) { arm(limit, applied, applied); }

    // The same, with the figure the backlog starts from: `base` is the companion's "finished" figure (late messages not
    // subtracted) and `applied` its handled figure (late messages subtracted). The backlog right after the arm is
    // base - applied (never negative): the late messages still waiting in the companion count as in flight, so a re-arm
    // (after a sound restart or a Wait-limit change) gives the player no extra unchecked room (review P2-2).
    void arm(int64_t limit, int64_t base, int64_t applied)
    {
        if (base < applied) base = applied;
        applied_.store(applied, std::memory_order_relaxed);
        applied_ns_.store(now_ns(), std::memory_order_relaxed);
        offset_.store(sent_.load(std::memory_order_relaxed) - base, std::memory_order_relaxed);
        peak_.store(0, std::memory_order_relaxed);
        longest_ns_.store(0, std::memory_order_relaxed);
        armed_.store(true, std::memory_order_release);
        limit_.store(limit < 0 ? 0 : limit, std::memory_order_release);
    }

    // Stop following (the companion is not the output, or an older companion).
    void disarm()
    {
        limit_.store(0, std::memory_order_release);
        armed_.store(false, std::memory_order_release);
        release();
    }

    // Ends every wait now (any thread).
    void release() { epoch_.fetch_add(1, std::memory_order_acq_rel); }
    // The engine's Stop, Pause, seek and close: end every wait now and do not hold again until resume() (as the Sonivox output's
    // release_pending_). Writes made meanwhile (note-offs, controller resets) go straight through, in order.
    void release_until_resume()
    {
        released_.store(true, std::memory_order_release);
        epoch_.fetch_add(1, std::memory_order_acq_rel);
    }
    // Playback goes on again: the gate may hold once more.
    void resume() { released_.store(false, std::memory_order_release); }
    bool released() const { return released_.load(std::memory_order_acquire); }
    // How long one write may be held, in ms; 0 = no limit (the companion's Wait limit is off). Negative values count as 0.
    void set_max_wait_ms(int64_t ms) { max_wait_ms_.store(ms < 0 ? 0 : ms, std::memory_order_release); }
    int64_t max_wait_ms() const { return max_wait_ms_.load(std::memory_order_acquire); }

    // Messages written but not yet reported applied, as far as the gate knows (never negative); 0 when not armed.
    int64_t backlog() const
    {
        if (!armed_.load(std::memory_order_acquire)) return 0;
        const int64_t b = sent_.load(std::memory_order_relaxed) - applied_.load(std::memory_order_acquire) - offset_.load(std::memory_order_relaxed);
        return b < 0 ? 0 : b;
    }
    // The size of one write while the gate holds: small enough that a write cannot overshoot the limit by much.
    // Writes of whole messages, 3 bytes each at most; at least 4 messages.
    size_t write_cap_bytes(size_t normal_cap) const
    {
        const int64_t limit = limit_.load(std::memory_order_acquire);
        if (limit <= 0) return normal_cap;
        const int64_t bytes = limit * 3;
        const int64_t floor_bytes = 12;
        const int64_t cap = bytes < floor_bytes ? floor_bytes : bytes;
        return cap < static_cast<int64_t>(normal_cap) ? static_cast<size_t>(cap) : normal_cap;
    }

    int64_t limit() const { return limit_.load(std::memory_order_relaxed); }
    int64_t peak_backlog() const { return peak_.load(std::memory_order_relaxed); }
    int64_t sent() const { return sent_.load(std::memory_order_relaxed); }
    int64_t waits() const { return waits_.load(std::memory_order_relaxed); }
    int64_t waited_ms() const { return waited_ns_.load(std::memory_order_relaxed) / 1000000; }
    int64_t timeouts() const { return timeouts_.load(std::memory_order_relaxed); }
    // true while a write is being held right now (the player is held by the send limit); the longest single hold since the arm, ms.
    bool holding() const { return holding_.load(std::memory_order_acquire); }
    int64_t longest_wait_ms() const { return longest_ns_.load(std::memory_order_relaxed) / 1000000; }

private:
    SendGate() : limit_(0), armed_(false), sent_(0), applied_(0), offset_(0), peak_(0), applied_ns_(0), epoch_(0), waits_(0), waited_ns_(0), timeouts_(0),
                 max_wait_ms_(kMaxWaitMs), released_(false), holding_(false), longest_ns_(0) {}

    static int64_t now_ns()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void wait_for_room()
    {
        const int64_t start = now_ns();
        const int64_t epoch = epoch_.load(std::memory_order_acquire);
        bool timeout = false;
        holding_.store(true, std::memory_order_release);
        for (;;) {
            const int64_t now = now_ns();
            if (epoch_.load(std::memory_order_acquire) != epoch) break;               // released
            if (released_.load(std::memory_order_acquire)) break;                     // stopped, paused, seeking or closing
            if (limit_.load(std::memory_order_acquire) <= 0 || backlog() <= limit_.load(std::memory_order_acquire)) break;
            if (now - applied_ns_.load(std::memory_order_acquire) > kStaleMs * 1000000) break;   // no news from the companion
            const int64_t max_ms = max_wait_ms_.load(std::memory_order_acquire);
            if (max_ms > 0 && now - start > max_ms * 1000000) { timeout = true; break; }   // 0 = no limit (Wait never gives up)
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        const int64_t took = now_ns() - start;
        holding_.store(false, std::memory_order_release);
        int64_t longest = longest_ns_.load(std::memory_order_relaxed);
        while (took > longest && !longest_ns_.compare_exchange_weak(longest, took, std::memory_order_relaxed)) {}
        waits_.fetch_add(1, std::memory_order_relaxed);
        waited_ns_.fetch_add(took, std::memory_order_relaxed);
        if (timeout) timeouts_.fetch_add(1, std::memory_order_relaxed);
    }

    std::atomic<int64_t> limit_;
    std::atomic<bool> armed_;
    std::atomic<int64_t> sent_, applied_, offset_, peak_;
    std::atomic<int64_t> applied_ns_;
    std::atomic<int64_t> epoch_;
    std::atomic<int64_t> waits_, waited_ns_, timeouts_;
    std::atomic<int64_t> max_wait_ms_;
    std::atomic<bool> released_;
    std::atomic<bool> holding_;          // a write is held right now
    std::atomic<int64_t> longest_ns_;    // the longest single hold since the arm
};

} // namespace android
} // namespace midibn
