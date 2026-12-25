// the two Windows sound outputs (waveout_sink.cpp, wasapi_sink.cpp) against simulated devices only: no real sound device
// is opened. The sources are compiled into this file with waveOut, the device list and the making of a thread replaced:
//   1. a thread Windows refuses, at a start and at a reopen (the exception used to end the program),
//   2. a PC that slept (the waveOut output used to report a working device as stopped),
//   3. a hung driver that still holds the sound memory when the output closes (it was given back while the driver could write to it),
//   4. a default device that changes while the output is being opened (the sound stayed on the old device),
//   5. the counters after a reopen that failed,
//      (and, with MIDIBN_PRIVATE_SYNTHS and the folder of bass.dll and bassmidi.dll as the argument, BASSMIDI's own two threads),
//   6. the words for a bass.dll of the wrong kind (32-bit programs asked for the 64-bit one).
// Exit code 0: every check passed; 1: a check failed; 2: the simulated device did not do its part (nothing is said about the outputs).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <process.h>
#include <malloc.h>
// Before every C++ header: <mutex> and <future> bring <thread> with them, and std::thread must call the replacement.
uintptr_t test_beginthreadex(void* sec, unsigned stack, _beginthreadex_proc_type fn, void* arg, unsigned flags, unsigned* id);
#define _beginthreadex test_beginthreadex
#include <thread>
#undef _beginthreadex
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <new>
#include <string>
#include <system_error>

static std::atomic<bool> g_refuse_threads{false};
static std::atomic<int> g_refused{0}, g_allow{0};   // g_allow: this many threads are still made before the refusal
uintptr_t test_beginthreadex(void* sec, unsigned stack, _beginthreadex_proc_type fn, void* arg, unsigned flags, unsigned* id)
{
    if (g_refuse_threads.load() && g_allow.fetch_sub(1) <= 0) { ++g_refused; errno = EAGAIN; return 0; }
    return _beginthreadex(sec, stack, fn, arg, flags, id);
}
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>

static int g_checks = 0, g_failures = 0;
#define CHECK(c, what) do { ++g_checks; const bool ok_ = (c); if (!ok_) ++g_failures; std::printf("  %s: %s\n", ok_ ? "ok" : "FAILED", what); std::fflush(stdout); } while (0)
template <typename F> static bool eventually(F f, int ms = 15000)
{
    for (int i = 0; i < ms / 10; ++i) { if (f()) return true; Sleep(10); }
    return f();
}
static void not_run(const char* why) { std::printf("NOT RUN: %s\n", why); std::fflush(stdout); std::_Exit(2); }

// ---- memory a driver still holds: a delete of a block with one of these addresses inside is counted
static void* volatile g_held[8];
static std::atomic<int> g_freed_held{0};
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void* p) noexcept
{
    if (!p) return;
    const char* a = static_cast<const char*>(p);
    const size_t n = _msize(p);
    for (void* volatile& h : g_held) if (h && static_cast<const char*>(h) >= a && static_cast<const char*>(h) < a + n) ++g_freed_held;
    std::free(p);
}
void operator delete(void* p, size_t) noexcept { operator delete(p); }

// ---- the simulated waveOut device: finishes one buffer every 20 ms
struct FakeWave {
    std::mutex lock;
    std::deque<WAVEHDR*> queue;
    HANDLE event = nullptr;
    std::atomic<bool> frozen{false}, hung{false}, refuse_write{false}, quit{false};
    std::atomic<int> opens{0}, closes{0};
    void tick()
    {
        std::lock_guard<std::mutex> g(lock);
        if (frozen || hung || queue.empty()) return;
        WAVEHDR* h = queue.front();
        queue.pop_front();
        h->dwFlags = (h->dwFlags & ~static_cast<DWORD>(WHDR_INQUEUE)) | WHDR_DONE;
        SetEvent(event);
    }
} g_wave;
static MMRESULT WINAPI fake_waveOutOpen(LPHWAVEOUT dev, UINT, LPCWAVEFORMATEX, DWORD_PTR cb, DWORD_PTR, DWORD)
{
    std::lock_guard<std::mutex> g(g_wave.lock);
    g_wave.queue.clear();
    g_wave.event = reinterpret_cast<HANDLE>(cb);
    ++g_wave.opens;
    *dev = reinterpret_cast<HWAVEOUT>(static_cast<ULONG_PTR>(0x1234));
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI fake_waveOutPrepareHeader(HWAVEOUT, LPWAVEHDR h, UINT) { h->dwFlags |= WHDR_PREPARED; return MMSYSERR_NOERROR; }
static MMRESULT WINAPI fake_waveOutUnprepareHeader(HWAVEOUT, LPWAVEHDR h, UINT)
{
    if (h->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    h->dwFlags &= ~static_cast<DWORD>(WHDR_PREPARED);
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI fake_waveOutWrite(HWAVEOUT, LPWAVEHDR h, UINT)
{
    if (g_wave.refuse_write) return MMSYSERR_NODRIVER;
    std::lock_guard<std::mutex> g(g_wave.lock);
    h->dwFlags |= WHDR_INQUEUE;
    g_wave.queue.push_back(h);
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI fake_waveOutReset(HWAVEOUT)
{
    if (g_wave.hung) return MMSYSERR_ERROR;
    std::lock_guard<std::mutex> g(g_wave.lock);
    for (WAVEHDR* h : g_wave.queue) h->dwFlags = (h->dwFlags & ~static_cast<DWORD>(WHDR_INQUEUE)) | WHDR_DONE;
    g_wave.queue.clear();
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI fake_waveOutClose(HWAVEOUT)
{
    std::lock_guard<std::mutex> g(g_wave.lock);
    if (!g_wave.queue.empty()) return WAVERR_STILLPLAYING;
    ++g_wave.closes;
    return MMSYSERR_NOERROR;
}
// The PC sleeps while the output waits for the device: a wait of 200 ms comes back as timed out 1.5 s later (Windows XP to 7 count the time
// asleep), and the device goes on only a moment after that.
static std::atomic<int> g_sleep{0};   // 1: at the next wait, 2: slept
static DWORD fake_wait(HANDLE h, DWORD ms)
{
    int want = 1;
    if (!g_sleep.compare_exchange_strong(want, 2)) return WaitForSingleObject(h, ms);
    g_wave.frozen = true;
    Sleep(1500);
    ResetEvent(h);
    return WAIT_TIMEOUT;
}
static MMRESULT WINAPI fake_waveOutGetDevCapsW(UINT_PTR, LPWAVEOUTCAPSW c, UINT) { wcscpy_s(c->szPname, L"Simulated"); return MMSYSERR_NOERROR; }
static MMRESULT WINAPI fake_waveOutGetErrorTextW(MMRESULT, LPWSTR t, UINT) { t[0] = 0; return MMSYSERR_NOERROR; }

// ---- the simulated device list and WASAPI device. The default device is "A" until something makes it "B".
static std::atomic<wchar_t> g_default{L'A'};
static std::atomic<bool> g_change_while_opening{false};
static std::atomic<int> g_registered{0};
template <typename I> struct Com : I {
    std::atomic<ULONG> refs{1};
    virtual ~Com() {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG n = --refs; if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
};
struct FakeRender : Com<IAudioRenderClient> {
    BYTE data[48000 * 8];
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT32, BYTE** d) override { *d = data; return S_OK; }
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32, DWORD) override { return S_OK; }
};
struct FakeClient : Com<IAudioClient> {
    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE, DWORD, REFERENCE_TIME, REFERENCE_TIME, const WAVEFORMATEX*, LPCGUID) override
    {
        if (g_change_while_opening.exchange(false)) g_default = L'B';   // the notice is registered only later: nobody is told
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32* n) override { *n = 4800; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32* n) override { *n = 480; return S_OK; }
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE, const WAVEFORMATEX*, WAVEFORMATEX**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME* a, REFERENCE_TIME* b) override { *a = *b = 100000; return S_OK; }
    HRESULT STDMETHODCALLTYPE Start() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Stop() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Reset() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetService(REFIID, void** out) override { *out = static_cast<IAudioRenderClient*>(new FakeRender()); return S_OK; }
};
static LPWSTR com_text(wchar_t c)
{
    LPWSTR s = static_cast<LPWSTR>(CoTaskMemAlloc(4));
    if (s) { s[0] = c; s[1] = 0; }
    return s;
}
struct FakeStore : Com<IPropertyStore> {
    wchar_t name;
    explicit FakeStore(wchar_t n) : name(n) {}
    HRESULT STDMETHODCALLTYPE GetCount(DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetAt(DWORD, PROPERTYKEY*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY, PROPVARIANT* v) override { v->vt = VT_LPWSTR; v->pwszVal = com_text(name); return S_OK; }
    HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit() override { return E_NOTIMPL; }
};
struct FakeDevice : Com<IMMDevice> {
    wchar_t name;
    explicit FakeDevice(wchar_t n) : name(n) {}
    HRESULT STDMETHODCALLTYPE Activate(REFIID, DWORD, PROPVARIANT*, void** out) override { *out = static_cast<IAudioClient*>(new FakeClient()); return S_OK; }
    HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD, IPropertyStore** s) override { *s = new FakeStore(name); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetId(LPWSTR* id) override { *id = com_text(name); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetState(DWORD*) override { return E_NOTIMPL; }
};
struct FakeList : Com<IMMDeviceEnumerator> {
    HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow, DWORD, IMMDeviceCollection**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow, ERole, IMMDevice** d) override { *d = new FakeDevice(g_default.load()); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR, IMMDevice**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient*) override { ++g_registered; return S_OK; }
    HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient*) override { --g_registered; return S_OK; }
};
static HRESULT fake_CoCreateInstance(REFCLSID, LPUNKNOWN, DWORD, REFIID, void** out) { *out = static_cast<IMMDeviceEnumerator*>(new FakeList()); return S_OK; }

#define waveOutOpen fake_waveOutOpen
#define waveOutPrepareHeader fake_waveOutPrepareHeader
#define waveOutUnprepareHeader fake_waveOutUnprepareHeader
#define waveOutWrite fake_waveOutWrite
#define waveOutReset fake_waveOutReset
#define waveOutClose fake_waveOutClose
#define waveOutGetDevCapsW fake_waveOutGetDevCapsW
#define waveOutGetErrorTextW fake_waveOutGetErrorTextW
#define CoCreateInstance fake_CoCreateInstance
#include "../wasapi_sink.cpp"
#define WaitForSingleObject fake_wait
#include "../waveout_sink.cpp"
#undef WaitForSingleObject
#if __has_include("../bass_api.cpp")   // (not in the public tree: part 6 is left out there)
#include "../bass_api.cpp"
#define SINK_FAULTS_WITH_BASS_API 1
#endif

using namespace midibn::synths;

static void silence16(void* out, uint32_t frames) { std::memset(out, 0, static_cast<size_t>(frames) * 4); }
static void silence_float(void* out, uint32_t frames) { std::memset(out, 0, static_cast<size_t>(frames) * 8); }

// start() or reopen() while Windows refuses a thread: 0 false with a reason, 1 true (it says it plays), 2 an
// exception came out (it ends the program), 3 false without a reason
template <typename F> static int refused(F call)
{
    std::string e, d;
    g_refuse_threads = true;
    int r = 2;
    try { r = call(e, d) ? 1 : 0; } catch (const std::system_error&) {}
    g_refuse_threads = false;
    if (g_refused == 0) not_run("no thread was refused");   // the replacement above does not reach std::thread
    return r == 0 && (e.empty() || d.empty()) ? 3 : r;
}

int main(int argc, char** argv)
{
    std::string e, d;
    std::thread device([] { while (!g_wave.quit) { Sleep(20); g_wave.tick(); } });

    std::printf("waveOut: a thread Windows refuses\n");
    {
        WaveOutSink s;
        CHECK(refused([&](std::string& a, std::string& b) { return s.start(48000, false, 80, silence16, a, b); }) == 0, "the start fails with a reason");
        CHECK(!s.running() && s.ended_unexpectedly() && g_wave.closes == g_wave.opens, "the device is closed again and the output counts as lost");
        CHECK(refused([&](std::string& a, std::string& b) { return s.reopen(a, b); }) == 0, "the reopen fails with a reason");
        CHECK(s.reopen(e, d) && s.running() && !s.ended_unexpectedly(), "the next reopen brings the sound back");
    }
    std::printf("WASAPI: a thread Windows refuses\n");
    {
        WasapiSink s;
        CHECK(refused([&](std::string& a, std::string& b) { return s.start(48000, true, 40, silence_float, a, b); }) == 0, "the start fails with a reason");
        CHECK(!s.running() && s.ended_unexpectedly(), "the output counts as lost");
        CHECK(refused([&](std::string& a, std::string& b) { return s.reopen(a, b); }) == 0, "the reopen fails with a reason");
        CHECK(s.reopen(e, d) && s.running() && !s.ended_unexpectedly(), "the next reopen brings the sound back");
    }

    std::printf("waveOut: the PC sleeps for 1.5 s\n");
    {
        WaveOutSink s;
        if (!s.start(48000, false, 80, silence16, e, d)) not_run("the simulated device did not start");
        if (!eventually([&] { return s.wakeups() > 10; })) not_run("the simulated device does not play");
        g_sleep = 1;
        if (!eventually([&] { return g_sleep == 2; })) not_run("the output never waited for the device");
        Sleep(1550);            // the PC is awake again; the device goes on a moment later
        g_wave.frozen = false;
        const uint64_t before = s.frames_written();
        CHECK(eventually([&] { return s.ended_unexpectedly() || s.frames_written() > before + 4800; }) && !s.ended_unexpectedly(), "the sound goes on without being reported as stopped");
        g_wave.frozen = true;   // and a device that really stands still is still noticed
        CHECK(eventually([&] { return s.ended_unexpectedly(); }), "a device that stands still is reported as stopped");
        g_wave.frozen = false;
    }

    std::printf("waveOut: counters after a failed reopen\n");
    {
        WaveOutSink s;
        if (!s.start(48000, false, 80, silence16, e, d) || !eventually([&] { return s.frames_written() > 9600; })) not_run("the simulated device does not play");
        g_wave.refuse_write = true;
        if (!eventually([&] { return s.ended_unexpectedly(); })) not_run("the refused write did not end the output");
        CHECK(!s.reopen(e, d) && !s.reopen_due() && s.reopen_due(0), "after a failed try the next one waits a second");
        const uint64_t frames = s.frames_written();
        CHECK(!s.reopen(e, d) && s.frames_written() == frames, "a failed reopen keeps the counters");
        g_wave.refuse_write = false;
        CHECK(s.reopen(e, d) && s.frames_written() >= frames, "and so does the one that works");
    }

    std::printf("waveOut: the first try after a loss\n");
    {
        WaveOutSink s;
        if (!s.start(48000, false, 80, silence16, e, d)) not_run("the simulated device did not start");
        Sleep(1200);
        g_wave.refuse_write = true;
        if (!eventually([&] { return s.ended_unexpectedly(); })) not_run("the refused write did not end the output");
        CHECK(s.reopen_due(), "it is due at once");
        g_wave.refuse_write = false;
        CHECK(s.reopen(e, d) && !s.reopen_due(0), "it plays again");
    }

    std::printf("waveOut: a hung driver still holds the sound memory at the close\n");
    {
        WaveOutSink s;
        if (!s.start(48000, false, 80, silence16, e, d)) not_run("the simulated device did not start");
        g_wave.hung = true;
        if (!eventually([&] { return s.ended_unexpectedly(); })) not_run("the hung driver did not end the output");
        {
            std::lock_guard<std::mutex> g(g_wave.lock);
            size_t i = 0;
            for (WAVEHDR* h : g_wave.queue) { if (i + 1 < 8) { g_held[i++] = h; g_held[i++] = h->lpData; } }
            if (i == 0) not_run("the hung driver holds nothing");
        }
        s.stop();
        CHECK(g_freed_held == 0, "nothing the driver holds is given back");
        for (void* volatile& h : g_held) h = nullptr;
        g_wave.hung = false;
        CHECK(s.start(48000, false, 80, silence16, e, d) && s.running(), "the output starts again");
        const int closed = g_wave.closes;
        s.stop();
        CHECK(g_wave.closes == closed + 1, "a working device is closed as before");
    }

    std::printf("WASAPI: the default device changes while the output is opened\n");
    {
        g_default = L'A';
        g_change_while_opening = true;
        WasapiSink s;
        if (!s.start(48000, true, 40, silence_float, e, d)) not_run("the simulated WASAPI device did not start");
        CHECK(eventually([&] { return s.info().device == "B"; }, 3000), "the sound moves to the new default device");
        Sleep(500);
        CHECK(s.running() && !s.ended_unexpectedly() && s.device_switches() == 1, "once, and it plays on");
        s.stop();
        CHECK(g_registered == 0, "no notice is left registered");
    }

    (void)argc; (void)argv;

#ifdef SINK_FAULTS_WITH_BASS_API
    std::printf("BASS files of the wrong kind\n");
    {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        const std::wstring folder = std::wstring(temp) + L"midibn-bassrev-" + std::to_wstring(GetCurrentProcessId());
        CreateDirectoryW(folder.c_str(), nullptr);
        for (const wchar_t* n : { L"\\bass.dll", L"\\bassmidi.dll" }) {
            HANDLE f = CreateFileW((folder + n).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD w = 0;
            if (f == INVALID_HANDLE_VALUE || !WriteFile(f, "not a program", 13, &w, nullptr)) not_run("the stand-in files could not be written");
            CloseHandle(f);
        }
        BassApi api;
        const bool loaded = api.load(folder, e, d);
        CHECK(!loaded && e.find(sizeof(void*) == 8 ? "the 64-bit one" : "the 32-bit one") != std::string::npos, e.c_str());
        DeleteFileW((folder + L"\\bass.dll").c_str());
        DeleteFileW((folder + L"\\bassmidi.dll").c_str());
        RemoveDirectoryW(folder.c_str());
    }
#endif

    g_wave.quit = true;
    device.join();
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
