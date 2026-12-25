// Linux MIDI In through the ALSA sequencer (post-2.0, DD-233; the platform-neutral side is midibn/midi_input.h).
// One AlsaMidiInput = one opened input port of another sequencer client (a keyboard, an interface, a software port). It
// owns a small sequencer client "MIDIBottleneck Player In" with one writable port that the chosen source is subscribed
// to, and one reader thread that turns each sequencer event into the same short messages / SysEx pieces the Windows input
// delivers. The thread never calls a MIDI output; the sink (app::LiveInputSession) timestamps and queues.
//
// The few sequencer calls go through the AlsaSeqInput seam below so a unit test can drive the whole class with a fake
// that produces snd_seq_event_t values (WSL has no sequencer device).
#pragma once

#include "alsa_seq.h"

#include "midibn/midi_input.h"

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace posix {

// ALSA's convention: 0 or positive on success, a negative errno value on failure.
class AlsaSeqInput {
public:
    virtual ~AlsaSeqInput() {}
    virtual int open(const char* client_name) = 0;              // opens the sequencer for input (non-blocking) and names the client
    virtual bool is_open() const = 0;
    virtual int client_id() const = 0;
    virtual int create_input_port(const char* port_name) = 0;   // writable + subscribable; returns the port number
    virtual int list_ports(std::vector<AlsaPortInfo>& ports) = 0;
    virtual int connect_from(int port, int source_client, int source_port) = 0;   // source -> our port
    // Waits up to timeout_ms for one event. 1 = `event` is filled (a SysEx payload pointer stays valid until the next
    // call), 0 = timeout, negative = ALSA error (-ENOSPC = the input FIFO overran and events were lost).
    virtual int wait_event(int timeout_ms, snd_seq_event_t& event) = 0;
    // is our port still subscribed to the source? 0 = no, positive = yes, negative = it cannot be told.
    virtual int is_connected_from(int /*port*/, int /*source_client*/, int /*source_port*/) { return 1; }
    virtual void close() = 0;
};

std::unique_ptr<AlsaSeqInput> make_real_alsa_seq_input();

class AlsaMidiInput : public platform::MidiInput {
public:
    static constexpr const char* kClientName = "MIDIBottleneck Player In";

    AlsaMidiInput();                                         // the real sequencer
    explicit AlsaMidiInput(std::unique_ptr<AlsaSeqInput> seq);   // a substitute sequencer (tests)
    ~AlsaMidiInput() override;
    AlsaMidiInput(const AlsaMidiInput&) = delete;
    AlsaMidiInput& operator=(const AlsaMidiInput&) = delete;

    // Readable, subscribable ports of other clients (not ours, not client 0, not no-export ports). The same naming and
    // device_id (client * 256 + port) as the output list, so a device that is both an input and an output has the same name.
    static std::vector<platform::InputDeviceInfo> enumerate_devices();
    static std::vector<platform::InputDeviceInfo> sources_from(const std::vector<AlsaPortInfo>& ports, int own_client);

    // One sequencer event as a MIDI message. Returns 1 = `packed` is a short message, 2 = a SysEx piece (data/length
    // point into the event), 0 = nothing to play (an announcement, a client event, an unsupported type).
    static int convert_event(const snd_seq_event_t& event, uint32_t& packed, const uint8_t*& data, size_t& length);

    const char* backend_name() const override { return "ALSA"; }
    std::vector<platform::InputDeviceInfo> enumerate() const override;
    platform::OutputStatus open(uint32_t device_id, platform::MidiInputSink* sink, int source) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_; }

private:
    void run();
    bool handle_event(const snd_seq_event_t& event);   // false = the source went away (the thread ends)
    void report_source_gone();

    std::unique_ptr<AlsaSeqInput> seq_;
    platform::MidiInputSink* sink_ = nullptr;
    int source_ = 0;
    int sourceClient_ = -1, sourcePort_ = -1;
    std::string sourceName_;
    int ownPort_ = -1;
    bool open_ = false;
    std::atomic<int> stop_{ 0 };
    std::thread thread_;
};

} // namespace posix
} // namespace midibn
