// (Step 2.4): Windows and Linux built-in synth. "Live notes skip the song's queue" off means live MIDI In messages join the song's
// event buffer (same size, same full-queue rule, same fixed delay, in exact order with the song). Switching it on while such messages are
// still waiting must not let a key's release overtake its own press, so a skipping live message first waits until the joined ones have
// left the event buffer. This counts them there; the synth counts them from there on (SonivoxSynth::push_joined_live, joined_live_idle).
// (review P1-2): exact counts only, no clock. The output skips only when this count and the synth's are both zero.
#pragma once

#include <atomic>
#include <cstdint>

namespace midibn {
namespace android {

class LiveJoinTracker {
public:
    // A live message is about to enter the song's event buffer (sending thread).
    void pushed() { inflight_.fetch_add(1, std::memory_order_acq_rel); }
    // The event buffer refused it (it was counted there).
    void refused() { drop(1); }
    // The event buffer's consumer took one live message (handed to the synth, which counts it from then on, or dropped by the synth's
    // rule): it is no longer waiting there. Called after the hand-over, so a sender that sees the lower count also sees the synth's.
    void handed() { drop(1); }
    // The event buffer was started afresh (opened: SynthEventBuffer::reset_all, while neither of its threads runs): nothing is waiting.
    // (review P3-2, P3-5): no longer called at the player's reset (Stop, a jump). That ran on the buffer's consumer thread
    // when it reached the reset marker, and also wiped a live message pushed after the reset that was still waiting; a release sent
    // with the switch on could then overtake it. The live messages the reset really skipped are counted by the buffer instead
    // (discarded_live_records) and taken off in settled(), as the evicted ones are.
    void reset() { evicted_seen_.store(0, std::memory_order_relaxed); inflight_.store(0, std::memory_order_release); }
    // True when no joined live message is still waiting in the event buffer. `gone_total` is the event buffer's count of live
    // messages that left it without being handed over (SynthEventBuffer::gone_live_records: thrown away by "Drop the oldest", or
    // skipped at a reset). The caller then also asks the synth (SonivoxSynth::joined_live_idle), after this call.
    bool settled(uint64_t gone_total)
    {
        uint64_t seen = evicted_seen_.load(std::memory_order_relaxed);
        if (gone_total < seen) seen = 0;   // the buffer's counters were reset
        if (gone_total != seen) drop(static_cast<int64_t>(gone_total - seen));
        evicted_seen_.store(gone_total, std::memory_order_relaxed);
        return inflight_.load(std::memory_order_acquire) <= 0;
    }

private:
    void drop(int64_t n)
    {
        int64_t cur = inflight_.load(std::memory_order_acquire);
        while (!inflight_.compare_exchange_weak(cur, cur > n ? cur - n : 0, std::memory_order_acq_rel)) {}
    }
    std::atomic<int64_t> inflight_{0};
    std::atomic<uint64_t> evicted_seen_{0};
};

} // namespace android
} // namespace midibn
