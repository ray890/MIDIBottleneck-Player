#include "midibn/usb_midi_packets.h"

namespace midibn {
namespace output {

uint8_t usb_midi_cin_for_status(uint8_t status)
{
    if (status >= 0xF8) return 0x0F;
    if (status >= 0x80 && status < 0xF0) return static_cast<uint8_t>(status >> 4);
    if (status == 0xF1 || status == 0xF3) return 2;
    if (status == 0xF2) return 3;
    if (status == 0xF6) return 5;
    return 0;
}

bool usb_midi_pack_short(uint8_t cable, uint32_t packed, uint8_t out[4])
{
    const uint8_t status = static_cast<uint8_t>(packed & 0xFF);
    const uint8_t cin = usb_midi_cin_for_status(status);
    if (cin == 0) return false;
    int data = 2;
    if (status >= 0xF8 || status == 0xF6) data = 0;
    else if ((status >= 0xC0 && status < 0xE0) || status == 0xF1 || status == 0xF3) data = 1;
    out[0] = static_cast<uint8_t>(((cable & 0x0F) << 4) | cin);
    out[1] = status;
    out[2] = data >= 1 ? static_cast<uint8_t>((packed >> 8) & 0x7F) : 0;
    out[3] = data >= 2 ? static_cast<uint8_t>((packed >> 16) & 0x7F) : 0;
    return true;
}

size_t usb_midi_sysex_packet_count(size_t length) { return (length + 2) / 3; }

size_t usb_midi_pack_sysex(uint8_t cable, const uint8_t* data, size_t length, std::vector<uint8_t>& out)
{
    size_t packets = 0;
    const uint8_t c = static_cast<uint8_t>((cable & 0x0F) << 4);
    for (size_t i = 0; i < length; i += 3) {
        const size_t n = length - i < 3 ? length - i : 3;
        uint8_t cin;
        if (n == 3) cin = (i + 3 == length) ? 7 : 4;
        else cin = n == 2 ? 6 : 5;
        out.push_back(static_cast<uint8_t>(c | cin));
        out.push_back(data[i]);
        out.push_back(n > 1 ? data[i + 1] : 0);
        out.push_back(n > 2 ? data[i + 2] : 0);
        ++packets;
    }
    return packets;
}

UsbMidiBatcher::UsbMidiBatcher(UsbTransferSink* sink, uint8_t cable, size_t endpoint_max_packet_bytes)
    : sink_(sink), cable_(static_cast<uint8_t>(cable & 0x0F))
{
    size_t l = endpoint_max_packet_bytes / kUsbMidiPacketBytes;
    if (l < 1) l = 1;
    if (l > kUsbMidiMaxPerTransfer) l = kUsbMidiMaxPerTransfer;
    limit_ = l;
}

void UsbMidiBatcher::set_mode(UsbSendKind kind, size_t packets_per_transfer)
{
    kind_ = kind;
    if (kind == UsbSendKind::Honest) { per_transfer_ = 1; return; }
    size_t n = packets_per_transfer;
    if (n < 1) n = 1;
    if (n > limit_) n = limit_;
    per_transfer_ = n;
}

bool UsbMidiBatcher::send_short(uint32_t packed)
{
    ++counters_.messages;
    uint8_t packet[4];
    if (!usb_midi_pack_short(cable_, packed, packet)) { ++counters_.rejected_messages; return false; }
    bool ok = add_packet(packet);
    if (batch_depth_ == 0) ok = flush() && ok;
    return ok;
}

bool UsbMidiBatcher::send_sysex(const uint8_t* data, size_t length)
{
    ++counters_.messages;
    if (data == nullptr || length == 0) { ++counters_.rejected_messages; return false; }
    std::vector<uint8_t> packets;
    packets.reserve(usb_midi_sysex_packet_count(length) * kUsbMidiPacketBytes);
    usb_midi_pack_sysex(cable_, data, length, packets);
    bool ok = true;
    for (size_t i = 0; i < packets.size(); i += kUsbMidiPacketBytes) ok = add_packet(&packets[i]) && ok;
    if (batch_depth_ == 0) ok = flush() && ok;
    return ok;
}

bool UsbMidiBatcher::add_packet(const uint8_t packet[4])
{
    pending_.insert(pending_.end(), packet, packet + 4);
    ++counters_.packets_accepted;
    if (waiting_packets() >= per_transfer_) return send_pending();
    return true;
}

bool UsbMidiBatcher::end_batch()
{
    if (batch_depth_ > 0) --batch_depth_;
    return batch_depth_ == 0 ? flush() : true;
}

bool UsbMidiBatcher::flush() { return pending_.empty() ? true : send_pending(); }

bool UsbMidiBatcher::send_pending()
{
    const size_t packets = waiting_packets();
    const bool ok = sink_ != nullptr && sink_->write_transfer(pending_.data(), pending_.size());
    pending_.clear();
    if (ok) {
        counters_.packets_sent += packets;
        ++counters_.transfers_sent;
        if (packets > counters_.largest_transfer_packets) counters_.largest_transfer_packets = packets;
    } else {
        counters_.packets_failed += packets;
        ++counters_.transfers_failed;
    }
    return ok;
}

void UsbMidiBatcher::discard()
{
    counters_.packets_failed += waiting_packets();
    pending_.clear();
}

} // namespace output
} // namespace midibn
