#include "waveout_sink.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <system_error>
#include <vector>

// (project decision of 12-16): the sound thread's priority,
// NORMAL unless the test switch --fm-sound-priority sets another (main.cpp). Defined in both sinks; the XP build links both (:
// ChosenSink) and takes wasapi_sink.cpp's, the 9x build links only this one.
// NORMAL since 3:00 AM 12-20 (the user, answering QUESTIONS 4: "I am settling with Normal priority everywhere"; was HIGHEST):
// the redo (fmdrop/REDO.md) found the 386 unstable at Highest and Above normal, steady at Normal.
extern "C" int midibn_fm_sound_priority;
#ifdef MIDIBN_WIN98_BUILD
int midibn_fm_sound_priority = THREAD_PRIORITY_NORMAL;
#endif

namespace midibn {
namespace synths {

namespace {
std::string narrow_utf8(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize(static_cast<size_t>(n) - 1);
    return s;
}

const int kBuffers = 4;
} // namespace

void windows_version(unsigned& major, unsigned& minor)
{
    major = minor = 0;
    typedef LONG(WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn get = ntdll ? reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
    OSVERSIONINFOW v = {};
    v.dwOSVersionInfoSize = sizeof(v);
    if (get && get(&v) == 0) { major = v.dwMajorVersion; minor = v.dwMinorVersion; }
}

// (project decision of 12-17): both players use this sink; the XP build queued 40 ms (Sonivox) or 60 ms (FM) in four buffers, the 9x build 200 ms.
// Windows Vista plays waveOut through its new audio engine (10 ms periods, waveOut emulated on top), which Windows 7 reworked; four
// buffers of 10-15 ms leave it no room. On Vista only, at least the 200 ms the 9x build plays with.
// (project decision on
// Windows 7): Windows 7's sound engine takes 10.16 ms at a time (224 frames at 22,050 Hz). A shorter buffer (220 frames at a setting of
// 40 ms) leaves a gap in every period until the gaps add up to about one buffer: 31 cents flat for the first 0.5 to 1 s. A plain
// waveOut test program does the same (v2/tools/w7start/WoTone.cs: 10 ms buffers 8 of 8 starts off, also when held paused
// until all are queued; 15 ms buffers 0 of 8). So at least 60 ms (four of 15 ms) on Windows 7. XP and Windows 8+ (not measured) keep the setting.
int waveout_ahead_floor_ms(unsigned major, unsigned minor)
{
    if (major != 6) return 0;
    return minor == 0 ? 200 : minor == 1 ? 60 : 0;
}

int waveout_ahead_floor_ms_here()
{
    unsigned major = 0, minor = 0;
    windows_version(major, minor);
    return waveout_ahead_floor_ms(major, minor);
}

struct WaveOutSink::Impl {
    HWAVEOUT dev = nullptr;
    HANDLE event = nullptr;
    WAVEHDR hdr[kBuffers];
    std::vector<int16_t> data[kBuffers];
    bool prepared[kBuffers] = {};
    uint32_t frames_per_buffer = 0;
    Info info;
    std::promise<bool> started;   // (review P3-6): set once the first buffers were written (true) or a write failed (false)
    std::string start_detail;     // why the first writes failed
};

WaveOutSink::WaveOutSink() {}
WaveOutSink::~WaveOutSink() { stop(); }

namespace {
int64_t steady_ms_now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

// (review P2-1): a failed start counts as an unexpected end, as in WasapiSink, so an owner that keeps its output open
// (a settings restart) has it tried again by reopen(). Returns false for the caller's convenience.
bool WaveOutSink::fail_start(const std::string& detail)
{
    {
        std::lock_guard<std::mutex> lock(detail_lock_);
        end_detail_ = detail;
    }
    ended_ = true;
    running_ = false;
    return false;
}

std::string waveout_device_name()
{
    WAVEOUTCAPSW caps = {};
    if (waveOutGetDevCapsW(static_cast<UINT_PTR>(WAVE_MAPPER), &caps, sizeof(caps)) != MMSYSERR_NOERROR) return std::string();
    return narrow_utf8(caps.szPname);
}
#ifdef MIDIBN_WIN98_BUILD
std::string default_playback_device_name() { return waveout_device_name(); }
#endif

WaveOutSink::Info WaveOutSink::info() const
{
    std::lock_guard<std::mutex> lock(impl_pointer_lock_);   // start() and stop() replace impl_ while the window may ask for the info
    return impl_ ? impl_->info : last_info_;   // (review P3-1): while lost, the last device that played
}

bool WaveOutSink::start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail)
{
    stop();
    last_try_ms_ = steady_ms_now();
    if (float32) { error = "The sound output cannot play this sound format."; detail = "waveOut sink: 16-bit only"; return false; }
    render_ = std::move(render);
    rate_ = rate;
    ahead_ms_ = ahead_ms;
    std::unique_ptr<Impl> impl(new Impl());
    WAVEFORMATEX fmt = {};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = static_cast<DWORD>(rate);
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    impl->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl->event) { error = "The sound output could not be started."; detail = "CreateEvent failed"; return fail_start(detail); }
    MMRESULT r = test_fault_.load() == kFaultOpen ? static_cast<MMRESULT>(MMSYSERR_NODRIVER)
                                                  : waveOutOpen(&impl->dev, WAVE_MAPPER, &fmt, reinterpret_cast<DWORD_PTR>(impl->event), 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) {
        wchar_t text[256] = {};
        waveOutGetErrorTextW(r, text, 255);
        error = "The computer's sound output could not be opened, so the built-in synth cannot be heard.";
        detail = "waveOutOpen: " + narrow_utf8(text);
        CloseHandle(impl->event);
        return fail_start(detail);
    }
    const int floor_ms = std::max(20, waveout_ahead_floor_ms_here());   // 200 ms on Vista, 60 on Windows 7 (above), else the old 20
    const uint32_t ahead_frames = static_cast<uint32_t>(std::max(floor_ms, ahead_ms)) * static_cast<uint32_t>(rate) / 1000u;
    impl->frames_per_buffer = std::max<uint32_t>(128, ahead_frames / kBuffers);
    for (int i = 0; i < kBuffers; ++i) {
        impl->data[i].assign(static_cast<size_t>(impl->frames_per_buffer) * 2, 0);
        impl->hdr[i] = WAVEHDR();
        impl->hdr[i].lpData = reinterpret_cast<LPSTR>(impl->data[i].data());
        impl->hdr[i].dwBufferLength = impl->frames_per_buffer * 4;
        if (waveOutPrepareHeader(impl->dev, &impl->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            error = "The computer's sound output could not be prepared.";
            detail = "waveOutPrepareHeader failed";
            for (int k = 0; k < i; ++k) waveOutUnprepareHeader(impl->dev, &impl->hdr[k], sizeof(WAVEHDR));
            waveOutClose(impl->dev);
            CloseHandle(impl->event);
            return fail_start(detail);
        }
        impl->prepared[i] = true;
    }
    impl->info.device = waveout_device_name();
    impl->info.rate = rate;
    impl->info.is_float = false;
    impl->info.ahead_frames = impl->frames_per_buffer * kBuffers;
    impl->info.device_buffer_frames = impl->info.ahead_frames;
    impl->info.period_us = static_cast<uint32_t>(static_cast<uint64_t>(impl->frames_per_buffer) * 1000000ull / static_cast<uint64_t>(rate));
    std::future<bool> started = impl->started.get_future();
    {
        std::lock_guard<std::mutex> lock(impl_pointer_lock_);
        impl_ = std::move(impl);
    }
    stop_ = false;
    underruns_ = 0;
    frames_ = 0;
    wakeups_ = 0;
    running_ = true;
    Impl* const fresh = impl_.get();
    // a thread Windows refuses (seen on Windows 98; a full 32-bit program) is a failed start; the exception used to come out
    // of here and, at a reopen, ended the program (the helper thread has nobody above it to catch it).
    try { thread_ = std::thread([this, fresh] { run(fresh); }); }
    catch (const std::system_error&) {
        error = "The computer's sound output could not be started, so the built-in synth cannot be heard.";
        detail = "Windows refused another thread for the sound output";
        stop();
        return fail_start(detail);
    }
    // (review P3-6): success only once the first buffers were written, as in WasapiSink (a device that opens but refuses
    // every write used to count as a successful reopen once a second). The writes take moments; 8 seconds if the driver hangs.
    const bool ready = started.wait_for(std::chrono::seconds(8)) == std::future_status::ready;
    if (!ready || !started.get()) {
        const std::string why = ready ? fresh->start_detail : std::string("the first waveOutWrite did not return within 8 seconds");
        error = "The computer's sound output could not be started, so the built-in synth cannot be heard.";
        detail = why;
        stop();
        return fail_start(why);
    }
    {
        std::lock_guard<std::mutex> lock(impl_pointer_lock_);
        last_info_ = fresh->info;
    }
    return true;
}

void WaveOutSink::run(Impl* impl)
{
    SetThreadPriority(GetCurrentThread(), midibn_fm_sound_priority);
    auto write = [this, impl](int i) -> MMRESULT {
        const int fault = test_fault_.load();
        if (fault == kFaultWrite) return static_cast<MMRESULT>(MMSYSERR_NODRIVER);
        return waveOutWrite(impl->dev, &impl->hdr[i], sizeof(WAVEHDR));
    };
    // Fill all the buffers once, then keep them full.
    for (int i = 0; i < kBuffers; ++i) {
        queued_now_.store(static_cast<uint32_t>(i) * impl->frames_per_buffer, std::memory_order_relaxed);   // first fill, not playing yet
        render_(impl->data[i].data(), impl->frames_per_buffer);
        impl->hdr[i].dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
        const MMRESULT r = write(i);
        if (r != MMSYSERR_NOERROR) {
            char b[96];
            std::snprintf(b, sizeof(b), "waveOutWrite failed (MMRESULT %u)", static_cast<unsigned>(r));
            impl->start_detail = b;
            impl->started.set_value(false);
            return;
        }
        frames_ += impl->frames_per_buffer;
    }
    ended_ = false;   // before start() returns, and before this thread can end again
    impl->started.set_value(true);
    // (review P2-6): a driver that neither finishes the queued buffers nor fails the next write (a USB device pulled on
    // Windows XP, depending on the driver) used to leave this thread waiting for good: no "sound output stopped", no reopen. Now no
    // buffer finished for a whole second (each buffer is at most 125 ms of sound) also ends the output, as a lost device.
    // that second is counted in waits that ended without a word from the device, as in WasapiSink, not by the clock: after
    // the PC slept the clock had moved on by the whole sleep, so a working device was reported as stopped and opened again. A thread
    // held up for long (a starved virtual machine) finds the finished buffers at its next look, which starts the count again.
    const DWORD kWaitMs = 200;
    const int kSilentWaitsToEnd = 5;
    int silentWaits = 0;
    while (!stop_.load()) {
        const bool signalled = WaitForSingleObject(impl->event, kWaitMs) == WAIT_OBJECT_0;
        if (stop_.load()) break;
        wakeups_++;
        const bool stalled = test_fault_.load() == kFaultStall;   // tests: the driver stops finishing buffers
        int done = 0;
        for (int i = 0; i < kBuffers; ++i) if (!stalled && (impl->hdr[i].dwFlags & WHDR_DONE)) ++done;
        if (done > 0) silentWaits = 0;
        else if (!signalled && ++silentWaits >= kSilentWaitsToEnd) {
            note_end("no sound buffer finished for about 1 second");
            return;
        }
        if (done == kBuffers) underruns_++;
        for (int i = 0; i < kBuffers && done > 0; ++i) {
            if (!(impl->hdr[i].dwFlags & WHDR_DONE)) continue;
            {   // the buffers still on their way to the speaker (not finished, not this one)
                uint32_t queued = 0;
                for (int k = 0; k < kBuffers; ++k) if (k != i && !(impl->hdr[k].dwFlags & WHDR_DONE)) queued += impl->frames_per_buffer;
                queued_now_.store(queued, std::memory_order_relaxed);
            }
            render_(impl->data[i].data(), impl->frames_per_buffer);
            impl->hdr[i].dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
            const MMRESULT r = write(i);
            if (r != MMSYSERR_NOERROR) {
                char b[96];
                std::snprintf(b, sizeof(b), "waveOutWrite failed (MMRESULT %u)", static_cast<unsigned>(r));
                note_end(b);
                return;
            }
            frames_ += impl->frames_per_buffer;
        }
    }
}

void WaveOutSink::stop()
{
    if (!impl_) return;
    stop_ = true;
    if (impl_->event) SetEvent(impl_->event);
    if (thread_.joinable()) thread_.join();
    // a hung driver may refuse to give the buffers back (the reset fails, the buffer stays "in the queue"). Their memory and
    // the event then stay with it for good (at most the sound ahead, some 40 KB): it may still write there, into what the program
    // uses for something else by then.
    bool held = false;
    if (impl_->dev) {
        waveOutReset(impl_->dev);
        for (int i = 0; i < kBuffers; ++i) {
            if (impl_->prepared[i] && waveOutUnprepareHeader(impl_->dev, &impl_->hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR && (impl_->hdr[i].dwFlags & WHDR_INQUEUE)) held = true;
        }
        waveOutClose(impl_->dev);
    }
    if (impl_->event && !held) CloseHandle(impl_->event);
    {
        std::unique_ptr<Impl> old;
        std::lock_guard<std::mutex> lock(impl_pointer_lock_);
        old.swap(impl_);
        if (held) old.release();
    }
    running_ = false;
}

// the same reopen calls as WasapiSink, so the XP builds get their sound back the same way.
void WaveOutSink::note_end(const std::string& detail)
{
    {
        std::lock_guard<std::mutex> lock(detail_lock_);
        end_detail_ = detail;
    }
    ended_ = true;
    running_ = false;
}

std::string WaveOutSink::end_detail() const
{
    if (!ended_.load()) return std::string();
    std::lock_guard<std::mutex> lock(detail_lock_);
    return end_detail_;
}

bool WaveOutSink::reopen(std::string& error, std::string& detail)
{
    if (!render_) {
        error = "The sound output was never started.";
        detail = "WaveOutSink::reopen before start";
        return false;
    }
    if (running_.load() && !ended_.load()) return true;   // it plays: nothing to do
    last_try_ms_ = steady_ms_now();
    const uint64_t under = underruns_.load(), frames = frames_.load(), wakes = wakeups_.load();
    RenderFn render = render_;
    const bool ok = start(rate_, false, ahead_ms_, render, error, detail);   // start() stops the ended thread first
    if (ok) {
        underruns_ += under;   // the counters are kept across a reopen
        frames_ += frames;
        wakeups_ += wakes;
        reopen_attempts_ = 0;
        ++reopened_;
    }
    else {
        underruns_ = under;   // a start that failed at its first write had set them to 0 (the sound gaps shown fell back)
        frames_ = frames;
        wakeups_ = wakes;
        ++reopen_attempts_;
        ended_ = true;   // still no sound: the "sound output stopped" line stays
    }
    return ok;
}

bool WaveOutSink::reopen_due(uint32_t interval_ms) const
{
    return ended_.load() && steady_ms_now() - last_try_ms_.load() >= static_cast<int64_t>(interval_ms);
}

} // namespace synths
} // namespace midibn
