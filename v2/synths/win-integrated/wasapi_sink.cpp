#include "wasapi_sink.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <mutex>
#include <system_error>

// the XP build's Windows 7.1 SDK lacks these (Windows 7+ flags; values from the
// Windows 10 SDK's Audiosessiontypes.h and Audioclient.h). The sink is only chosen on Windows 7+.
#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif
#ifndef AUDCLNT_ERR
#define AUDCLNT_ERR(n) MAKE_HRESULT(SEVERITY_ERROR, FACILITY_AUDCLNT, n)
#endif
#ifndef AUDCLNT_E_RESOURCES_INVALIDATED
#define AUDCLNT_E_RESOURCES_INVALIDATED AUDCLNT_ERR(0x026)
#endif

// see waveout_sink.cpp (the test switch --fm-sound-priority; NORMAL otherwise, the user's choice of 3:00 AM 12-20).
extern "C" int midibn_fm_sound_priority;
int midibn_fm_sound_priority = THREAD_PRIORITY_NORMAL;

namespace midibn {
namespace synths {
namespace {

std::string narrow(const wchar_t* w)
{
    if (!w || !*w) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 1), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize(s.size() - 1);
    return s;
}

std::string hr_text(const char* what, HRESULT hr)
{
    char b[128];
    std::snprintf(b, sizeof(b), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return b;
}

std::string device_friendly_name(IMMDevice* device)
{
    std::string name;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) name = narrow(v.pwszVal);
        PropVariantClear(&v);
        store->Release();
    }
    return name;
}

// the codes with which Windows says the stream's device is gone for good (no later call on this stream can work).
const char* device_gone_text(HRESULT hr)
{
    switch (hr) {
    case AUDCLNT_E_DEVICE_INVALIDATED: return "the playback device was removed or changed";
    case AUDCLNT_E_SERVICE_NOT_RUNNING: return "Windows' audio service is not running";
    case AUDCLNT_E_RESOURCES_INVALIDATED: return "the stream's resources were taken away";
    default: return nullptr;
    }
}

int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

typedef HANDLE(WINAPI* AvSetFn)(LPCWSTR, LPDWORD);
typedef BOOL(WINAPI* AvRevertFn)(HANDLE);

// (review P2-5): Windows' notice that the default playback device changed. Windows calls it on a thread of its own; it only
// sets a flag, which the output thread reads at its next wake-up (at most 100 ms later). Only the role this code opens (eConsole, the
// "Default Device" of the Sound settings) and only a device other than the one the stream plays on count.
class DefaultDeviceWatcher : public IMMNotificationClient {
public:
    explicit DefaultDeviceWatcher(const std::wstring& ours) : ours_(ours) {}
    bool take_changed() { return changed_.exchange(false); }
    // the default device as it is once the notice is registered: a change made while the stream was being opened has no notice.
    void look_again(IMMDeviceEnumerator* list)
    {
        IMMDevice* now = nullptr;
        LPWSTR id = nullptr;
        if (SUCCEEDED(list->GetDefaultAudioEndpoint(eRender, eConsole, &now)) && now) {
            if (SUCCEEDED(now->GetId(&id)) && id) { OnDefaultDeviceChanged(eRender, eConsole, id); CoTaskMemFree(id); }
            now->Release();
        }
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG n = InterlockedDecrement(&refs_);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override
    {
        // No id: no playback device at all any more; the stream's own "device gone" error handles that (the retries take over).
        if (flow == eRender && role == eConsole && id != nullptr && ours_ != id) changed_.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    volatile LONG refs_ = 1;
    const std::wstring ours_;
    std::atomic<bool> changed_{false};
};

// The real stream: WASAPI shared mode on the default playback device, event driven.
class SharedModeStream : public WasapiStream {
public:
    ~SharedModeStream() override
    {
        if (watcher_) {   // no more notices once this returns, so the watcher can go
            if (enumerator_) enumerator_->UnregisterEndpointNotificationCallback(watcher_);
            watcher_->Release();
        }
        if (renderClient_) renderClient_->Release();
        if (client_) client_->Release();
        if (device_) device_->Release();
        if (enumerator_) enumerator_->Release();
        if (event_) CloseHandle(event_);
    }
    bool open(int rate, bool is_float, int ahead_ms, Opened& opened, std::string& error, std::string& detail) override
    {
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator_));
        if (FAILED(hr)) { error = "Windows' audio system could not be reached."; detail = hr_text("CoCreateInstance(MMDeviceEnumerator)", hr); return false; }
        hr = enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &device_);
        if (FAILED(hr)) { error = "There is no sound output device to play through."; detail = hr_text("GetDefaultAudioEndpoint", hr); return false; }
        hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client_));
        if (FAILED(hr)) { error = "The sound output device could not be opened."; detail = hr_text("IMMDevice::Activate", hr); return false; }
        WAVEFORMATEX fmt = {};
        fmt.wFormatTag = is_float ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = static_cast<DWORD>(rate);
        fmt.wBitsPerSample = is_float ? 32 : 16;
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * fmt.wBitsPerSample / 8);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        const REFERENCE_TIME bufferDuration = static_cast<REFERENCE_TIME>(ahead_ms * 2 + 20) * 10000;
        hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            bufferDuration, 0, &fmt, nullptr);
        if (FAILED(hr)) { error = "The sound output could not be started."; detail = hr_text("IAudioClient::Initialize", hr); return false; }
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        hr = client_->SetEventHandle(event_);
        if (FAILED(hr)) { error = "The sound output could not be started."; detail = hr_text("SetEventHandle", hr); return false; }
        UINT32 bufferFrames = 0;
        hr = client_->GetBufferSize(&bufferFrames);
        if (FAILED(hr)) { error = "The sound output could not be started."; detail = hr_text("GetBufferSize", hr); return false; }
        hr = client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&renderClient_));
        if (FAILED(hr)) { error = "The sound output could not be started."; detail = hr_text("GetService(IAudioRenderClient)", hr); return false; }
        REFERENCE_TIME defPeriod = 0, minPeriod = 0;
        client_->GetDevicePeriod(&defPeriod, &minPeriod);
        opened.device = device_friendly_name(device_);
        opened.buffer_frames = bufferFrames;
        opened.period_us = static_cast<uint32_t>(defPeriod / 10);
        // (review P2-5): follow a change of the default device. Without the notice (very old systems) nothing else changes.
        LPWSTR id = nullptr;
        if (SUCCEEDED(device_->GetId(&id)) && id) {
            watcher_ = new DefaultDeviceWatcher(id);
            CoTaskMemFree(id);
            if (FAILED(enumerator_->RegisterEndpointNotificationCallback(watcher_))) { watcher_->Release(); watcher_ = nullptr; }
            else watcher_->look_again(enumerator_);
        }
        return true;
    }
    bool default_changed() override { return watcher_ != nullptr && watcher_->take_changed(); }
    bool wait(uint32_t ms) override { return WaitForSingleObject(event_, ms) == WAIT_OBJECT_0; }
    long padding(uint32_t& frames) override
    {
        UINT32 p = 0;
        const HRESULT hr = client_->GetCurrentPadding(&p);
        frames = p;
        return hr;
    }
    long get_buffer(uint32_t frames, uint8_t*& data) override
    {
        BYTE* d = nullptr;
        const HRESULT hr = renderClient_->GetBuffer(frames, &d);
        data = d;
        return hr;
    }
    long release_buffer(uint32_t frames) override { return renderClient_->ReleaseBuffer(frames, 0); }
    long start() override { return client_->Start(); }
    void stop() override { if (client_) client_->Stop(); }

private:
    IMMDeviceEnumerator* enumerator_ = nullptr;
    IMMDevice* device_ = nullptr;
    IAudioClient* client_ = nullptr;
    IAudioRenderClient* renderClient_ = nullptr;
    HANDLE event_ = nullptr;
    DefaultDeviceWatcher* watcher_ = nullptr;
};

} // namespace

struct WasapiSink::Impl {
    int rate = 48000;
    bool is_float = true;
    int ahead_ms = 40;
    Info info;
    mutable std::mutex info_lock;
    std::promise<bool> started;
    std::string error, detail;
    // carried from one Impl to the next by launch() (a reopen keeps them; start() clears them)
    StreamFactory factory;
    std::atomic<uint32_t> reopen_attempts{0}, reopened{0}, device_switches{0};
    std::atomic<int64_t> last_try_ms{0};   // steady-clock milliseconds of the last start() or reopen() attempt
    std::string end_detail;                  // under info_lock
};

const uint32_t WasapiSink::kFailedWakeupsToEnd;
const uint32_t WasapiSink::kWaitMs;
const uint32_t WasapiSink::kRetryWaitMs;
const uint32_t WasapiSink::kStuckWaitsToEnd;

WasapiSink::WasapiSink() {}
WasapiSink::~WasapiSink() { stop(); }

WasapiSink::Info WasapiSink::info() const
{
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);   // start() replaces impl_ while the window may ask for the info
    if (!impl_) return Info();
    std::lock_guard<std::mutex> lock(impl_->info_lock);
    return impl_->info;
}

std::string WasapiSink::end_detail() const
{
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    if (!impl_) return std::string();
    std::lock_guard<std::mutex> lock(impl_->info_lock);
    return impl_->end_detail;
}

uint32_t WasapiSink::reopen_attempts() const
{
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    return impl_ ? impl_->reopen_attempts.load() : 0;
}

uint32_t WasapiSink::reopened() const
{
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    return impl_ ? impl_->reopened.load() : 0;
}

uint32_t WasapiSink::device_switches() const
{
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    return impl_ ? impl_->device_switches.load() : 0;
}

// Only the owner's thread (the one that calls start/stop) replaces impl_, so it may use impl_ without the pointer lock.
static std::atomic<int> g_test_gap_ms{0};
void WasapiSink::set_gap_every_ms_for_tests(int ms) { g_test_gap_ms = std::max(0, ms); }

void WasapiSink::ensure_impl()
{
    if (impl_) return;
    std::unique_ptr<Impl> fresh(new Impl());
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    impl_.swap(fresh);
}

void WasapiSink::set_stream_factory(StreamFactory factory)
{
    ensure_impl();
    impl_->factory = std::move(factory);
}

void WasapiSink::note_end(Impl* impl, const std::string& detail)
{
    {
        std::lock_guard<std::mutex> lock(impl->info_lock);
        impl->end_detail = detail;
    }
    ended_ = true;   // last, so whoever sees it also finds the detail and the time
}

bool WasapiSink::start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail)
{
    stop();
    ensure_impl();
    impl_->rate = rate;
    impl_->is_float = float32;
    impl_->ahead_ms = ahead_ms < 20 ? 20 : (ahead_ms > 500 ? 500 : ahead_ms);
    render_ = std::move(render);
    ended_ = false;
    {
        std::lock_guard<std::mutex> lock(impl_->info_lock);
        impl_->end_detail.clear();
    }
    underruns_ = 0;
    frames_ = 0;
    wakeups_ = 0;
    impl_->reopen_attempts = 0;
    impl_->reopened = 0;
    impl_->device_switches = 0;
    impl_->last_try_ms = steady_ms();
    if (launch(error, detail)) return true;
    // (review P2-1): a failed start counts as an unexpected end. An owner that restarts the output for a setting while the
    // device is missing keeps its output open: the "sound output stopped" line stays, the Drop modes keep counting "no sound output", and
    // its helper thread keeps calling reopen() about once a second, so the sound returns by itself. (Before, the flag was left cleared
    // and the retrying stopped for good.) An owner whose open() fails closes again and never asks.
    note_end(impl_.get(), detail.empty() ? error : detail);
    return false;
}

bool WasapiSink::reopen(std::string& error, std::string& detail)
{
    if (!render_) {
        error = "The sound output was never started.";
        detail = "WasapiSink::reopen before start";
        return false;
    }
    if (running_.load() && !ended_.load()) return true;   // it plays: nothing to do
    stop();   // the ended thread is joined at once (it has returned or is returning)
    impl_->last_try_ms = steady_ms();
    const bool ok = launch(error, detail);   // ended_ stays true unless the new thread starts (it clears the flag itself)
    if (ok) {
        impl_->reopen_attempts = 0;
        ++impl_->reopened;
    }
    else {
        ++impl_->reopen_attempts;
        ended_ = true;   // still no sound: the "sound output stopped" line stays
    }
    return ok;
}

bool WasapiSink::reopen_due(uint32_t interval_ms) const
{
    if (!ended_.load()) return false;
    std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
    return impl_ && steady_ms() - impl_->last_try_ms.load() >= static_cast<int64_t>(interval_ms);
}

// Starts the output thread with the stored settings and waits until it plays or fails. stop() has been called; impl_ exists.
bool WasapiSink::launch(std::string& error, std::string& detail)
{
    {
        std::unique_ptr<Impl> fresh(new Impl());
        Impl& old = *impl_;   // its thread has ended: only this thread uses it now
        fresh->rate = old.rate;
        fresh->is_float = old.is_float;
        fresh->ahead_ms = old.ahead_ms;
        fresh->factory = old.factory;
        fresh->reopen_attempts = old.reopen_attempts.load();
        fresh->reopened = old.reopened.load();
        fresh->device_switches = old.device_switches.load();
        fresh->last_try_ms = old.last_try_ms.load();
        {
            std::lock_guard<std::mutex> lock(old.info_lock);
            fresh->end_detail = old.end_detail;
            fresh->info = old.info;   // (review P3-1): the last device's name, rate and buffer stay shown while it is lost
        }
        std::lock_guard<std::mutex> pointer_lock(impl_pointer_lock_);
        impl_.swap(fresh);   // the old one is destroyed after the lock is released
    }
    stop_ = false;
    std::future<bool> result = impl_->started.get_future();
    Impl* impl = impl_.get();
    running_ = true;
    // a thread Windows refuses (a full 32-bit program) is a failed start; the exception used to end the program at a reopen.
    try { thread_ = std::thread([this, impl] { run(impl); }); }
    catch (const std::system_error&) {
        error = "The sound output could not be started.";
        detail = "Windows refused another thread for the sound output";
        running_ = false;
        return false;
    }
    if (result.wait_for(std::chrono::seconds(8)) != std::future_status::ready) {
        error = "The sound output did not start in time.";
        detail = "WASAPI start-up took more than 8 seconds.";
        stop_ = true;
        thread_.join();
        running_ = false;
        return false;
    }
    const bool ok = result.get();
    if (!ok) {
        error = impl->error;
        detail = impl->detail;
        thread_.join();
        running_ = false;
    }
    return ok;
}

void WasapiSink::stop()
{
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    running_ = false;
}

void WasapiSink::run(Impl* impl)
{
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE mmcss = nullptr;
    HMODULE avrt = nullptr;
    AvRevertFn revert = nullptr;
    bool signalled = false;
    auto fail = [&](const char* sentence, const std::string& detail) {
        if (!signalled) {
            impl->error = sentence;
            impl->detail = detail;
            impl->started.set_value(false);
            signalled = true;
        }
    };
    // (review P2-5): after the first stream played, a failure while moving to a new default device is an unexpected end
    // (the owner's helper thread then reopens about once a second), never a failed start.
    auto give_up = [&](const char* sentence, const std::string& detail) {
        if (!signalled) fail(sentence, detail);
        else if (!stop_.load()) note_end(impl, "moving to the new default playback device: " + detail);
    };
    {
        auto make_stream = [impl]() { return impl->factory ? impl->factory() : std::unique_ptr<WasapiStream>(new SharedModeStream()); };
        std::unique_ptr<WasapiStream> stream(make_stream());
        for (;;) {
            if (!stream) { give_up("The sound output could not be started.", "no stream"); break; }
            WasapiStream::Opened opened;
            std::string error, detail;
            if (!stream->open(impl->rate, impl->is_float, impl->ahead_ms, opened, error, detail)) { give_up(error.c_str(), detail); break; }
            const UINT32 bufferFrames = opened.buffer_frames;
            const UINT32 blockAlign = impl->is_float ? 8u : 4u;   // stereo, 32-bit float or 16-bit integer
            UINT32 ahead = static_cast<UINT32>(static_cast<uint64_t>(impl->ahead_ms) * static_cast<uint64_t>(impl->rate) / 1000);
            if (ahead > bufferFrames) ahead = bufferFrames;
            {
                std::lock_guard<std::mutex> lock(impl->info_lock);
                impl->info.device = opened.device;
                impl->info.rate = impl->rate;
                impl->info.is_float = impl->is_float;
                impl->info.ahead_frames = ahead;
                impl->info.device_buffer_frames = bufferFrames;
                impl->info.period_us = opened.period_us;
            }
            // Priority through MMCSS (loaded at run time, so nothing is linked). Once per thread.
            if (!avrt) {
                avrt = LoadLibraryW(L"avrt.dll");
                if (avrt) {
                    AvSetFn set = reinterpret_cast<AvSetFn>(GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW"));
                    revert = reinterpret_cast<AvRevertFn>(GetProcAddress(avrt, "AvRevertMmThreadCharacteristics"));
                    DWORD task = 0;
                    if (set) mmcss = set(L"Pro Audio", &task);
                }
                if (!mmcss) SetThreadPriority(GetCurrentThread(), midibn_fm_sound_priority);
            }
            // First fill, then start.
            uint8_t* data = nullptr;
            HRESULT hr = stream->get_buffer(ahead, data);
            if (FAILED(hr)) { give_up("The sound output could not be started.", hr_text("GetBuffer", hr)); break; }
            {   // in pieces of one engine period, like the steady state, so the synths see ordinary callback sizes from the start
                UINT32 chunk = static_cast<UINT32>(static_cast<uint64_t>(opened.period_us > 0 ? opened.period_us : 10000) * static_cast<uint64_t>(impl->rate) / 1000000ull);
                if (chunk < 32) chunk = 32;
                for (UINT32 done = 0; done < ahead; done += chunk) { queued_now_.store(done, std::memory_order_relaxed); render_(data + static_cast<size_t>(done) * blockAlign, std::min(chunk, ahead - done)); }
            }
            hr = stream->release_buffer(ahead);
            if (FAILED(hr)) { give_up("The sound output could not be started.", hr_text("ReleaseBuffer", hr)); break; }
            frames_ += ahead;
            hr = stream->start();
            if (FAILED(hr)) { give_up("The sound output could not be started.", hr_text("IAudioClient::Start", hr)); break; }
            if (!signalled) {
                {   // a reopen() succeeded: the "sound output stopped" line goes (cleared here, before this thread can end again)
                    std::lock_guard<std::mutex> lock(impl->info_lock);
                    impl->end_detail.clear();
                }
                ended_ = false;
                impl->started.set_value(true);
                signalled = true;
            }
            uint64_t primedWakes = 0;
            DWORD testGap = 0;
            uint32_t failedWakes = 0;   // failed wake-ups in a row
            uint32_t stuckWaits = 0;    // see below
            std::string why;
            bool moveToNewDefault = false;
            while (!stop_.load()) {
                const bool asked = stream->wait(failedWakes > 0 ? kRetryWaitMs : kWaitMs);
                if (stop_.load()) break;
                if (stream->default_changed()) { moveToNewDefault = true; break; }   // (review P2-5)
                wakeups_++;
                UINT32 padding = 0;
                const char* step = "GetCurrentPadding";
                hr = stream->padding(padding);
                if (SUCCEEDED(hr)) {
                    if (++primedWakes > 3 && padding == 0) underruns_++;
                    else if (const int every = g_test_gap_ms.load(std::memory_order_relaxed)) {   // tests only
                        const DWORD now = GetTickCount();
                        if (testGap == 0) testGap = now;
                        else if (now - testGap >= static_cast<DWORD>(every)) { testGap = now; underruns_++; }
                    }
                    UINT32 n = padding >= ahead ? 0 : ahead - padding;
                    if (n > bufferFrames - std::min(padding, bufferFrames)) n = bufferFrames - std::min(padding, bufferFrames);
                    // a device that takes no more sound but reports no error (a hung USB sound card) ends the output as a lost one
                    // does, as in WaveOutSink; it used to stay silent for good, without a word. Counted in waits, not by the clock, so a PC
                    // that slept does not count as one.
                    if (asked || n > 0) stuckWaits = 0;
                    else if (++stuckWaits >= kStuckWaitsToEnd) { why = "the playback device took no sound for about 2 seconds"; break; }
                    if (n > 0) {
                        step = "GetBuffer";
                        hr = stream->get_buffer(n, data);
                        if (SUCCEEDED(hr)) {
                            queued_now_.store(padding, std::memory_order_relaxed);   //
                            render_(data, n);
                            step = "ReleaseBuffer";
                            hr = stream->release_buffer(n);
                            if (SUCCEEDED(hr)) frames_ += n;
                        }
                    }
                }
                if (SUCCEEDED(hr)) { failedWakes = 0; continue; }
                // Before a failed GetCurrentPadding after a timed-out wait was retried for ever: once the device is gone
                // Windows no longer signals the event, so the thread idled every 100 ms and the end was never reported.
                ++failedWakes;
                const char* gone = device_gone_text(hr);
                if (gone != nullptr || failedWakes >= kFailedWakeupsToEnd) {
                    char b[192];
                    if (gone != nullptr) std::snprintf(b, sizeof(b), "%s failed (0x%08lX: %s)", step, static_cast<unsigned long>(hr), gone);
                    else std::snprintf(b, sizeof(b), "%s failed (0x%08lX) at %u wake-ups in a row", step, static_cast<unsigned long>(hr), failedWakes);
                    why = b;
                    break;
                }
            }
            stream->stop();
            if (moveToNewDefault && !stop_.load()) {
                // (review P2-5): Windows chose another default playback device while this one still works (headphones
                // plugged back in, or a new default set in the Sound settings). The same thread opens the new default at once and
                // renders on, so no message waits or is dropped and nothing counts as lost; only the sound already queued on the old
                // device (about the "ahead" time) is cut. If the new one cannot be opened, the output ends as for a lost device.
                stream.reset();   // released here, on this thread (inside the COM apartment)
                stream = make_stream();
                ++impl->device_switches;
                continue;
            }
            if (!stop_.load()) note_end(impl, why.empty() ? std::string("the output thread ended") : why);
            break;
        }
        fail("The sound output stopped.", "WASAPI loop ended");
        // the stream is released here, still on this thread (inside the COM apartment)
    }
    if (mmcss && revert) revert(mmcss);
    if (avrt) FreeLibrary(avrt);
    if (SUCCEEDED(coInit)) CoUninitialize();
}

std::string default_playback_device_name()
{
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::string name;
    IMMDeviceEnumerator* e = nullptr;
    IMMDevice* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&e))) &&
        SUCCEEDED(e->GetDefaultAudioEndpoint(eRender, eConsole, &d))) name = device_friendly_name(d);
    if (d) d->Release();
    if (e) e->Release();
    if (SUCCEEDED(coInit)) CoUninitialize();
    return name;
}

} // namespace synths
} // namespace midibn
