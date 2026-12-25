#include "alsa_seq.h"

#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace midibn {
namespace posix {
namespace {

void ignore_library_message(const char*, int, const char*, int, const char*, ...) {}

// The kernel's struct snd_seq_client_pool and its question SNDRV_SEQ_IOCTL_GET_CLIENT_POOL (sound/asequencer.h, which cannot be
// included beside the library's own header). The library's snd_seq_get_client_pool asks only about our own client.
struct KernelPool {
    int client, output_pool, input_pool, output_room, output_free, input_free;
    char reserved[64];
};
static_assert(sizeof(KernelPool) == 88, "as in the kernel's header");
const unsigned long kGetClientPool = _IOWR('S', 0x4b, KernelPool);

class RealAlsaSeq : public AlsaSeq {
public:
    ~RealAlsaSeq() override { close(); }

    int open(const char* client_name) override
    {
        close();
        // libasound prints its own English diagnostics to stderr when /dev/snd/seq is missing; the player reports
        // the failure in its own words, so the library's message is silenced (process-wide, once).
        static bool silenced = (snd_lib_error_set_handler(ignore_library_message), true);
        (void)silenced;
        snd_seq_t* handle = nullptr;
        // "hw" is the sequencer device itself (/dev/snd/seq); no ALSA configuration file is needed.
        int result = snd_seq_open(&handle, "hw", SND_SEQ_OPEN_OUTPUT, 0);
        if (result < 0) return result;
        result = snd_seq_set_client_name(handle, client_name);
        if (result < 0) { snd_seq_close(handle); return result; }
        seq_ = handle;
        pollfd device;
        device.fd = -1;
        fd_ = snd_seq_poll_descriptors(handle, &device, 1, POLLOUT) == 1 ? device.fd : -1;
        return 0;
    }

    bool is_open() const override { return seq_ != nullptr; }
    int client_id() const override { return seq_ != nullptr ? snd_seq_client_id(seq_) : -1; }

    int create_output_port(const char* port_name) override
    {
        if (seq_ == nullptr) return -EBADF;
        return snd_seq_create_simple_port(seq_, port_name, SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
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

    int connect_to(int port, int dest_client, int dest_port) override
    {
        if (seq_ == nullptr) return -EBADF;
        return snd_seq_connect_to(seq_, port, dest_client, dest_port);
    }

    int output_direct(snd_seq_event_t& event) override
    {
        return seq_ != nullptr ? snd_seq_event_output_direct(seq_, &event) : -EBADF;
    }

    int output_buffered(snd_seq_event_t& event) override
    {
        return seq_ != nullptr ? snd_seq_event_output(seq_, &event) : -EBADF;
    }

    int output_buffered_run(snd_seq_event_t* events, int count, int& done) override
    {
        done = 0;
        if (seq_ == nullptr) return count > 0 ? -EBADF : 0;
        int result = 0;
        for (; done < count; ++done) {
            result = snd_seq_event_output(seq_, &events[done]);
            if (result < 0) break;
        }
        return result;
    }

    int receiver_rooms(int port, std::vector<AlsaRoom>& rooms) override
    {
        if (seq_ == nullptr || fd_ < 0) return -EBADF;
        snd_seq_query_subscribe_t* query = nullptr;
        snd_seq_query_subscribe_alloca(&query);
        snd_seq_addr_t own;
        own.client = static_cast<unsigned char>(snd_seq_client_id(seq_));
        own.port = static_cast<unsigned char>(port);
        int count = 1;
        for (int i = 0; i < count; ++i) {
            snd_seq_query_subscribe_set_root(query, &own);
            snd_seq_query_subscribe_set_type(query, SND_SEQ_QUERY_SUBS_READ);
            snd_seq_query_subscribe_set_index(query, i);
            const int result = snd_seq_query_port_subscribers(seq_, query);
            if (result == -ENOENT) break;   // no (more) receivers
            if (result < 0) return result;
            count = snd_seq_query_subscribe_get_num_subs(query);
            KernelPool pool = KernelPool();
            pool.client = snd_seq_query_subscribe_get_addr(query)->client;
            if (ioctl(fd_, kGetClientPool, &pool) < 0) {
                if (errno == ENOENT) continue;   // it has just left
                return -errno;
            }
            AlsaRoom room;
            room.size = pool.input_pool;
            room.free = pool.input_free;
            rooms.push_back(room);
        }
        return 0;
    }

    int drain() override { return seq_ != nullptr ? snd_seq_drain_output(seq_) : -EBADF; }
    int drop_output() override { return seq_ != nullptr ? snd_seq_drop_output(seq_) : -EBADF; }

    int watch_announcements(int, int) override
    {
        if (seq_ == nullptr) return -EBADF;
        if (watch_ != nullptr) return 0;
        snd_seq_t* handle = nullptr;
        int result = snd_seq_open(&handle, "hw", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK);
        if (result < 0) return result;
        snd_seq_set_client_name(handle, "MIDIBottleneck output watch");
        int port = snd_seq_create_simple_port(handle, "Announce", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_NO_EXPORT,
            SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (port >= 0) result = snd_seq_connect_from(handle, port, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
        else result = port;
        if (result < 0) { snd_seq_close(handle); return result; }
        watch_ = handle;
        return 0;
    }

    int next_announcement(snd_seq_event_t& event) override
    {
        if (watch_ == nullptr) return 0;
        for (int tries = 0; tries < 8; ++tries) {
            snd_seq_event_t* in = nullptr;
            int result = snd_seq_event_input(watch_, &in);
            if (result == -ENOSPC) return result;   // overran: events were lost
            if (result < 0 || in == nullptr) return 0;
            event = *in;
            snd_seq_free_event(in);
            return 1;
        }
        return 0;
    }

    int is_connected_to(int port, int dest_client, int dest_port) override
    {
        if (seq_ == nullptr) return -EBADF;
        snd_seq_port_subscribe_t* subscription = nullptr;
        snd_seq_port_subscribe_alloca(&subscription);
        snd_seq_addr_t sender, dest;
        sender.client = static_cast<unsigned char>(snd_seq_client_id(seq_));
        sender.port = static_cast<unsigned char>(port);
        dest.client = static_cast<unsigned char>(dest_client);
        dest.port = static_cast<unsigned char>(dest_port);
        snd_seq_port_subscribe_set_sender(subscription, &sender);
        snd_seq_port_subscribe_set_dest(subscription, &dest);
        const int result = snd_seq_get_port_subscription(seq_, subscription);
        return result >= 0 ? 1 : result == -ENOENT ? 0 : result;
    }

    void close() override
    {
        if (watch_ != nullptr) snd_seq_close(watch_);
        watch_ = nullptr;
        if (seq_ != nullptr) snd_seq_close(seq_);
        seq_ = nullptr;
        fd_ = -1;
    }

private:
    snd_seq_t* seq_ = nullptr;
    int fd_ = -1;   // the sequencer device behind seq_
    snd_seq_t* watch_ = nullptr;
};

} // namespace

bool AlsaPortWatch::open()
{
    close();
    snd_lib_error_set_handler(ignore_library_message);
    if (snd_seq_open(&seq_, "hw", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0) { seq_ = nullptr; return false; }
    snd_seq_set_client_name(seq_, "MIDIBottleneck device watch");
    const int port = snd_seq_create_simple_port(seq_, "Announce", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_NO_EXPORT,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    pollfd device;
    device.fd = -1;
    if (port < 0 || snd_seq_connect_from(seq_, port, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE) < 0 ||
        snd_seq_poll_descriptors(seq_, &device, 1, POLLIN) != 1) { close(); return false; }
    fd_ = device.fd;
    seen_ = look();
    return true;
}

void AlsaPortWatch::close()
{
    if (seq_ != nullptr) snd_seq_close(seq_);
    seq_ = nullptr;
    fd_ = -1;
}

bool AlsaPortWatch::changed()
{
    if (seq_ == nullptr) return false;
    for (int i = 0; i < 4096; ++i) {   // -ENOSPC: some were lost, the look below finds out what they said
        snd_seq_event_t* event = nullptr;
        const int result = snd_seq_event_input(seq_, &event);
        if (result < 0 && result != -ENOSPC && result != -EINTR) break;
        if (result >= 0 && event == nullptr) break;
    }
    const std::string now = look();
    if (now == seen_) return false;
    seen_ = now;
    return true;
}

std::string AlsaPortWatch::look()
{
    std::string ports;
    snd_seq_client_info_t* client = nullptr;
    snd_seq_port_info_t* port = nullptr;
    snd_seq_client_info_alloca(&client);
    snd_seq_port_info_alloca(&port);
    snd_seq_client_info_set_client(client, -1);
    while (snd_seq_query_next_client(seq_, client) >= 0) {
        const int id = snd_seq_client_info_get_client(client);
        if (snd_seq_client_info_get_pid(client) == ::getpid()) continue;
        snd_seq_port_info_set_client(port, id);
        snd_seq_port_info_set_port(port, -1);
        while (snd_seq_query_next_port(seq_, port) >= 0)
            ports += std::to_string(id) + ":" + std::to_string(snd_seq_port_info_get_port(port)) + " " + std::to_string(snd_seq_port_info_get_capability(port)) +
                " " + snd_seq_client_info_get_name(client) + ": " + snd_seq_port_info_get_name(port) + "\n";
    }
    return ports;
}

std::unique_ptr<AlsaSeq> make_real_alsa_seq() { return std::unique_ptr<AlsaSeq>(new RealAlsaSeq()); }

} // namespace posix
} // namespace midibn
