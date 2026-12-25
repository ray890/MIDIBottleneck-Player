// Linux MIDI output through the ALSA sequencer (Milestone 8, stage 4; ARCHITECTURE.md section 4). The same MidiOutput
// interface as WinMM and KDMAPI. The player creates one client "MIDIBottleneck Player" with one output port and
// connects it to the chosen destination port; every message is delivered DIRECTLY (no sequencer queue, no timestamps):
// the engine's own clock decides when a message is sent, as it does on Windows.
#pragma once

#include "alsa_seq.h"

#include "midibn/midi_output.h"

#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace posix {

// How send_short reaches the sequencer (the three call patterns the send-check tool measures).
enum class AlsaSendPattern {
    Direct,         // snd_seq_event_output_direct for every message: one write per message
    BufferedEach,   // snd_seq_event_output + snd_seq_drain_output for every message: one write per message
    Batched         // Direct outside a SendBatch; inside one: buffered, one drain at the end of the batch
};

class AlsaMidiOutput : public platform::MidiOutput {
public:
    static constexpr const char* kClientName = "MIDIBottleneck Player";
    static constexpr const char* kPortName = "Output";

    AlsaMidiOutput();                                      // the real sequencer
    explicit AlsaMidiOutput(std::unique_ptr<AlsaSeq> seq); // a substitute sequencer (tests)
    ~AlsaMidiOutput() override;
    AlsaMidiOutput(const AlsaMidiOutput&) = delete;
    AlsaMidiOutput& operator=(const AlsaMidiOutput&) = delete;

    // Writable, subscribable ports of other clients: not our own client, not client 0 (System: Timer and Announce),
    // not ports marked no-export. device_id = client * 256 + port.
    static std::vector<platform::OutputDeviceInfo> enumerate_devices();
    static uint32_t make_device_id(int client, int port) { return static_cast<uint32_t>(client) * 256u + static_cast<uint32_t>(port); }
    static int device_client(uint32_t device_id) { return static_cast<int>(device_id / 256u); }
    static int device_port(uint32_t device_id) { return static_cast<int>(device_id % 256u); }
    // The filter and the display name, separated from the library so a test can drive them.
    static std::vector<platform::OutputDeviceInfo> destinations_from(const std::vector<AlsaPortInfo>& ports, int own_client);
    // Plain sentence for a failed sequencer call: errno (positive) and what we were doing.
    static std::string unavailable_text(int error);
    // Why enumerate() last returned nothing because of an error (empty when the last listing worked).
    const std::string& last_enumeration_error() const { return lastEnumerationError_; }

    // Which call pattern send_short uses; the default is Batched. Set before open.
    void set_send_pattern(AlsaSendPattern pattern) { pattern_ = pattern; }
    AlsaSendPattern send_pattern() const { return pattern_; }

    // A receiver without room for a message is waited for, not reported (see claim_room and retry_when_full). The wait is
    // limited to this many milliseconds per call (default 2000: a stuck receiver); calls that waited are counted.
    void set_full_queue_wait_ms(int milliseconds) { fullQueueWaitMs_ = milliseconds; }
    long long full_queue_waits() const { return fullQueueWaits_; }   // calls that found no room and then succeeded
    double full_queue_wait_seconds() const { return static_cast<double>(fullQueueWaitNs_) / 1e9; }   // time spent in them

    const char* backend_name() const override { return "ALSA"; }
    std::vector<platform::OutputDeviceInfo> enumerate() const override;
    platform::OutputStatus open(uint32_t deviceId) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return connected_; }
    platform::OutputStatus send_short(uint32_t packed) override;
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override;   // no status object on success
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override;
    platform::OutputStatus reset() override;
    platform::OutputStatus panic() override;
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string& path_utf8) override { sourceFile_ = path_utf8; }
    std::string path_description() const override;
    void begin_send_batch() override;
    void end_send_batch() override;
    // Group sending on Linux too: the engine's group
    // hand-over (MidiOutput::takes_short_groups). Inside a Batched send batch the messages that are due together arrive as
    // one array: one call instead of one virtual try_send_short each, the open and pending-error checks once, and the
    // events buffered by one tight loop (AlsaSeq::output_buffered_run); the batch's single drain is unchanged. The events,
    // their order, the full-queue waits and the failure texts are exactly those of try_send_short one by one. Outside a
    // batch, or in the Direct and BufferedEach patterns, no groups are asked for.
    bool takes_short_groups() const override { return inBatch_; }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override;

    // Builds the sequencer event for a packed short message (status | data1 << 8 | data2 << 16). Returns false for a
    // byte that is not a status (running status) or a status with no sequencer event (F0, F4, F5, F7, F9, FD).
    static bool make_short_event(uint32_t packed, int source_port, snd_seq_event_t& event);
    // true when a System:Announce event means the destination (or our subscription to it) is gone.
    static bool announcement_means_gone(const snd_seq_event_t& e, int destClient, int destPort, int ownClient, int ownPort);

private:
    int send_event(snd_seq_event_t& event);
    int buffer_event(snd_seq_event_t& event);
    int drain_buffered();
    // a message is sent only when the receiver is known to have room for it (alsa_midi_output.cpp, "room").
    int ask_room(int places);
    int claim_room(int places);
    template <class Call> int retry_when_full(int places, Call call);
    template <class Call> int wait_while_full(int places, Call call);
    platform::OutputStatus alsa_failure(const std::string& what, int error) const;
    void watch_destination(bool force);   // reads System:Announce without blocking; a lost destination sets deferredError_ = ENODEV

    mutable std::unique_ptr<AlsaSeq> seq_;
    mutable std::string lastEnumerationError_;
    AlsaSendPattern pattern_ = AlsaSendPattern::Batched;
    bool connected_ = false;
    int port_ = -1;
    int destClient_ = -1;
    int destPort_ = -1;
    std::string destName_;
    std::string sourceFile_;
    bool inBatch_ = false;
    int fullQueueWaitMs_ = 2000;
    long long fullQueueWaits_ = 0;
    long long fullQueueWaitNs_ = 0;
    int64_t lastWatchTicks_ = 0;
    unsigned sinceWatch_ = 0;
    int room_ = 0;           // places at the receiver that are known to be free and not yet used by us
    int askBelow_ = 0;       // after a batch: ask again when fewer are left
    int unsent_ = 0;         // messages buffered since the last drain (at most; the library may have written some already)
    std::vector<AlsaRoom> rooms_;
    int deferredError_ = 0;  // a drain at the end of a batch failed; reported by the next call
    output::SystemExclusiveAssembler assembler_;
};

} // namespace posix
} // namespace midibn
