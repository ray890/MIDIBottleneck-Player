// USB-MIDI 1.0 event packets and their grouping into bulk transfers. Portable: no Windows headers.
// The same rules as the phone app's direct USB sending (UsbMidiPackets / UsbSendMode in v2/android/core): every packet is
// 4 bytes (cable number in the high nibble and Code Index Number in the low nibble of byte 0, then up to three MIDI bytes);
// "Honest" sends one packet per transfer; "Large batches" puts up to N packets (N chosen by the user, default 8, at most what the
// endpoint takes in one packet) into one transfer. Order is never changed; nothing is dropped silently (counters).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace midibn {
namespace output {

constexpr size_t kUsbMidiPacketBytes = 4;
constexpr size_t kUsbMidiMaxPerTransfer = 128;   // as the phone app: the most messages per transfer ever
constexpr size_t kUsbMidiDefaultPerTransfer = 8;

// Code Index Number of a short message's status byte (0x80..0xEF channel messages, F1/F3 two bytes, F2 three bytes, F6 one byte,
// F8..FF real time). Returns 0 for a byte that is not a one-packet message (data bytes, F0, F4, F5, F7).
uint8_t usb_midi_cin_for_status(uint8_t status);

// One short message, packed as status | data1 << 8 | data2 << 16 (the engine's form, running status already resolved), into one
// 4-byte packet. False (nothing written) when the status byte cannot form a one-packet message. Bytes the message does not have are 0.
bool usb_midi_pack_short(uint8_t cable, uint32_t packed, uint8_t out[4]);

// A complete SysEx message F0 ... F7. Appends 4 bytes per packet: three bytes each with CIN 4, the last packet with CIN 5 (1 byte),
// 6 (2 bytes) or 7 (3 bytes, ending in F7). Returns the number of packets appended.
size_t usb_midi_pack_sysex(uint8_t cable, const uint8_t* data, size_t length, std::vector<uint8_t>& out);
size_t usb_midi_sysex_packet_count(size_t length);   // (length + 2) / 3, 0 for 0

// Where finished transfers go (the Windows output writes them to the USB pipe).
class UsbTransferSink {
public:
    virtual ~UsbTransferSink() {}
    // Sends `bytes` (a multiple of 4) as ONE bulk transfer. True when the device took it all.
    virtual bool write_transfer(const uint8_t* data, size_t bytes) = 0;
};

enum class UsbSendKind : uint8_t { Honest = 0, LargeBatches = 1 };

struct UsbBatcherCounters {
    uint64_t messages = 0;            // short messages and SysEx messages handed in
    uint64_t packets_accepted = 0;
    uint64_t packets_sent = 0;        // packets in transfers the device took
    uint64_t transfers_sent = 0;
    uint64_t packets_failed = 0;      // packets in transfers that failed or were discarded (counted, never hidden)
    uint64_t transfers_failed = 0;
    uint64_t rejected_messages = 0;   // messages that cannot be packed (bad status byte, empty SysEx)
    size_t largest_transfer_packets = 0;
};

// Groups packets into transfers. One thread (the engine's sender thread), like the output.
// Outside begin_batch/end_batch every message is sent at once (one transfer per message, whatever the mode: nothing waits for company
// on a quiet stream). Inside a batch (a burst of events that are due together) a transfer is sent when it holds N packets, and the
// rest at end_batch. Honest: N = 1.
class UsbMidiBatcher {
public:
    // `endpoint_max_packet_bytes`: the endpoint's maximum packet size (32 for a cheap cable, 64 full speed, 512 high speed). A transfer
    // never holds more packets than packet size / 4 (at least 1), nor more than kUsbMidiMaxPerTransfer.
    UsbMidiBatcher(UsbTransferSink* sink, uint8_t cable, size_t endpoint_max_packet_bytes);

    void set_mode(UsbSendKind kind, size_t packets_per_transfer);   // N is brought into 1 .. limit()
    UsbSendKind kind() const { return kind_; }
    size_t packets_per_transfer() const { return per_transfer_; }   // 1 for Honest
    size_t limit() const { return limit_; }

    bool send_short(uint32_t packed);                           // false when it cannot be packed or its transfer failed
    bool send_sysex(const uint8_t* data, size_t length);        // a complete F0...F7 message
    void begin_batch() { ++batch_depth_; }
    bool end_batch();                                           // sends what is waiting when the outermost batch ends
    bool flush();                                               // sends what is waiting now
    void discard();                                             // drops what is waiting (Stop); counted as failed packets
    size_t waiting_packets() const { return pending_.size() / kUsbMidiPacketBytes; }

    const UsbBatcherCounters& counters() const { return counters_; }
    void reset_counters() { counters_ = UsbBatcherCounters(); }

private:
    bool add_packet(const uint8_t packet[4]);
    bool send_pending();
    UsbTransferSink* sink_;
    uint8_t cable_;
    size_t limit_;
    UsbSendKind kind_ = UsbSendKind::Honest;
    size_t per_transfer_ = 1;
    int batch_depth_ = 0;
    std::vector<uint8_t> pending_;
    UsbBatcherCounters counters_;
};

} // namespace output
} // namespace midibn
