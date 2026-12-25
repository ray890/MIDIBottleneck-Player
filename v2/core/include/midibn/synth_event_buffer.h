// The synth event buffer (prompt 015 Step 6, register DD-306; prompt 016 Step 5 "queue"): the place where an integrated synth
// receives MIDI messages from the player, with a size the user can set and a choice of what happens when it is full.
//
//   * Size: how many messages can wait at most (1 .. the capacity, which can be changed while it runs: set_capacity).
//     Every value works, 1 included (one waiting message: the strongest slowdown). OmniMIDI's "EVBuffer" size N holds N-1
//     waiting messages (one slot always stays empty), so OmniMIDI N corresponds to our N-1. OmniMIDI's size 1 is a mailbox
//     that never waits; ours is not: the stage gives size 1 one waiting message, exactly like size 2 (project decision of 11-20).
//   * When full (WhenFull): Drop the newest (the default, a user decision of 2026-11-01), Drop the oldest, Drop but keep
//     note-offs (releases use a reserve), or Wait (backpressure: the sender waits until there is room, so nothing is missed
//     and the player falls behind instead). A wait has a limit (max_wait_ms, 0 = no limit); a message still not taken then is
//     refused and counted as "timed out". Stop, Pause and closing always release a waiting sender (abort_waits).
//   * Who empties it and when is decided by the owner (SynthEventStage): at once, once per audio block, or steadily every
//     N microseconds. The buffer only offers drain / drain_snapshot / drain_while with a maximum count per call.
//
// Threads: one producer (the engine's output thread: push, discard_pending) and one consumer (the event thread or the
// audio thread: drain, drain_snapshot). Lock-free between them, except in Drop-the-oldest mode where both sides take a
// small mutex around the moments they move the tail (the producer evicts the oldest message, the consumer claims one);
// the only other lock is the "doorbell" used when the producer sleeps in Wait mode. A change of the capacity or of the
// "Drop the oldest" mode briefly stops both threads (quiesced()). No allocation after construction except by set_capacity.
// Statistics may be read from any thread.
//
// Messages: up to 7 bytes are stored in the slot itself; longer ones (System Exclusive) keep their bytes in a second
// ring (long_bytes, default 128 KB; one long message may use at most half of it) and still count as one message of
// the size. A long message is stored in one piece (if it would cross the end of the ring, the rest of the ring is
// skipped), so the consumer never copies. Each message carries a 32-bit
// timestamp (microseconds; the owner's clock) so the synth can place it inside its audio block.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)   // padded on purpose: producer and consumer counters on their own cache lines
#endif

namespace midibn {
namespace output {

// Stored numbers (settings files): 0 Drop newest events, 1 Wait so nothing is missed, 2 Drop oldest events (,
// 2026-11-09: purely event-based, nothing is kept, the cheapest), 3 Drop newest notes (keep note-offs), 4 Drop oldest notes
// the oldest is thrown away but a song's releases are kept, see an earlier change below).
enum class WhenFull { Drop = 0, Wait = 1, DropOldest = 2, KeepNoteOffs = 3, DropOldestNotes = 4 };
// Both "Drop oldest" choices throw the oldest waiting message away (the claimed drain with its small mutex).
inline bool drops_oldest(WhenFull w) { return w == WhenFull::DropOldest || w == WhenFull::DropOldestNotes; }
enum class EventThreadMode { Separate = 0, SameAsAudio = 1 };

enum class PushResult {
    Queued = 0,        // there was room at once
    QueuedAfterWait,   // Wait mode: there was room after waiting
    Dropped,           // full, refused (Drop the newest, Keep note-offs for a non-release, or the oldest was being handed over)
    TimedOut,          // Wait mode: still full after the wait limit, refused
    Aborted,           // Wait mode: abort_waits() was called while waiting (Stop, Pause, reset, close), refused
    Invalid            // empty, or longer than the long-message ring can ever hold, refused
};
inline bool accepted(PushResult r) { return r == PushResult::Queued || r == PushResult::QueuedAfterWait; }

struct SynthEventBufferStats {
    uint64_t queued = 0;            // messages accepted (with or without waiting)
    uint64_t waited = 0;            // of those, how many had to wait
    uint64_t wait_total_us = 0;     // total time the sender spent waiting
    uint64_t wait_max_us = 0;       // longest single wait
    uint64_t dropped = 0;           // refused: full (the newest)
    uint64_t dropped_oldest = 0;    // accepted earlier, then discarded to make room (Drop the oldest)
    uint64_t kept_releases = 0;     // releases accepted into the reserve although the buffer was full (Keep note-offs)
    uint64_t owed_releases = 0;     // song releases taken out to make room (Drop the oldest) but still played, in their place
                                    // (counted in delivered when played, never in dropped_oldest)
    uint64_t timed_out = 0;         // refused: still full after the wait limit
    uint64_t aborted = 0;           // refused: waiting when the buffer was told to stop waiting
    uint64_t invalid = 0;           // refused: empty or too long
    uint64_t delivered = 0;         // handed to the synth
    uint64_t discarded = 0;         // skipped by discard_pending (the player's reset)
    uint64_t largest_drain = 0;     // most messages handed over in one drain call
    uint32_t fill = 0;              // messages waiting now
    uint32_t peak_fill = 0;         // most messages waiting at once
    uint32_t size = 0;              // the current size setting
    uint64_t refused() const { return dropped + dropped_oldest + timed_out + aborted + invalid; }
};

// One message as the consumer sees it. `bytes` is valid only during the callback.
struct BufferedEvent {
    uint32_t ts_us;
    const uint8_t* bytes;
    size_t length;        // 0 = a marker (see push_marker), not a MIDI message
    uint32_t marker;      // the marker's code when length == 0
    uint32_t source = 0;  // who sent it: 0 = the song (the default), 1 = live MIDI In joined to the song's queue (see push_stamped)
};

// A release: a message that ends something, so losing it would leave a note or the pedal hanging.
inline bool is_release_message(const uint8_t* d, size_t n)
{
    if (n != 3) return false;
    const uint8_t st = d[0] & 0xF0;
    if (st == 0x80) return true;
    if (st == 0x90) return d[2] == 0;
    if (st == 0xB0) return (d[1] == 64 && d[2] < 64) || d[1] == 120 || d[1] == 123;
    return false;
}

// one key for each thing a release ends (a channel's note, or a channel's sustain pedal, "all sound off" or "all notes
// off"), so "one release per key" can be kept with a small table. Shared by the event buffer and Sonivox's own queue.
static constexpr uint32_t kReleaseKeys = 16 * 128 + 16 * 3;
inline uint32_t release_key(const uint8_t* d)   // d is a 3-byte release (is_release_message)
{
    const uint32_t ch = d[0] & 15u;
    if ((d[0] & 0xF0) != 0xB0) return ch * 128u + (d[1] & 127u);
    const uint32_t which = d[1] == 64 ? 0u : (d[1] == 120 ? 1u : 2u);
    return 16u * 128u + which * 16u + ch;
}

class SynthEventBuffer {
public:
    static const uint32_t kInlineBytes = 7;   // 7 (not 8) since an earlier change: the slot also carries the one-byte source
    static const uint32_t kMarkerSlots = 8;   // extra slots only markers may use, so a reset always gets through
    static const uint32_t kSlotBytes = 16;    // memory of one slot (the panel's memory figure)
    // Extra slots only releases may use in Keep-note-offs mode.
    static uint32_t reserve_for(uint32_t max_size) { return std::min<uint32_t>(65536u, std::max<uint32_t>(64u, max_size / 16u)); }

    // max_size: the capacity (the largest size that can be set without set_capacity).
    // long_bytes: room for the bytes of long messages (rounded up to a power of two, at least 1024).
    explicit SynthEventBuffer(uint32_t max_size = 65536, size_t long_bytes = 131072)
        : long_ring_(round_up_pow2(long_bytes)), long_mask_(long_ring_.size() - 1)
    {
        static_assert(sizeof(Slot) == kSlotBytes, "slot size");
        max_size_ = std::max<uint32_t>(1, max_size);
        reserve_ = reserve_for(max_size_);
        slot_count_ = max_size_ + reserve_ + kMarkerSlots;
        slots_.reset(new Slot[slot_count_]);
        size_.store(max_size_);
        scratch_.reserve(longest_message());   // the consumer never allocates for a long message
    }
    SynthEventBuffer(const SynthEventBuffer&) = delete;
    SynthEventBuffer& operator=(const SynthEventBuffer&) = delete;

    // ---- settings (any thread, take effect for the next push) -------------------------------------------------------
    uint32_t max_size() const { return max_size_; }
    void set_size(uint32_t n) { size_.store(std::min(std::max<uint32_t>(1, n), max_size_)); ring_doorbell(); }
    uint32_t size() const { return size_.load(); }
    void set_when_full(WhenFull w)
    {
        clear_marks_.store(true, std::memory_order_release);   //
        const WhenFull old = when_full();
        if (drops_oldest(old) != drops_oldest(w)) quiesced([&] { mode_.store(static_cast<uint8_t>(w)); });
        else mode_.store(static_cast<uint8_t>(w));
        ring_doorbell(true);
    }
    WhenFull when_full() const { return static_cast<WhenFull>(mode_.load()); }
    // Producer side: would a message of `length` bytes be accepted right now without waiting or dropping? (the desktop synth
    // app's pump asks this in Wait, so a message the buffer cannot take stays in the program's ring. Only the producer may rely on it.)
    bool room_for(size_t length) const { return has_room(length); }
    // The longest a sender waits for room, in milliseconds; 0 = no limit (Stop, Pause and closing still release it).
    void set_max_wait_ms(uint32_t ms) { max_wait_ms_.store(ms); }
    uint32_t max_wait_ms() const { return max_wait_ms_.load(); }
    // Old hand-over style (kept for the Android synth): N > 0 makes a waiting sender and an idle consumer look again every
    // N microseconds instead of being woken. The desktop stage no longer uses it (it has a steady intake instead).
    void set_poll_us(uint32_t us) { poll_us_.store(us); ring_doorbell(true); }
    uint32_t poll_us() const { return poll_us_.load(); }
    // A waiting sender looks again without sleeping for up to this long before it sleeps (0 = sleep at once). The stage sets
    // it for short steady-intake steps, where a sleep and wake-up would cost a good part of the step.
    void set_spin_us(uint32_t us) { spin_us_.store(us); }
    size_t long_capacity() const { return long_ring_.size(); }
    size_t longest_message() const { return long_ring_.size() / 2; }

    // Changes the capacity (the largest size) while the buffer runs: the waiting messages keep their order and places.
    // Never smaller than what waits now. False (nothing changed) when the memory cannot be had. Control thread only.
    bool set_capacity(uint32_t new_max)
    {
        new_max = std::max<uint32_t>(1, new_max);
        if (new_max == max_size_) return true;
        bool ok = true;
        quiesced([&] {
            const uint64_t t = tail_.load(), h = head_.load();
            const uint64_t fill = h - t;
            const uint32_t reserve = reserve_for(new_max);
            // when more waits than the new size holds, the promised ends (marks) keep their places too (see end_fits)
            const uint64_t want = std::max<uint64_t>(static_cast<uint64_t>(new_max) + reserve + kMarkerSlots, fill + mark_count_ + kMarkerSlots);
            if (want > 0xFFFFFFF0ull) { ok = false; return; }
            std::unique_ptr<Slot[]> fresh;
            try { fresh.reset(new Slot[static_cast<size_t>(want)]); } catch (const std::bad_alloc&) { ok = false; return; }
            for (uint64_t p = t; p < h; ++p) fresh[static_cast<size_t>(p % want)] = slots_[static_cast<size_t>(p % slot_count_)];
            slots_.swap(fresh);
            slot_count_ = static_cast<uint32_t>(want);
            max_size_ = new_max;
            reserve_ = reserve;
            if (size_.load() > new_max) size_.store(new_max);
            scratch_.reserve(longest_message());   // (the consumer is stopped here; normally already reserved: no allocation later)
        });
        return ok;
    }

    // ---- producer ---------------------------------------------------------------------------------------------------
    PushResult push(uint32_t ts_us, const uint8_t* data, size_t length)
    {
        return push_stamped([ts_us] { return ts_us; }, data, length);
    }
    // push() for a producer that must never wait (the synth app's pump, which keeps what it cannot hand over
    // in the sending program's ring): in Wait mode with no room now, nothing is taken or counted and `kept` is set true (the
    // result is then Dropped, meaning only "not taken"); the caller keeps the message and tries again later. The "when
    // full" rule is read once, here, so a switch from a Drop rule to Wait just before the call can never make it wait.
    PushResult push_without_waiting(uint32_t ts_us, const uint8_t* data, size_t length, bool& kept)
    {
        kept = false;
        return push_stamped([ts_us] { return ts_us; }, data, length, 0, &kept);
    }
    // The same, with the timestamp taken from now() at the moment the message is actually written, that is after any
    // wait: a synth that places messages by their timestamps then plays a slowed-down passage evenly slowed (the spacing
    // the player really sent), instead of piling up the waited messages as "late".
    // `source` travels with the message to the consumer (BufferedEvent::source); the buffer itself treats every source the same.
    template <class Now> PushResult push_stamped(Now&& now, const uint8_t* data, size_t length, uint32_t source = 0,
        bool* keptInsteadOfWaiting = nullptr)
    {
        if (length == 0 || data == nullptr || (length > kInlineBytes && length > longest_message())) {
            invalid_.fetch_add(1, std::memory_order_relaxed);
            return PushResult::Invalid;
        }
        enter_producer();
        struct Leave { SynthEventBuffer* b; ~Leave() { b->prod_active_.store(false, std::memory_order_release); } } leave{this};
        for (;;) {   // (review fable-wait F2): once more when "when full" changed while this message waited
            const WhenFull mode = when_full();
            if (drops_oldest(mode)) return push_oldest(now, data, length, source, mode == WhenFull::DropOldestNotes);
            PushResult result = PushResult::Queued;
            const int gate = mode == WhenFull::KeepNoteOffs ? keep_gate(head_.load(std::memory_order_relaxed), data, length) : 0;   //
            if (gate < 0 || (gate == 1 && !end_fits(head_.load(std::memory_order_relaxed)))) { bump(dropped_); return PushResult::Dropped; }
            if (gate == 1 && !has_room(length)) kept_releases_.fetch_add(1, std::memory_order_relaxed);
            else if (!has_room(length)) {
                if (mode == WhenFull::KeepNoteOffs && is_release_message(data, length) && has_room(length, reserve_)) {
                    kept_releases_.fetch_add(1, std::memory_order_relaxed);
                } else if (mode != WhenFull::Wait) {
                    bump(dropped_);
                    return PushResult::Dropped;
                } else if (keptInsteadOfWaiting != nullptr) {
                    *keptInsteadOfWaiting = true;   // not taken, not counted (see push_without_waiting)
                    return PushResult::Dropped;
                } else {
                    bool rule_changed = false;
                    result = wait_for_room(length, &rule_changed);
                    // (F2): the user left Wait while this message waited: it is decided again under the new rule (a
                    // release is then kept by "Drop newest notes" and by both "Drop oldest" choices), never dropped as the newest.
                    if (rule_changed) continue;
                    if (result == PushResult::TimedOut) place_timeout_marker(static_cast<uint32_t>(now()), data, length);
                    if (result != PushResult::QueuedAfterWait) return result;
                }
            }
            write(static_cast<uint32_t>(now()), data, length, 0, source);
            if (mode == WhenFull::KeepNoteOffs) keep_commit(data, length);
            return result;
        }
    }
    // many short messages at once, for a player that hands over hundreds of messages in one write. Every message is
    // decided exactly as push_stamped() decides it (invalid, room, the "when full" mode, the reserve for releases, Wait waiting
    // for room, Drop the oldest throwing the oldest away), in order, one after another; what is shared is the cost: one entry to the
    // producer side, one clock reading (read again after a wait, so a waited message is stamped when it is accepted), and one
    // publish (head store, fence, wake-up) for every run of accepted messages instead of one per message. A run is published before
    // anything waits, so the consumer can always make the room the sender waits for. Messages are refused one by one, never the
    // whole batch. Returns the number of messages accepted; `bytes_accepted` (if given) receives their bytes.
    // `stopped_at` (if given) asks for a Wait-mode batch to end at the first message refused because Stop or Pause
    // released the wait (abort_waits()): that message and every later one are left to the caller, which keeps them for later (none of
    // the later ones is tried, so none can overtake it); it receives that message's index, or `count` when the batch was not cut.
    // Without it a later message that finds room is still taken, as before.
    struct BatchMessage { const uint8_t* data; size_t length; };
    template <class Now> size_t push_batch_stamped(Now&& now, const BatchMessage* msgs, size_t count, size_t* bytes_accepted = nullptr,
        size_t* stopped_at = nullptr)
    {
        return push_batch_impl(now, nullptr, msgs, count, bytes_accepted, stopped_at, nullptr);
    }
    // push_without_waiting() for a run of messages (the synth app's pump), each with its own stamp (`stamps[i]`, written
    // as given). Every message is decided exactly as push_without_waiting() decides it, in order; the cost is shared as in
    // push_batch_stamped (one entry to the producer side, one publish per run). In Wait mode the run stops at the first message that
    // finds no room: that message and every later one are not tried, taken or counted, and `kept_at` receives its index (`count` when
    // the run was not stopped); the caller keeps them. `taken[i]` (count entries) is 1 for each message accepted, 0 for one refused
    // (counted) or not tried. Returns the number accepted.
    size_t push_run_without_waiting(const BatchMessage* msgs, const uint32_t* stamps, size_t count, uint8_t* taken, size_t* kept_at)
    {
        size_t kept = count;
        const size_t n = push_batch_impl([] { return 0u; }, stamps, msgs, count, nullptr, &kept, taken);
        if (kept_at) *kept_at = kept;
        return n;
    }
private:
    // push_batch_stamped and push_run_without_waiting. `taken` set: the never-waiting run (stamps given, `stopped_at` set where
    // Wait has no room). Otherwise `stamps` is null and every message is stamped by now() as push_batch_stamped says.
    template <class Now> size_t push_batch_impl(Now&& now, const uint32_t* stamps, const BatchMessage* msgs, size_t count,
        size_t* bytes_accepted, size_t* stopped_at, uint8_t* taken)
    {
        size_t accepted = 0, bytes = 0, run = 0;
        if (stopped_at) *stopped_at = count;
        if (taken) std::memset(taken, 0, count);
        if (count == 0) { if (bytes_accepted) *bytes_accepted = 0; return 0; }
        enter_producer();
        struct Leave { SynthEventBuffer* b; ~Leave() { b->prod_active_.store(false, std::memory_order_release); } } leave{this};
        uint32_t ts = 0;
        bool have_ts = false;
        size_t i = 0;
        // (review fable-wait F2): the rule is read once per pass. When the user leaves Wait while this batch waits, the pass
        // ends there and a fresh pass decides that message and the rest under the new rule (taking the "Drop oldest" lock if needed);
        // they used to be refused one by one as "dropped" under neither rule, releases included.
        for (bool again = true; again;) {
        again = false;
        const WhenFull mode = when_full();
        const bool oldest = drops_oldest(mode), keep_releases = mode == WhenFull::DropOldestNotes;
        std::unique_lock<std::mutex> lk(ring_mutex_, std::defer_lock);
        if (oldest) { make_way_for_consumer(); lk.lock(); }   //
        uint64_t h = head_.load(std::memory_order_relaxed);   // this thread is the only writer of head_
        // Makes the run of messages written so far visible to the consumer (what write() does after every message).
        auto publish = [&] {
            if (run == 0) return;
            head_.store(h, std::memory_order_release);
            bump(queued_, run);
            run = 0;
            std::atomic_thread_fence(std::memory_order_seq_cst);   // pairs with the fence in wait_for_data(), as in write()
            if (consumer_idle_.load(std::memory_order_relaxed)) ring_doorbell(true);
        };
        for (; i < count; ++i) {
            const uint8_t* data = msgs[i].data;
            const size_t length = msgs[i].length;
            if (length == 0 || data == nullptr || (length > kInlineBytes && length > longest_message())) {
                invalid_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const int gate = mode == WhenFull::KeepNoteOffs ? keep_gate(h, data, length) : 0;   //
            if (gate < 0 || (gate == 1 && !end_fits(h))) { bump(dropped_); continue; }
            if (gate == 1) { if (!has_room_at(h, length)) kept_releases_.fetch_add(1, std::memory_order_relaxed); }
            else if (!has_room_at(h, length)) {
                if (oldest) {
                    bool refused = false;
                    // room for the whole rest of the group in one step (see evict_block); the loop below then has nothing
                    // left to do, or handles what the block step leaves (a marker in front, a long message, the batch's own messages).
                    if (length <= kInlineBytes) evict_block(h, msgs + i, count - i, keep_releases);
                    while (!has_room_at(h, length)) {
                        uint64_t t = tail_.load(std::memory_order_relaxed);
                        if (t >= head_.load(std::memory_order_relaxed)) {
                            if (run == 0) { refused = true; break; }
                            publish();   // the oldest waiting message is one of this batch: make it visible before it can be thrown away
                            continue;
                        }
                        const Slot& s = slots_[static_cast<size_t>(t % slot_count_)];
                        if (s.length == 0) {   // a marker first in line (see push_oldest)
                            if (release_behind_marker(data, length, 0, keep_releases) && has_room_at(h, length, reserve_))
                                kept_releases_.fetch_add(1, std::memory_order_relaxed);
                            else refused = true;
                            break;
                        }
                        if (s.length > kInlineBytes) {
                            const uint64_t lt = long_tail_.load(std::memory_order_relaxed);
                            long_tail_.store(lt + long_footprint(lt, s.length), std::memory_order_release);
                        }
                        tail_.store(t + 1, std::memory_order_release);
                        if (t < discard_mark_.load(std::memory_order_acquire)) discard_before_mark(s);
                        else evict_oldest(s, t, keep_releases);   // Drop oldest notes: a song release is owed, not lost
                    }
                    if (refused) { bump(dropped_); continue; }
                } else if (mode == WhenFull::KeepNoteOffs && is_release_message(data, length) && has_room_at(h, length, reserve_)) {
                    kept_releases_.fetch_add(1, std::memory_order_relaxed);
                } else if (mode != WhenFull::Wait) {
                    bump(dropped_);
                    continue;
                } else if (taken) {
                    *stopped_at = i;   // never waits; this one and the rest are kept by the caller (published below)
                    break;
                } else {
                    publish();   // what is written so far must be visible, or nobody can make room
                    bool rule_changed = false;
                    const PushResult waited = wait_for_room(length, &rule_changed);
                    if (rule_changed) { have_ts = false; again = true; break; }   // (F2): message i again, in a fresh pass
                    if (waited == PushResult::Aborted && stopped_at) { *stopped_at = i; break; }   // (see above)
                    if (waited == PushResult::TimedOut) {   // (F7): a release refused by the Wait limit
                        place_timeout_marker(static_cast<uint32_t>(now()), data, length);
                        h = head_.load(std::memory_order_relaxed);   // (the marker, if placed, is published already)
                    }
                    if (waited != PushResult::QueuedAfterWait) continue;   // refused and counted inside
                    have_ts = false;   // stamped when accepted, after the wait
                }
            }
            if (stamps) ts = stamps[i];
            else if (!have_ts) { ts = static_cast<uint32_t>(now()); have_ts = true; }
            store_slot(h, ts, data, length);
            if (mode == WhenFull::KeepNoteOffs) keep_commit(data, length);
            if (taken) taken[i] = 1;
            ++h;
            ++run;
            ++accepted;
            bytes += length;
        }
        publish();
        if (oldest) note_fill(head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_relaxed));
        }
        if (bytes_accepted) *bytes_accepted = bytes;
        return accepted;
    }
public:
    // An in-band marker for the consumer (length 0 in the BufferedEvent, `code` in .marker), for example "reset the
    // synth's own queue here": it keeps its place among the messages and may use a few extra slots beyond the size, so
    // it is never dropped and never waits for the size. False only when even those are full (consumer not running).
    bool push_marker(uint32_t code, uint32_t ts_us = 0)
    {
        enter_producer();
        struct Leave { SynthEventBuffer* b; ~Leave() { b->prod_active_.store(false, std::memory_order_release); } } leave{this};
        const bool oldest = drops_oldest(when_full());
        std::unique_lock<std::mutex> lk(ring_mutex_, std::defer_lock);
        if (oldest) lk.lock();
        const uint64_t h = head_.load(std::memory_order_relaxed), t = tail_.load(std::memory_order_acquire);
        if (h - t >= slot_count_) return false;
        write(ts_us, nullptr, 0, code);
        return true;
    }
    // (review fable-wait F7): Wait must never leave a note sounding. A release (note-off, pedal up, all notes off, all sound
    // off) refused because the Wait limit ran out used to be simply lost unless the sound device was gone. With a code set here, such a
    // refusal puts this marker in the release's own place (it uses the marker slots, so it is never refused for room); the owner's
    // consumer releases every note there. If even the marker slots are full (nothing empties the buffer), take_unplaced_timeout_marker()
    // tells the owner once, to place it later. 0 = off (the default). Set once, before the buffer is used.
    void set_timeout_release_marker(uint32_t code) { timeout_marker_.store(code, std::memory_order_relaxed); }
    bool take_unplaced_timeout_marker()
    {
        return timeout_marker_unplaced_.load(std::memory_order_relaxed) && timeout_marker_unplaced_.exchange(false, std::memory_order_acq_rel);
    }
    // Releases every waiting push (it returns Aborted) and makes pushes that would wait return Aborted at once until
    // resume_waits(). For Stop, Pause, reset and close: the player must never hang on a synth that is going away.
    void abort_waits() { aborting_.store(true); ring_doorbell(true); }
    void resume_waits() { aborting_.store(false); }
    // a message its sender dropped before pushing it (the rest of a System Exclusive message whose earlier piece was
    // refused) is counted as dropped, like a refusal. Producer thread.
    void count_dropped() { bump(dropped_); }
    // The player's reset: everything pushed so far is skipped by the consumer (counted as discarded). Producer thread.
    void discard_pending()
    {
        clear_marks_.store(true, std::memory_order_release);   //
        discard_mark_.store(head_.load(std::memory_order_relaxed), std::memory_order_release);
        ring_doorbell();
    }

    // ---- consumer ---------------------------------------------------------------------------------------------------
    // Hands every waiting message (at most max_events) to f(const BufferedEvent&), oldest first. Returns the count.
    template <class F> size_t drain(F&& f, size_t max_events = SIZE_MAX)
    {
        ConsumerScope scope(*this);
        skip_discarded();
        return drain_until(head_.load(std::memory_order_acquire), std::forward<F>(f), max_events);
    }
    // The audio thread's version: only the messages that were already there when it was called.
    template <class F> size_t drain_snapshot(F&& f, size_t max_events = SIZE_MAX) { return drain(std::forward<F>(f), max_events); }
    // Like drain(), for a synth whose own queue can be full: f returns bool, and false means "the synth
    // cannot take this message now". That message then stays in the buffer, first in line, and the call returns, so a
    // Wait-mode synth loses nothing behind the event buffer (the sender keeps waiting on the event buffer instead).
    template <class F> size_t drain_while(F&& f, size_t max_events = SIZE_MAX) { return drain(std::forward<F>(f), max_events); }
    // True when a message is waiting (consumer).
    bool empty() const { return tail_.load(std::memory_order_relaxed) >= head_.load(std::memory_order_acquire) && owed_n_.load(std::memory_order_acquire) == 0; }

    // ---- consumer idle wait (the separate event thread) --------------------------------------------------------------
    // Sleeps until a message arrives, wake_consumer() is called, or timeout_us passes. Consumer thread.
    void wait_for_data(uint32_t timeout_us)
    {
        if (!empty()) return;
        const uint32_t poll = poll_us_.load(std::memory_order_relaxed);
        if (poll) {   // look again after a short sleep, nobody rings
            if (!stop_consumer_wait_.load()) std::this_thread::sleep_for(std::chrono::microseconds(std::min(poll, timeout_us)));
            return;
        }
        std::unique_lock<std::mutex> lock(bell_mutex_);
        consumer_idle_.store(true);
        std::atomic_thread_fence(std::memory_order_seq_cst);   // the idle flag before the empty check (pairs with write)
        if (empty() && !stop_consumer_wait_.load())
            bell_cv_.wait_for(lock, std::chrono::microseconds(timeout_us),
                              [this] { return !empty() || stop_consumer_wait_.load() || consumer_poked_.load(); });
        consumer_idle_.store(false);
        consumer_poked_.store(false);
    }
    void wake_consumer(bool stop) { stop_consumer_wait_.store(stop); std::lock_guard<std::mutex> lock(bell_mutex_); bell_cv_.notify_all(); }
    // ends one idle wait early without a message (any thread), for a wish the consumer applies when idle (the synth
    // window's "Stop all sound"), so a long idle timeout does not delay it. The flag lasts until the consumer's next wait ends.
    void poke_consumer() { consumer_poked_.store(true); std::lock_guard<std::mutex> lock(bell_mutex_); bell_cv_.notify_all(); }

    // ---- statistics (any thread) --------------------------------------------------------------------------------------
    // The counts since the buffer was opened (stats() shows them minus the baseline of the last live reset).
    SynthEventBufferStats raw_stats() const
    {
        SynthEventBufferStats s;
        s.queued = queued_.load(std::memory_order_relaxed);
        s.waited = waited_.load(std::memory_order_relaxed);
        s.wait_total_us = wait_total_us_.load(std::memory_order_relaxed);
        s.wait_max_us = wait_max_us_.load(std::memory_order_relaxed);
        s.dropped = dropped_.load(std::memory_order_relaxed);
        s.dropped_oldest = dropped_oldest_.load(std::memory_order_relaxed);
        s.kept_releases = kept_releases_.load(std::memory_order_relaxed);
        s.owed_releases = owed_releases_.load(std::memory_order_relaxed);
        s.timed_out = timed_out_.load(std::memory_order_relaxed);
        s.aborted = aborted_.load(std::memory_order_relaxed);
        s.invalid = invalid_.load(std::memory_order_relaxed);
        s.delivered = delivered_.load(std::memory_order_relaxed);
        s.discarded = discarded_.load(std::memory_order_relaxed);
        s.largest_drain = largest_drain_.load(std::memory_order_relaxed);
        const uint64_t h = head_.load(std::memory_order_acquire), t = tail_.load(std::memory_order_acquire);
        s.fill = h > t ? static_cast<uint32_t>(h - t) : 0;
        note_fill(s.fill);
        s.peak_fill = peak_fill_.load(std::memory_order_relaxed);
        s.size = size_.load(std::memory_order_relaxed);
        return s;
    }
    // What the window shows: the raw counts minus the baseline taken by the last reset_statistics_live().
    // Reading these figures takes a lock (base_mutex_): do not call it on an audio thread where a reset (clear) can run at the same time.
    // Android's latency probe (sonivox_route_target.cpp, about line 525) does call it on the audio thread; that is harmless there because
    // Android never clears these figures.
    SynthEventBufferStats stats() const
    {
        SynthEventBufferStats s = raw_stats();
        std::lock_guard<std::mutex> lock(base_mutex_);
        const auto sub = [](uint64_t& v, uint64_t b) { v = v > b ? v - b : 0; };
        sub(s.queued, base_.queued); sub(s.waited, base_.waited); sub(s.wait_total_us, base_.wait_total_us);
        sub(s.dropped, base_.dropped); sub(s.dropped_oldest, base_.dropped_oldest); sub(s.kept_releases, base_.kept_releases);
        sub(s.owed_releases, base_.owed_releases);
        sub(s.timed_out, base_.timed_out); sub(s.aborted, base_.aborted); sub(s.invalid, base_.invalid);
        sub(s.delivered, base_.delivered); sub(s.discarded, base_.discarded);
        return s;
    }
    // "Clear the counters" while playing. Safe from any thread: it changes no counter the audio or sending threads write
    // (they keep counting where they are); it remembers the current counts and stats() shows the difference. The two "most ever"
    // figures and the highest fill restart by a plain store (a concurrent update at worst wins, showing a slightly larger maximum).
    // Nothing is dropped, reordered or waited for.
    void reset_statistics_live()
    {
        const SynthEventBufferStats r = raw_stats();
        {
            std::lock_guard<std::mutex> lock(base_mutex_);
            base_ = r;
        }
        wait_max_us_.store(0, std::memory_order_relaxed);
        largest_drain_.store(0, std::memory_order_relaxed);
        peak_fill_.store(r.fill, std::memory_order_relaxed);
    }
    // Only while neither thread runs: empties the buffer and zeroes the statistics.
    void reset_all()
    {
        clear_marks_.store(true, std::memory_order_release);   //
        const uint64_t h = head_.load();
        tail_.store(h);
        discard_mark_.store(h);
        long_tail_.store(long_head_.load());
        queued_ = waited_ = wait_total_us_ = wait_max_us_ = dropped_ = dropped_oldest_ = kept_releases_ = timed_out_ = aborted_ = invalid_ = 0;
        evicted_live_releases_.store(0, std::memory_order_relaxed);
        evicted_live_records_.store(0, std::memory_order_relaxed);
        discarded_live_records_.store(0, std::memory_order_relaxed);
        owed_clear();
        owed_releases_ = 0;
        delivered_ = discarded_ = largest_drain_ = 0;
        peak_fill_ = 0;
        { std::lock_guard<std::mutex> lock(base_mutex_); base_ = SynthEventBufferStats(); }
        aborting_ = false;
        stop_consumer_wait_ = false;
        timeout_marker_unplaced_ = false;   // (F7): the buffer is empty and the synth starts afresh
    }

private:
    struct Slot {
        uint32_t ts_us;
        uint32_t length;              // > kInlineBytes: the bytes are in the long ring
        uint8_t source;               // BufferedEvent::source (0 or 1)
        uint8_t bytes[kInlineBytes];
    };
    // a message with source 1 (live MIDI In) that is a release and was thrown away to make room: the synth silences the
    // live notes (a lost release must never leave a note hanging). Live messages are short, so they are always inline.
    void note_evicted(const Slot& s)
    {
        if (s.source != 0 && s.length != 0 && s.length <= kInlineBytes && is_release_message(s.bytes, s.length))
            evicted_live_releases_.fetch_add(1, std::memory_order_relaxed);
        // every live record (any kind, any size) thrown away: the synth's count of joined live records in flight goes down.
        if (s.source != 0 && s.length != 0) evicted_live_records_.fetch_add(1, std::memory_order_relaxed);
    }
    // (post-merge review P2-1): Drop the oldest threw away slot `s`, which is before the player's reset mark (the
    // consumer has not skipped it yet). It would have been skipped at the reset anyway, so it counts as discarded, and a live record
    // also in discarded_live_records_ (the consumer's skip_discarded will not see it any more, so it is never counted twice). Without
    // this the owner's count of joined live records waiting never came back to 0. Under ring_mutex_ (Drop-the-oldest modes only).
    void discard_before_mark(const Slot& s)
    {
        if (s.source != 0 && s.length != 0) discarded_live_records_.fetch_add(1, std::memory_order_relaxed);
        discarded_.fetch_add(1, std::memory_order_relaxed);
    }
    std::atomic<uint64_t> evicted_live_releases_{0};
    std::atomic<uint64_t> evicted_live_records_{0};
    std::atomic<uint64_t> discarded_live_records_{0};
public:
    // How many live (source 1) releases were thrown away by Drop the oldest (or lost when a taken message could not be put back).
    uint64_t evicted_live_releases() const { return evicted_live_releases_.load(std::memory_order_relaxed); }
    // All live (source 1) records thrown away the same way (not only releases).
    uint64_t evicted_live_records() const { return evicted_live_records_.load(std::memory_order_relaxed); }
    // (review P3-2, P3-5): live (source 1) records skipped by the player's reset (discard_pending), owed live releases
    // included. Counted by the consumer when it really skips them (or by the producer when Drop the oldest throws one away before the
    // consumer reaches the mark), so a live record pushed after the reset mark is never in it. The
    // owner takes these off its count of joined live records still waiting, instead of setting that count to 0 at the reset.
    uint64_t discarded_live_records() const { return discarded_live_records_.load(std::memory_order_relaxed); }
    // Every live record that left this buffer without being handed over (thrown away to make room, or skipped at a reset).
    uint64_t gone_live_records() const { return evicted_live_records() + discarded_live_records(); }
private:
    // ---- releases owed by Drop the oldest -------------------------------------------------------------------
    // A song (source 0) release (note-off, pedal up, all notes off, all sound off) thrown away to make room in Drop-the-oldest mode
    // is not lost: it is set aside here with its stamp and its place (seq: the ring position it had), and the consumer hands it over
    // before anything newer. Only the oldest waiting message is ever thrown away, so everything still waiting is newer than every
    // owed release: handing the owed ones over first keeps the order exactly, and each plays with its own stamp. One entry per key:
    // a second release of a key that is still owed (everything between the two was thrown away too, so no note of that key started in
    // between) is merged into the first and counted as dropped. So at most 16 x 128 note-offs and 16 x 3 controller releases are owed
    // at once: the store is made with the buffer, never allocates, costs a few writes per thrown-away release and nothing otherwise.
    // If it were ever full (only after the synth refused owed releases many times) a release is dropped and counted as before.
    // Live (source 1) releases keep their own repair (note_evicted: the synth silences the live notes), unless the owner asked for
    // them to be owed too (set_owe_live_releases: the Windows and Linux built-in synth, which have no such repair).
    // The owed_* fields are guarded by ring_mutex_; owed_n_ mirrors the count for a lock-free "anything owed?" look.
    struct OwedSlot { uint64_t seq; Slot slot; };
    static constexpr uint32_t kOwedKeys = kReleaseKeys;
    static constexpr uint32_t kOwedSlots = kOwedKeys + 32;   // room for releases the synth refused and that are put back (drain_claimed)
    static uint32_t owed_key(const uint8_t* d) { return release_key(d); }   // d is a 3-byte release (is_release_message)
    bool owable(const Slot& s) const
    {
        return (s.source == 0 || owe_live_releases_.load(std::memory_order_relaxed)) && s.length == 3 && is_release_message(s.bytes, 3);
    }
    std::atomic<bool> owe_live_releases_{false};
    // a new message that Drop oldest notes keeps in the reserve when a marker first in line stops the oldest from going:
    // a release the rule would have owed had it been thrown away (a song release; a live one only where live releases are owed).
    bool release_behind_marker(const uint8_t* d, size_t n, uint32_t source, bool keep_releases) const
    {
        return keep_releases && (source == 0 || owe_live_releases_.load(std::memory_order_relaxed)) && n == 3 && is_release_message(d, 3);
    }
public:
    // (review P1-1): live (source 1) releases thrown away by "Drop the oldest, keep releases" are owed and played in order,
    // exactly as the song's are, instead of only being counted (evicted_live_releases) for the owner to repair. For an owner that has
    // no repair of its own (the Windows and Linux built-in synth's event buffer); the phone's synth keeps false (it silences the
    // live notes instead). Set once, before the buffer is used.
    void set_owe_live_releases(bool on) { owe_live_releases_.store(on, std::memory_order_relaxed); }
private:
    void owed_publish() { owed_n_.store(owed_size_, std::memory_order_release); }
    // Producer, under ring_mutex_: the oldest waiting message (ring position seq, not discarded) is thrown away to make room.
    // `dropped` (if given) collects the count of messages thrown away for the caller to add in one step.
    void evict_oldest(const Slot& s, uint64_t seq, bool keep_releases, uint64_t* dropped = nullptr)   // keep_releases: Drop oldest notes
    {
        if (keep_releases && owable(s)) {
            const uint32_t k = owed_key(s.bytes);
            if (owed_by_key_[k] == 0 && owed_size_ < kOwedSlots) {
                OwedSlot& o = owed_[(owed_first_ + owed_size_) % kOwedSlots];
                o.seq = seq;
                o.slot = s;
                ++owed_size_;
                ++owed_by_key_[k];
                owed_publish();
                owed_releases_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
        if (dropped) ++*dropped;
        else dropped_oldest_.fetch_add(1, std::memory_order_relaxed);
        note_evicted(s);
    }
    // (profile of 11-23: with Drop oldest and a full buffer the sender threw out one message per message it put in, each
    // time moving the tail and adding to a counter that shares its cache line with the synth thread's delivered count). Producer,
    // under ring_mutex_, when the message at h (rest[0], a short one) finds no room: the oldest waiting messages are thrown away in
    // one step for rest[0] and every following short valid message of the group (each needs exactly one slot), with one move of the
    // tail and one addition to the counter. Exactly the messages the one-by-one loop would throw away, in the same order and with the
    // same rules (each goes through evict_oldest or discard_before_mark, so Drop oldest notes still owes its releases): it stops at a
    // marker (never thrown away; the loop then refuses as before) and at the end of what is published (the loop then publishes the
    // group's own messages before throwing them away, as before). Long messages in the ring are thrown away like short ones.
    void evict_block(uint64_t h, const BatchMessage* rest, size_t n, bool keep_releases)
    {
        size_t k = 0;
        while (k < n && rest[k].data != nullptr && rest[k].length != 0 && rest[k].length <= kInlineBytes) ++k;
        uint64_t t = tail_.load(std::memory_order_relaxed);
        const uint64_t size = size_.load(std::memory_order_relaxed);
        if (h - t + k <= size) return;   // (not called then: rest[0] found no room)
        uint64_t want = h - t + k - size;
        const uint64_t published = head_.load(std::memory_order_relaxed), mark = discard_mark_.load(std::memory_order_acquire);
        const uint64_t first = t;
        uint64_t lt = long_tail_.load(std::memory_order_relaxed), dropped = 0;
        bool long_moved = false;
        for (; want != 0 && t < published; --want, ++t) {
            const Slot& s = slots_[static_cast<size_t>(t % slot_count_)];
            if (s.length == 0) break;
            if (s.length > kInlineBytes) { lt += long_footprint(lt, s.length); long_moved = true; }
            if (t < mark) discard_before_mark(s);
            else evict_oldest(s, t, keep_releases, &dropped);
        }
        if (t == first) return;
        if (long_moved) long_tail_.store(lt, std::memory_order_release);
        tail_.store(t, std::memory_order_release);
        if (dropped != 0) dropped_oldest_.fetch_add(dropped, std::memory_order_relaxed);
    }
    // Consumer, under ring_mutex_: a claimed message the synth refused and that cannot be put back in the ring (the producer moved on).
    // It is older than every owed release (it was claimed while none was owed), so a release goes first in line here.
    bool owe_in_front(const Slot& s, uint64_t seq)
    {
        if (!owable(s) || owed_size_ >= kOwedSlots) return false;
        owed_first_ = (owed_first_ + kOwedSlots - 1) % kOwedSlots;
        owed_[owed_first_].seq = seq;
        owed_[owed_first_].slot = s;
        ++owed_size_;
        ++owed_by_key_[owed_key(s.bytes)];
        owed_publish();
        owed_releases_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    void owed_pop_front()   // under ring_mutex_, owed_size_ > 0
    {
        --owed_by_key_[owed_key(owed_[owed_first_].slot.bytes)];
        owed_first_ = (owed_first_ + 1) % kOwedSlots;
        --owed_size_;
        owed_publish();
    }
    void owed_clear()   // only while neither thread runs
    {
        owed_first_ = owed_size_ = 0;
        std::fill(owed_by_key_.begin(), owed_by_key_.end(), static_cast<uint16_t>(0));
        owed_publish();
    }
    std::vector<OwedSlot> owed_ = std::vector<OwedSlot>(kOwedSlots);
    std::vector<uint16_t> owed_by_key_ = std::vector<uint16_t>(kOwedKeys, 0);
    uint32_t owed_first_ = 0, owed_size_ = 0;
    std::atomic<uint32_t> owed_n_{0};
    std::atomic<uint64_t> owed_releases_{0};

    // A counter that only one thread ever writes (the producer thread for the producer-side statistics): a plain relaxed
    // load and store instead of a locked read-modify-write. Nothing is lost or counted twice because no other thread writes
    // it (reset_all runs only while both threads are stopped); readers (stats) may see a value one message behind.
    static void bump(std::atomic<uint64_t>& c, uint64_t n = 1) { c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
    // The most-queued statistic: a raise-only maximum, taken by the consumer (at the start of a drain and every few messages)
    // and by stats(), in Drop-the-oldest mode also by the producer under its mutex. Several writers, so a compare-exchange;
    // the common case is one relaxed load.
    void note_fill(uint64_t fill) const
    {
        const uint32_t f = static_cast<uint32_t>(fill);
        uint32_t cur = peak_fill_.load(std::memory_order_relaxed);
        while (f > cur && !peak_fill_.compare_exchange_weak(cur, f, std::memory_order_relaxed)) {}
    }

    static size_t round_up_pow2(size_t n) { size_t p = 1024; while (p < n) p <<= 1; return p; }

    // ---- the brief stop of both threads (capacity change, switch of the Drop-the-oldest mode) -------------------------
    // ("Drop newest notes" never leaves a stuck note): the buffer remembers which notes (and which sustain pedals) it has
    // accepted the start of and not yet the end of ("marks", producer side only, one byte per release_key). Every such end is promised a
    // slot: a message that is not itself an end is accepted only while (slots in use) + (marks) + (what it adds) still fit in the size plus
    // the reserve, so the end of a mark always finds room (before this, a flood of ends overflowed the reserve and the ends of notes
    // that had been accepted were dropped: stuck notes). An end whose start was never accepted (dropped) is the ordinary newest-drop.
    // "All sound off" and "all notes off" keep using the plain reserve (a few spare slots are left for them). Cleared (lazily, by the
    // producer) when the rule changes, on discard_pending and on reset_all.
    // Returns 1: an end of a marked thing (accept, it has room); 0: the usual rules; -1: refuse (counted as dropped).
    static bool mark_candidate(const uint8_t* d, size_t n)
    {
        if (n != 3) return false;
        const uint8_t st = d[0] & 0xF0;
        return (st == 0x90 && d[2] != 0) || (st == 0xB0 && d[1] == 64 && d[2] >= 64);
    }
    // how many starts of one key wait for their own end. A pedal has one state: any number of "down" values (a pianist's
    // pedal sends many) end with one "up". They used to be counted like note-ons, so after a while up to half the buffer stayed
    // reserved for ends that never come, and messages were dropped with the buffer half empty.
    static uint8_t mark_limit(const uint8_t* d) { return (d[0] & 0xF0) == 0xB0 ? 1 : 255; }
    // room for a promised end, in the slots themselves: the size may have been made smaller while more waits than it
    // now holds, and the notes accepted before that must still get their ends. The marker slots stay free.
    bool end_fits(uint64_t h) const { return h - tail_.load(std::memory_order_acquire) + kMarkerSlots < slot_count_; }
    int keep_gate(uint64_t h, const uint8_t* d, size_t n)
    {
        if (clear_marks_.exchange(false, std::memory_order_acq_rel)) { std::memset(marks_, 0, sizeof(marks_)); mark_count_ = 0; }
        const bool rel = is_release_message(d, n);
        if (rel && marks_[release_key(d)]) return 1;
        if (rel && n == 3 && (d[0] & 0xF0) == 0xB0 && d[1] != 64) return 0;   // all sound off / all notes off: the plain reserve
        const uint64_t t = tail_.load(std::memory_order_acquire);
        const uint64_t cap = static_cast<uint64_t>(size_.load(std::memory_order_relaxed)) + reserve_;
        const uint32_t spare = std::min<uint32_t>(32u, reserve_ / 4u);
        const uint32_t held = static_cast<uint32_t>(std::min<uint64_t>(mark_count_, cap / 2));   // absurd numbers of held notes never block everything
        uint32_t need = 1;
        if (!rel) {
            need += spare;
            if (mark_candidate(d, n) && marks_[release_key(d)] < mark_limit(d)) need += 1;   // each start of one key counts: two starts need two ends
        }
        return (h - t) + held + need <= cap ? 0 : -1;
    }
    void keep_commit(const uint8_t* d, size_t n)   // after the message was written
    {
        if (n != 3) return;
        if (is_release_message(d, n)) {
            const uint32_t k = release_key(d);
            if (marks_[k]) { --marks_[k]; --mark_count_; }
            if ((d[0] & 0xF0) == 0xB0 && d[1] != 64) {   // all sound off / all notes off ends this channel's notes
                for (uint32_t key = 0; key < 128; ++key) { uint8_t& m = marks_[(d[0] & 15u) * 128u + key]; if (m) { mark_count_ -= m; m = 0; } }
            }
        } else if (mark_candidate(d, n)) {
            const uint32_t k = release_key(d);   // (a note-on's key is channel * 128 + note; a pedal-down's is the pedal key)
            if (marks_[k] < mark_limit(d)) { ++marks_[k]; ++mark_count_; }   // a count, so a key struck twice before its end keeps both ends promised
        }
    }
    void enter_producer()
    {
        for (;;) {
            prod_active_.store(true, std::memory_order_relaxed);
            // Needed: the "I am active" store must be visible before resizing_ is read (store then load of another variable;
            // acquire/release does not order that). Pairs with the seq_cst store and fence in quiesced(), so either the
            // resizer sees this thread active and waits, or this thread sees resizing_ and steps aside.
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (!resizing_.load(std::memory_order_acquire)) return;
            prod_active_.store(false, std::memory_order_release);
            while (resizing_.load(std::memory_order_acquire)) std::this_thread::yield();
        }
    }
    // A waiting producer steps aside while the buffer changes.
    void producer_step_aside()
    {
        if (!resizing_.load(std::memory_order_acquire)) return;
        prod_active_.store(false, std::memory_order_release);
        enter_producer();
    }
    struct ConsumerScope {
        SynthEventBuffer& b;
        explicit ConsumerScope(SynthEventBuffer& buf) : b(buf)
        {
            for (;;) {
                b.cons_active_.store(true, std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (!b.resizing_.load(std::memory_order_acquire)) return;
                b.cons_active_.store(false, std::memory_order_release);
                while (b.resizing_.load(std::memory_order_acquire)) std::this_thread::yield();
            }
        }
        ~ConsumerScope() { b.cons_active_.store(false, std::memory_order_release); }
    };
    template <class F> void quiesced(F&& f)
    {
        std::lock_guard<std::mutex> one(control_mutex_);
        resizing_.store(true, std::memory_order_seq_cst);
        ring_doorbell(true);   // a waiting sender notices and steps aside
        std::atomic_thread_fence(std::memory_order_seq_cst);
        while (prod_active_.load(std::memory_order_acquire) || cons_active_.load(std::memory_order_acquire)) {
            ring_doorbell(true);
            std::this_thread::yield();
        }
        f();
        resizing_.store(false, std::memory_order_release);
    }

    // Bytes a long message of `length` takes when written at ring position `pos`: itself, plus the rest of the ring
    // when it would cross the end (it then starts at 0). Producer and consumer compute the same.
    size_t long_footprint(uint64_t pos, size_t length) const
    {
        const size_t start = static_cast<size_t>(pos) & long_mask_;
        return start + length <= long_ring_.size() ? length : (long_ring_.size() - start) + length;
    }

    // `extra`: slots beyond the size that this message may use (the reserve of releases).
    bool has_room(size_t length, uint32_t extra = 0) const
    {
        const uint64_t h = head_.load(std::memory_order_relaxed), t = tail_.load(std::memory_order_acquire);
        if (h - t >= static_cast<uint64_t>(size_.load(std::memory_order_relaxed)) + extra) return false;
        if (length > kInlineBytes) {
            const uint64_t lh = long_head_.load(std::memory_order_relaxed), lt = long_tail_.load(std::memory_order_acquire);
            if (long_footprint(lh, length) > long_ring_.size() - static_cast<size_t>(lh - lt)) return false;
        }
        return true;
    }

    // has_room() for a producer that has written messages at positions up to `h` (exclusive) that are not published yet.
    bool has_room_at(uint64_t h, size_t length, uint32_t extra = 0) const
    {
        const uint64_t t = tail_.load(std::memory_order_acquire);
        if (h - t >= static_cast<uint64_t>(size_.load(std::memory_order_relaxed)) + extra) return false;
        if (length > kInlineBytes) {
            const uint64_t lh = long_head_.load(std::memory_order_relaxed), lt = long_tail_.load(std::memory_order_acquire);
            if (long_footprint(lh, length) > long_ring_.size() - static_cast<size_t>(lh - lt)) return false;
        }
        return true;
    }
    // The slot at position h, without publishing it (a real message: length > 0).
    void store_slot(uint64_t h, uint32_t ts_us, const uint8_t* data, size_t length)
    {
        Slot& s = slots_[static_cast<size_t>(h % slot_count_)];
        s.ts_us = ts_us;
        s.length = static_cast<uint32_t>(length);
        s.source = 0;
        if (length <= kInlineBytes) {
            std::memcpy(s.bytes, data, length);
        } else {
            const uint64_t lh = long_head_.load(std::memory_order_relaxed);
            const size_t footprint = long_footprint(lh, length);
            const size_t start = footprint == length ? (static_cast<size_t>(lh) & long_mask_) : 0;
            std::memcpy(&long_ring_[start], data, length);
            long_head_.store(lh + footprint, std::memory_order_release);
        }
    }

    void write(uint32_t ts_us, const uint8_t* data, size_t length, uint32_t marker, uint32_t source = 0)
    {
        const uint64_t h = head_.load(std::memory_order_relaxed);
        Slot& s = slots_[static_cast<size_t>(h % slot_count_)];
        s.ts_us = ts_us;
        s.length = static_cast<uint32_t>(length);
        s.source = static_cast<uint8_t>(source);
        if (length == 0) {
            std::memcpy(s.bytes, &marker, sizeof marker);
        } else if (length <= kInlineBytes) {
            std::memcpy(s.bytes, data, length);
        } else {
            const uint64_t lh = long_head_.load(std::memory_order_relaxed);
            const size_t footprint = long_footprint(lh, length);
            const size_t start = footprint == length ? (static_cast<size_t>(lh) & long_mask_) : 0;
            std::memcpy(&long_ring_[start], data, length);
            long_head_.store(lh + footprint, std::memory_order_release);
        }
        head_.store(h + 1, std::memory_order_release);
        if (length) bump(queued_);   // markers are not messages
        // The most-queued statistic is no longer updated here (it cost a read of the consumer's line on every message); the
        // consumer and stats() sample the fill instead (note_fill).
        // Needed: the head store must be visible before the idle flag is read (a store followed by a load of another
        // variable; release/acquire does not order that). Pairs with the fence in wait_for_data(), so either this side
        // sees the flag and rings, or the consumer sees the new head and does not sleep.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (consumer_idle_.load(std::memory_order_relaxed)) ring_doorbell(true);
    }

    // (F7): producer, Wait mode (no "Drop oldest" lock is needed, as in push_marker), right after a message was refused by
    // the Wait limit: if it was a release, the timeout marker goes in its place (see set_timeout_release_marker).
    std::atomic<uint32_t> timeout_marker_{0};
    std::atomic<bool> timeout_marker_unplaced_{false};
    void place_timeout_marker(uint32_t ts_us, const uint8_t* data, size_t length)
    {
        const uint32_t code = timeout_marker_.load(std::memory_order_relaxed);
        if (code == 0 || !is_release_message(data, length)) return;
        const uint64_t h = head_.load(std::memory_order_relaxed), t = tail_.load(std::memory_order_acquire);
        if (h - t >= slot_count_) { timeout_marker_unplaced_.store(true, std::memory_order_release); return; }
        write(ts_us, nullptr, 0, code);
    }

    // Drop the oldest: under ring_mutex_ (the consumer claims messages under it too) the oldest waiting messages are thrown
    // away until the new one fits. A marker or the message the consumer is handing over right now is never thrown away; then
    // the new message is refused instead (rare, and counted as dropped like any other).
    template <class Now> PushResult push_oldest(Now&& now, const uint8_t* data, size_t length, uint32_t source, bool keep_releases)
    {
        make_way_for_consumer();   //
        std::lock_guard<std::mutex> lk(ring_mutex_);
        while (!has_room(length)) {
            const uint64_t t = tail_.load(std::memory_order_relaxed), h = head_.load(std::memory_order_relaxed);
            if (t >= h || slots_[static_cast<size_t>(t % slot_count_)].length == 0) {
                // a marker first in line is never thrown away, so nothing older can go; Drop oldest notes then keeps a
                // release in the reserve (as Drop newest notes does), or a note begun after the marker would be left sounding.
                if (release_behind_marker(data, length, source, keep_releases) && has_room(length, reserve_)) {
                    kept_releases_.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                bump(dropped_);
                return PushResult::Dropped;
            }
            const Slot& s = slots_[static_cast<size_t>(t % slot_count_)];
            if (s.length > kInlineBytes) {
                const uint64_t lt = long_tail_.load(std::memory_order_relaxed);
                long_tail_.store(lt + long_footprint(lt, s.length), std::memory_order_release);
            }
            tail_.store(t + 1, std::memory_order_release);
            if (t < discard_mark_.load(std::memory_order_acquire)) discard_before_mark(s);
            else evict_oldest(s, t, keep_releases);   // Drop oldest notes: a song release is owed, not lost
        }
        write(static_cast<uint32_t>(now()), data, length, 0, source);
        note_fill(head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_relaxed));   // under the mutex: cheap enough here
        return PushResult::Queued;
    }

    // `rule_changed` (review fable-wait F2): when "when full" stops being Wait during the wait, the result is Dropped and,
    // if this is given, it is set true and nothing is counted as dropped: the caller decides the message again under the new rule.
    PushResult wait_for_room(size_t length, bool* rule_changed = nullptr)
    {
        const auto start = std::chrono::steady_clock::now();
        const uint32_t limit_ms = max_wait_ms_.load();
        const bool limited = limit_ms != 0;
        const auto limit = start + std::chrono::milliseconds(limit_ms);
        PushResult result = PushResult::QueuedAfterWait;
        const uint32_t poll = poll_us_.load(std::memory_order_relaxed);
        if (poll) {
            // Look again after a sleep; nobody rings.
            for (;;) {
                producer_step_aside();
                if (aborting_.load()) { result = PushResult::Aborted; break; }
                if (when_full() != WhenFull::Wait) { result = PushResult::Dropped; break; }
                if (has_room(length)) break;
                if (limited && std::chrono::steady_clock::now() >= limit) { result = PushResult::TimedOut; break; }
                std::this_thread::sleep_for(std::chrono::microseconds(poll));
            }
        } else {
            // A short spin first: the event thread usually frees a slot within microseconds. it also ends at once on
            // Stop/Pause (abort) or a switch away from Wait: on a fully loaded PC every yield can hand the processor away for a whole
            // time slice, and 64 of them kept a released sender (or one whose rule became a Drop rule) waiting for up to seconds.
            for (int i = 0; i < 64 && !has_room(length) && !aborting_.load(std::memory_order_relaxed) && when_full() == WhenFull::Wait; ++i)
                std::this_thread::yield();
            // A steady intake with short steps: keep looking (no sleep) so the refill starts the moment the take is done.
            const uint32_t spin = spin_us_.load(std::memory_order_relaxed);
            if (spin) {
                const auto until = start + std::chrono::microseconds(spin);
                while (!has_room(length) && std::chrono::steady_clock::now() < until && !aborting_.load() && when_full() == WhenFull::Wait) {
                    producer_step_aside();
                    std::this_thread::yield();
                }
            }
        }
        if (!poll && !has_room(length)) {
            std::unique_lock<std::mutex> lock(bell_mutex_);
            producer_waiting_.store(true, std::memory_order_seq_cst);
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the flag before the room check (pairs with ring_doorbell)
            for (;;) {
                if (resizing_.load(std::memory_order_acquire)) {
                    lock.unlock();
                    producer_step_aside();
                    lock.lock();
                }
                if (aborting_.load()) { result = PushResult::Aborted; break; }
                if (when_full() != WhenFull::Wait) { result = PushResult::Dropped; break; }   // switched while waiting
                if (has_room(length)) break;
                const auto now = std::chrono::steady_clock::now();
                if (limited && now >= limit) { result = PushResult::TimedOut; break; }
                // The consumer rings after every drain while producer_waiting_ is set; the 2 ms cap only bounds a lost ring.
                const auto nap = now + std::chrono::milliseconds(2);
                bell_cv_.wait_until(lock, limited ? std::min(limit, nap) : nap);
            }
            producer_waiting_.store(false);
        }
        const uint64_t us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
        switch (result) {
        case PushResult::Aborted: aborted_.fetch_add(1, std::memory_order_relaxed); break;
        case PushResult::Dropped:   // only "the rule is no longer Wait" (see rule_changed)
            if (rule_changed) *rule_changed = true;
            else bump(dropped_);
            break;
        case PushResult::TimedOut: timed_out_.fetch_add(1, std::memory_order_relaxed); break;
        default: bump(waited_); break;
        }
        bump(wait_total_us_, us);
        if (us > wait_max_us_.load(std::memory_order_relaxed)) wait_max_us_.store(us, std::memory_order_relaxed);
        return result;
    }

    // `force`: ring even if nobody is flagged as waiting (abort, consumer wake).
    // (12-12): Drop the oldest, a sender that pushes group after group (the player's 64-message groups) re-took ring_mutex_
    // the moment it let it go, so the consumer, asleep in the mutex, hardly ever got its claim in: on a song with 10,501 messages
    // at one moment (many-events-segments.mid, size 4,096) it took 0 to 400 of them while they arrived, against about 10,400 in the
    // lock-free modes, and up to 6,406 of the oldest were thrown away while nothing was late. Now the consumer spins for the mutex
    // (a short wait: the sender holds it for one group) and says so, and the sender steps aside for a moment before it takes the
    // mutex again. Nothing else changes: the same messages, order, stamps and rules; only fewer are dropped when the consumer can keep up.
    void lock_as_consumer(std::unique_lock<std::mutex>& lk)
    {
        if (lk.try_lock()) return;
        consumer_wants_ring_.store(true, std::memory_order_relaxed);
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(kConsumerSpinUs);   // bounded by time too (review 12-12: on one processor 4000 yields could cost milliseconds)
        for (int k = 0; k < kConsumerSpins && !aborting_.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < until; ++k) {
            if (lk.try_lock()) { consumer_wants_ring_.store(false, std::memory_order_relaxed); return; }
            std::this_thread::yield();
        }
        lk.lock();
        consumer_wants_ring_.store(false, std::memory_order_relaxed);
    }
    // Producer, before it takes ring_mutex_: while the consumer is waiting for it, let it go first (bounded: never a real wait).
    void make_way_for_consumer()
    {
        for (int k = 0; k < kMakeWaySpins && consumer_wants_ring_.load(std::memory_order_relaxed); ++k) std::this_thread::yield();
    }
    static constexpr int kConsumerSpins = 4000, kMakeWaySpins = 32, kConsumerSpinUs = 100;

    void ring_doorbell(bool force = false)
    {
        if (!force) {
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the tail store before the flag check (pairs with wait_for_room)
            if (!producer_waiting_.load(std::memory_order_relaxed)) return;
        }
        std::lock_guard<std::mutex> lock(bell_mutex_);
        bell_cv_.notify_all();
    }

    template <class F> static bool call_sink(F&& f, const BufferedEvent& ev)
    {
        if constexpr (std::is_same<decltype(f(ev)), bool>::value) return f(ev);   // false: not taken, stays first in line
        else { f(ev); return true; }
    }
    void note_drain(size_t n, size_t markers)
    {
        if (!n) return;
        delivered_.fetch_add(n - markers, std::memory_order_relaxed);
        if (n > largest_drain_.load(std::memory_order_relaxed)) largest_drain_.store(n, std::memory_order_relaxed);
    }

    template <class F> size_t drain_until(uint64_t head, F&& f, size_t max_events)
    {
        // also while releases owed by Drop the oldest are left (after a switch to another mode), so they go first
        if (drops_oldest(when_full()) || owed_n_.load(std::memory_order_acquire) != 0) return drain_claimed(f, max_events, head);
        uint64_t t = tail_.load(std::memory_order_relaxed);
        uint64_t lt = long_tail_.load(std::memory_order_relaxed);
        size_t n = 0, markers = 0;
        note_fill(head - t);
        while (t < head && n < max_events) {
            const Slot& s = slots_[static_cast<size_t>(t % slot_count_)];
            BufferedEvent ev;
            ev.ts_us = s.ts_us;
            ev.length = s.length;
            ev.source = s.source;
            ev.marker = 0;
            size_t footprint = 0;
            if (s.length == 0) {
                std::memcpy(&ev.marker, s.bytes, sizeof ev.marker);
                ev.bytes = s.bytes;
            } else if (s.length <= kInlineBytes) {
                ev.bytes = s.bytes;
            } else {
                footprint = long_footprint(lt, s.length);
                ev.bytes = &long_ring_[footprint == s.length ? (static_cast<size_t>(lt) & long_mask_) : 0];
            }
            if (!call_sink(f, ev)) break;   // not taken: stays first in line
            if (s.length == 0) ++markers;
            if (footprint) {
                lt += footprint;
                long_tail_.store(lt, std::memory_order_release);
            }
            ++t;
            ++n;
            tail_.store(t, std::memory_order_release);
            // A waiting sender is woken at once: a plain look at its flag after every message (no fence); the one fenced
            // check after the loop covers a sender that registered just after a look (it also has its own 2 ms re-check).
            if (producer_waiting_.load(std::memory_order_relaxed)) ring_doorbell();
            if ((n & 15) == 0) note_fill(head_.load(std::memory_order_relaxed) - t);
        }
        if (n) { note_fill(head_.load(std::memory_order_relaxed) - t); ring_doorbell(); }
        note_drain(n, markers);
        return n;
    }

    // Drop-the-oldest mode: the producer may throw away the oldest message at any moment, so the consumer claims each message
    // under ring_mutex_ (copying it out and moving the tail), then hands the copy over. If the synth cannot take it, it is
    // put back at the front when nothing has moved meanwhile; otherwise it counts as dropped (rare).
    // (fable-report): the take ends at `head`, the end of what was waiting when it began (as in the other modes), so
    // "once per audio block" takes at most what waited (at most the size) even while the sender keeps pushing; messages the sender
    // threw away meanwhile only end the take earlier. Owed releases (older than anything in the ring) still go first.
    template <class F> size_t drain_claimed(F& f, size_t max_events, uint64_t head)
    {
        size_t n = 0, markers = 0;
        while (n < max_events) {
            Slot copy{};   // {}: no "may be used uninitialized" warning (it is always set before use)
            size_t footprint = 0;
            uint64_t t = 0, lt = 0;
            bool owed = false;   // an owed release goes before anything in the ring (it is older)
            size_t run_n = 0;    // short messages claimed together (claimed_)
            // a lock-free look first, so Drop oldest events (which never owes) takes the mutex once per message;
            // a release owed just after this look is caught by the owed_size_ check under the mutex below.
            if (owed_n_.load(std::memory_order_acquire) != 0) {
                std::lock_guard<std::mutex> lk(ring_mutex_);
                if (owed_size_ != 0) {
                    copy = owed_[owed_first_].slot;   // stays owed until the synth has taken it (only this thread removes owed ones)
                    owed = true;
                }
            }
            if (owed) {
                BufferedEvent ev;
                ev.ts_us = copy.ts_us;
                ev.length = copy.length;
                ev.source = copy.source;
                ev.marker = 0;
                ev.bytes = copy.bytes;
                if (!call_sink(f, ev)) break;   // not taken: stays owed, first in line
                {
                    std::lock_guard<std::mutex> lk(ring_mutex_);
                    owed_pop_front();
                }
                ++n;
                continue;
            }
            {
                std::unique_lock<std::mutex> lk(ring_mutex_, std::defer_lock);
                lock_as_consumer(lk);   // the sender lets this claim in (see lock_as_consumer)
                if (owed_size_ != 0) continue;   // the producer owed a release meanwhile: it goes first
                t = tail_.load(std::memory_order_relaxed);
                if (t >= head_.load(std::memory_order_acquire) || t >= head) break;
                copy = slots_[static_cast<size_t>(t % slot_count_)];
                if (copy.length <= kInlineBytes) {
                    // (audit second half; measured on the LG G6: the lock per message, against a sender that
                    // holds the lock for a whole batch, cost the event thread about a quarter of its time in waits): a run of
                    // short messages is claimed under one lock and handed over after it; a long message still goes alone.
                    const uint64_t end = std::min(std::min(head_.load(std::memory_order_acquire), head),
                                                  t + static_cast<uint64_t>(std::min(kClaimRun, max_events - n)));
                    run_n = 0;
                    for (uint64_t u = t; u < end; ++u) {
                        const Slot& s = slots_[static_cast<size_t>(u % slot_count_)];
                        if (s.length > kInlineBytes) break;
                        claimed_[run_n++] = s;
                    }
                    tail_.store(t + run_n, std::memory_order_release);
                    note_fill(head_.load(std::memory_order_relaxed) - t);
                }
                lt = long_tail_.load(std::memory_order_relaxed);
                if (run_n == 0 && copy.length > kInlineBytes) {
                    footprint = long_footprint(lt, copy.length);
                    const size_t start = footprint == copy.length ? (static_cast<size_t>(lt) & long_mask_) : 0;
                    scratch_.assign(long_ring_.begin() + start, long_ring_.begin() + start + copy.length);
                    long_tail_.store(lt + footprint, std::memory_order_release);
                }
                if (run_n == 0) {
                    tail_.store(t + 1, std::memory_order_release);
                    note_fill(head_.load(std::memory_order_relaxed) - t);
                }
            }
            if (run_n != 0) {
                size_t i = 0;
                for (; i < run_n; ++i) {
                    BufferedEvent rev;
                    rev.ts_us = claimed_[i].ts_us;
                    rev.length = claimed_[i].length;
                    rev.source = claimed_[i].source;
                    rev.marker = 0;
                    rev.bytes = claimed_[i].bytes;
                    if (rev.length == 0) std::memcpy(&rev.marker, claimed_[i].bytes, sizeof rev.marker);
                    if (!call_sink(f, rev)) break;
                    if (rev.length == 0) ++markers;
                    ++n;
                    ring_doorbell();
                }
                if (i == run_n) continue;
                // Not taken: the rest of the run goes back to the front when nothing has moved meanwhile (as for one message below);
                // otherwise it counts as dropped, the oldest (Drop oldest notes: a song release is owed, in order, first in line).
                bool restorable;
                {
                    std::lock_guard<std::mutex> lk(ring_mutex_);
                    restorable = tail_.load() == t + run_n && head_.load() - (t + i) < slot_count_;
                    if (restorable) {
                        for (size_t j = i; j < run_n; ++j) slots_[static_cast<size_t>((t + j) % slot_count_)] = claimed_[j];
                        tail_.store(t + i, std::memory_order_release);
                    } else {
                        for (size_t j = run_n; j-- > i;) {
                            if (claimed_[j].length == 0) continue;   // a marker is never thrown away (applied below)
                            if (when_full() != WhenFull::DropOldestNotes || !owe_in_front(claimed_[j], t + j)) {
                                dropped_oldest_.fetch_add(1, std::memory_order_relaxed);
                                note_evicted(claimed_[j]);
                            }
                        }
                    }
                }
                // the reset and all-notes-off markers in the part thrown away are applied now, in their order (the
                // messages before them are gone, everything newer still waits in the ring). They used to be thrown away with the
                // messages and counted as dropped: a "Stop all sound" or the player's reset could be lost (Drop the oldest
                // choices, event thread, the synth's queue full while the sender pushed past the claimed run).
                if (!restorable) {
                    for (size_t j = i + 1; j < run_n; ++j) {
                        if (claimed_[j].length != 0) continue;
                        BufferedEvent rev;
                        rev.ts_us = claimed_[j].ts_us;
                        rev.length = 0;
                        rev.source = claimed_[j].source;
                        rev.marker = 0;
                        rev.bytes = claimed_[j].bytes;
                        std::memcpy(&rev.marker, claimed_[j].bytes, sizeof rev.marker);
                        call_sink(f, rev);
                        ++markers;
                        ++n;
                    }
                }
                break;
            }
            BufferedEvent ev;
            ev.ts_us = copy.ts_us;
            ev.length = copy.length;
            ev.source = copy.source;
            ev.marker = 0;
            ev.bytes = copy.length > kInlineBytes ? scratch_.data() : copy.bytes;
            if (copy.length == 0) std::memcpy(&ev.marker, copy.bytes, sizeof ev.marker);
            if (!call_sink(f, ev)) {
                std::lock_guard<std::mutex> lk(ring_mutex_);
                const bool restorable = tail_.load() == t + 1 && head_.load() - t < slot_count_ &&
                    (footprint == 0 || (long_tail_.load() == lt + footprint && long_head_.load() - lt <= long_ring_.size()));
                if (restorable) {
                    slots_[static_cast<size_t>(t % slot_count_)] = copy;
                    if (footprint) {
                        const size_t start = footprint == copy.length ? (static_cast<size_t>(lt) & long_mask_) : 0;
                        std::memcpy(&long_ring_[start], scratch_.data(), copy.length);
                        long_tail_.store(lt, std::memory_order_release);
                    }
                    tail_.store(t, std::memory_order_release);
                } else if (when_full() != WhenFull::DropOldestNotes || !owe_in_front(copy, t)) {   // Drop oldest notes: a song release is owed (first in line)
                    dropped_oldest_.fetch_add(1, std::memory_order_relaxed);
                    note_evicted(copy);
                }
                break;
            }
            if (copy.length == 0) ++markers;
            ++n;
            ring_doorbell();
        }
        note_drain(n, markers);
        return n;
    }

    void skip_discarded()
    {
        // owed releases from before the reset are skipped too (they are older than the mark; counted as discarded).
        if (owed_n_.load(std::memory_order_acquire) != 0) {
            std::lock_guard<std::mutex> lk(ring_mutex_);
            const uint64_t mark = discard_mark_.load(std::memory_order_acquire);
            while (owed_size_ != 0 && owed_[owed_first_].seq < mark) {
                if (owed_[owed_first_].slot.source != 0) discarded_live_records_.fetch_add(1, std::memory_order_relaxed);
                owed_pop_front();
                discarded_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        std::unique_lock<std::mutex> lk(ring_mutex_, std::defer_lock);
        if (drops_oldest(when_full())) lk.lock();
        const uint64_t mark = discard_mark_.load(std::memory_order_acquire);
        uint64_t t = tail_.load(std::memory_order_relaxed);
        if (t >= mark) return;
        uint64_t lt = long_tail_.load(std::memory_order_relaxed);
        const uint64_t n = mark - t;
        uint64_t live = 0;
        for (; t < mark; ++t) {
            const Slot& s = slots_[static_cast<size_t>(t % slot_count_)];
            if (s.length > kInlineBytes) lt += long_footprint(lt, s.length);
            if (s.source != 0 && s.length != 0) ++live;   // see discarded_live_records()
        }
        if (live != 0) discarded_live_records_.fetch_add(live, std::memory_order_relaxed);
        long_tail_.store(lt, std::memory_order_release);
        tail_.store(mark, std::memory_order_release);
        discarded_.fetch_add(n, std::memory_order_relaxed);
        ring_doorbell();
    }

    // Capacity and storage change only inside quiesced(); both threads read them only inside their scopes.
    uint32_t max_size_ = 1;
    uint32_t reserve_ = 0;
    uint8_t marks_[kReleaseKeys] = {};   // producer side only
    uint32_t mark_count_ = 0;
    std::atomic<bool> clear_marks_{false};
    uint32_t slot_count_ = 0;   // max_size_ + reserve_ + kMarkerSlots (more after a shrink below the fill)
    std::unique_ptr<Slot[]> slots_;
    std::vector<uint8_t> long_ring_;
    const size_t long_mask_;

    // Layout: every group below is written by one thread only and sits on its own cache line(s), so the producer and the
    // consumer do not take the line from each other on every message.
    alignas(64) std::atomic<uint64_t> head_{0};        // producer
    std::atomic<uint64_t> long_head_{0};               // producer
    std::atomic<uint64_t> discard_mark_{0};            // producer
    std::atomic<bool> prod_active_{false};             // producer
    alignas(64) std::atomic<uint64_t> tail_{0};        // consumer (and the producer, in Drop-the-oldest mode, under ring_mutex_)
    std::atomic<uint64_t> long_tail_{0};
    std::atomic<bool> cons_active_{false};             // consumer
    std::atomic<bool> consumer_idle_{false};           // consumer (the producer reads it after every push, next to the tail it reads anyway)

    alignas(64) std::atomic<uint32_t> size_{1};        // changed rarely, read by both
    std::atomic<uint8_t> mode_{static_cast<uint8_t>(WhenFull::Drop)};
    std::atomic<uint32_t> max_wait_ms_{2000};
    std::atomic<uint32_t> poll_us_{0};
    std::atomic<uint32_t> spin_us_{0};
    std::atomic<bool> aborting_{false};
    std::atomic<bool> producer_waiting_{false};
    std::atomic<bool> stop_consumer_wait_{false};
    std::atomic<bool> consumer_poked_{false};   // see poke_consumer()
    std::mutex bell_mutex_;
    std::condition_variable bell_cv_;
    std::mutex ring_mutex_;        // Drop-the-oldest mode only
    std::atomic<bool> consumer_wants_ring_{false};   // the consumer is waiting for ring_mutex_ to claim (lock_as_consumer)
    std::vector<uint8_t> scratch_; // consumer: the claimed long message
    static constexpr size_t kClaimRun = 32;   // at most this many short messages claimed under one lock (drain_claimed)
    Slot claimed_[kClaimRun];                 // consumer: that run
    std::mutex control_mutex_;
    alignas(64) std::atomic<bool> resizing_{false};    // read-mostly

    // Statistics written by the producer thread only (single writer: bump()).
    alignas(64) std::atomic<uint64_t> queued_{0}, waited_{0}, wait_total_us_{0}, wait_max_us_{0};
    std::atomic<uint64_t> dropped_{0}, kept_releases_{0}, timed_out_{0}, aborted_{0}, invalid_{0};
    // Statistics written by the consumer (dropped_oldest_ and discarded_ also by the producer in Drop-the-oldest mode,
    // under ring_mutex_ like the tail they belong to; peak_fill_ by either, see note_fill).
    alignas(64) std::atomic<uint64_t> delivered_{0}, discarded_{0}, dropped_oldest_{0}, largest_drain_{0};
    mutable std::atomic<uint32_t> peak_fill_{0};
    mutable std::mutex base_mutex_;   // guards base_; used only by stats() and reset_statistics_live()
    SynthEventBufferStats base_;      // the counts at the last live reset
};

// The separate event thread: takes messages from the buffer as soon as they arrive and hands them to the synth's own
// input (BASSMIDI's event call, Sonivox's internal timed queue, ...). sink is called on the pump thread only.
class SynthEventPump {
public:
    using Sink = std::function<void(const BufferedEvent&)>;
    SynthEventPump() {}
    ~SynthEventPump() { stop(); }
    // idle_timeout_us: how long the thread sleeps at most when the buffer is empty (it is woken earlier by a push).
    void start(SynthEventBuffer& buffer, Sink sink, uint32_t idle_timeout_us = 1000)
    {
        stop();
        buffer_ = &buffer;
        sink_ = std::move(sink);
        running_.store(true);
        buffer.wake_consumer(false);
        thread_ = std::thread([this, idle_timeout_us] {
            while (running_.load(std::memory_order_relaxed)) {
                if (buffer_->drain(sink_) == 0) buffer_->wait_for_data(idle_timeout_us);
            }
            buffer_->drain(sink_);   // what is left at stop is still delivered
        });
    }
    void stop()
    {
        if (!thread_.joinable()) return;
        running_.store(false);
        buffer_->wake_consumer(true);
        thread_.join();
        buffer_->wake_consumer(false);
    }
    bool running() const { return thread_.joinable(); }

private:
    SynthEventBuffer* buffer_ = nullptr;
    Sink sink_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

// Plain-language names for statistics and settings text.
const char* when_full_name(WhenFull w);
const char* thread_mode_name(EventThreadMode m);
const char* push_result_name(PushResult r);
// One line for a synth's statistics block, e.g.
// "Event buffer: 37 of 64 waiting (peak 64); waited 1,204 times (longest 12.4 ms); refused 0".
std::string describe(const SynthEventBufferStats& s, WhenFull mode);

// ---- sizes, memory and the steady timer (synth_event_buffer.cpp) ---------------------------------------------------
// Memory one buffer of `size` messages takes: slots (with the release reserve and the marker slots) plus the long-message ring.
// "About": the long-message room is a fixed 128 KB.
uint64_t event_buffer_memory_bytes(uint32_t size);
// Installed memory in bytes (0 = unknown). 32-bit builds cap the buffer at 64 MB whatever the memory.
uint64_t installed_ram_bytes();
// bytes this process can still allocate now (0 = unknown): on Windows the smaller of the free address
// space and the free memory plus page file (GlobalMemoryStatusEx; GlobalMemoryStatus before Windows 2000).
int64_t free_memory_for_loading();
// The largest size the panel accepts on a computer with `ram` bytes (0 = unknown, then 4 GB is assumed): a quarter of the
// memory, and 64 MB on 32-bit builds. One number for the label and the message.
uint32_t max_event_buffer_size(uint64_t ram);
uint32_t max_event_buffer_size();   // this computer
// "12 B", "48 kB", "64 MB", "1.5 GB" (decimal-free below a megabyte).
std::string format_bytes(uint64_t bytes);
std::string group_digits(uint64_t n);
// What the panel says about a typed size.
struct SizeVerdict {
    enum Level { Ok, Warn, Refuse };
    Level level = Ok;
    uint32_t size = 0;           // the parsed value (0 when refused as not a number)
    uint64_t memory_bytes = 0;
    std::string memory_text;     // "about 64 kB"
    std::string text;            // one plain sentence ("" when nothing needs saying)
    bool applicable() const { return level != Refuse; }
};
SizeVerdict judge_event_buffer_size(const std::string& typed, uint64_t ram);
SizeVerdict judge_event_buffer_size(const std::string& typed);   // this computer
// Sleeps until the steady-clock moment (microseconds since the clock's epoch) with a precise timer, not the operating
// system's tick: a high-resolution timer for most of the wait, a short spin for the rest.
uint64_t precise_clock_us();
void precise_wait_until_us(uint64_t target_us);

} // namespace output
} // namespace midibn

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
