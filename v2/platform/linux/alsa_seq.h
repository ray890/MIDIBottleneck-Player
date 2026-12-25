// The seam between the ALSA MIDI output and the ALSA sequencer library (Milestone 8, stage 4). The output class calls
// only the few functions below; the real implementation forwards them to libasound, and a unit test substitutes a fake
// that records the exact snd_seq_event_t values the output produced. Nothing here opens a device until open() is called.
#pragma once

#include <alsa/asoundlib.h>

#include <cerrno>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace posix {

// One port of one sequencer client, with the fields the output filters on.
struct AlsaPortInfo {
    int client = 0;
    int port = 0;
    std::string client_name;
    std::string port_name;
    unsigned capability = 0;   // SND_SEQ_PORT_CAP_*
    unsigned type = 0;         // SND_SEQ_PORT_TYPE_*
};

// The waiting room of one program that receives from our port, in places (a short message takes one, a long one takes one plus
// one for every 28 bytes). size 0: it has none (hardware and other ports inside the kernel).
struct AlsaRoom {
    int size = 0;
    int free = 0;
};

// All functions return 0 or a positive value on success and a negative errno value on failure (ALSA's own convention).
class AlsaSeq {
public:
    virtual ~AlsaSeq() {}
    // Opens the sequencer for output and names our client.
    virtual int open(const char* client_name) = 0;
    virtual bool is_open() const = 0;
    virtual int client_id() const = 0;
    // Creates a readable, subscribable application port; returns its port number (>= 0).
    virtual int create_output_port(const char* port_name) = 0;
    // Every port of every client, in the order the sequencer lists them (client 0 included).
    virtual int list_ports(std::vector<AlsaPortInfo>& ports) = 0;
    // Subscribes our output port to the destination.
    virtual int connect_to(int port, int dest_client, int dest_port) = 0;
    // snd_seq_event_output_direct: delivered at once, no output buffer, no queue.
    virtual int output_direct(snd_seq_event_t& event) = 0;
    // snd_seq_event_output: appended to the output buffer (drained by drain() or when the buffer is full).
    virtual int output_buffered(snd_seq_event_t& event) = 0;
    // output_buffered for events[0 .. count-1] in this order, stopping at the first that returns a negative
    // value. `done` is how many were buffered; the result is that negative value, or the last call's result. The default
    // loops over output_buffered (so a test's fake records each event); the real one calls the library directly.
    virtual int output_buffered_run(snd_seq_event_t* events, int count, int& done)
    {
        int result = 0;
        for (done = 0; done < count; ++done) {
            result = output_buffered(events[done]);
            if (result < 0) break;
        }
        return result;
    }
    // fills `rooms` with the waiting room of every receiver subscribed to our port (another program can be connected
    // to it as well as the chosen one). Negative: it cannot be told. The default cannot tell, so nothing is held back.
    virtual int receiver_rooms(int /*port*/, std::vector<AlsaRoom>& /*rooms*/) { return -ENOSYS; }
    virtual int drain() = 0;          // snd_seq_drain_output
    virtual int drop_output() = 0;    // snd_seq_drop_output: discards what is buffered and not yet sent
    virtual void close() = 0;
    // a non-blocking watch on System:Announce so a destination that goes away is noticed. watch_announcements
    // opens (best effort) a small input client subscribed to the announcements; next_announcement copies the next waiting
    // event into `event` and returns 1, or returns 0 when none is waiting (or no watch is open). close() ends the watch.
    // The defaults do nothing, so a sequencer without a watch behaves as before.
    virtual int watch_announcements(int /*own_client*/, int /*own_port*/) { return 0; }
    // -ENOSPC when announcements were lost (more came than the watch holds, for example during a long pause).
    virtual int next_announcement(snd_seq_event_t& /*event*/) { return 0; }
    // is our port still subscribed to the destination? 0 = no, positive = yes, negative = it cannot be told.
    virtual int is_connected_to(int /*port*/, int /*dest_client*/, int /*dest_port*/) { return 1; }
};

// Tells when the MIDI ports of other programs and devices change (LINUXGAPS), so the lists follow plugging and unplugging at once,
// as on Windows. Main thread only. The program's own ports are left out: looking at the lists or opening a port must not look like news.
class AlsaPortWatch {
public:
    AlsaPortWatch() {}
    ~AlsaPortWatch() { close(); }
    AlsaPortWatch(const AlsaPortWatch&) = delete;
    AlsaPortWatch& operator=(const AlsaPortWatch&) = delete;
    bool open();                 // false: there is no sequencer
    void close();
    int fd() const { return fd_; }   // readable when announcements wait; -1 when closed
    bool changed();              // takes the waiting announcements; true when the ports are not the ones of the last look
private:
    std::string look();
    snd_seq_t* seq_ = nullptr;
    int fd_ = -1;
    std::string seen_;
};

// The real implementation over libasound ("hw", blocking output).
std::unique_ptr<AlsaSeq> make_real_alsa_seq();

} // namespace posix
} // namespace midibn
