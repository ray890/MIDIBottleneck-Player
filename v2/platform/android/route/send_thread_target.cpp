// the sending thread of one output. See send_thread_target.h.
#include "send_thread_target.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>

#if defined(__linux__)
#include <pthread.h>
#include <sys/resource.h>
#endif

namespace midibn {
namespace android {

const char* const kStuckWriteText =
    "The MIDI device stopped taking messages for 2 seconds. It may have been switched off or gone out of reach. Choose the output again.";

namespace {

enum Kind { kWrite, kWriteLive, kDiscard, kOpen, kClose };
typedef std::chrono::steady_clock Clock;

std::atomic<bool> g_stallPending(false);
std::atomic<uint64_t> g_stalls(0);
std::atomic<bool> g_recoverPending(false);
std::atomic<uint64_t> g_recoveries(0);

// What the device has been given, per channel and key, and which releases it is still owed (see send_thread_target.h).
// Guarded by the State mutex.
struct Keys {
    uint8_t on[16][128];      // 1 = a note-on went to the device and no note-off since
    uint8_t owed[16][128];    // 1 = a note-off for a sounding key was refused or dropped: to be sent on recovery
    bool sus[16];             // the sustain pedal is down at the device
    bool owedSus[16];         // a pedal-up for a pedal that is down was refused or dropped
    bool any;                 // something is owed
    Keys() { reset(); }
    void reset() { std::memset(on, 0, sizeof on); std::memset(owed, 0, sizeof owed); std::memset(sus, 0, sizeof sus); std::memset(owedSus, 0, sizeof owedSus); any = false; }
};

// Walks the channel messages of one write (running status; system exclusive and real-time bytes skipped).
template <class F> void each_message(const uint8_t* d, size_t n, F f)
{
    uint8_t status = 0;
    size_t i = 0;
    while (i < n) {
        const uint8_t b = d[i];
        if (b >= 0xF8) { ++i; continue; }
        if (b == 0xF0) { while (i < n && d[i] != 0xF7) ++i; ++i; status = 0; continue; }
        if (b >= 0xF0) { status = 0; ++i; continue; }
        if (b >= 0x80) { status = b; ++i; }
        else if (status == 0) { ++i; continue; }
        const unsigned type = status & 0xF0u;
        const size_t len = (type == 0xC0 || type == 0xD0) ? 1 : 2;
        if (i + len > n) break;
        f(status, d[i], len == 2 ? d[i + 1] : uint8_t(0));
        i += len;
    }
}

// The messages are going to the device now (or went with a write that returned): record what it has.
void keys_delivered(Keys& k, const uint8_t* d, size_t n)
{
    each_message(d, n, [&k](uint8_t st, uint8_t a, uint8_t b) {
        const unsigned type = st & 0xF0u, ch = st & 0x0Fu;
        if (type == 0x90 && b > 0) { k.on[ch][a & 127] = 1; k.owed[ch][a & 127] = 0; }
        else if (type == 0x80 || type == 0x90) { k.on[ch][a & 127] = 0; k.owed[ch][a & 127] = 0; }
        else if (type == 0xB0) {
            if (a == 64) { k.sus[ch] = b >= 64; k.owedSus[ch] = false; }
            else if (a == 120 || a == 123) { std::memset(k.on[ch], 0, 128); std::memset(k.owed[ch], 0, 128); }
            else if (a == 121) k.sus[ch] = false;
        }
    });
}

// The messages were refused or dropped: remember the releases the device is owed for keys it holds.
void keys_refused(Keys& k, const uint8_t* d, size_t n)
{
    each_message(d, n, [&k](uint8_t st, uint8_t a, uint8_t b) {
        const unsigned type = st & 0xF0u, ch = st & 0x0Fu;
        if (type == 0x80 || (type == 0x90 && b == 0)) {
            if (k.on[ch][a & 127]) { k.owed[ch][a & 127] = 1; k.any = true; }
        } else if (type == 0xB0) {
            if (a == 64) {
                if (b < 64) { if (k.sus[ch]) { k.owedSus[ch] = true; k.any = true; } }
                else k.owedSus[ch] = false;
            } else if (a == 120 || a == 123) {
                for (int key = 0; key < 128; ++key) if (k.on[ch][key]) { k.owed[ch][key] = 1; k.any = true; }
            }
        }
    });
}

// The owed releases as messages (note-offs first, then pedal-ups), in channel and key order; clears what is owed.
void keys_take_owed(Keys& k, std::vector<uint8_t>& out)
{
    out.clear();
    for (int ch = 0; ch < 16; ++ch)
        for (int key = 0; key < 128; ++key) {
            if (k.owed[ch][key] && k.on[ch][key]) { out.push_back(uint8_t(0x80 | ch)); out.push_back(uint8_t(key)); out.push_back(0); }
            k.owed[ch][key] = 0;
        }
    for (int ch = 0; ch < 16; ++ch) {
        if (k.owedSus[ch] && k.sus[ch]) { out.push_back(uint8_t(0xB0 | ch)); out.push_back(64); out.push_back(0); }
        k.owedSus[ch] = false;
    }
    k.any = false;
}

// The caller's priority (nice value), so the sending thread runs as urgently as the thread whose messages it sends (the
// engine's worker is raised a little on Android). Read again every 256 calls; one system call then, none otherwise.
int caller_nice()
{
#if defined(__linux__)
    thread_local int cached = INT_MIN;
    thread_local unsigned calls = 0;
    if (cached == INT_MIN || (++calls & 255u) == 0) {
        errno = 0;
        const int n = ::getpriority(PRIO_PROCESS, 0);
        cached = errno == 0 ? n : 0;
    }
    return cached;
#else
    return 0;
#endif
}

} // namespace

bool take_send_stall() { return g_stallPending.exchange(false, std::memory_order_acq_rel); }
void clear_send_stall() { g_stallPending.store(false, std::memory_order_release); g_recoverPending.store(false, std::memory_order_release); }
bool take_send_recovery() { return g_recoverPending.exchange(false, std::memory_order_acq_rel); }
uint64_t send_recovery_count() { return g_recoveries.load(std::memory_order_acquire); }
uint64_t send_stall_count() { return g_stalls.load(std::memory_order_acquire); }

struct SendThreadTarget::State {
    struct Slot {
        int kind = kWrite;
        std::vector<uint8_t> bytes;
        uint32_t device = 0;
        int nice = 0;
        bool handed = false;   // the caller was told "sent" without waiting (Stop): kept when the output recovers
        bool skip = false;     // answered "refused" while the output was lost: not sent
    };
    std::mutex m;
    std::condition_variable work;   // the sending thread waits here for commands
    std::condition_variable done;   // callers wait here for their command
    std::unique_ptr<RouteTarget> inner;
    std::vector<Slot> ring;
    size_t head = 0, count = 0;
    uint64_t submitted = 0, completed = 0;
    bool busy = false;              // a command is inside the real target now
    Clock::time_point busySince;
    bool threadIdle = false;
    int waiters = 0;
    bool released = false;          // release_sender .. resume_sender: no caller waits
    std::atomic<bool> lost{false};
    bool releaseRequested = false, threadDone = false;
    bool failPending = false;       // a command failed; the next caller that waits for its own command reports it
    std::string failError;
    std::atomic<bool> isOpen{false};
    uint64_t refused = 0, dropped = 0;
    Clock::duration limit;
    Keys keys;
    uint64_t releasesSent = 0;      // owed releases sent after a stall (tests)
    uint64_t refusedFrom = 1, refusedTo = 0;   // the commands (by sequence number) refused while the last stall lasted

    bool stuck(Clock::time_point now) const { return busy && now - busySince >= limit; }
    void mark_lost(bool report = true)   // report = false: the output is being let go, nobody asks about it any more
    {
        if (lost.load(std::memory_order_relaxed)) return;
        lost.store(true, std::memory_order_release);
        g_stalls.fetch_add(1, std::memory_order_acq_rel);
        g_recoverPending.store(false, std::memory_order_release);
        if (report) g_stallPending.store(true, std::memory_order_release);
        done.notify_all();
    }
    // One bounded wait of a caller (lock held): until the thread reports progress, or the command inside the target has
    // been there for the limit (then the output is lost).
    void wait_once(std::unique_lock<std::mutex>& lk, Clock::time_point cap = Clock::time_point::max())
    {
        Clock::time_point deadline = busy ? busySince + limit : Clock::now() + limit;
        if (cap < deadline) deadline = cap;
        ++waiters;
        done.wait_until(lk, deadline);
        --waiters;
        if (stuck(Clock::now())) mark_lost(cap == Clock::time_point::max());
    }
};

static void send_thread_main(std::shared_ptr<SendThreadTarget::State> s)
{
#if defined(__linux__)
    ::pthread_setname_np(::pthread_self(), "midibn-send");
    errno = 0;
    int myNice = ::getpriority(PRIO_PROCESS, 0);
    if (errno != 0) myNice = 0;
#endif
    std::unique_lock<std::mutex> lk(s->m);
    std::vector<uint8_t> owedBytes;
    // Sends the releases the device is owed (lock held on entry and exit). True when nothing is owed any more.
    // While the output is lost, callers are refused and may add to what is owed, so this runs until nothing is left.
    auto flush_owed = [&]() -> bool {
        while (s->keys.any) {
            keys_take_owed(s->keys, owedBytes);
            if (owedBytes.empty()) break;
            keys_delivered(s->keys, owedBytes.data(), owedBytes.size());
            s->busy = true;
            s->busySince = Clock::now();
            lk.unlock();
            bool ok = true;
            std::string error;
            for (size_t at = 0; ok && at < owedBytes.size(); at += 300)
                ok = s->inner->write(owedBytes.data() + at, std::min<size_t>(300, owedBytes.size() - at), error);
            lk.lock();
            s->busy = false;
            if (!ok) return false;
            s->releasesSent += owedBytes.size() / 3;
        }
        return true;
    };
    for (;;) {
        while (s->count == 0 && !s->releaseRequested) {
            s->threadIdle = true;
            s->work.wait(lk);
        }
        s->threadIdle = false;
        if (s->count == 0) break;   // release asked for and every queued command done
        if (s->keys.any && !s->lost.load(std::memory_order_relaxed) && !s->releaseRequested && !flush_owed()) {
            s->failPending = true;   // releases dropped while the queue was full: sent first, before the next command
            s->failError = "MIDI messages could not be sent to the device.";
        }
        SendThreadTarget::State::Slot& slot = s->ring[s->head];   // stays put: the slot counts as used until popped
        bool ok = true, recovered = false;
        std::string error;
        if (slot.skip) {
            // refused while the output was lost: not sent
        } else if (!s->lost.load(std::memory_order_relaxed)) {   // once lost, queued commands are dropped (the device is gone)
            if (slot.kind == kWrite || slot.kind == kWriteLive) keys_delivered(s->keys, slot.bytes.data(), slot.bytes.size());
            else if (slot.kind == kOpen || slot.kind == kClose) s->keys.reset();
            s->busy = true;
            s->busySince = Clock::now();
            lk.unlock();
#if defined(__linux__)
            if (slot.nice != myNice && ::setpriority(PRIO_PROCESS, 0, slot.nice) == 0) myNice = slot.nice;
#endif
            RouteTarget& t = *s->inner;
            switch (slot.kind) {
            case kWrite: ok = t.write(slot.bytes.data(), slot.bytes.size(), error); break;
            case kWriteLive: ok = t.write_live(slot.bytes.data(), slot.bytes.size(), error); break;
            case kDiscard: t.discard_pending(); break;
            case kOpen: ok = t.open(slot.device, error); break;
            case kClose: t.close(); break;
            }
            const bool open = t.is_open();
            lk.lock();
            s->busy = false;
            s->isOpen.store(open, std::memory_order_release);
            if (!ok) {
                s->failPending = true;
                s->failError = error.empty() ? "MIDI messages could not be sent to the device." : error;
            } else if (s->lost.load(std::memory_order_relaxed)) {
#ifndef MIDIBN_BTSTUCK_NORECOVER   // test switch: the recovery undone
                recovered = true;   // the write that stayed stuck came back successfully
#endif
            }
        } else if (slot.kind == kWrite || slot.kind == kWriteLive) {
            keys_refused(s->keys, slot.bytes.data(), slot.bytes.size());
        }
        s->head = (s->head + 1) % s->ring.size();
        --s->count;
        ++s->completed;
        if (recovered) {
            // The commands queued behind the stuck write were answered "refused" to their callers: they are not sent and
            // their releases are owed. Commands handed over without a wait (Stop's all-notes-off) stay and go out in order.
            s->refusedFrom = s->completed + 1;
            s->refusedTo = s->submitted;
            for (size_t i = 0; i < s->count; ++i) {
                SendThreadTarget::State::Slot& q = s->ring[(s->head + i) % s->ring.size()];
                if (q.handed) continue;
                q.skip = true;
                if (q.kind == kWrite || q.kind == kWriteLive) keys_refused(s->keys, q.bytes.data(), q.bytes.size());
            }
            // Only the owed releases go first (callers are still refused meanwhile, so nothing can overtake them); then
            // the output is usable again.
            if (flush_owed() && s->lost.load(std::memory_order_relaxed)) {
                s->lost.store(false, std::memory_order_release);
                g_recoveries.fetch_add(1, std::memory_order_acq_rel);
                g_recoverPending.store(true, std::memory_order_release);
            }
        }
        if (s->waiters) s->done.notify_all();
    }
    lk.unlock();
    s->inner->release();   // after every write has returned: never under a write
    s->isOpen.store(false, std::memory_order_release);
    lk.lock();
    s->threadDone = true;
    s->done.notify_all();
}

SendThreadTarget::SendThreadTarget(std::unique_ptr<RouteTarget> inner, int limit_ms, size_t queue_slots)
    : state_(std::make_shared<State>())
{
    name_ = inner->name();
    devices_ = inner->devices();
    describe_ = inner->describe();
    if (queue_slots < 2) queue_slots = 2;
    state_->ring.resize(queue_slots);
    for (size_t i = 0; i < queue_slots; ++i) state_->ring[i].bytes.reserve(kMaxRouteWrite + 16);
    state_->limit = std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(limit_ms));
    state_->isOpen.store(inner->is_open());
    state_->inner = std::move(inner);
    thread_ = std::thread(send_thread_main, state_);
}

SendThreadTarget::~SendThreadTarget() { release(); }

bool SendThreadTarget::submit(int kind, const uint8_t* data, size_t length, uint32_t device_id, std::string& error)
{
    const int nice = caller_nice();
    State& s = *state_;
    std::unique_lock<std::mutex> lk(s.m);
    if (s.busy && s.stuck(Clock::now())) s.mark_lost();
    for (;;) {
        if (s.lost.load(std::memory_order_relaxed)) {
            ++s.refused;
            if (kind == kWrite || kind == kWriteLive) keys_refused(s.keys, data, length);   // its releases are owed to the device
            error = kStuckWriteText;
            return false;
        }
        if (s.releaseRequested) { error = "The MIDI output is closed."; return false; }
        if (s.count < s.ring.size()) break;
        if (s.released) {   // stopping with a stuck device: nothing waits
            ++s.dropped;
            if (kind == kWrite || kind == kWriteLive) keys_refused(s.keys, data, length);
            return true;
        }
        s.wait_once(lk);
    }
    State::Slot& slot = s.ring[(s.head + s.count) % s.ring.size()];
    slot.kind = kind;
    slot.bytes.assign(data, data + length);   // within the reserved size: no allocation
    slot.device = device_id;
    slot.nice = nice;
    slot.handed = false;
    slot.skip = false;
    ++s.count;
    const uint64_t seq = ++s.submitted;
    if (s.threadIdle) s.work.notify_one();
    if (s.released) { slot.handed = true; return true; }   // handed over; Stop does not wait for a device
    while (s.completed < seq) {
        if (s.released) { slot.handed = true; return true; }
        if (s.lost.load(std::memory_order_relaxed)) { error = kStuckWriteText; return false; }
        s.wait_once(lk);
    }
    if (seq >= s.refusedFrom && seq <= s.refusedTo) { ++s.refused; error = kStuckWriteText; return false; }   // refused during a stall that has ended
    if (s.failPending) {
        s.failPending = false;
        error = s.failError;
        return false;
    }
    return true;
}

bool SendThreadTarget::open(uint32_t device_id, std::string& error) { return submit(kOpen, nullptr, 0, device_id, error); }
void SendThreadTarget::close() { std::string e; submit(kClose, nullptr, 0, 0, e); }
void SendThreadTarget::discard_pending() { std::string e; submit(kDiscard, nullptr, 0, 0, e); }
bool SendThreadTarget::write(const uint8_t* data, size_t length, std::string& error) { return submit(kWrite, data, length, 0, error); }
bool SendThreadTarget::write_live(const uint8_t* data, size_t length, std::string& error) { return submit(kWriteLive, data, length, 0, error); }

bool SendThreadTarget::is_open() const
{
    return state_->isOpen.load(std::memory_order_acquire) && !state_->lost.load(std::memory_order_acquire);
}

void SendThreadTarget::release()
{
    if (!thread_.joinable()) return;   // released already
    State& s = *state_;
    std::unique_lock<std::mutex> lk(s.m);
    s.releaseRequested = true;
    if (s.threadIdle) s.work.notify_one();
    // the queued commands (the stop's all-notes-off) go out first; the wait is at most half a second (like BatchingOutput's
    // close), then the thread finishes the queue and the release alone
    const Clock::duration most = std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(500));
    const Clock::time_point end = Clock::now() + (s.limit < most ? s.limit : most);
    while (!s.threadDone && !s.lost.load(std::memory_order_relaxed) && Clock::now() < end) s.wait_once(lk, end);
    const bool finished = s.threadDone;
    lk.unlock();
    if (finished) thread_.join();
    else thread_.detach();   // a write is stuck: the thread releases the target itself when it returns, then ends
}

void SendThreadTarget::release_sender()
{
    {
        std::lock_guard<std::mutex> lk(state_->m);
        state_->released = true;
        state_->done.notify_all();
    }
    state_->inner->release_sender();   // for any thread by contract
}

void SendThreadTarget::resume_sender()
{
    {
        std::lock_guard<std::mutex> lk(state_->m);
        state_->released = false;
    }
    state_->inner->resume_sender();
}

bool SendThreadTarget::lost() const { return state_->lost.load(std::memory_order_acquire); }
uint64_t SendThreadTarget::refused() const { std::lock_guard<std::mutex> lk(state_->m); return state_->refused; }
uint64_t SendThreadTarget::dropped() const { std::lock_guard<std::mutex> lk(state_->m); return state_->dropped; }
uint64_t SendThreadTarget::releases_sent() const { std::lock_guard<std::mutex> lk(state_->m); return state_->releasesSent; }

} // namespace android
} // namespace midibn
