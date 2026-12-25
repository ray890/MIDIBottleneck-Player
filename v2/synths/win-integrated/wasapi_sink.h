// WASAPI shared-mode audio output for the private integrated synths (Windows Vista and later; not for XP).
//
// One thread, event driven. The device is asked for `ahead_ms` of sound in advance: at each wake-up the thread asks how much
// the device still holds (GetCurrentPadding) and renders just enough to bring it back to `ahead`. The render callback gets a
// buffer in the stream's own format (stereo, 16-bit integer or 32-bit float at the synth's rate); Windows' audio engine converts
// to the speaker format (AUTOCONVERTPCM). Nothing here changes the system volume, the default device or any setting.
//
// (audit): when the playback device goes away (unplugged, disabled, its format changed in Windows' sound settings,
// the audio service stopped) Windows stops signalling the stream and every call fails. The thread then ends at once on the
// "device gone" codes (AUDCLNT_E_DEVICE_INVALIDATED, AUDCLNT_E_SERVICE_NOT_RUNNING, AUDCLNT_E_RESOURCES_INVALIDATED) and after
// 3 failed wake-ups in a row on any other failure, and says so through ended_unexpectedly() (before, it idled for good and the
// "sound output stopped" line almost never appeared). reopen() opens the output again on the device Windows now uses.
//
// a start() that fails also counts as an unexpected end (review P2-1: a setting that restarts the output while the device
// is missing used to switch the retrying off for good). When Windows chooses another default playback device while the old one still
// works (headphones plugged back in), the output thread moves to the new default by itself, without a gap in the messages (review P2-5).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "sink_info.h"

namespace midibn {
namespace synths {

// The parts of a shared-mode stream that the output thread uses (WASAPI's IAudioClient and IAudioRenderClient). The real one opens
// the default playback device; the tests put in a fake one (WasapiSink::set_stream_factory) to check what happens when the device
// goes away. It is made, used and destroyed on the output thread only. The `long` results are HRESULTs (so this header needs no windows.h).
class WasapiStream {
public:
    struct Opened {
        std::string device;               // the playback device's name
        uint32_t buffer_frames = 0;       // the device buffer
        uint32_t period_us = 0;           // the engine's period in microseconds (0: unknown)
    };
    virtual ~WasapiStream() {}
    // Opens the stream (stereo, 16-bit integer or 32-bit float at `rate`) with room for about `ahead_ms` twice. False: `error` is one
    // plain sentence, `detail` the technical text.
    virtual bool open(int rate, bool is_float, int ahead_ms, Opened& opened, std::string& error, std::string& detail) = 0;
    virtual bool wait(uint32_t ms) = 0;                             // true: the device asked for more; false: timed out
    virtual long padding(uint32_t& frames) = 0;                     // GetCurrentPadding
    virtual long get_buffer(uint32_t frames, uint8_t*& data) = 0;   // GetBuffer
    virtual long release_buffer(uint32_t frames) = 0;               // ReleaseBuffer
    virtual long start() = 0;
    virtual void stop() = 0;
    // (review P2-5): true once (then false again) when Windows chose another default playback device than the one this
    // stream plays on (headphones plugged in, or another device set as default in the Sound settings). The output then moves to it.
    virtual bool default_changed() { return false; }
};

class WasapiSink {
public:
    typedef std::function<void(void* out, uint32_t frames)> RenderFn;
    typedef std::function<std::unique_ptr<WasapiStream>()> StreamFactory;

    // How the thread decides that the device is gone (see the top of this file).
    static const uint32_t kFailedWakeupsToEnd = 3;   // failed wake-ups in a row (any failure code)
    static const uint32_t kWaitMs = 100;             // the longest wait for the device's signal
    static const uint32_t kStuckWaitsToEnd = 20;     // waits in a row that ended without a signal and without room for sound (about 2 s)
    static const uint32_t kRetryWaitMs = 30;         // the wait after a failed wake-up (so 3 failures end within about 100 ms)

    typedef SinkInfo Info;
    // whether start() takes 32-bit float samples (the synths render float and convert to 16-bit only where it does not).
    bool takes_float() const { return true; }

    WasapiSink();
    ~WasapiSink();
    WasapiSink(const WasapiSink&) = delete;
    WasapiSink& operator=(const WasapiSink&) = delete;

    // Starts the output on the default playback device. False: `error` is one plain sentence, `detail` the technical text; the output
    // then counts as ended unexpectedly, so an owner that keeps it open (a settings restart) has it tried again by reopen().
    bool start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail);
    // the sound still queued in the device (frames) when the current render call began; read by the render function
    // (its own thread) to know how much time it may spend before the device runs short. 0 before the first call.
    uint32_t queued_frames_now() const { return queued_now_.load(std::memory_order_relaxed); }
    void stop();
    bool running() const { return running_.load(); }
    // The output thread ended although nobody stopped it (the playback device was removed or changed), or the last start() failed: no
    // more sound until reopened. It stays true through failed reopen() attempts and becomes false when a reopen() or a start() succeeds.
    bool ended_unexpectedly() const { return ended_.load(); }
    // Why it ended, technical text (for the statistics and diagnostics), e.g. "GetCurrentPadding failed (0x88890004: the playback
    // device was removed or changed)". Empty while it has not ended unexpectedly.
    std::string end_detail() const;

    // ---- opening again after the device went away (to be wired by the owner of the synth output) ----
    // Opens the output again with the same rate, format, sound-ahead and render function on the device Windows uses now (the default
    // playback device). Call it from the thread that calls start() and stop() (never from the render function); it waits for the
    // output thread to start (normally a few milliseconds; at most 8 seconds if Windows' audio system hangs). Does nothing and
    // returns true while the output plays. True: sound again (ended_unexpectedly() is false). False: still no device that works;
    // `error` and `detail` as for start(), ended_unexpectedly() stays true, so the "sound output stopped" line stays.
    bool reopen(std::string& error, std::string& detail);
    // True when the output ended unexpectedly and at least `interval_ms` have passed since it was last opened or tried:
    // a timer that ticks every few hundred milliseconds calls reopen() when this says so (the first time at once after a
    // loss, then about once a second; a device that opens and fails again at once is tried once a second too).
    bool reopen_due(uint32_t interval_ms = 1000) const;
    uint32_t reopen_attempts() const;   // failed reopen() attempts since the output ended
    uint32_t reopened() const;          // successful reopens since start()

    // Tests only (the programs' --sound-gaps-test MS): while above 0, every output counts a gap each so many ms though the device
    // plays on, so what the automatic sound buffer does can be seen on a real device without loading the computer. 0 (the start) = off.
    static void set_gap_every_ms_for_tests(int ms);

    uint64_t underruns() const { return underruns_.load(); }      // wake-ups at which the device had run dry (kept across reopens)
    uint64_t frames_written() const { return frames_.load(); }
    uint64_t wakeups() const { return wakeups_.load(); }
    uint32_t device_switches() const;   // moves to a new default playback device since start()
    // The device, rate and buffer of the output. (review P3-1): while the output is lost, those of the last one that played.
    Info info() const;

    // Tests only: the streams are made by `factory` instead of WASAPI on the default device (empty: WASAPI again). Before start().
    void set_stream_factory(StreamFactory factory);

private:
    // everything new lives in Impl (made on the heap), so the size and layout of this class stay as before: the synth
    // objects that hold a sink keep their memory layout (a timing-sensitive synth-app test depends on it, see the notes).
    struct Impl;
    bool launch(std::string& error, std::string& detail);
    void run(Impl* impl);
    void note_end(Impl* impl, const std::string& detail);
    void ensure_impl();
    std::unique_ptr<Impl> impl_;
    mutable std::mutex impl_pointer_lock_;
    std::thread thread_;
    std::atomic<bool> running_{false}, stop_{false}, ended_{false};
    std::atomic<uint64_t> underruns_{0}, frames_{0}, wakeups_{0};
    RenderFn render_;
    std::atomic<uint32_t> queued_now_{0};   // see queued_frames_now()
};

// The friendly name of the default playback device, or an empty string.
std::string default_playback_device_name();

} // namespace synths
} // namespace midibn
