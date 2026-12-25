// A bounded, timestamped queue of MIDI byte chunks from one producer thread to one consumer thread (lock-free, never waits).
// The built-in synth uses it between the engine's output thread (push) and the audio thread (front / copy / pop). The companion
// synth app is meant to use the same queue (Step 6 of prompt 014), so the overflow policy is NOT inside the queue: push() only
// says "full" (false) and the caller decides what to do (drop and count; later: wait, keep note-offs, report busy).
//
// A record is one push(): a 32-bit timestamp (microseconds of a monotonic clock, wraps after 71 minutes; read it back with
// stamp_on_clock below) and the bytes. The bytes of one record are applied together, so a record should be what the engine handed
// over in one burst. A record is written completely before it becomes visible to the consumer.
//
//   Producer (one thread)                       Consumer (one thread)
//   bool push(ts, bytes, n)                     bool front(ts, n)      the oldest record not yet popped (skips discarded ones)
//   size_t free_bytes()                         size_t copy(off, dst, max)  bytes of the front record from offset `off`
//   void discard_pending()                      void pop()             removes the front record
//                                               size_t pending_bytes() / pending_records()  estimates (any thread)
//
// discard_pending() (the engine's reset) marks everything pushed so far as skipped; the consumer drops those records the next
// time it looks and counts their bytes (discarded_bytes()).
//
// a record can carry a "live" tag (push(..., true)): the consumer writes it to its other MIDI stream (live MIDI
// In joined to the song queue keeps its own stream so a song System Exclusive message is never cut by a live key). It is still
// timed like every record. The tag is the top bit of the stored length word; front() reports it in `live`; every length returned is without it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace midibn {
namespace android {

// A record's 32-bit stamp back on the 64-bit clock it came from; now_us = that clock now.
// nobody sends from the future, so a stamp that seems more than a second ahead has waited for more than half a turn of the
// 32 bits (the PC slept, or the playback device was away). Taken as it seemed, it held back every message behind it, a Stop too, for up
// to 35 minutes. Up to a second ahead is kept as it is: a message can be a moment newer than the caller's clock reading.
inline int64_t stamp_on_clock(uint32_t ts_us, int64_t now_us)
{
    const int64_t ts = now_us - static_cast<int32_t>(static_cast<uint32_t>(now_us) - ts_us);
    return ts > now_us + 1000000 ? ts - (int64_t(1) << 32) : ts;
}

class TimedEventQueue {
public:
    static const size_t kHeaderBytes = 8;   // timestamp (4) + length (4), stored in the ring in front of the bytes
    static const uint32_t kLiveFlag = 0x80000000u;   // in the stored length word: the record came from live MIDI In (see above)

    // capacity_bytes is rounded up to a power of two (at least 1024). It counts headers too.
    explicit TimedEventQueue(size_t capacity_bytes = 65536)
        : ring_(round_up(capacity_bytes)), capacity_(ring_.size()), mask_(ring_.size() - 1), head_(0), tail_(0), discard_mark_(0),
          discarded_bytes_(0), pushed_records_(0), consumed_records_(0) {}

    // Any thread (the statistics read it while the queue may be reconfigured).
    size_t capacity() const { return capacity_.load(std::memory_order_acquire); }
    // Largest record push() can ever take.
    size_t max_record_bytes() const { return capacity() - kHeaderBytes; }
    // The ring size reconfigure() makes for a wanted size in bytes (rounded up to a power of two, at least 1024).
    static size_t ring_size_for(size_t capacity_bytes) { return round_up(capacity_bytes); }

    // a new ring (made by the caller outside any lock, ring_size_for() bytes) replaces the old one, which is handed back
    // in `fresh` so the caller frees it outside its locks. Only while the queue is empty (pending_records() == 0) and while
    // neither the producer nor the consumer is inside a call (the caller holds both their locks). The positions keep counting.
    bool reconfigure(std::vector<uint8_t>& fresh)
    {
        if (fresh.size() < 1024 || (fresh.size() & (fresh.size() - 1)) != 0) return false;
        if (pending_records() != 0 || pending_bytes() != 0) return false;
        const uint64_t head = head_.load(std::memory_order_relaxed);
        tail_.store(head, std::memory_order_relaxed);
        discard_mark_.store(head, std::memory_order_relaxed);
        ++skips_;   // a walk position kept by the consumer starts again (see walk_from)
        ring_.swap(fresh);
        mask_ = ring_.size() - 1;
        capacity_.store(ring_.size(), std::memory_order_release);
        return true;
    }

    // the same while messages wait: the waiting bytes [tail, head) are copied to the same absolute
    // positions in the new ring (a position's place is pos & mask, so the copy wraps by itself) and nothing is lost or
    // reordered. False (nothing changed) when they do not fit the new ring. Same locking rule as reconfigure().
    bool reconfigure_keeping(std::vector<uint8_t>& fresh)
    {
        if (fresh.size() < 1024 || (fresh.size() & (fresh.size() - 1)) != 0) return false;
        const uint64_t head = head_.load(std::memory_order_relaxed), tail = tail_.load(std::memory_order_relaxed);
        if (head - tail > fresh.size()) return false;
        const uint64_t newMask = fresh.size() - 1;
        for (uint64_t pos = tail; pos != head; ++pos) fresh[static_cast<size_t>(pos & newMask)] = ring_[static_cast<size_t>(pos & mask_)];
        ++skips_;   // a walk position kept by the consumer starts again (see walk_from)
        ring_.swap(fresh);
        mask_ = ring_.size() - 1;
        capacity_.store(ring_.size(), std::memory_order_release);
        return true;
    }

    // ---- producer --------------------------------------------------------------------------------------------------
    // False when the record does not fit right now (or is empty-sized/too big); nothing is written then. Never blocks.
    bool push(uint32_t ts_us, const uint8_t* data, size_t length, bool live = false)
    {
        if (length == 0 || length > max_record_bytes()) return false;
        const uint64_t head = head_.load(std::memory_order_relaxed);   // only the producer writes head_
        const uint64_t tail = tail_.load(std::memory_order_acquire);
        if (kHeaderBytes + length > capacity() - static_cast<size_t>(head - tail)) return false;
        uint8_t header[kHeaderBytes];
        const uint32_t len32 = static_cast<uint32_t>(length) | (live ? kLiveFlag : 0u);
        std::memcpy(header, &ts_us, 4);
        std::memcpy(header + 4, &len32, 4);
        write_at(head, header, kHeaderBytes);
        write_at(head + kHeaderBytes, data, length);
        pushed_records_.fetch_add(1, std::memory_order_relaxed);   // before head_ is published: pending_records() never goes below 0
        head_.store(head + kHeaderBytes + length, std::memory_order_release);
        return true;
    }
    // Would a record of `length` bytes fit now?
    bool fits(size_t length) const { return length > 0 && kHeaderBytes + length <= free_bytes(); }
    size_t free_bytes() const
    {
        const uint64_t head = head_.load(std::memory_order_relaxed), tail = tail_.load(std::memory_order_acquire);
        return capacity() - static_cast<size_t>(head - tail);
    }
    // Skip everything pushed so far (producer thread).
    void discard_pending() { discard_mark_.store(head_.load(std::memory_order_relaxed), std::memory_order_release); }

    // ---- consumer --------------------------------------------------------------------------------------------------
    // The oldest record that is still wanted. False when there is none.
    bool front(uint32_t& ts_us, size_t& length, bool* live = nullptr)
    {
        skip_discarded();
        const uint64_t tail = tail_.load(std::memory_order_relaxed), head = head_.load(std::memory_order_acquire);
        if (tail >= head) return false;
        uint8_t header[kHeaderBytes];
        read_at(tail, header, kHeaderBytes);
        uint32_t len32;
        std::memcpy(&ts_us, header, 4);
        std::memcpy(&len32, header + 4, 4);
        length = len32 & ~kLiveFlag;
        if (live) *live = (len32 & kLiveFlag) != 0;
        return true;
    }
    // counts records from the front without taking them, while pred(ts_us, live) is true (at most `max`).
    // Consumer thread only. The cost is the number of records counted.
    template <class Pred> size_t count_front_while(Pred pred, size_t max = static_cast<size_t>(-1))
    {
        skip_discarded();
        uint64_t pos = tail_.load(std::memory_order_relaxed);
        const uint64_t head = head_.load(std::memory_order_acquire);
        size_t n = 0;
        while (pos < head && n < max) {
            uint8_t header[kHeaderBytes];
            read_at(pos, header, kHeaderBytes);
            uint32_t ts, len32;
            std::memcpy(&ts, header, 4);
            std::memcpy(&len32, header + 4, 4);
            if (!pred(ts, (len32 & kLiveFlag) != 0)) break;
            pos += kHeaderBytes + (len32 & ~kLiveFlag);
            ++n;
        }
        return n;
    }
    // (review P1-1): a walk that goes on from where the caller's last walk stopped, so a count of the front records kept
    // from call to call costs only the records added to it, not the whole line. A record's number is its place in the order of push()
    // (the front record's number is front_number(); the numbers keep counting across reconfigure and reset_all). A walk position is a
    // record boundary `pos` with that record's `number`; it stays valid while it is not behind the front and no discarded record was
    // skipped since (skip_count() unchanged): the caller checks both and starts again from the front (front_mark) otherwise.
    // Consumer thread only.
    // The front's position and number, after skipping the discarded records (as front() does).
    void front_mark(uint64_t& pos, uint64_t& number)
    {
        skip_discarded();
        pos = tail_.load(std::memory_order_relaxed);
        number = consumed_records_.load(std::memory_order_relaxed);
    }
    // The front record's number now (no skipping; right after front() returned true, it is that record's number).
    uint64_t front_number() const { return consumed_records_.load(std::memory_order_relaxed); }
    // the end of the records pushed so far, for walks that must see the same records (walk_from's `end`).
    uint64_t end_mark() const { return head_.load(std::memory_order_acquire); }
    // Changes whenever records were skipped (discard_pending reached the consumer, reset_all) or the ring was replaced (reconfigure).
    uint64_t skip_count() const { return skips_; }
    // Walks on from (pos, number) while pred(ts_us, live) is true; both are moved past every record that passed. Returns how many passed.
    // `end` (an earlier end_mark()) stops the walk there, so two walks see the same records while the producer pushes.
    template <class Pred> size_t walk_from(uint64_t& pos, uint64_t& number, Pred pred, uint64_t end = ~uint64_t{0})
    {
        const uint64_t pushed = head_.load(std::memory_order_acquire);
        const uint64_t head = end < pushed ? end : pushed;
        size_t n = 0;
        while (pos < head) {
            uint8_t header[kHeaderBytes];
            read_at(pos, header, kHeaderBytes);
            uint32_t ts, len32;
            std::memcpy(&ts, header, 4);
            std::memcpy(&len32, header + 4, 4);
            if (!pred(ts, (len32 & kLiveFlag) != 0)) break;
            pos += kHeaderBytes + (len32 & ~kLiveFlag);
            ++number;
            ++n;
        }
        return n;
    }
    // Copies up to `max` bytes of the front record, starting `offset` bytes into it. Call only after front() returned true.
    size_t copy(size_t offset, uint8_t* dst, size_t max) const
    {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        uint8_t header[kHeaderBytes];
        read_at(tail, header, kHeaderBytes);
        uint32_t len32;
        std::memcpy(&len32, header + 4, 4);
        len32 &= ~kLiveFlag;
        if (offset >= len32) return 0;
        const size_t n = std::min(max, static_cast<size_t>(len32) - offset);
        read_at(tail + kHeaderBytes + offset, dst, n);
        return n;
    }
    // the front record's bytes where they lie in the ring (`length` as front() gave it), valid until pop(); null when they
    // wrap round the end of the ring (then copy() them). Call only after front() returned true.
    const uint8_t* front_data(size_t length) const
    {
        const size_t start = static_cast<size_t>(tail_.load(std::memory_order_relaxed) + kHeaderBytes) & mask_;
        return length <= ring_.size() - start ? &ring_[start] : nullptr;
    }
    // pop() for a caller that still has the length front() gave it (the header is not read again).
    void pop_front(size_t length)
    {
        tail_.store(tail_.load(std::memory_order_relaxed) + kHeaderBytes + length, std::memory_order_release);
        consumed_records_.fetch_add(1, std::memory_order_release);
    }
    void pop()
    {
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        uint8_t header[kHeaderBytes];
        read_at(tail, header, kHeaderBytes);
        uint32_t len32;
        std::memcpy(&len32, header + 4, 4);
        len32 &= ~kLiveFlag;
        tail_.store(tail + kHeaderBytes + len32, std::memory_order_release);
        consumed_records_.fetch_add(1, std::memory_order_release);
    }

    // ---- any thread (estimates) -------------------------------------------------------------------------------------
    // Records pushed and not yet popped or skipped (records skipped by discard_pending count until the consumer skips them).
    size_t pending_records() const
    {
        const uint64_t done = consumed_records_.load(std::memory_order_acquire);
        const uint64_t pushed = pushed_records_.load(std::memory_order_acquire);
        return pushed > done ? static_cast<size_t>(pushed - done) : 0;
    }
    size_t pending_bytes() const
    {
        const uint64_t head = head_.load(std::memory_order_acquire), tail = tail_.load(std::memory_order_acquire);
        const uint64_t mark = discard_mark_.load(std::memory_order_acquire);
        const uint64_t from = std::max(tail, mark);
        return head > from ? static_cast<size_t>(head - from) : 0;
    }
    uint64_t discarded_bytes() const { return discarded_bytes_.load(std::memory_order_relaxed); }
    // records with the live tag skipped by discard_pending (counted when the consumer really skips them).
    uint64_t discarded_live_records() const { return discarded_live_records_.load(std::memory_order_relaxed); }
    // Only while neither thread is running: forget everything and start with empty counters.
    void reset_all()
    {
        const uint64_t head = head_.load(std::memory_order_relaxed);
        tail_.store(head, std::memory_order_relaxed);
        discard_mark_.store(head, std::memory_order_relaxed);
        discarded_bytes_.store(0, std::memory_order_relaxed);
        discarded_live_records_.store(0, std::memory_order_relaxed);
        consumed_records_.store(pushed_records_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        ++skips_;
    }

private:
    static size_t round_up(size_t n) { size_t p = 1024; while (p < n) p <<= 1; return p; }
    void write_at(uint64_t pos, const uint8_t* src, size_t n)
    {
        const size_t start = static_cast<size_t>(pos) & mask_;
        const size_t first = std::min(n, capacity_ - start);
        std::memcpy(&ring_[start], src, first);
        if (first < n) std::memcpy(&ring_[0], src + first, n - first);
    }
    void read_at(uint64_t pos, uint8_t* dst, size_t n) const
    {
        const size_t start = static_cast<size_t>(pos) & mask_;
        const size_t first = std::min(n, capacity_ - start);
        std::memcpy(dst, &ring_[start], first);
        if (first < n) std::memcpy(dst + first, &ring_[0], n - first);
    }
    void skip_discarded()
    {
        const uint64_t mark = discard_mark_.load(std::memory_order_acquire);
        const uint64_t tail = tail_.load(std::memory_order_relaxed);
        if (tail < mark) {
            // Count the payload bytes of the skipped records (not the headers), walking record by record up to the mark.
            uint64_t pos = tail, payload = 0, records = 0, live = 0;
            while (pos < mark) {
                uint8_t header[kHeaderBytes];
                read_at(pos, header, kHeaderBytes);
                uint32_t len32;
                std::memcpy(&len32, header + 4, 4);
                if (len32 & kLiveFlag) ++live;
                len32 &= ~kLiveFlag;
                payload += len32;
                pos += kHeaderBytes + len32;
                ++records;
            }
            discarded_bytes_.fetch_add(payload, std::memory_order_relaxed);
            if (live != 0) discarded_live_records_.fetch_add(live, std::memory_order_relaxed);
            tail_.store(mark, std::memory_order_release);
            consumed_records_.fetch_add(records, std::memory_order_release);
            ++skips_;
        }
    }

    std::vector<uint8_t> ring_;
    std::atomic<size_t> capacity_;   // changed only by reconfigure()
    size_t mask_;
    alignas(64) std::atomic<uint64_t> head_;          // written by the producer
    alignas(64) std::atomic<uint64_t> tail_;          // written by the consumer
    alignas(64) std::atomic<uint64_t> discard_mark_;  // written by the producer: head at the last discard_pending
    std::atomic<uint64_t> discarded_bytes_;
    std::atomic<uint64_t> discarded_live_records_{0};   // consumer
    std::atomic<uint64_t> pushed_records_;     // producer
    std::atomic<uint64_t> consumed_records_;   // consumer (popped or skipped)
    uint64_t skips_ = 0;                       // consumer (skip_discarded), or while neither thread runs (reconfigure, reset_all)
};

} // namespace android
} // namespace midibn
