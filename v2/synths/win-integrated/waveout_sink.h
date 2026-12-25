// waveOut audio output for the integrated Sonivox synth in the Windows XP builds (XP has no WASAPI). Same interface as WasapiSink.
//
// Four buffers of ahead/4 ms each go to the device; one thread, woken by the driver's "buffer finished" event, renders a finished buffer again
// and queues it. So about `ahead_ms` of sound is always on its way to the speaker, like the WASAPI sink. 16-bit stereo only (Sonivox's format).
// Nothing here changes the system volume, the default device or any setting.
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

class WaveOutSink {
public:
    typedef std::function<void(void* out, uint32_t frames)> RenderFn;

    typedef SinkInfo Info;
    bool takes_float() const { return false; }   // 16-bit only (see WasapiSink::takes_float)

    WaveOutSink();
    ~WaveOutSink();
    WaveOutSink(const WaveOutSink&) = delete;
    WaveOutSink& operator=(const WaveOutSink&) = delete;

    // Starts the output on the default playback device; true once the first buffers were written. False: `error` is one plain sentence,
    // `detail` the technical text, and the output counts as ended unexpectedly, as in WasapiSink.
    bool start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail);
    // the sound still queued in the device (frames) when the current render call began; read by the render function
    // (its own thread) to know how much time it may spend before the device runs short. 0 before the first call.
    uint32_t queued_frames_now() const { return queued_now_.load(std::memory_order_relaxed); }
    void stop();
    bool running() const { return running_.load(); }
    // The output thread ended although nobody stopped it (the playback device was removed or changed, a write failed, or no buffer
    // finished for a second), or the last start() failed.
    bool ended_unexpectedly() const { return ended_.load(); }
    // Why it ended, technical text (empty while it has not ended unexpectedly).
    std::string end_detail() const;

    // ---- opening again after the device went away (the same calls as WasapiSink, so the XP builds reopen too) ----
    // Opens the output again with the same rate, sound-ahead and render function on the device Windows uses now. Call it from the
    // thread that owns start() and stop() (never from the render function). Returns true at once while the output plays.
    bool reopen(std::string& error, std::string& detail);
    // True when the output ended unexpectedly and at least `interval_ms` have passed since it was last opened or tried.
    bool reopen_due(uint32_t interval_ms = 1000) const;
    uint32_t reopen_attempts() const { return reopen_attempts_.load(); }   // failed reopen() attempts since the output ended
    uint32_t reopened() const { return reopened_.load(); }                 // successful reopens since start()

    uint64_t underruns() const { return underruns_.load(); }      // wake-ups at which every buffer had finished (the device had run dry)
    uint64_t frames_written() const { return frames_.load(); }
    uint64_t wakeups() const { return wakeups_.load(); }
    // The device, rate and buffer of the output. (review P3-1): while the output is lost, those of the last one that played.
    Info info() const;

    // Tests only (review P2-6): make waveOut misbehave as a lost device can. kFaultOpen: waveOutOpen fails; kFaultWrite:
    // every waveOutWrite fails; kFaultStall: no buffer is seen finished any more (a driver that neither finishes nor fails). 0: normal.
    static const int kFaultOpen = 1, kFaultWrite = 2, kFaultStall = 3;
    void set_fault_for_tests(int fault) { test_fault_.store(fault); }

private:
    struct Impl;
    void run(Impl* impl);
    bool fail_start(const std::string& detail);
    Info last_info_;                    // under impl_pointer_lock_
    std::atomic<int> test_fault_{0};
    std::atomic<uint32_t> queued_now_{0};   // see queued_frames_now()
    std::unique_ptr<Impl> impl_;
    mutable std::mutex impl_pointer_lock_;
    std::thread thread_;
    std::atomic<bool> running_{false}, stop_{false}, ended_{false};
    std::atomic<uint64_t> underruns_{0}, frames_{0}, wakeups_{0};
    RenderFn render_;
    // kept for reopen(); start() sets them
    void note_end(const std::string& detail);
    int rate_ = 0, ahead_ms_ = 0;
    std::atomic<uint32_t> reopen_attempts_{0}, reopened_{0};
    std::atomic<int64_t> last_try_ms_{0};   // steady-clock milliseconds of the last start() or reopen() attempt
    mutable std::mutex detail_lock_;
    std::string end_detail_;
};

std::string default_playback_device_name();   // the 9x build's; the XP build has WasapiSink's
std::string waveout_device_name();            // the waveOut mapper's device name
// The running Windows version (RtlGetVersion: GetVersionEx may be told a lower one by compatibility settings).
void windows_version(unsigned& major, unsigned& minor);
// the least sound (ms) the sink queues on this Windows version (200 on Vista, 60 on Windows 7, 0 = only the usual 20 ms floor).
int waveout_ahead_floor_ms(unsigned major, unsigned minor);

} // namespace synths
} // namespace midibn
