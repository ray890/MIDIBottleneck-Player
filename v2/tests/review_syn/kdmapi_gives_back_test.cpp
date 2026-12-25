// what the player does when a KDMAPI provider still holds a long message after a reset. The provider is made up.
//   kdmapi_gives_back_test [group]     exit 0 = pass, 1 = fail, 2 = could not run (no such group)
#include <windows.h>
#include <mmsystem.h>
#include "kdmapi_midi_output.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

using namespace midibn;
using namespace midibn::win32;
// never called here (the made-up provider has no timed session); the real ones are in win32_timing.cpp
namespace midibn { namespace win32 { void note_stamped_output_open(bool) {} int64_t slept_ticks() { return 0; } } }

// Memory the made-up provider holds: a delete of such a block is counted, and the block kept, so the test itself stays sound.
static void* g_held[64];
static int g_heldCount = 0, g_freedWhileHeld = 0;
static void hold(void* p) { if (g_heldCount < 64) g_held[g_heldCount++] = p; }
static void let_go(void* p) { for (int i = 0; i < g_heldCount; ++i) if (g_held[i] == p) { g_held[i] = g_held[--g_heldCount]; return; } }
static bool is_held(void* p) { for (int i = 0; i < g_heldCount; ++i) if (g_held[i] == p) return true; return false; }
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { if (p && is_held(p)) { ++g_freedWhileHeld; return; } std::free(p); }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

static int g_checks = 0, g_failures = 0;
static void check(bool ok, const char* what) { ++g_checks; if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); } }

struct Provider : KdmApiNative {
    MIDIHDR* queued = nullptr;
    bool keepAfterReset = false;
    int giveBackAfterAsks = -1;       // given back after this many questions (-1: never)
    int terminations = 0, heldAtTermination = 0, shorts = 0;
    void give_back() { if (!queued) return; let_go(queued); let_go(queued->lpData); queued->dwFlags |= MHDR_DONE; queued = nullptr; }
    HANDLE hangReset = nullptr;       // set: the reset does not return before this event
    volatile LONG inReset = 0;
    bool is_available() override { return true; }
    bool initialize_stream() override { return true; }
    bool terminate_stream() override { ++terminations; if (queued) ++heldAtTermination; return true; }
    void reset_stream() override { InterlockedIncrement(&inReset); if (hangReset) WaitForSingleObject(hangReset, INFINITE); if (!keepAfterReset) give_back(); }
    void send_short(uint32_t) override { ++shorts; }
    uint32_t prepare_long(void* h, uint32_t) override { static_cast<MIDIHDR*>(h)->dwFlags |= MHDR_PREPARED; return 0; }
    uint32_t send_long(void* h, uint32_t) override { queued = static_cast<MIDIHDR*>(h); hold(queued); hold(queued->lpData); return 0; }
    uint32_t unprepare_long(void* h, uint32_t) override
    {
        if (h != queued) return 0;
        if (giveBackAfterAsks == 0) { give_back(); return 0; }
        if (giveBackAfterAsks > 0) --giveBackAfterAsks;
        return MIDIERR_STILLPLAYING;
    }
    std::string version() const override { return "1"; }
    std::string provider_path() const override { return std::string(); }
    bool supports_long_messages() const override { return true; }
    std::string long_message_status() const override { return "made up"; }
};

static const uint8_t kSysex[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
static platform::OutputStatus send_sysex(platform::MidiOutput& out)
{
    output::SystemExclusiveEvent e; e.status = 0xF0; e.data = kSysex; e.length = sizeof kSysex;
    return out.send_long(e);
}
static void fresh() { g_heldCount = 0; g_freedWhileHeld = 0; }

static void test_stop()
{
    fresh();
    Provider p; platform::OutputStatus status;
    KdmApiMidiOutput out(&p);
    check(out.open(0).ok() && send_sysex(out).ok() && p.queued, "stop: the provider holds a long message");
    out.reset();
    check(out.outstanding_long_messages() == 0 && g_freedWhileHeld == 0, "stop: given back at the reset, the memory is freed");
    send_sysex(out); p.keepAfterReset = true;
    out.reset();
    check(g_freedWhileHeld == 0, "stop: no memory the provider still holds is freed");
    check(out.open(0).ok() && out.kept_open_count() == 1 && g_freedWhileHeld == 0, "stop: the next Play leaves it alone too");
    p.give_back();
    check(out.try_send_short(0x90, status) && p.shorts == 1 && out.outstanding_long_messages() == 0, "stop: given back later, the memory is freed then");
}

static void test_close()
{
    fresh();
    {
        Provider p; KdmApiMidiOutput out(&p);
        out.open(0); send_sysex(out); p.keepAfterReset = true; p.giveBackAfterAsks = 5;
        check(out.close().ok() && g_freedWhileHeld == 0 && p.terminations == 1, "close: no memory the provider still holds is freed");
        check(p.heldAtTermination == 0 && out.outstanding_long_messages() == 0, "close: waits a moment, so the provider lets go first");
    }
    fresh();
    {
        Provider p; KdmApiMidiOutput out(&p);
        out.open(0); send_sysex(out); p.keepAfterReset = true;
        const ULONGLONG t = GetTickCount64();
        check(out.close().ok() && g_freedWhileHeld == 0, "close: a provider that never lets go keeps valid memory");
        check(GetTickCount64() - t < 5000 && p.terminations == 1, "close: ends all the same");
        check(out.open(0).ok() && out.outstanding_long_messages() == 0 && send_sysex(out).ok(), "close: opens and plays again");
        p.giveBackAfterAsks = 0;
    }
    check(g_freedWhileHeld == 0, "close: nor when the output is deleted");
}

// a provider that never comes back from its reset. Last: afterwards KDMAPI is not started again in this program.
static void test_hang()
{
    fresh();
    static Provider p;   // given up by the output, still used by the thread inside it
    p.hangReset = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    KdmApiMidiOutput* out = new KdmApiMidiOutput(&p);
    out->set_close_wait_milliseconds(300);
    check(out->open(0).ok() && send_sysex(*out).ok(), "hang: opens");
    struct Job { KdmApiMidiOutput* out; platform::OutputStatus status; } job = { out, platform::OutputStatus::success() };
    HANDLE t = CreateThread(nullptr, 0, [](void* a) -> DWORD { Job* j = static_cast<Job*>(a); j->status = j->out->close(); return 0; }, &job, 0, nullptr);
    const bool ended = WaitForSingleObject(t, 5000) == WAIT_OBJECT_0;
    check(p.inReset == 1, "hang: the close asks for one reset");
    check(ended, "hang: closing ends although the provider's reset does not return");
    if (ended) {
        check(!job.status.ok() && job.status.message.find("ResetKDMAPIStream did not return") != std::string::npos, "hang: the message names the reset");
        check(p.terminations == 0 && g_freedWhileHeld == 0, "hang: the provider is left alone, its memory is kept");
        check(!out->open(0).ok(), "hang: KDMAPI is not started again");
        delete out;
    }
    SetEvent(p.hangReset);
    WaitForSingleObject(t, 5000);
    Sleep(100);
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const struct { const char* name; void (*run)(); } groups[] = { { "stop", test_stop }, { "close", test_close }, { "hang", test_hang } };
    int ran = 0;
    for (const auto& g : groups) if (argc < 2 || std::string(argv[1]) == g.name) { g.run(); ++ran; }
    if (ran == 0) { std::printf("ERROR no such group\n"); return 2; }
    std::printf("kdmapi_gives_back_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
