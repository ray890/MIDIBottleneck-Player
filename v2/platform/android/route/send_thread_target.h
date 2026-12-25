// a sending thread of its own for one output (the AMidi route).
//
// Android's AMidiInputPort_send writes to a BLOCKING socket. While Android still keeps a Bluetooth device that was switched
// off (about 20 to 30 seconds), that write waits inside Android and cannot be interrupted; the player's position stood still
// and Stop reported "The MIDI output call did not return within 2000 ms". Closing the port under such a write could free
// memory the write still uses, so the write is not cut short: it is moved to a thread of its own.
//
// SendThreadTarget wraps the real target. Every call that reaches the device (open, close, write, write_live,
// discard_pending, release) is a command in one bounded, order-keeping queue that the sending thread works through in
// order, so the order of all messages (file playback and live MIDI In alike) is the order of the calls. A caller waits for
// its command to finish, as before (the result, the error text and the write time seen by BatchingOutput's adaptive write
// size are unchanged), but never longer than the time limit counted from the moment the device's write began:
//   * a write inside the device for longer than the limit marks the output LOST: the waiting call returns false with
//     kStuckWriteText, every later command is refused at once (counted), and the global stall mark is set for the Java side
//     (RouteNative.takeSendStall), which then treats the output as unplugged (no error box, the red entry, music goes on);
//   * release_sender() (Stop, Pause, seek, close) ends a wait at once: the command stays queued (its bytes go out if the
//     device recovers) and the call returns true; until resume_sender(), commands are queued without waiting (when the
//     queue is full they are dropped and counted: the device is stuck);
//   * the stuck write is left to return by itself; the port is closed (release) only by the sending thread, after that
//     write has returned. release() waits for that at most the limit; then the thread finishes the release alone and
//     frees the target when it is done.
// The cost per call is one hand-over to the sending thread and back (a mutex and two condition-variable wake-ups, no sleep).
#pragma once

#include "route_output.h"

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace android {

// How long one write may stay inside the device's send before the output counts as lost (milliseconds).
const int kStuckWriteLimitMs = 2000;

// The error text of a write that stayed stuck (shown only if the Java side does not treat the output as unplugged).
extern const char* const kStuckWriteText;

// Global stall mark: set when an output is marked lost because a write stayed stuck; take_send_stall() answers true once
// and clears it (the Java side asks when playback reports an output failure). send_stall_count() counts every stall.
bool take_send_stall();
void clear_send_stall();
uint64_t send_stall_count();
// Recovery: true once after an output marked lost came back (its stuck write returned successfully and the releases it was
// owed went out); the Java side then takes the device back. send_recovery_count() counts every recovery.
bool take_send_recovery();
uint64_t send_recovery_count();

class SendThreadTarget : public RouteTarget {
public:
    // `limit_ms` is the stuck-write limit (tests use shorter ones). `queue_slots` commands may wait in the queue.
    explicit SendThreadTarget(std::unique_ptr<RouteTarget> inner, int limit_ms = kStuckWriteLimitMs, size_t queue_slots = 64);
    ~SendThreadTarget() override;

    const char* name() const override { return name_; }
    std::vector<platform::OutputDeviceInfo> devices() const override { return devices_; }
    bool open(uint32_t device_id, std::string& error) override;
    void close() override;
    void release() override;
    bool is_open() const override;
    bool write(const uint8_t* data, size_t length, std::string& error) override;
    bool write_live(const uint8_t* data, size_t length, std::string& error) override;
    void discard_pending() override;
    void release_sender() override;
    void resume_sender() override;
    std::string describe() const override { return describe_; }

    // Tests and statistics.
    bool lost() const;
    uint64_t refused() const;   // commands refused because the output was lost
    uint64_t dropped() const;   // commands dropped while released with a full queue
    uint64_t releases_sent() const;   // note-offs and pedal-ups sent first after a stall

    struct State;   // shared with the sending thread (which may outlive this object while a write is stuck)

private:
    SendThreadTarget(const SendThreadTarget&);
    SendThreadTarget& operator=(const SendThreadTarget&);
    bool submit(int kind, const uint8_t* data, size_t length, uint32_t device_id, std::string& error);

    std::shared_ptr<State> state_;
    std::thread thread_;
    const char* name_;
    std::vector<platform::OutputDeviceInfo> devices_;
    std::string describe_;
};

} // namespace android
} // namespace midibn
