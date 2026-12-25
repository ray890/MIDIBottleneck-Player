// memory that runs out inside the Windows MIDI outputs and the MIDI input, at every single allocation in turn, and
// Direct WinMM after another driver hung. Made-up drivers only: no device, no window, no sound.
#include "kdmapi_midi_output.h"
#include "winmm_direct_output.h"
#include "winmm_midi_input.h"
#include "winmm_midi_output.h"

#include <windows.h>
#include <mmsystem.h>

#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>

using namespace midibn;
using namespace midibn::win32;

static thread_local long g_fail_at = 0;   // the n-th allocation of this thread from now on fails; 0: none
static thread_local bool g_failed = false;
void* operator new(size_t size)
{
    if (g_fail_at > 0 && --g_fail_at == 0) { g_failed = true; throw std::bad_alloc(); }
    void* p = std::malloc(size ? size : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

static std::set<void*> g_held;   // the buffers the made-up driver holds
static int g_faults = 0, g_checks = 0;
static void check(bool ok, const char* what, long n)
{
    ++g_checks;
    if (!ok) { ++g_faults; std::printf("FAIL %s (allocation %ld)\n", what, n); }
}
// The driver takes a buffer; its own list never fails.
static void take(void* h) { const long keep = g_fail_at; g_fail_at = 0; g_held.insert(h); g_fail_at = keep; }
static uint32_t __stdcall driver(uint32_t, uint32_t message, uintptr_t instance, uintptr_t p1, uintptr_t)
{
    if (message == drv::kModOpen && instance) *reinterpret_cast<uintptr_t*>(instance) = 1;
    if (message == drv::kModLongData) take(reinterpret_cast<void*>(p1));
    if (message == drv::kModUnprepare) g_held.erase(reinterpret_cast<void*>(p1));
    return 0;
}
struct Kdm : KdmApiNative {
    bool is_available() override { return true; }
    bool initialize_stream() override { return true; }
    bool terminate_stream() override { return true; }
    void reset_stream() override {}
    void send_short(uint32_t) override {}
    uint32_t prepare_long(void*, uint32_t) override { return 0; }
    uint32_t send_long(void* h, uint32_t) override { take(h); return 0; }
    uint32_t unprepare_long(void* h, uint32_t) override { g_held.erase(h); return 0; }
    std::string version() const override { return "1"; }
    std::string provider_path() const override { return std::string(); }
    bool supports_long_messages() const override { return true; }
    std::string long_message_status() const override { return "made up"; }
};
static std::unique_ptr<platform::MidiOutput> make(int kind)
{
    if (kind == 0) {
        WinMmMidiOutput::Api api;
        api.short_msg = [](void*, uint32_t) { return 0u; };
        api.prepare_header = [](void*, void*, uint32_t) { return 0u; };
        api.long_msg = [](void*, void* h, uint32_t) { take(h); return 0u; };
        api.unprepare_header = [](void*, void* h, uint32_t) { g_held.erase(h); return 0u; };
        api.reset = [](void*) { return 0u; };
        api.error_text = [](uint32_t) { return std::wstring(L"made up"); };
        return std::unique_ptr<platform::MidiOutput>(new WinMmMidiOutput(api));
    }
    if (kind == 1) return std::unique_ptr<platform::MidiOutput>(new KdmApiMidiOutput(std::unique_ptr<KdmApiNative>(new Kdm)));
    std::unique_ptr<WinMmDirectOutput> d(new WinMmDirectOutput([](uint32_t) {
        DirectResolution r; r.ok = true; r.mod_message = &driver; r.device_name = "Made up"; r.driver_file = "madeup.dll"; return r; }));
    d->set_close_wait_milliseconds(50);
    return std::unique_ptr<platform::MidiOutput>(d.release());
}

int main(int argc, char** argv)
{
    if (argc != 2 || (std::string(argv[1]) != "memory" && std::string(argv[1]) != "stuck")) { std::printf("ERROR usage: short_of_memory_test memory|stuck\n"); return 2; }
    if (std::string(argv[1]) == "stuck") {
        std::unique_ptr<platform::MidiOutput> open = make(2), other;
        check(open->open(0).ok(), "Direct WinMM opens while no driver hung", 0);
        int asked = 0;
        other.reset(new WinMmDirectOutput([&asked](uint32_t) { ++asked; DirectResolution r; r.ok = true; r.mod_message = &driver; return r; }));
        WinMmMidiOutput::mark_driver_close_stuck();
        const platform::OutputStatus s = other->open(1);
        check(!s.ok() && asked == 0 && s.kind == platform::OutputErrorKind::NotSupported, "after a hung driver no other device is looked for", 0);
        std::printf("told: %s\n", s.message.c_str());
        check(open->open(0).ok() && open->send_short(0x643C90).ok(), "a device that is open and answers stays usable", 0);
    } else {
        const char* names[] = { "Windows device", "KDMAPI", "Direct WinMM" };
        const uint8_t bytes[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
        for (int kind = 0; kind < 3; ++kind) {
            long n = 1;
            for (;; ++n) {
                g_held.clear();
                std::unique_ptr<platform::MidiOutput> out = make(kind);
                if (kind != 0 && !out->open(0).ok()) { std::printf("ERROR %s does not open\n", names[kind]); return 2; }
                output::SystemExclusiveEvent e = output::SystemExclusiveEvent();
                e.status = 0xF0; e.data = bytes; e.length = sizeof bytes;   // the data begins with F0
                bool good = false;
                g_failed = false; g_fail_at = n;
                try { good = out->send_long(e).ok(); } catch (const std::bad_alloc&) {}
                g_fail_at = 0;
                const bool ran_out = g_failed;
                check(good || g_held.empty(), "SysEx: a message that was not sent leaves the driver no buffer", n);
                check(ran_out || (good && g_held.size() == 1), "SysEx: with memory the driver gets it", n);
                g_failed = false; g_fail_at = n;
                try { (void)out->reset(); } catch (const std::bad_alloc&) {}
                g_fail_at = 0;
                const bool more = ran_out || g_failed;
                (void)out->reset();
                check(g_held.empty(), "the next reset takes every buffer back", n);
                const platform::OutputStatus closed = out->close();
                check(closed.ok(), "the device closes", n);
                if (kind != 0) check(out->open(0).ok(), "and opens again", n);
                if (!more) break;
            }
            std::printf("%s: %ld allocations tried\n", names[kind], n - 1);
        }
        long n = 1;
        for (;; ++n) {   // MIDI In
            g_held.clear();
            WinMmMidiInput::Api api;
            int opened = 0;
            api.open = [&opened](void** h, uint32_t, void*, void*) { ++opened; *h = reinterpret_cast<void*>(1); return 0u; };
            api.prepare_header = [](void*, void*, uint32_t) { return 0u; };
            api.add_buffer = [](void*, void* h, uint32_t) { take(h); return 0u; };
            api.unprepare_header = [](void*, void* h, uint32_t) { g_held.erase(h); return 0u; };
            api.start = api.stop = api.reset = [](void*) { return 0u; };
            api.close = [&opened](void*) { --opened; return 0u; };
            api.error_text = [](uint32_t) { return std::wstring(L"made up"); };
            WinMmMidiInput in(api);
            bool good = false;
            g_failed = false; g_fail_at = n;
            try { good = in.open(0, nullptr, 0).ok(); } catch (const std::bad_alloc&) {}
            g_fail_at = 0;
            const bool ran_out = g_failed;
            check(good || (opened == 0 && !in.is_open()), "MIDI In: a failed open leaves no device open", n);
            in.close();
            check(g_held.empty() && opened == 0, "MIDI In: every buffer comes back at the close", n);
            if (!ran_out) { check(good, "MIDI In opens with memory", n); break; }
        }
        std::printf("MIDI In: %ld allocations tried\n", n - 1);
    }
    std::printf("%d checks, %d faults\n%s\n", g_checks, g_faults, g_faults ? "FAIL" : "PASS");
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_faults ? 1 : 0);
}
