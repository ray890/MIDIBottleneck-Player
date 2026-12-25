#include "alsa_midi_input.h"

#include "alsa_midi_output.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <system_error>

namespace midibn {
namespace posix {
namespace {

using platform::OutputErrorKind;
using platform::OutputStatus;

const int kPollMilliseconds = 100;   // how often the reader thread looks at its stop flag

void ignore_library_message(const char*, int, const char*, int, const char*, ...) {}

// ---------------------------------------------------------------- the real sequencer

class RealAlsaSeqInput : public AlsaSeqInput {
public:
    ~RealAlsaSeqInput() override { close(); }

    int open(const char* client_name) override
    {
        close();
        static bool silenced = (snd_lib_error_set_handler(ignore_library_message), true);
        (void)silenced;
        snd_seq_t* handle = nullptr;
        int result = snd_seq_open(&handle, "hw", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK);
        if (result < 0) return result;
        result = snd_seq_set_client_name(handle, client_name);
        if (result < 0) { snd_seq_close(handle); return result; }
        // 2,000 waiting places, the most the sequencer allows, instead of its usual 200: when they overflow, the sequencer throws
        // away everything waiting, note-offs too. The library's read buffer grows with it: a System Exclusive event larger than that buffer is
        // never handed over (the read fails while poll() reports data), and nothing after it either.
        snd_seq_set_client_pool_input(handle, 2000);
        snd_seq_set_input_buffer_size(handle, 2000 * sizeof(snd_seq_event_t));
        seq_ = handle;
        return 0;
    }
    bool is_open() const override { return seq_ != nullptr; }
    int client_id() const override { return seq_ != nullptr ? snd_seq_client_id(seq_) : -1; }

    int create_input_port(const char* port_name) override
    {
        if (seq_ == nullptr) return -EBADF;
        return snd_seq_create_simple_port(seq_, port_name, SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
            SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    }

    int list_ports(std::vector<AlsaPortInfo>& ports) override
    {
        if (seq_ == nullptr) return -EBADF;
        snd_seq_client_info_t* client = nullptr;
        snd_seq_port_info_t* port = nullptr;
        snd_seq_client_info_alloca(&client);
        snd_seq_port_info_alloca(&port);
        snd_seq_client_info_set_client(client, -1);
        while (snd_seq_query_next_client(seq_, client) >= 0) {
            int id = snd_seq_client_info_get_client(client);
            snd_seq_port_info_set_client(port, id);
            snd_seq_port_info_set_port(port, -1);
            while (snd_seq_query_next_port(seq_, port) >= 0) {
                AlsaPortInfo info;
                info.client = id;
                info.port = snd_seq_port_info_get_port(port);
                info.client_name = snd_seq_client_info_get_name(client);
                info.port_name = snd_seq_port_info_get_name(port);
                info.capability = snd_seq_port_info_get_capability(port);
                info.type = snd_seq_port_info_get_type(port);
                ports.push_back(info);
            }
        }
        return 0;
    }

    int connect_from(int port, int source_client, int source_port) override
    {
        if (seq_ == nullptr) return -EBADF;
        return snd_seq_connect_from(seq_, port, source_client, source_port);
    }

    int wait_event(int timeout_ms, snd_seq_event_t& event) override
    {
        if (seq_ == nullptr) return -EBADF;
        for (;;) {
            snd_seq_event_t* incoming = nullptr;
            int result = snd_seq_event_input(seq_, &incoming);
            if (result >= 0 && incoming != nullptr) { event = *incoming; return 1; }
            if (result != -EAGAIN) return result == 0 ? 0 : result;   // -ENOSPC (overrun) and real errors go to the caller
            const int count = snd_seq_poll_descriptors_count(seq_, POLLIN);
            std::vector<pollfd> fds(static_cast<size_t>(count > 0 ? count : 1));
            if (count > 0) snd_seq_poll_descriptors(seq_, fds.data(), static_cast<unsigned>(count), POLLIN);
            const int ready = poll(fds.data(), static_cast<nfds_t>(count), timeout_ms);
            if (ready == 0) return 0;
            if (ready < 0) return errno == EINTR ? 0 : -errno;
        }
    }

    int is_connected_from(int port, int source_client, int source_port) override
    {
        if (seq_ == nullptr) return -EBADF;
        snd_seq_port_subscribe_t* subscription = nullptr;
        snd_seq_port_subscribe_alloca(&subscription);
        snd_seq_addr_t sender, dest;
        sender.client = static_cast<unsigned char>(source_client);
        sender.port = static_cast<unsigned char>(source_port);
        dest.client = static_cast<unsigned char>(snd_seq_client_id(seq_));
        dest.port = static_cast<unsigned char>(port);
        snd_seq_port_subscribe_set_sender(subscription, &sender);
        snd_seq_port_subscribe_set_dest(subscription, &dest);
        const int result = snd_seq_get_port_subscription(seq_, subscription);
        return result >= 0 ? 1 : result == -ENOENT ? 0 : result;
    }

    void close() override
    {
        if (seq_ != nullptr) snd_seq_close(seq_);
        seq_ = nullptr;
    }

private:
    snd_seq_t* seq_ = nullptr;
};

std::string system_text(int error) { return std::strerror(error); }

} // namespace

std::unique_ptr<AlsaSeqInput> make_real_alsa_seq_input() { return std::unique_ptr<AlsaSeqInput>(new RealAlsaSeqInput()); }

AlsaMidiInput::AlsaMidiInput() : seq_(make_real_alsa_seq_input()) {}
AlsaMidiInput::AlsaMidiInput(std::unique_ptr<AlsaSeqInput> seq) : seq_(std::move(seq)) {}
AlsaMidiInput::~AlsaMidiInput() { close(); }

// ---------------------------------------------------------------- devices

std::vector<platform::InputDeviceInfo> AlsaMidiInput::sources_from(const std::vector<AlsaPortInfo>& ports, int own_client)
{
    std::vector<platform::InputDeviceInfo> devices;
    const unsigned need = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ;
    for (size_t i = 0; i < ports.size(); ++i) {
        const AlsaPortInfo& port = ports[i];
        if (port.client == own_client || port.client == SND_SEQ_CLIENT_SYSTEM) continue;   // client 0: Timer, Announce
        if ((port.capability & need) != need) continue;
        if (port.capability & SND_SEQ_PORT_CAP_NO_EXPORT) continue;
        // Our own output and input clients (also those of another copy of the player) would only send the player its own notes.
        if (port.client_name == AlsaMidiOutput::kClientName || port.client_name == kClientName) continue;
        platform::InputDeviceInfo info;
        info.device_id = AlsaMidiOutput::make_device_id(port.client, port.port);
        std::string label = port.client_name;
        if (!port.port_name.empty() && port.port_name != port.client_name) label += ": " + port.port_name;
        info.name = label + " (" + std::to_string(port.client) + ":" + std::to_string(port.port) + ")";   // as in the output list
        devices.push_back(info);
    }
    return devices;
}

std::vector<platform::InputDeviceInfo> AlsaMidiInput::enumerate_devices()
{
    AlsaMidiInput input;
    return input.enumerate();
}

std::vector<platform::InputDeviceInfo> AlsaMidiInput::enumerate() const
{
    std::vector<platform::InputDeviceInfo> none;
    const bool temporary = !seq_->is_open();
    if (temporary && seq_->open(kClientName) < 0) return none;   // no sequencer: no devices (the output list reports why)
    std::vector<AlsaPortInfo> ports;
    const int result = seq_->list_ports(ports);
    const int own = seq_->client_id();
    if (temporary) seq_->close();
    return result < 0 ? none : sources_from(ports, own);
}

// ---------------------------------------------------------------- events

int AlsaMidiInput::convert_event(const snd_seq_event_t& e, uint32_t& packed, const uint8_t*& data, size_t& length)
{
    auto make = [&](unsigned status, unsigned d1, unsigned d2) {
        packed = (status & 0xFFu) | ((d1 & 0x7Fu) << 8) | ((d2 & 0x7Fu) << 16);
        return 1;
    };
    switch (e.type) {
    case SND_SEQ_EVENT_NOTEON: return make(0x90u | (e.data.note.channel & 15u), e.data.note.note, e.data.note.velocity);
    case SND_SEQ_EVENT_NOTEOFF: return make(0x80u | (e.data.note.channel & 15u), e.data.note.note, e.data.note.velocity);
    case SND_SEQ_EVENT_KEYPRESS: return make(0xA0u | (e.data.note.channel & 15u), e.data.note.note, e.data.note.velocity);
    case SND_SEQ_EVENT_CONTROLLER: return make(0xB0u | (e.data.control.channel & 15u), e.data.control.param, static_cast<unsigned>(e.data.control.value));
    case SND_SEQ_EVENT_PGMCHANGE: return make(0xC0u | (e.data.control.channel & 15u), static_cast<unsigned>(e.data.control.value), 0);
    case SND_SEQ_EVENT_CHANPRESS: return make(0xD0u | (e.data.control.channel & 15u), static_cast<unsigned>(e.data.control.value), 0);
    case SND_SEQ_EVENT_PITCHBEND: {
        int value = e.data.control.value + 8192;   // ALSA: -8192..8191
        if (value < 0) value = 0;
        if (value > 16383) value = 16383;
        return make(0xE0u | (e.data.control.channel & 15u), static_cast<unsigned>(value) & 0x7Fu, static_cast<unsigned>(value) >> 7);
    }
    case SND_SEQ_EVENT_SONGPOS: {
        const unsigned value = static_cast<unsigned>(e.data.control.value) & 0x3FFFu;
        return make(0xF2u, value & 0x7Fu, value >> 7);
    }
    case SND_SEQ_EVENT_SONGSEL: return make(0xF3u, static_cast<unsigned>(e.data.control.value), 0);
    case SND_SEQ_EVENT_TUNE_REQUEST: return make(0xF6u, 0, 0);
    case SND_SEQ_EVENT_CLOCK: return make(0xF8u, 0, 0);
    case SND_SEQ_EVENT_START: return make(0xFAu, 0, 0);
    case SND_SEQ_EVENT_CONTINUE: return make(0xFBu, 0, 0);
    case SND_SEQ_EVENT_STOP: return make(0xFCu, 0, 0);
    case SND_SEQ_EVENT_SENSING: return make(0xFEu, 0, 0);
    case SND_SEQ_EVENT_RESET: return make(0xFFu, 0, 0);
    case SND_SEQ_EVENT_SYSEX:
        if (e.data.ext.ptr == nullptr || e.data.ext.len == 0) return 0;
        data = static_cast<const uint8_t*>(e.data.ext.ptr);
        length = e.data.ext.len;
        return 2;
    default: return 0;
    }
}

void AlsaMidiInput::report_source_gone()
{
    sink_->on_input_lost(source_, "The MIDI input \"" + sourceName_ + "\" was disconnected or its program closed. "
        "MIDI In keeps running with the other inputs. Connect it again and turn MIDI In off and on to use it.");
}

bool AlsaMidiInput::handle_event(const snd_seq_event_t& e)
{
    if (e.source.client == SND_SEQ_CLIENT_SYSTEM) {   // an announcement: did our source go away?
        bool gone = false;
        if (e.type == SND_SEQ_EVENT_PORT_EXIT) gone = e.data.addr.client == sourceClient_ && e.data.addr.port == sourcePort_;
        else if (e.type == SND_SEQ_EVENT_CLIENT_EXIT) gone = e.data.addr.client == sourceClient_;
        else if (e.type == SND_SEQ_EVENT_PORT_UNSUBSCRIBED)
            gone = e.data.connect.sender.client == sourceClient_ && e.data.connect.sender.port == sourcePort_ &&
                   e.data.connect.dest.client == seq_->client_id();
        if (gone) {
            report_source_gone();
            return false;
        }
        return true;
    }
    uint32_t packed = 0;
    const uint8_t* data = nullptr;
    size_t length = 0;
    const int kind = convert_event(e, packed, data, length);
    if (kind == 1) sink_->on_short_message(source_, packed);
    else if (kind == 2) sink_->on_long_data(source_, data, length);
    return true;
}

void AlsaMidiInput::run()
{
    snd_seq_event_t event;
    while (!stop_.load()) {
        const int result = seq_->wait_event(kPollMilliseconds, event);
        if (stop_.load()) break;
        if (result == 1) {
            if (!handle_event(event)) break;
        }
        else if (result == -ENOSPC) {   // the sequencer's input FIFO overran: events were lost
            sink_->on_input_error(source_);
            // the announcement that the source went away may be among them, and nothing would ever come again.
            if (seq_->is_connected_from(ownPort_, sourceClient_, sourcePort_) == 0) { report_source_gone(); break; }
        }
        else if (result < 0 && result != -EAGAIN && result != -EINTR) {
            sink_->on_input_lost(source_, "The MIDI input \"" + sourceName_ + "\" stopped delivering (" + system_text(-result) + ").");
            break;
        }
    }
}

// ---------------------------------------------------------------- open / close

OutputStatus AlsaMidiInput::open(uint32_t device_id, platform::MidiInputSink* sink, int source)
{
    close();
    if (sink == nullptr) return OutputStatus::failure(OutputErrorKind::InvalidOperation, "No MIDI input is available.");
    int result = seq_->open(kClientName);
    if (result < 0) return OutputStatus::failure(OutputErrorKind::IoError, AlsaMidiOutput::unavailable_text(-result), result);
    ownPort_ = seq_->create_input_port("Input");
    if (ownPort_ < 0) {
        const int error = ownPort_;
        seq_->close();
        return OutputStatus::failure(OutputErrorKind::IoError,
            "The MIDI input could not be opened.\n\nDetails: the sequencer port could not be created (" + system_text(-error) + ").", error);
    }
    sourceClient_ = AlsaMidiOutput::device_client(device_id);
    sourcePort_ = AlsaMidiOutput::device_port(device_id);
    sourceName_.clear();
    {
        std::vector<AlsaPortInfo> ports;
        if (seq_->list_ports(ports) >= 0) {
            std::vector<platform::InputDeviceInfo> found = sources_from(ports, seq_->client_id());
            for (size_t i = 0; i < found.size(); ++i) if (found[i].device_id == device_id) sourceName_ = found[i].name;
        }
        if (sourceName_.empty()) sourceName_ = "MIDI input " + std::to_string(sourceClient_) + ":" + std::to_string(sourcePort_);
    }
    // The announcement port first (so a port that disappears right after is noticed), then the source.
    seq_->connect_from(ownPort_, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
    result = seq_->connect_from(ownPort_, sourceClient_, sourcePort_);
    if (result < 0) {
        seq_->close();
        return OutputStatus::failure(OutputErrorKind::IoError,
            "The MIDI input \"" + sourceName_ + "\" could not be opened. It may have been unplugged or its program closed; "
            "choose the inputs again.\n\nDetails: the sequencer connection failed (" + system_text(-result) + ").", result);
    }
    sink_ = sink;
    source_ = source;
    stop_ = 0;
    open_ = true;
    try {
        thread_ = std::thread([this] { run(); });
    } catch (const std::system_error& failed) {   // no more threads can be started; this ended the program
        seq_->close();
        open_ = false;
        sink_ = nullptr;
        const int error = failed.code().value();
        return OutputStatus::failure(OutputErrorKind::IoError,
            "The MIDI input \"" + sourceName_ + "\" could not be opened. Close other programs and try again."
            "\n\nDetails: its reader thread could not be started (" + system_text(error) + ").", -error);
    }
    return OutputStatus::success();
}

OutputStatus AlsaMidiInput::close()
{
    if (!open_ && !thread_.joinable()) return OutputStatus::success();
    stop_ = 1;
    if (thread_.joinable()) thread_.join();   // the last callback has returned
    seq_->close();
    open_ = false;
    sink_ = nullptr;
    return OutputStatus::success();
}

} // namespace posix
} // namespace midibn
