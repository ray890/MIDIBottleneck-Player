// MIDI In (post-2.0, DD-231): the platform-neutral input side. A MidiInput is one opened input device that
// delivers what it receives to a MidiInputSink on the driver's own thread. Backends: WinMM (platform/win32); Android
// and Linux follow. The sink (app::LiveInputSession) never calls a MIDI output from these callbacks: it timestamps the
// message and puts it into a bounded queue that the live engine plays from.
#pragma once

#include "midibn/midi_output.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace platform {

struct InputDeviceInfo {
    uint32_t device_id = 0;
    std::string name;   // UTF-8; "MIDI input <id>" when the driver gives no name
};

// Called on the driver's thread. Implementations must be quick and must not block or call a MIDI output.
class MidiInputSink {
public:
    virtual ~MidiInputSink() {}
    // One short message (status | data1 << 8 | data2 << 16); `source` is the tag given to MidiInput::open.
    virtual void on_short_message(int source, uint32_t packed) = 0;
    // A piece of a System Exclusive message exactly as the driver delivered it (the first piece starts with 0xF0, the
    // last ends with 0xF7; a long message may arrive in several pieces).
    virtual void on_long_data(int source, const uint8_t* data, size_t length) = 0;
    // The driver reported a receive error or overrun (the message was lost before it reached us).
    virtual void on_input_error(int source) = 0;
    // The device went away or the driver closed it. `message` is a plain sentence.
    virtual void on_input_lost(int source, const std::string& message) = 0;
};

class MidiInput {
public:
    virtual ~MidiInput() {}
    virtual const char* backend_name() const = 0;
    virtual std::vector<InputDeviceInfo> enumerate() const = 0;
    // Opens the device and starts delivering to `sink` (which must outlive the open input).
    virtual OutputStatus open(uint32_t device_id, MidiInputSink* sink, int source) = 0;
    // Stops delivery, waits for the driver's last callback, and closes. Safe to call twice.
    virtual OutputStatus close() = 0;
    virtual bool is_open() const = 0;
};

} // namespace platform
} // namespace midibn
