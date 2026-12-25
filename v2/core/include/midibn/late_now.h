// (project decision of 12-24: the synth's present lateness as a figure): how late messages reach the sound now, as the
// worst of about the last half second (a quarter to a half second back). The sound thread calls block() once a block with the block's
// length and the worst lateness in it (0 when on time; a message left waiting past its time counts with its age). Its cost there is one
// relaxed store, and only when the value changes. The time is counted in sound made, so a test needs no clock. us() from any thread.
#pragma once

#include <atomic>
#include <cstdint>

namespace midibn {

class LateNow {
public:
    static constexpr int64_t kHalfUs = 250000;

    void block(int64_t length_us, int64_t worst_us)
    {
        if (clear_.load(std::memory_order_relaxed)) { age_us_ = before_ = now_ = shown_here_ = 0; shown_.store(0, std::memory_order_relaxed); clear_.store(false, std::memory_order_release); }
        age_us_ += length_us;
        if (age_us_ > kHalfUs) { before_ = now_; now_ = 0; age_us_ = length_us; }
        if (worst_us > now_) now_ = worst_us;
        const int64_t v = before_ > now_ ? before_ : now_;
        if (v != shown_here_) { shown_here_ = v; shown_.store(v, std::memory_order_relaxed); }
    }
    // the statistics start again (Play after Stop, a jump, Reset statistics): what was late before does not show. Any thread.
    void clear() { clear_.store(true, std::memory_order_relaxed); }
    // Only while no block runs (the synth is being opened).
    void restart() { clear_.store(false, std::memory_order_relaxed); age_us_ = before_ = now_ = shown_here_ = 0; shown_.store(0, std::memory_order_relaxed); }
    int64_t us() const { return clear_.load(std::memory_order_relaxed) ? 0 : shown_.load(std::memory_order_relaxed); }

private:
    int64_t age_us_ = 0, before_ = 0, now_ = 0, shown_here_ = 0;   // sound thread
    std::atomic<int64_t> shown_{0};
    std::atomic<bool> clear_{false};
};

} // namespace midibn
