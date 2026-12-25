// Android MIDI output, shared part of both routes (Milestone 8, U12; ARCHITECTURE.md section 4).
//
// BatchingOutput is the midibn::platform::MidiOutput the engine talks to on Android. It turns every message into raw
// MIDI bytes, collects the bytes of one engine burst (begin_send_batch .. end_send_batch) in a native buffer and hands
// the whole buffer to a RouteTarget with ONE write. A RouteTarget is the last hop:
//   * AMidiRouteTarget (amidi_route_target.cpp, "modern" flavor): AMidiInputPort_send from C++.
//   * JavaRouteTarget (java_route_target.cpp, "android6" flavor): one JNI call to MidiRoute.sendBytes, which does one
//     MidiInputPort.send of the whole buffer.
//   * FakeRouteTarget (fake_route_target.h): records the writes; used by the tests.
// One thread sends at a time (the MidiOutput contract), except set_lost(), which any thread may call, and release_target(),
// which the Java side may call from another thread while the engine is sending: every entry that touches the
// buffer, the open state or the target takes one small lock (uncontended while one thread works; a close from another
// thread waits for the send in progress, so it can never land in the middle of a write).
#pragma once

#include "midibn/midi_output.h"
#include "midibn/sysex_assembler.h"
#include "send_gate.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace android {

// Largest single write handed to a target. A MIDI port takes about 1015 bytes per packet; whole messages are never
// split, a long SysEx message is cut into pieces of this size.
const size_t kMaxRouteWrite = 1000;

// Packed short message (status | data1 << 8 | data2 << 16) to raw bytes. Returns the byte count (1 to 3), or 0 when the
// value is not a sendable message (not a status byte, or F0, F4, F5, F7, F9, FD which are not short messages).
size_t encode_short_message(uint32_t packed, uint8_t out[3]);

// Write trace: a small lock-free ring of the latest writes to the device (bytes, time inside the write, result),
// for the overload investigation. Off by default; while off a write costs one relaxed atomic load. The Java side reads it
// (RouteNative.traceSnapshot) and dumps it to logcat with tag "MIDIBN-route". Times are CLOCK_MONOTONIC nanoseconds, the
// same clock as Java's System.nanoTime.
struct WriteTraceRecord {
    int route;          // 0 = Java route, 1 = native (AMidi) route
    int64_t start_ns;
    int64_t duration_ns;
    int bytes;
    int result;         // bytes written, or -1 on failure
};
void write_trace_enable(bool on);   // also clears the ring when turned on
bool write_trace_enabled();
void write_trace_record(const WriteTraceRecord& record);
std::vector<WriteTraceRecord> write_trace_snapshot();   // oldest first

// set once by the player (player_jni.cpp): true while the calling thread is sending live MIDI In (midibn::app::live_send_active).
void set_route_live_send_query(bool (*query)());

class RouteTarget {
public:
    virtual ~RouteTarget() {}
    virtual const char* name() const = 0;
    // The devices this route can open, as far as native code knows them (may be empty).
    virtual std::vector<platform::OutputDeviceInfo> devices() const { return std::vector<platform::OutputDeviceInfo>(); }
    // Called by MidiOutput::open. A target whose device was opened on the Java side returns true when it is attached.
    virtual bool open(uint32_t device_id, std::string& error) = 0;
    virtual void close() = 0;
    // Gives back everything the target holds for good: the device and its port. close() above is the engine
    // closing its output and may leave the device attached; release() is the Java side detaching it, and it must work
    // however many owners still hold the output object (the player's RoutedOutput keeps one). Safe to call twice.
    virtual void release() {}
    virtual bool is_open() const = 0;
    // One write of whole messages (or a piece of a SysEx message), at most kMaxRouteWrite bytes. False on failure with
    // the plain-sentence reason in `error`.
    virtual bool write(const uint8_t* data, size_t length, std::string& error) = 0;
    // the same for live MIDI In messages (the engine is inside a live send). A target that has a separate
    // connection for live playing (the BASSMIDI Synth companion's Port 2) writes there; the default is an ordinary write.
    virtual bool write_live(const uint8_t* data, size_t length, std::string& error) { return write(data, length, error); }
    // MidiOutput::reset: discard what the device side has queued, if the platform can (may do nothing).
    virtual void discard_pending() {}
    // the engine is stopping or pausing: a sender blocked inside this target (the built-in synth's event buffer in Wait
    // mode) must come back now / may block again when playing resumes. Default: nothing blocks.
    virtual void release_sender() {}
    virtual void resume_sender() {}
    virtual std::string describe() const { return std::string(); }
};

class BatchingOutput : public platform::MidiOutput, public std::enable_shared_from_this<BatchingOutput> {
public:
    explicit BatchingOutput(std::unique_ptr<RouteTarget> target);

    const char* backend_name() const override { return target_->name(); }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return target_->devices(); }
    platform::OutputStatus open(uint32_t device_id) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_; }
    platform::OutputStatus send_short(uint32_t packed) override;
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override;
    // (project decision of 12-10; as an earlier change on Windows): the engine's group hand-over. Every Android route (the built-in Sonivox and FM
    // synths, the Java and AMidi MIDI out routes, the BASSMIDI Synth companion) is sent to through this output, which already
    // collects the bytes of a burst into one write; the group form takes the lock, the live question and the close-request
    // check once per group instead of once per message. Each message is handled exactly as try_send_short would (same bytes,
    // same writes at the same places, same failures). A close asked for by release_target while a group runs ends the group
    // early (processed < count), so the engine sends the rest one by one and the close gets the lock between them, as before.
    // No refused mark is needed: the targets keep what Stop or Pause refused themselves (take_refused_on_release stays false).
    bool takes_short_groups() const override { return true; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override;
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    platform::OutputStatus reset() override;
    platform::OutputStatus panic() override;
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string& path_utf8) override { sourceFile_ = path_utf8; }
    std::string path_description() const override;
    void begin_send_batch() override { OutputLock guard(*this); inBatch_ = true; }
    void end_send_batch() override;
    // also the companion send gate (Stop, Pause, seek, close end its wait and keep it open until resumed)
    void release_blocked_sender() override;
    void resume_blocked_sender() override;

    // Detach: close and release the device and its port NOW, whoever still holds this object. The bug it
    // fixes: an AMidi port was freed only when the last owner dropped the object, and the player's RoutedOutput kept one
    // after the route was closed, so a later open of the same input port failed with -10000 for good.
    // a sender blocked in the send gate or the target is released first, then close and release run under the
    // lock, after any send in progress, so a port is never closed while a write is inside it.
    // the wait for the lock is at most kCloseWaitMs. Over that (a write stuck in a full AMidi socket), the call
    // returns false without closing: it has left a "close requested" mark, and the sending thread closes and releases the
    // target itself as soon as its write returns, still under the lock (honor_close_request). Returns true when it closed here.
    // The caller's own shared_ptr may be dropped at once: the sending thread's owner (the engine's output) keeps the object alive.
    // The gate is only released for the wait going on now (release()), not switched off until the next Play or Pause: a late
    // close must not leave the Wait-mode back-pressure off for the rest of the playback (P3-1).
    bool release_target() {
        closeRequested_.store(true, std::memory_order_release);
        SendGate::get().release();
        target_->release_sender();
        std::unique_lock<std::recursive_mutex> guard(lock_, std::defer_lock);
        // try_lock in 1 ms steps: a timed wait on a recursive mutex is not tracked by ThreadSanitizer (false reports)
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(kCloseWaitMs));   // the cast keeps the constant from being odr-used (a debug Android build had no definition for it)
        while (!guard.try_lock()) {
            if (std::chrono::steady_clock::now() >= deadline) { keep_alive_until_closed(); return false; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!closeRequested_.exchange(false, std::memory_order_acq_rel)) return true;   // the sender already closed it
        close();
        target_->release();
        return true;
    }
    static constexpr int kCloseWaitMs = 500;
    bool close_requested() const { return closeRequested_.load(std::memory_order_acquire); }

    // Any thread: the device is gone (unplugged, closed by the system). Every later send reports `message`.
    void set_lost(const std::string& message);
    // Bytes in the buffer not yet written, and the number of target writes so far (tests, benchmark).
    size_t pending_bytes() const { return buffer_.size(); }
    uint64_t write_count() const { return writes_; }
    size_t write_cap() const { return writeCap_; }
    RouteTarget* target() { return target_.get(); }

private:
    // Takes the output lock; when it lets go, a close asked for by release_target while a write was in progress is done
    // first. Every entry that used the plain lock uses this.
    class OutputLock {
    public:
        explicit OutputLock(BatchingOutput& o) : o_(o), guard_(o.lock_) { ++o_.lockDepth_; }
        ~OutputLock()
        {
            o_.honor_close_request();
            // outermost lock, close done: take over the self-reference; it is dropped after guard_ (declared below) lets go
            if (--o_.lockDepth_ == 0 && !o_.closeRequested_.load(std::memory_order_acquire)) {
                std::lock_guard<std::mutex> k(o_.keepMutex_);
                keep_ = std::move(o_.selfKeep_);
            }
        }
    private:
        OutputLock(const OutputLock&);
        OutputLock& operator=(const OutputLock&);
        BatchingOutput& o_;
        std::shared_ptr<BatchingOutput> keep_;   // declared before guard_: destroyed after the lock is released
        std::lock_guard<std::recursive_mutex> guard_;
    };
    void honor_close_request();   // lock held: close and release the target when release_target could not get the lock in time
    std::atomic<bool> closeRequested_{false};
    void keep_alive_until_closed()
    {
        std::lock_guard<std::mutex> k(keepMutex_);
        if (closeRequested_.load(std::memory_order_acquire)) selfKeep_ = weak_from_this().lock();   // null when not shared (tests)
    }
    std::mutex keepMutex_;                       // guards selfKeep_
    std::shared_ptr<BatchingOutput> selfKeep_;   // set by a close that gave up; taken by the sender's last lock release
    int lockDepth_ = 0;                          // OutputLock nesting, changed only with lock_ held
    bool timed_write(const uint8_t* data, size_t length, std::string& error, bool live = false);
    bool flush(platform::OutputStatus& failure);
    void adapt_write_size(size_t bytes, int64_t nanoseconds);
    bool write_chunked(const uint8_t* data, size_t length, bool live, platform::OutputStatus& failure);
    bool check_ready(platform::OutputStatus& failure);
    bool append_short(uint32_t packed, bool live, platform::OutputStatus& failure);   // lock held: the body of try_send_short
    void fail(const std::string& text, platform::OutputStatus& failure);

    std::recursive_mutex lock_;     // see the top of this file; recursive: send_short calls try_send_short, open calls close
    std::unique_ptr<RouteTarget> target_;
    std::vector<uint8_t> buffer_;
    bool open_ = false;
    bool inBatch_ = false;
    bool bufferLive_ = false;       // the bytes in buffer_ are live MIDI In (written with write_live), not file playback
    bool failed_ = false;           // a write failed: later sends report the same failure until close/open
    platform::OutputStatus failure_;
    std::atomic<bool> lost_;
    std::string lostMessage_;
    uint64_t writes_ = 0;
    size_t bufferMessages_ = 0;     // messages in buffer_ (counted by the send gate when they are written)
    size_t writeCap_ = kMaxRouteWrite;   // bytes collected before a write; smaller while the device is slow (see adapt_write_size)
    std::string sourceFile_;
    output::SystemExclusiveAssembler assembler_;
};

} // namespace android
} // namespace midibn
