// faults found on reading win32_timing, midi_driver_discovery and winmm_midi_input. Made-up registry list, driver and MIDI
// input: no device, no window, no sound. One group per run, because a fault may hang: small_faults_test <group>.
#include "midi_driver_discovery.h"
#include "win32_timing.h"
#include "winmm_midi_input.h"

#include <windows.h>
#include <mmsystem.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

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

static int g_checks = 0, g_faults = 0;
static void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_faults; std::printf("FAIL %s\n", what.c_str()); }
}
static int finish()
{
    std::printf("%d checks, %d faults\n%s\n", g_checks, g_faults, g_faults ? "FAIL" : "PASS");
    std::fflush(stdout);
    return g_faults ? 1 : 0;
}

// Runs work on a thread of its own; one that does not end in time is reported and ends the program (nothing could be cleaned up).
struct Work { void (*run)(void*); void* with; };
static DWORD WINAPI work_entry(LPVOID p) { Work* w = static_cast<Work*>(p); w->run(w->with); return 0; }
template <class F> static void within(DWORD milliseconds, const std::string& what, F& body)
{
    static Work work;
    work.run = [](void* p) { (*static_cast<F*>(p))(); };
    work.with = &body;
    HANDLE t = CreateThread(nullptr, 0, work_entry, &work, 0, nullptr);
    if (t == nullptr) { std::printf("ERROR no thread\n"); std::fflush(stdout); TerminateProcess(GetCurrentProcess(), 2); return; }
    const bool ended = WaitForSingleObject(t, milliseconds) == WAIT_OBJECT_0;
    CloseHandle(t);
    check(ended, what);
    if (!ended) TerminateProcess(GetCurrentProcess(), static_cast<UINT>(finish()));
}

// ---- the registry list
static LONG g_list_end = ERROR_NO_MORE_ITEMS;   // what the made-up list answers after its entries
LONG WINAPI fake_RegEnumValueW(HKEY, DWORD index, LPWSTR name, LPDWORD nameLength, LPDWORD, LPDWORD type, LPBYTE data, LPDWORD dataLength)
{
    const wchar_t* names[] = { L"midi1", L"oversized", L"midi" };
    if (index == 1) return ERROR_MORE_DATA;
    if (index > 2) return g_list_end;
    wcscpy_s(name, *nameLength, names[index]);
    *nameLength = static_cast<DWORD>(wcslen(names[index]));
    const wchar_t value[] = L"wdmaud.drv";
    std::memcpy(data, value, sizeof value);
    *dataLength = sizeof value;
    *type = REG_SZ;
    return ERROR_SUCCESS;
}
static void test_registry()
{
    const LONG ends[] = { ERROR_NO_MORE_ITEMS, ERROR_KEY_DELETED, ERROR_ACCESS_DENIED };
    for (LONG end : ends) {
        g_list_end = end;
        size_t found = 0;
        auto body = [&] { std::string error; found = read_driver_entries(system_folders(), error).size(); };
        within(5000, "reading the driver list ends when Windows answers " + std::to_string(end), body);
        check(found == 2, "the entries around an oversized one are kept");
    }
}

// ---- the reason shown for a device that cannot be told apart
static void test_names()
{
    DeviceIdentity id; id.name = L"Port";
    CandidateDevices a, b; a.file_name = L"a.dll"; b.file_name = L"b.dll";
    a.devices = { id, id };
    const DeviceChoice one = choose_direct_device(id, { a }, false);
    std::printf("one driver: %s\n", one.reason.c_str());
    check(!one.found && one.reason.find("more than one driver") == std::string::npos && one.reason.find("a.dll, a.dll") == std::string::npos,
        "two equal devices of one driver are not called two drivers");
    a.devices = { id }; b.devices = { id };
    const DeviceChoice two = choose_direct_device(id, { a, b }, false);
    check(!two.found && two.reason.find("more than one driver (a.dll, b.dll)") == 0, "two drivers are named as before");
}

// ---- a playback thread started while the memory runs out
static void test_thread()
{
    for (long n = 1;; ++n) {
        bool ran_out = false, started = false;
        volatile LONG ran = 0;
        auto body = [&] {
            std::string error;
            std::unique_ptr<Win32Thread> t;
            g_failed = false; g_fail_at = n;
            try { t = Win32Thread::start([&ran] { InterlockedIncrement(&ran); }, platform::ThreadPriority::AboveNormal, L"test", error); }
            catch (const std::bad_alloc&) {}
            g_fail_at = 0;
            ran_out = g_failed; started = t != nullptr;
            if (t) t->join();
        };
        within(5000, "starting a thread returns, allocation " + std::to_string(n), body);
        check(started == (ran == 1), "a thread that was started runs, another does not");
        auto option = [] { set_few_cpu_option_normal_priority(false); };
        within(5000, "the priority option can still be switched, allocation " + std::to_string(n), option);
        if (!ran_out) { check(started, "with memory the thread starts"); std::printf("%ld allocations tried\n", n - 1); break; }
    }
}

// ---- a driver loaded while the memory runs out (the earlier change's repair, untested then)
static void test_driver()
{
    wchar_t file[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, file, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) { std::printf("ERROR path\n"); std::exit(2); }
    DriverEntry entry;
    entry.name = L"midi9"; entry.file_name = L"plain_driver.dll"; entry.kind = DriverEntryKind::UserModeDriver; entry.file_exists = true;
    entry.path = std::wstring(file); entry.path = entry.path.substr(0, entry.path.find_last_of(L'\\') + 1) + entry.file_name;
    if (GetFileAttributesW(entry.path.c_str()) == INVALID_FILE_ATTRIBUTES) { std::printf("ERROR no plain_driver.dll\n"); std::exit(2); }
    for (long n = 1;; ++n) {
        bool ran_out = false, good = false, again = false;
        auto body = [&] {
            std::string error;
            std::shared_ptr<MidiDriverModule> driver;
            g_failed = false; g_fail_at = n;
            try { driver = MidiDriverModule::acquire(entry, error); } catch (const std::bad_alloc&) {}
            g_fail_at = 0;
            ran_out = g_failed; good = driver != nullptr;
            driver.reset();
            driver = MidiDriverModule::acquire(entry, error);
            again = driver != nullptr;
        };
        within(8000, "loading a driver returns, allocation " + std::to_string(n), body);
        check(again, "the driver loads afterwards, allocation " + std::to_string(n));
        if (!ran_out) { check(good, "with memory the driver loads"); std::printf("%ld allocations tried\n", n - 1); break; }
    }
}

// ---- MIDI In
struct Sink : platform::MidiInputSink {
    int shorts = 0, errors = 0;
    bool no_memory = false;
    volatile LONG inside = 0, done = 0;
    DWORD hold = 0;
    void on_short_message(int, uint32_t) override
    {
        ++shorts;
        if (no_memory) throw std::bad_alloc();
        InterlockedExchange(&inside, 1);
        if (hold) Sleep(hold);
        InterlockedExchange(&done, 1);
    }
    void on_long_data(int, const uint8_t*, size_t) override { if (no_memory) throw std::bad_alloc(); }
    void on_input_error(int) override { ++errors; }
    void on_input_lost(int, const std::string&) override {}
};
struct Device { void* callback = nullptr; void* instance = nullptr; std::vector<void*> buffers; uint32_t close_answer = 0; };
static WinMmMidiInput::Api api_of(Device& d)
{
    WinMmMidiInput::Api api;
    api.open = [&d](void** h, uint32_t, void* callback, void* instance) { d.callback = callback; d.instance = instance; *h = reinterpret_cast<void*>(static_cast<uintptr_t>(16)); return 0u; };
    api.prepare_header = api.unprepare_header = [](void*, void*, uint32_t) { return 0u; };
    api.add_buffer = [&d](void*, void* h, uint32_t) { d.buffers.push_back(h); return 0u; };
    api.start = api.stop = api.reset = [](void*) { return 0u; };
    api.close = [&d](void*) { return d.close_answer; };
    api.error_text = [](uint32_t) { return std::wstring(L"made up"); };
    return api;
}
// As Windows does it: through the function and the value the device was opened with.
static void deliver(const Device& d, UINT message, DWORD_PTR p1)
{
    reinterpret_cast<void(CALLBACK*)(HMIDIIN, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR)>(d.callback)(nullptr, message, reinterpret_cast<DWORD_PTR>(d.instance), p1, 0);
}
static void test_input_memory()
{
    Device d; Sink sink;
    WinMmMidiInput in(api_of(d));
    check(in.open(0, &sink, 0).ok() && d.buffers.size() == 4, "the input opens with four buffers");
    if (d.buffers.empty()) return;
    MIDIHDR* h = static_cast<MIDIHDR*>(d.buffers[0]);
    h->dwBytesRecorded = 6;
    sink.no_memory = true;
    bool escaped = false;
    try { deliver(d, MIM_LONGDATA, reinterpret_cast<DWORD_PTR>(h)); } catch (...) { escaped = true; }
    check(!escaped, "a long message without memory does not throw into Windows");
    check(sink.errors == 1, "it is counted as a lost message");
    check(d.buffers.size() == 5, "the driver gets its buffer back");
    escaped = false;
    try { deliver(d, MIM_DATA, 0x403C90); } catch (...) { escaped = true; }
    check(!escaped && sink.errors == 2, "nor does a note");
    sink.no_memory = false;
    deliver(d, MIM_DATA, 0x403C90);
    check(sink.done == 1, "with memory the next note arrives");
    check(in.close().ok(), "the input closes");
}
static void test_input_late()
{
    // An unplugged device whose driver does not close and still sends; the player has opened the input again, at the same address.
    alignas(WinMmMidiInput) static unsigned char place[sizeof(WinMmMidiInput)];
    Device gone, back; Sink first, second;
    gone.close_answer = MMSYSERR_NODRIVER;
    WinMmMidiInput* in = new (place) WinMmMidiInput(api_of(gone));
    check(in->open(0, &first, 0).ok(), "the first opening");
    deliver(gone, MIM_DATA, 0x403C90);
    check(first.shorts == 1, "a note of the open device arrives");
    check(!in->close().ok(), "the made-up driver refuses to close");
    in->~WinMmMidiInput();
    in = new (place) WinMmMidiInput(api_of(back));
    check(in->open(0, &second, 0).ok(), "the second opening");
    deliver(gone, MIM_DATA, 0x403C90);
    deliver(gone, MIM_CLOSE, 0);
    check(first.shorts == 1 && second.shorts == 0, "a note of the device that is gone reaches nobody");
    deliver(back, MIM_DATA, 0x403C90);
    check(second.shorts == 1, "a note of the new device arrives");
    in->~WinMmMidiInput();
    deliver(back, MIM_DATA, 0x403C90);
    check(second.shorts == 1, "and none after the end");
}
static DWORD WINAPI note_entry(LPVOID d) { deliver(*static_cast<Device*>(d), MIM_DATA, 0x403C90); return 0; }
static void test_input_inside()
{
    Device d; Sink sink;
    sink.hold = 150;
    WinMmMidiInput in(api_of(d));
    check(in.open(0, &sink, 0).ok(), "the input opens");
    HANDLE t = CreateThread(nullptr, 0, note_entry, &d, 0, nullptr);
    if (t == nullptr) { std::printf("ERROR no thread\n"); std::exit(2); }
    for (int i = 0; i < 2000 && !sink.inside; ++i) Sleep(1);
    check(sink.inside == 1, "a note is being taken in");
    check(in.close().ok(), "the input closes meanwhile");
    check(sink.done == 1, "closing waits until the note is taken in (its receiver may be gone right after)");
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const struct { const char* name; void (*run)(); } groups[] = { { "registry", test_registry }, { "names", test_names }, { "thread", test_thread },
        { "driver", test_driver }, { "input-memory", test_input_memory }, { "input-late", test_input_late }, { "input-inside", test_input_inside } };
    for (const auto& g : groups) if (argc == 2 && std::string(argv[1]) == g.name) { g.run(); return finish(); }
    std::printf("ERROR usage: small_faults_test registry|names|thread|driver|input-memory|input-late|input-inside\n");
    return 2;
}
