// faults in the player's Linux MIDI and file code. Every MIDI port is made up; no sequencer is needed.
// Built and run by linux_faults.sh. exit 0 = pass, 1 = fail, 2 = could not run
#include "alsa_midi_input.h"
#include "alsa_midi_output.h"
#include "linux_platform.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace midibn;
using namespace midibn::posix;

static int g_failures = 0;
static void check(bool ok, const char* what)
{
    if (!ok) ++g_failures;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
}

// ------------------------------------------------ a system with no more threads to give
static std::atomic<bool> g_no_threads{ false };
extern "C" int pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* p) noexcept
{
    typedef int (*Create)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
    static Create real = reinterpret_cast<Create>(dlsym(RTLD_NEXT, "pthread_create"));
    return g_no_threads.load() ? EAGAIN : real(t, a, f, p);
}

// ------------------------------------------------ the output
struct FakeOut : AlsaSeq {
    bool opened = false, watching = false, connected = false, leavesAfterConnect = false;
    std::deque<snd_seq_event_t> events;
    int lost = 0;   // the next N looks say that announcements were lost
    void destination_leaves()
    {
        connected = false;
        snd_seq_event_t e;
        std::memset(&e, 0, sizeof(e));
        e.type = SND_SEQ_EVENT_CLIENT_EXIT;
        e.data.addr.client = 20;
        if (watching) events.push_back(e);
    }
    int open(const char*) override { opened = true; return 0; }
    bool is_open() const override { return opened; }
    int client_id() const override { return 128; }
    int create_output_port(const char*) override { return 0; }
    int list_ports(std::vector<AlsaPortInfo>& out) override
    {
        AlsaPortInfo p;
        p.client = 20; p.client_name = "Synth"; p.port_name = "Synth";
        p.capability = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
        out.push_back(p);
        return 0;
    }
    int connect_to(int, int, int) override { connected = true; if (leavesAfterConnect) destination_leaves(); return 0; }
    int output_direct(snd_seq_event_t&) override { return 28; }   // the sequencer reports nothing when nobody is connected
    int output_buffered(snd_seq_event_t&) override { return 28; }
    int drain() override { return 0; }
    int drop_output() override { return 0; }
    void close() override { opened = watching = connected = false; }
    int watch_announcements(int, int) override { watching = true; return 0; }
    int next_announcement(snd_seq_event_t& e) override
    {
        if (lost > 0) { --lost; return -ENOSPC; }
        if (events.empty()) return 0;
        e = events.front(); events.pop_front();
        return 1;
    }
    virtual int is_connected_to(int, int, int) { return connected ? 1 : 0; }   // (an earlier version does not ask)
};

static bool send_reports(AlsaMidiOutput& output)   // does one of the next 100 messages report a lost port?
{
    usleep(10000);
    platform::OutputStatus failure;
    for (int i = 0; i < 100; ++i)
        if (!output.try_send_short(0x643C90u, failure)) return failure.message.find("no longer available") != std::string::npos;
    return false;
}

static void output_cases()
{
    {
        FakeOut* fake = new FakeOut();
        AlsaMidiOutput output{ std::unique_ptr<AlsaSeq>(fake) };
        check(output.open(20 * 256).ok() && !send_reports(output), "output: a present port gets its messages");
        fake->lost = 1;
        check(!send_reports(output), "output: lost announcements alone are no reason to stop");
        fake->connected = false;   // it went away, and that announcement was among the lost ones
        fake->lost = 1;
        check(send_reports(output), "output: a port that went away while announcements were lost is reported");
    }
    {
        FakeOut* fake = new FakeOut();
        fake->leavesAfterConnect = true;
        AlsaMidiOutput output{ std::unique_ptr<AlsaSeq>(fake) };
        check(!output.open(20 * 256).ok() || send_reports(output), "output: a port that goes away right after the connection is reported");
    }
}

// ------------------------------------------------ the input
struct FakeIn : AlsaSeqInput {
    std::atomic<int> lost{ 0 };
    std::atomic<bool> connected{ true };
    bool opened = false;
    int open(const char*) override { opened = true; return 0; }
    bool is_open() const override { return opened; }
    int client_id() const override { return 129; }
    int create_input_port(const char*) override { return 0; }
    int list_ports(std::vector<AlsaPortInfo>&) override { return 0; }
    int connect_from(int, int, int) override { return 0; }
    int wait_event(int, snd_seq_event_t&) override
    {
        if (lost.load() > 0) { lost.fetch_sub(1); return -ENOSPC; }
        usleep(5000);
        return 0;
    }
    void close() override { opened = false; }
    virtual int is_connected_from(int, int, int) { return connected ? 1 : 0; }
};

struct Sink : platform::MidiInputSink {
    std::atomic<int> errors{ 0 }, gone{ 0 };
    void on_short_message(int, uint32_t) override {}
    void on_long_data(int, const uint8_t*, size_t) override {}
    void on_input_error(int) override { errors.fetch_add(1); }
    void on_input_lost(int, const std::string&) override { gone.fetch_add(1); }
};

static void input_cases()
{
    {
        FakeIn* fake = new FakeIn();
        Sink sink;
        AlsaMidiInput input{ std::unique_ptr<AlsaSeqInput>(fake) };
        check(input.open(24 * 256, &sink, 0).ok(), "input: opens");
        fake->lost = 1;
        usleep(100000);
        check(sink.errors == 1 && sink.gone == 0, "input: lost messages from a present keyboard are an error, not the end");
        fake->connected = false;
        fake->lost = 1;
        usleep(100000);
        check(sink.gone == 1, "input: a keyboard that went away while messages were lost is reported");
        input.close();
    }
    {
        FakeIn* fake = new FakeIn();
        Sink sink;
        AlsaMidiInput input{ std::unique_ptr<AlsaSeqInput>(fake) };
        bool threw = false;
        platform::OutputStatus status;
        g_no_threads = true;
        try { status = input.open(24 * 256, &sink, 0); } catch (const std::exception&) { threw = true; }
        g_no_threads = false;
        check(!threw && !status.ok() && !input.is_open(), "input: no thread to be had is a message, not the end of the program");
        if (!threw) check(input.open(24 * 256, &sink, 0).ok(), "input: and it opens the next time");
    }
}

// ------------------------------------------------ files
static void file_cases()
{
    char folder[] = "/tmp/midibn-review-XXXXXX";
    if (mkdtemp(folder) == nullptr) { std::printf("COULD NOT RUN: no temporary folder\n"); std::exit(2); }
    const std::string plain = std::string(folder) + "/plain.mid", pipe = std::string(folder) + "/pipe.mid";
    std::FILE* f = std::fopen(plain.c_str(), "wb");
    if (f == nullptr || std::fputs("MThd", f) < 0 || std::fclose(f) != 0 || mkfifo(pipe.c_str(), 0600) != 0) { std::printf("COULD NOT RUN: no test files\n"); std::exit(2); }
    PosixFileSystem files;
    std::string error;
    std::unique_ptr<platform::ByteSource> source = files.open_read(plain, error);
    uint8_t bytes[4] = {};
    check(source && source->size() == 4 && source->read_at(0, bytes, 4) == 4 && bytes[0] == 'M', "files: a file is read");
    std::atomic<bool> done{ false };
    bool refused = false;
    std::thread opener([&] { std::string why; refused = files.open_read(pipe, why) == nullptr; done = true; });
    for (int i = 0; i < 200 && !done; ++i) usleep(10000);
    const bool inTime = done;
    if (!inTime) { const int w = ::open(pipe.c_str(), O_WRONLY); opener.join(); ::close(w); }   // lets the waiting thread go
    else opener.join();
    check(inTime && refused, "files: a named pipe is refused at once instead of waited for");
    unlink(plain.c_str()); unlink(pipe.c_str()); rmdir(folder);
}

int main()
{
    output_cases();
    input_cases();
    file_cases();
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
