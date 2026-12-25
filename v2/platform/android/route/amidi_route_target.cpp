// Native (AMidi) route target: writes go straight from C++ to the device with AMidiInputPort_send (API 29+).
// Compiled only when MIDIBN_ROUTE_AMIDI is defined (the "modern" flavor; the CMake file then links amidi).
#ifdef MIDIBN_ROUTE_AMIDI

#include "route_targets.h"

#include <amidi/AMidi.h>

#include "amidi_error_text.h"
#include "send_thread_target.h"

#include <cerrno>
#include <cstring>
#include <time.h>

namespace midibn {
namespace android {

namespace {

class AMidiRouteTarget : public RouteTarget {
public:
    // `live_port` (may be null) is a second input port of the same device (the companion's Port 2) that live MIDI In uses;
    // `live_index` is its number, or -1 when the device has no live port. Without a separate live port, writes on the live number are
    // stamped (file playback) so the companion keeps their timed schedule; live MIDI In on that port is sent unstamped.
    AMidiRouteTarget(AMidiDevice* device, AMidiInputPort* port, int port_number, AMidiInputPort* live_port = nullptr, int live_index = -1)
        : device_(device), port_(port), portNumber_(port_number), livePort_(live_port), liveIndex_(live_index) {}
    ~AMidiRouteTarget() override { release(); }

    const char* name() const override { return "Native MIDI (AMidi)"; }

    std::vector<platform::OutputDeviceInfo> devices() const override
    {
        platform::OutputDeviceInfo info;
        info.device_id = static_cast<uint32_t>(portNumber_);
        info.name = "Attached MIDI device, input port " + std::to_string(portNumber_);
        return std::vector<platform::OutputDeviceInfo>(1, info);
    }

    // The Java side opened the device and attached it; open only confirms.
    bool open(uint32_t, std::string& error) override
    {
        if (!port_) { error = "The native MIDI port is closed. Open the device again."; return false; }
        return true;
    }

    // The engine closing its output does not detach the device; the Java side detaches (the destructor releases).
    void close() override {}

    void release() override
    {
        if (port_) { AMidiInputPort_close(port_); port_ = nullptr; }
        if (livePort_) { AMidiInputPort_close(livePort_); livePort_ = nullptr; }
        if (device_) {
            // the thread that lets go may be a sending thread the VM does not know (deferred close): attach it for the call
            const bool attached = attach_this_thread_for_jni();
            AMidiDevice_release(device_);
            device_ = nullptr;
            if (attached) detach_this_thread_after_jni();
        }
    }

    bool is_open() const override { return port_ != nullptr; }

    bool write(const uint8_t* data, size_t length, std::string& error) override { return send(port_, data, length, error, liveIndex_ >= 0 && portNumber_ == liveIndex_); }

    bool write_live(const uint8_t* data, size_t length, std::string& error) override
    {
        return livePort_ ? send(livePort_, data, length, error, false) : send(port_, data, length, error, false);
    }

    // the MIDIBottleneck Synth app (the only device with a live port) is not a cable: its own sentence, no code.
    static const char* companion_lost() { return "The connection to MIDIBottleneck Synth was lost. Press Play to continue."; }

    bool send(AMidiInputPort* port, const uint8_t* data, size_t length, std::string& error, bool stamped)
    {
        if (!port) { error = "The native MIDI port is closed."; return false; }
        int64_t stamp = 0;
        if (stamped) { timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); stamp = static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec; }
        while (length > 0) {
            ssize_t sent = stamped ? AMidiInputPort_sendWithTimestamp(port, data, length, stamp) : AMidiInputPort_send(port, data, length);
            if (sent < 0) {
                error = liveIndex_ >= 0 ? std::string(companion_lost()) : amidi_error_text("The MIDI device did not accept the messages.", static_cast<long>(sent));
                return false;
            }
            if (sent == 0) {
                // not "the pipe is full right now". Android's AMidiInputPort_send writes to a blocking socket
                // (a full pipe makes it wait inside the call; an interrupted write is retried) and answers 0 only when that
                // write failed: the system closed the connection, which it does to a device it is removing just before it
                // reports the removal. The player then checks whether the device was removed (RouteCatalog.outputUnplugged,
                // which now waits for that report even when the failure came first); this sentence is shown only when the
                // device is still listed after that check.
                error = liveIndex_ >= 0 ? companion_lost() : "The connection to the MIDI device was closed. It may have been unplugged or switched off. Choose the output again.";
                return false;
            }
            data += sent;
            length -= static_cast<size_t>(sent);
        }
        return true;
    }

    void discard_pending() override
    {
        if (port_) AMidiInputPort_sendFlush(port_);
        if (livePort_) AMidiInputPort_sendFlush(livePort_);
    }

    std::string describe() const override { return "Android native MIDI (AMidi), batched: one send per burst."; }

private:
    AMidiDevice* device_;
    AMidiInputPort* port_;
    int portNumber_;
    AMidiInputPort* livePort_;
    int liveIndex_;
};

} // namespace

std::unique_ptr<RouteTarget> make_amidi_route_target(JNIEnv* env, jobject midiDevice, int port_number, std::string& error, int live_port_index, bool send_thread)
{
    AMidiDevice* device = nullptr;
    remember_java_vm(env);
    media_status_t status = AMidiDevice_fromJava(env, midiDevice, &device);
    if (status != AMEDIA_OK || !device) {
        error = amidi_error_text("The MIDI device could not be opened.", static_cast<long>(status));
        return nullptr;
    }
    AMidiInputPort* port = nullptr;
    status = AMidiInputPort_open(device, port_number, &port);
    if (status != AMEDIA_OK || !port) {
        AMidiDevice_release(device);
        error = amidi_error_text("The MIDI port of the device could not be opened. Another app may be using it.", static_cast<long>(status));
        return nullptr;
    }
    // The companion's live port: opened beside the chosen one when it is another port; if another app holds it, live playing simply
    // shares the chosen port (still correct, only on the timed schedule).
    AMidiInputPort* live = nullptr;
    if (live_port_index >= 0 && live_port_index != port_number && AMidiInputPort_open(device, live_port_index, &live) != AMEDIA_OK) live = nullptr;
    // for a Bluetooth device the sends go through a sending thread of their own, so a write stuck inside Android (a Bluetooth device
    // switched off that Android still keeps) marks the output lost after 2 s instead of freezing playback and Stop.
    clear_send_stall();   // a stall of an earlier output must not count for this one
    std::unique_ptr<RouteTarget> target(new AMidiRouteTarget(device, port, port_number, live, live_port_index));
    if (!send_thread) return target;   // USB and virtual devices write fast: no hand-over cost (about 100 us per write measured on the G6)
    return std::unique_ptr<RouteTarget>(new SendThreadTarget(std::move(target)));
}

} // namespace android
} // namespace midibn

#endif // MIDIBN_ROUTE_AMIDI
