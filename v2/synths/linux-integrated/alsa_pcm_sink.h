// ALSA PCM audio output of the built-in synth of the Linux player (the counterpart of wasapi_sink / waveout_sink on Windows).
//
// One thread. The device is asked to hold `ahead_ms` of sound in advance: at each wake-up the thread asks how much the device still
// holds (its buffer size minus the frames that may be written now) and renders just enough to bring it back to `ahead`. The render
// callback gets 16-bit stereo at the synth's own rate; the ALSA "plug" layer (soft resampling and format conversion) adapts it to
// the sound card, so nothing here changes the card, its volume or any mixer setting.
//
// The device itself is behind the small interface PcmDevice, so the loop can be tested without a sound card (a simulated device
// that consumes sound at the real rate) and the real ALSA calls can be tested against ALSA's "null" device.
// No BASS code here: this file belongs to the public player.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midibn {
namespace synths {

// One playback stream. All calls come from the sink's thread (open and close from the thread that starts and stops the sink).
class PcmDevice {
public:
    struct Params {
        uint32_t buffer_frames = 0;       // the device's buffer
        uint32_t period_frames = 0;       // how often it wakes us
        int rate = 0;                     // the rate the device really runs at (the synth's rate is converted by ALSA's plug layer)
        std::string name;                 // a short description of the device for the statistics
    };
    virtual ~PcmDevice() {}
    // Opens the stream for 16-bit stereo at `rate`. False: `error` is one plain sentence, `detail` the technical text.
    virtual bool open(int rate, uint32_t want_buffer_frames, uint32_t want_period_frames, Params& out, std::string& error, std::string& detail) = 0;
    // Frames that may be written now, or a negative errno (-EPIPE: the device ran dry; -ENODEV: it went away).
    virtual long writable() = 0;
    // Writes whole frames (interleaved stereo); returns frames written (possibly fewer) or a negative errno.
    virtual long write(const int16_t* frames, uint32_t count) = 0;
    // Blocks until space may be available, or the timeout (milliseconds) passes. False: an error to be seen by writable().
    virtual bool wait(int timeout_ms) = 0;
    // Wake (wait returns) when at least this many frames may be written. Default: whatever the device does.
    virtual void set_wake_level(uint32_t writable_frames) { (void)writable_frames; }
    // Starts playing what was written (the sink writes the first sound before it starts the stream). False: it cannot start.
    virtual bool start() { return true; }
    // After -EPIPE: makes the stream ready again. False: it cannot be recovered.
    virtual bool recover(long error) = 0;
    virtual void close() = 0;
};

class AlsaPcmSink {
public:
    typedef std::function<void(void* out, uint32_t frames)> RenderFn;
    typedef std::function<std::unique_ptr<PcmDevice>()> DeviceFactory;

    struct Info {
        std::string device;               // the playback device's description
        int rate = 0;
        bool is_float = false;
        uint32_t ahead_frames = 0;        // sound kept ready in the device
        uint32_t device_buffer_frames = 0;
        uint32_t period_us = 0;
    };

    AlsaPcmSink();
    ~AlsaPcmSink();
    AlsaPcmSink(const AlsaPcmSink&) = delete;
    AlsaPcmSink& operator=(const AlsaPcmSink&) = delete;

    // Starts the output. `float32` must be false (the synth makes 16-bit sound). False: `error` is one plain sentence, `detail` the technical text.
    bool start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail);
    void stop();
    bool running() const { return running_.load(); }
    // The output thread ended although nobody stopped it (the playback device was removed): no more sound until reopened.
    bool ended_unexpectedly() const { return ended_.load(); }
    // After a start() that failed although a stream played just before: counts as a lost device, so the synth's helper goes on trying.
    void set_lost() { ended_ = true; }

    uint64_t underruns() const { return underruns_.load(); }      // times the device had run dry
    uint64_t frames_written() const { return frames_.load(); }
    uint64_t wakeups() const { return wakeups_.load(); }
    Info info() const;

    // Which device to open: the environment variable MIDIBN_ALSA_PCM names an ALSA device (for example "null"); otherwise "default".
    // Tests replace the whole device with a factory (a simulated sound card).
    void set_device_factory(DeviceFactory factory) { factory_ = std::move(factory); }
    static std::string pcm_name_from_environment();

private:
    struct Impl;
    void run(Impl* impl);
    std::unique_ptr<Impl> impl_;
    mutable std::mutex impl_pointer_lock_;
    std::thread thread_;
    std::atomic<bool> running_{false}, stop_{false}, ended_{false};
    std::atomic<uint64_t> underruns_{0}, frames_{0}, wakeups_{0};
    RenderFn render_;
    DeviceFactory factory_;
};

// The real ALSA stream (snd_pcm_*). `pcm_name`: "default", "null", "hw:0,0", ...
std::unique_ptr<PcmDevice> make_alsa_pcm_device(const std::string& pcm_name);

// A simulated sound card for tests: consumes written sound at the real rate from the moment sound was written first, so a
// render loop that is too slow runs it dry (-EPIPE) exactly as a real card would.
class SimulatedPcmDevice : public PcmDevice {
public:
    explicit SimulatedPcmDevice(uint32_t fixed_buffer_frames = 0) : fixed_buffer_(fixed_buffer_frames) {}
    bool open(int rate, uint32_t want_buffer_frames, uint32_t want_period_frames, Params& out, std::string& error, std::string& detail) override;
    long writable() override;
    long write(const int16_t* frames, uint32_t count) override;
    bool wait(int timeout_ms) override;
    void set_wake_level(uint32_t writable_frames) override { wake_ = writable_frames; }
    bool start() override;
    bool recover(long error) override;
    void close() override {}
    // What the "speakers" got: every frame written, in order (for the tests that look at the sound).
    std::vector<int16_t> captured;
    bool keep_capture = false;
    uint64_t written_frames() const { return written_; }
private:
    double consumed_now() const;
    uint32_t fixed_buffer_ = 0;
    uint32_t buffer_ = 0, period_ = 0, wake_ = 1;
    int rate_ = 22050;
    uint64_t written_ = 0;
    double start_s_ = -1;
    bool dry_ = false;
};

} // namespace synths
} // namespace midibn
