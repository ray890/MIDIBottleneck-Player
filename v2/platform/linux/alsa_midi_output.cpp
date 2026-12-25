#include "alsa_midi_output.h"

#include "linux_platform.h"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <sched.h>

namespace midibn {
namespace posix {
namespace {

using platform::OutputErrorKind;
using platform::OutputStatus;

const size_t kSysexChunkBytes = 512;   // one sequencer event of a long message; a chunk is delivered before the next is written

const int kNoRoomLimit = 1 << 30;      // the receiver has no waiting room to overfill, or it cannot be asked
// the kernel's own number for the "Midi Through" client (SNDRV_SEQ_CLIENT_DUMMY). Numbers below 16 are given out
// by the kernel only, so no program or sound card can have it, and it is the same whatever the client is called.
const int kMidiThroughClient = 14;

const int kSpareRoom = 16;             // places left for other programs that send to the same receiver

int places_for_sysex(size_t bytes) { return 1 + static_cast<int>((bytes + sizeof(snd_seq_event_t) - 1) / sizeof(snd_seq_event_t)); }

std::string system_text(int error) { return std::strerror(error); }

// One short pause while the receiver has no room: yield first (the receiver is usually about to read), then
// sleep a fraction of a millisecond so a slow receiver is not spun against.
void pause_for_full_queue(int attempt)
{
    if (attempt < 32) { sched_yield(); return; }
    timespec pause;
    pause.tv_sec = 0;
    pause.tv_nsec = 200 * 1000;
    nanosleep(&pause, nullptr);
}

} // namespace

AlsaMidiOutput::AlsaMidiOutput() : seq_(make_real_alsa_seq()) {}
AlsaMidiOutput::AlsaMidiOutput(std::unique_ptr<AlsaSeq> seq) : seq_(std::move(seq)) {}
AlsaMidiOutput::~AlsaMidiOutput() { close(); }

// ---------------------------------------------------------------- wording

std::string AlsaMidiOutput::unavailable_text(int error)
{
    switch (error) {
    case ENOENT:
    case ENODEV:
    case ENXIO:
        return "The ALSA sequencer is not available on this system (no /dev/snd/seq).";
    case EACCES:
    case EPERM:
        return "This user is not allowed to use the ALSA sequencer (/dev/snd/seq). "
               "Add the user to the audio group, sign in again and try again.";
    case EBUSY:
        return "The ALSA sequencer is busy and cannot be opened right now. Close other MIDI programs and try again.";
    case ENOMEM:
        return "There is not enough memory to open the ALSA sequencer. Close other programs and try again.";
    default:
        return "The ALSA sequencer could not be opened (" + system_text(error) + ").";
    }
}

OutputStatus AlsaMidiOutput::alsa_failure(const std::string& what, int error) const
{
    std::string text;
    if (error == EAGAIN)
        text = what + " The receiving MIDI port's queue stayed full: the program behind it is not reading its MIDI "
               "messages fast enough (or has stopped).";
    else if (error == ENOENT || error == ENXIO || error == ENODEV || error == EPIPE)
        text = what + " The MIDI port is no longer available. It may have been unplugged or its program closed. "
               "Choose the output again.";
    else
        text = what + " (" + system_text(error) + ")";
    return OutputStatus::failure(OutputErrorKind::IoError, text, -error);
}

// ---------------------------------------------------------------- devices

std::vector<platform::OutputDeviceInfo> AlsaMidiOutput::destinations_from(const std::vector<AlsaPortInfo>& ports, int own_client)
{
    std::vector<platform::OutputDeviceInfo> devices;
    const unsigned need = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
    for (size_t i = 0; i < ports.size(); ++i) {
        const AlsaPortInfo& port = ports[i];
        if (port.client == own_client || port.client == SND_SEQ_CLIENT_SYSTEM) continue;   // client 0: Timer, Announce
        if ((port.capability & need) != need) continue;
        if (port.capability & SND_SEQ_PORT_CAP_NO_EXPORT) continue;
        platform::OutputDeviceInfo info;
        info.device_id = make_device_id(port.client, port.port);
        info.passes_on_only = port.client == kMidiThroughClient;
        std::string label = port.client_name;
        if (!port.port_name.empty() && port.port_name != port.client_name) label += ": " + port.port_name;
        info.name = label + " (" + std::to_string(port.client) + ":" + std::to_string(port.port) + ")";
        devices.push_back(info);
    }
    return devices;
}

std::vector<platform::OutputDeviceInfo> AlsaMidiOutput::enumerate_devices()
{
    AlsaMidiOutput output;
    return output.enumerate();
}

std::vector<platform::OutputDeviceInfo> AlsaMidiOutput::enumerate() const
{
    lastEnumerationError_.clear();
    std::vector<platform::OutputDeviceInfo> none;
    bool temporary = !seq_->is_open();
    if (temporary) {
        int result = seq_->open(kClientName);
        if (result < 0) {
            lastEnumerationError_ = unavailable_text(-result);
            return none;
        }
    }
    std::vector<AlsaPortInfo> ports;
    int result = seq_->list_ports(ports);
    int own = seq_->client_id();
    if (temporary) seq_->close();
    if (result < 0) {
        lastEnumerationError_ = "The list of MIDI ports could not be read from the ALSA sequencer (" + system_text(-result) + ").";
        return none;
    }
    return destinations_from(ports, own);
}

// ---------------------------------------------------------------- open / close

OutputStatus AlsaMidiOutput::open(uint32_t deviceId)
{
    close();
    int destClient = device_client(deviceId);
    int destPort = device_port(deviceId);
    std::string name = std::to_string(destClient) + ":" + std::to_string(destPort);
    int result = seq_->open(kClientName);
    if (result < 0)
        return OutputStatus::failure(OutputErrorKind::IoError, unavailable_text(-result), result);
    // Look the destination up by name, for the status line and to say plainly when it has gone.
    std::vector<AlsaPortInfo> ports;
    if (seq_->list_ports(ports) >= 0) {
        std::vector<platform::OutputDeviceInfo> destinations = destinations_from(ports, seq_->client_id());
        bool found = false;
        for (size_t i = 0; i < destinations.size(); ++i)
            if (destinations[i].device_id == deviceId) { name = destinations[i].name; found = true; break; }
        if (!found) {
            seq_->close();
            return OutputStatus::failure(OutputErrorKind::IoError,
                "The MIDI port " + name + " is not available in the ALSA sequencer. It may have been unplugged or its "
                "program closed. Choose the output again.", -ENOENT);
        }
    }
    int port = seq_->create_output_port(kPortName);
    if (port < 0) {
        seq_->close();
        return alsa_failure("The player could not create its MIDI output port in the ALSA sequencer.", -port);
    }
    // Best effort: without it a lost destination is not noticed. Before the connection, so a destination that goes away right
    // after it is seen.
    seq_->watch_announcements(seq_->client_id(), port);
    result = seq_->connect_to(port, destClient, destPort);
    if (result < 0) {
        seq_->close();
        return alsa_failure("The player could not connect to the MIDI port " + name + ".", -result);
    }
    port_ = port;
    destClient_ = destClient;
    destPort_ = destPort;
    destName_ = name;
    connected_ = true;
    inBatch_ = false;
    deferredError_ = 0;
    unsent_ = 0;
    ask_room(1);
    lastWatchTicks_ = performance_counter();
    sinceWatch_ = 0;
    assembler_.reset();
    watch_destination(true);   // announcements that came while connecting (a destination that vanished in between)
    return OutputStatus::success();
}

OutputStatus AlsaMidiOutput::close()
{
    assembler_.reset();
    if (!connected_ && !seq_->is_open()) return OutputStatus::success();
    if (connected_ && inBatch_) drain_buffered();
    inBatch_ = false;
    connected_ = false;
    seq_->close();   // closing the client removes the subscription
    port_ = -1;
    return OutputStatus::success();
}

std::string AlsaMidiOutput::path_description() const
{
    if (!connected_) return std::string();
    return "ALSA sequencer, sending directly to " + destName_ + ".";
}

// ---------------------------------------------------------------- short messages

bool AlsaMidiOutput::make_short_event(uint32_t packed, int source_port, snd_seq_event_t& event)
{
    const unsigned status = packed & 0xFFu;
    const unsigned d1 = (packed >> 8) & 0x7Fu;
    const unsigned d2 = (packed >> 16) & 0x7Fu;
    if (status < 0x80u) return false;
    std::memset(&event, 0, sizeof(event));
    snd_seq_ev_set_source(&event, source_port);
    snd_seq_ev_set_subs(&event);
    snd_seq_ev_set_direct(&event);
    if (status < 0xF0u) {
        const unsigned channel = status & 0x0Fu;
        switch (status & 0xF0u) {
        case 0x80: snd_seq_ev_set_noteoff(&event, channel, d1, d2); break;
        case 0x90: snd_seq_ev_set_noteon(&event, channel, d1, d2); break;   // velocity 0 stays a note-on of velocity 0
        case 0xA0: snd_seq_ev_set_keypress(&event, channel, d1, d2); break;
        case 0xB0: snd_seq_ev_set_controller(&event, channel, d1, d2); break;
        case 0xC0: snd_seq_ev_set_pgmchange(&event, channel, d1); break;
        case 0xD0: snd_seq_ev_set_chanpress(&event, channel, d1); break;
        default: // 0xE0
            snd_seq_ev_set_pitchbend(&event, channel, static_cast<int>(d1 | (d2 << 7)) - 8192);
            break;
        }
        return true;
    }
    switch (status) {
    case 0xF1: event.type = SND_SEQ_EVENT_QFRAME; event.data.control.value = static_cast<int>(d1); return true;
    case 0xF2: event.type = SND_SEQ_EVENT_SONGPOS; event.data.control.value = static_cast<int>(d1 | (d2 << 7)); return true;
    case 0xF3: event.type = SND_SEQ_EVENT_SONGSEL; event.data.control.value = static_cast<int>(d1); return true;
    case 0xF6: event.type = SND_SEQ_EVENT_TUNE_REQUEST; return true;
    case 0xF8: event.type = SND_SEQ_EVENT_CLOCK; return true;
    case 0xFA: event.type = SND_SEQ_EVENT_START; return true;
    case 0xFB: event.type = SND_SEQ_EVENT_CONTINUE; return true;
    case 0xFC: event.type = SND_SEQ_EVENT_STOP; return true;
    case 0xFE: event.type = SND_SEQ_EVENT_SENSING; return true;
    case 0xFF: event.type = SND_SEQ_EVENT_RESET; return true;
    default: return false;
    }
}

// Room. A program's messages wait in a room of limited size (200 places unless it asks for more, at most
// 2,000) until it reads them. The sequencer does not block when the room is full, even on a blocking handle: it refuses the
// message (-EAGAIN) AND marks the receiver as overrun, and the receiver's next read then throws away everything that was
// waiting (Linux 6.8, sound/core/seq: snd_seq_fifo_event_in, snd_seq_read). So a full room is never tried:
//   - ask_room asks how many places are free. Only our own messages use them up (the receiver only frees places), so the
//     answer is good for that many messages: one question for up to 184 messages at 200 places, 1,984 at 2,000, not one
//     per message. A few places are left for other programs; the fullest receiver counts when there are several.
//   - claim_room takes places. With none left it first sends what is buffered, then waits until the receiver has read.
//     After 2 seconds without room (a stuck receiver) it gives up with -EAGAIN and nothing is sent.
//   - end_send_batch asks again early, after its messages have gone, so an ordinary song's messages are never held up.
// Hardware ports have no such room and are sent to without limit.
int AlsaMidiOutput::ask_room(int places)
{
    rooms_.clear();
    int least = kNoRoomLimit;
    if (seq_->receiver_rooms(port_, rooms_) >= 0) {
        for (size_t i = 0; i < rooms_.size(); ++i) {
            const int size = rooms_[i].size;
            if (size <= 0) continue;
            const int spare = size / 8 < kSpareRoom ? size / 8 : kSpareRoom;
            int room = rooms_[i].free - spare;
            if (rooms_[i].free >= size && room < places) room = places;   // empty: more room will never come
            if (room < least) least = room;
        }
    }
    room_ = least > 0 ? least : 0;
    askBelow_ = room_ == kNoRoomLimit ? 0 : room_ / 2;
    return room_;
}

int AlsaMidiOutput::claim_room(int places)
{
    if (room_ < places) {
        if (unsent_ > 0) {   // these have their places already; they must not wait for more room
            const int result = drain_buffered();
            if (result < 0) return result;
        }
        if (ask_room(places) < places) return wait_while_full(places, [] { return 0; });
    }
    room_ -= places;
    return 0;
}

// The call may still be refused when another program filled the room in the meantime, or when the receiver cannot be asked.
// The refused message was not delivered and a drain keeps what it could not write, so the same call is made again, in the
// same order, once there is room. It is not exact for the receiver: what was waiting there is lost (see above), and a
// second receiver of the same port gets the refused message twice.
template <class Call>
int AlsaMidiOutput::retry_when_full(int places, Call call)
{
    int result = call();
    if (result != -EAGAIN) return result;
    return wait_while_full(places, call);
}

// Waits until the receiver has room for `places`, then makes the call. The wait is limited (fullQueueWaitMs_).
template <class Call>
int AlsaMidiOutput::wait_while_full(int places, Call call)
{
    int result = -EAGAIN;
    const int64_t start = performance_counter();
    const int64_t limit = static_cast<int64_t>(fullQueueWaitMs_) * 1000000;
    for (int attempt = 0;; ++attempt) {
        if (performance_counter() - start >= limit) return result;
        pause_for_full_queue(attempt);
        if (ask_room(places) < places) continue;
        result = call();
        if (result != -EAGAIN) break;
    }
    room_ -= places;
    ++fullQueueWaits_;
    fullQueueWaitNs_ += performance_counter() - start;
    return result;
}

// Buffers one short message (one place). The library writes its buffer out by itself when it is full, so this can be refused.
int AlsaMidiOutput::buffer_event(snd_seq_event_t& event)
{
    int result = claim_room(1);
    if (result >= 0) result = retry_when_full(unsent_ + 1, [&] { return seq_->output_buffered(event); });
    if (result >= 0) ++unsent_;
    return result;
}

int AlsaMidiOutput::drain_buffered()
{
    const int result = retry_when_full(unsent_ > 0 ? unsent_ : 1, [&] { return seq_->drain(); });
    if (result >= 0) unsent_ = 0;
    return result;
}

// The sequencer's result for one event (negative: an error code).
int AlsaMidiOutput::send_event(snd_seq_event_t& event)
{
    if (inBatch_) return buffer_event(event);
    int result;
    if (pattern_ == AlsaSendPattern::BufferedEach) {
        result = buffer_event(event);
        if (result >= 0) result = drain_buffered();
    } else {
        result = claim_room(1);
        if (result >= 0) result = retry_when_full(1, [&] { return seq_->output_direct(event); });
    }
    return result;
}

OutputStatus AlsaMidiOutput::send_short(uint32_t packed)
{
    OutputStatus failure;   // stays the success value when try_send_short returns true
    try_send_short(packed, failure);
    return failure;
}

// The cheap success path: the same checks, sequencer calls and failure status as send_short always
// had, but no status object is built or destroyed for a message that was sent.
bool AlsaMidiOutput::try_send_short(uint32_t packed, OutputStatus& failure)
{
    if (!connected_) {
        failure = OutputStatus::failure(OutputErrorKind::InvalidOperation, "No MIDI output device is open.");
        return false;
    }
    if ((++sinceWatch_ & 31u) == 0) watch_destination(false);
    if (deferredError_ != 0) {
        int error = deferredError_;
        deferredError_ = 0;
        failure = alsa_failure("MIDI messages could not be sent through the ALSA sequencer.", error);
        return false;
    }
    snd_seq_event_t event;
    if (!make_short_event(packed, port_, event)) {
        failure = OutputStatus::failure(OutputErrorKind::InvalidOperation,
            "This MIDI message cannot be sent through the ALSA sequencer.");
        return false;
    }
    const int result = send_event(event);
    if (result < 0) {
        failure = alsa_failure("A MIDI message could not be sent through the ALSA sequencer.", -result);
        return false;
    }
    return true;
}

// see the header. Every way out leaves `processed` at the number of messages finished, as MidiOutput asks.
bool AlsaMidiOutput::try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, OutputStatus& failure)
{
    // Outside a Batched batch (or not open, or a drain error waiting to be reported): the plain loop over try_send_short,
    // which reports the first message's failure exactly as before.
    if (!inBatch_ || !connected_ || deferredError_ != 0) return platform::MidiOutput::try_send_short_group(packed, count, processed, failure);
    const uint32_t kRun = 64;   // the engine's largest group (kSendGroupMaxLimit); longer arrays go in runs of this size
    snd_seq_event_t events[kRun];
    uint32_t i = 0;
    while (i < count) {
        uint32_t built = 0;
        while (built < kRun && i + built < count && make_short_event(packed[i + built], port_, events[built])) ++built;
        if (built == 0) {   // packed[i] has no sequencer event: the same refusal as try_send_short
            failure = OutputStatus::failure(OutputErrorKind::InvalidOperation, "This MIDI message cannot be sent through the ALSA sequencer.");
            return false;
        }
        uint32_t k = 0;
        while (k < built) {
            // As many as the receiver has room for; when it has none, one message that waits for it.
            int done = 0;
            int result = -EAGAIN;
            if (room_ > 0) {
                const int left = static_cast<int>(built - k);
                result = seq_->output_buffered_run(events + k, left < room_ ? left : room_, done);
                room_ -= done;
                unsent_ += done;
            }
            k += static_cast<uint32_t>(done);
            processed = i + k;
            if (result >= 0) continue;
            // events[k] was refused: a full destination queue is waited out exactly as one send would wait it out.
            if (result == -EAGAIN) {
                snd_seq_event_t& event = events[k];
                if (room_ > 0) {
                    result = wait_while_full(unsent_ + 1, [&] { return seq_->output_buffered(event); });
                    if (result >= 0) ++unsent_;
                } else {
                    result = buffer_event(event);
                }
            }
            if (result < 0) {
                failure = alsa_failure("A MIDI message could not be sent through the ALSA sequencer.", -result);
                return false;
            }
            processed = i + ++k;
        }
        i += built;
    }
    return true;
}

void AlsaMidiOutput::begin_send_batch()
{
    if (connected_ && pattern_ == AlsaSendPattern::Batched) inBatch_ = true;
}

void AlsaMidiOutput::end_send_batch()
{
    if (!inBatch_) return;
    inBatch_ = false;
    const int result = drain_buffered();
    if (result < 0) deferredError_ = -result;
    else if (room_ < askBelow_) ask_room(1);
    watch_destination(false);
}

bool AlsaMidiOutput::announcement_means_gone(const snd_seq_event_t& e, int destClient, int destPort, int ownClient, int ownPort)
{
    switch (e.type) {
    case SND_SEQ_EVENT_PORT_EXIT: return e.data.addr.client == destClient && e.data.addr.port == destPort;
    case SND_SEQ_EVENT_CLIENT_EXIT: return e.data.addr.client == destClient;
    case SND_SEQ_EVENT_PORT_UNSUBSCRIBED:
        return e.data.connect.sender.client == ownClient && e.data.connect.sender.port == ownPort &&
               e.data.connect.dest.client == destClient && e.data.connect.dest.port == destPort;
    default: return false;
    }
}

// Called from the send paths: at most every 5 ms unless forced; never blocks (the watch is non-blocking).
void AlsaMidiOutput::watch_destination(bool force)
{
    if (!connected_) return;
    const int64_t now = performance_counter();
    if (!force && now - lastWatchTicks_ < 5 * 1000000) return;
    lastWatchTicks_ = now;
    snd_seq_event_t event;
    for (int i = 0; i < 64; ++i) {
        const int got = seq_->next_announcement(event);
        if (got == -ENOSPC) {   // some were lost, perhaps the one about our destination: ask
            if (seq_->is_connected_to(port_, destClient_, destPort_) == 0) deferredError_ = ENODEV;
            room_ = 0;
            continue;
        }
        if (got <= 0) break;
        if (announcement_means_gone(event, destClient_, destPort_, seq_->client_id(), port_)) deferredError_ = ENODEV;
        if (event.type == SND_SEQ_EVENT_PORT_SUBSCRIBED && event.data.connect.sender.client == seq_->client_id())
            room_ = 0;   // another program was connected to our port: ask about its room too
    }
}

// ---------------------------------------------------------------- long messages

OutputStatus AlsaMidiOutput::send_long(const output::SystemExclusiveEvent& fragment)
{
    if (!connected_) return OutputStatus::failure(OutputErrorKind::InvalidOperation, "No MIDI output device is open.");
    if (fragment.length == 0) return OutputStatus::success();
    // As for WinMM: an F0 event starts a packet, an F7 event continues it, and only a complete F0...F7 message is sent.
    output::SystemExclusivePacket packet;
    if (!assembler_.accept(fragment, packet)) return OutputStatus::success();
    // A long message goes out in chunks; each is delivered before the next is written, so the order is exact.
    if (inBatch_) {   // keep the order of earlier buffered short messages
        int result = drain_buffered();
        if (result < 0) return alsa_failure("A MIDI message could not be sent through the ALSA sequencer.", -result);
    }
    size_t offset = 0;
    while (offset < packet.bytes.size()) {
        size_t count = packet.bytes.size() - offset;
        if (count > kSysexChunkBytes) count = kSysexChunkBytes;
        snd_seq_event_t event;
        std::memset(&event, 0, sizeof(event));
        snd_seq_ev_set_source(&event, port_);
        snd_seq_ev_set_subs(&event);
        snd_seq_ev_set_direct(&event);
        snd_seq_ev_set_sysex(&event, static_cast<unsigned>(count), const_cast<uint8_t*>(packet.bytes.data() + offset));
        const int places = places_for_sysex(count);
        int result = claim_room(places);
        if (result >= 0) result = retry_when_full(places, [&] { return seq_->output_direct(event); });
        if (result < 0)
            return alsa_failure("A System Exclusive message could not be sent through the ALSA sequencer.", -result);
        offset += count;
    }
    return OutputStatus::success();
}

// ---------------------------------------------------------------- reset and panic

// As v1 Reset: discards any unfinished System Exclusive message and what is buffered but not yet sent. Like WinMM's
// reset it sends no controller messages of its own; reset_and_silence() follows it with panic().
OutputStatus AlsaMidiOutput::reset()
{
    assembler_.reset();
    if (!connected_) return OutputStatus::success();
    inBatch_ = false;
    if (deferredError_ != ENODEV) deferredError_ = 0;   // a lost destination stays lost
    seq_->drop_output();
    unsent_ = 0;
    return OutputStatus::success();
}

// As v1 Panic: per channel CC120, CC123, CC64 = 0 (the shared panic_message order), written in one drain.
OutputStatus AlsaMidiOutput::panic()
{
    if (!connected_) return OutputStatus::success();
    inBatch_ = false;
    if (deferredError_ != ENODEV) deferredError_ = 0;
    for (int i = 0; i < platform::kPanicMessageCount; ++i) {
        snd_seq_event_t event;
        make_short_event(platform::panic_message(i).packed, port_, event);
        int result = buffer_event(event);
        if (result < 0) {
            seq_->drop_output();
            unsent_ = 0;
            return alsa_failure(std::string("The ") + platform::panic_message(i).name +
                " panic message could not be sent through the ALSA sequencer.", -result);
        }
    }
    int result = drain_buffered();
    if (result < 0) return alsa_failure("The panic messages could not be sent through the ALSA sequencer.", -result);
    return OutputStatus::success();
}

} // namespace posix
} // namespace midibn
