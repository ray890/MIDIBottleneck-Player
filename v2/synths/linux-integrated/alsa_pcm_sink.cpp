#include "alsa_pcm_sink.h"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace midibn {
namespace synths {

namespace {
double now_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

// ------------------------------------------------------------------------------------------------ the real ALSA stream

namespace {

class AlsaPcm : public PcmDevice {
public:
    explicit AlsaPcm(std::string name) : name_(std::move(name)) {}
    ~AlsaPcm() override { close(); }

    bool open(int rate, uint32_t want_buffer_frames, uint32_t, Params& out, std::string& error, std::string& detail) override
    {
        int r = snd_pcm_open(&pcm_, name_.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
        if (r < 0) {
            pcm_ = nullptr;
            error = "The computer's sound output could not be opened, so the built-in synth cannot be heard.";
            detail = "snd_pcm_open(\"" + name_ + "\"): " + snd_strerror(r);
            return false;
        }
        const unsigned latency_us = static_cast<unsigned>(static_cast<uint64_t>(want_buffer_frames) * 1000000ull / static_cast<uint64_t>(rate));
        // 16-bit stereo, interleaved; soft_resample = 1 lets ALSA's plug layer convert the synth's 22,050 Hz to what the card runs at.
        r = snd_pcm_set_params(pcm_, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, static_cast<unsigned>(rate), 1, latency_us);
        if (r < 0) {
            error = "The computer's sound output does not accept the synth's sound format.";
            detail = "snd_pcm_set_params: " + std::string(snd_strerror(r));
            close();
            return false;
        }
        snd_pcm_uframes_t buffer = 0, period = 0;
        r = snd_pcm_get_params(pcm_, &buffer, &period);
        if (r < 0) {
            error = "The computer's sound output could not be prepared.";
            detail = "snd_pcm_get_params: " + std::string(snd_strerror(r));
            close();
            return false;
        }
        // Not by itself for now: the sink writes the first sound, then starts the stream (set_wake_level gives the level used while playing).
        snd_pcm_sw_params_t* sw = nullptr;
        snd_pcm_sw_params_alloca(&sw);
        if (snd_pcm_sw_params_current(pcm_, sw) == 0) {
            snd_pcm_sw_params_set_start_threshold(pcm_, sw, buffer * 2);
            snd_pcm_sw_params(pcm_, sw);
        }
        buffer_ = static_cast<uint32_t>(buffer);
        out.buffer_frames = buffer_;
        out.period_frames = static_cast<uint32_t>(period);
        out.rate = rate;
        unsigned used_rate = 0;
        snd_pcm_hw_params_t* hw = nullptr;
        snd_pcm_hw_params_alloca(&hw);
        if (snd_pcm_hw_params_current(pcm_, hw) == 0 && snd_pcm_hw_params_get_rate(hw, &used_rate, nullptr) == 0 && used_rate != 0) out.rate = static_cast<int>(used_rate);
        std::string card;
        snd_pcm_info_t* info = nullptr;
        snd_pcm_info_alloca(&info);
        if (snd_pcm_info(pcm_, info) == 0) {
            const char* n = snd_pcm_info_get_name(info);
            if (n && *n) card = n;
        }
        out.name = card.empty() ? "ALSA \"" + name_ + "\"" : card + " (ALSA \"" + name_ + "\")";
        return true;
    }

    long writable() override
    {
        const snd_pcm_sframes_t n = snd_pcm_avail_update(pcm_);
        if (n < 0) return static_cast<long>(n);
        return static_cast<long>(std::min<snd_pcm_sframes_t>(n, buffer_));
    }

    long write(const int16_t* frames, uint32_t count) override
    {
        const snd_pcm_sframes_t n = snd_pcm_writei(pcm_, frames, count);
        return static_cast<long>(n);
    }

    bool wait(int timeout_ms) override
    {
        const int r = snd_pcm_wait(pcm_, timeout_ms);
        return r >= 0;
    }

    void set_wake_level(uint32_t writable_frames) override
    {
        snd_pcm_sw_params_t* sw = nullptr;
        snd_pcm_sw_params_alloca(&sw);
        if (snd_pcm_sw_params_current(pcm_, sw) != 0) return;
        const snd_pcm_uframes_t wake = std::max<snd_pcm_uframes_t>(1, std::min<snd_pcm_uframes_t>(writable_frames, buffer_));
        snd_pcm_sw_params_set_avail_min(pcm_, sw, wake);
        // the start level is the least sound the loop keeps queued (buffer - wake). PulseAudio's ALSA plugin hands this value to
        // the sound server as "do not play again after a gap before this much waits". With more than the loop ever queues (it was twice the
        // buffer, and three quarters of it for the first stream) a gap that crossed a write, which the plugin does not report, was followed
        // by silence for good. The plugin reads the value when the stream is prepared, so it is prepared again here, before the first write.
        snd_pcm_sw_params_set_start_threshold(pcm_, sw, std::max<snd_pcm_uframes_t>(1, buffer_ - wake));
        if (snd_pcm_sw_params(pcm_, sw) == 0) snd_pcm_prepare(pcm_);
    }

    bool start() override
    {
        if (snd_pcm_state(pcm_) == SND_PCM_STATE_PREPARED) return snd_pcm_start(pcm_) >= 0;
        return true;
    }

    bool recover(long error) override
    {
        return snd_pcm_recover(pcm_, static_cast<int>(error), 1) >= 0;
    }

    void close() override
    {
        if (!pcm_) return;
        snd_pcm_drop(pcm_);
        snd_pcm_close(pcm_);
        pcm_ = nullptr;
    }

private:
    std::string name_;
    snd_pcm_t* pcm_ = nullptr;
    uint32_t buffer_ = 0;
};

} // namespace

std::unique_ptr<PcmDevice> make_alsa_pcm_device(const std::string& pcm_name)
{
    return std::unique_ptr<PcmDevice>(new AlsaPcm(pcm_name));
}

// ------------------------------------------------------------------------------------------------ the simulated card

bool SimulatedPcmDevice::open(int rate, uint32_t want_buffer_frames, uint32_t want_period_frames, Params& out, std::string&, std::string&)
{
    rate_ = rate;
    buffer_ = fixed_buffer_ ? fixed_buffer_ : want_buffer_frames;
    period_ = want_period_frames;
    out.buffer_frames = buffer_;
    out.period_frames = period_;
    out.rate = rate;
    out.name = "Simulated sound card";
    written_ = 0;
    start_s_ = -1;
    dry_ = false;
    return true;
}

double SimulatedPcmDevice::consumed_now() const
{
    return start_s_ < 0 ? 0.0 : (now_seconds() - start_s_) * rate_;
}

bool SimulatedPcmDevice::start()
{
    if (start_s_ < 0) start_s_ = now_seconds();
    return true;
}

long SimulatedPcmDevice::writable()
{
    if (dry_) return -EPIPE;
    if (start_s_ >= 0 && consumed_now() >= static_cast<double>(written_)) { dry_ = true; return -EPIPE; }
    const double queued = static_cast<double>(written_) - consumed_now();
    const long q = static_cast<long>(std::ceil(std::max(0.0, queued)));
    return std::max<long>(0, static_cast<long>(buffer_) - q);
}

long SimulatedPcmDevice::write(const int16_t* frames, uint32_t count)
{
    const long space = writable();
    if (space < 0) return space;
    if (space == 0) return -EAGAIN;
    const uint32_t n = std::min<uint32_t>(count, static_cast<uint32_t>(space));
    if (keep_capture) captured.insert(captured.end(), frames, frames + static_cast<size_t>(n) * 2);
    written_ += n;
    return static_cast<long>(n);
}

bool SimulatedPcmDevice::wait(int timeout_ms)
{
    double sleep_s = timeout_ms / 1000.0;
    if (start_s_ >= 0 && !dry_) {
        // time until the queue has fallen to (buffer - wake level)
        const double target_queue = static_cast<double>(buffer_) - static_cast<double>(wake_);
        const double over = (static_cast<double>(written_) - consumed_now()) - target_queue;
        sleep_s = std::min(sleep_s, std::max(0.0, over) / rate_);
    }
    if (sleep_s > 0) std::this_thread::sleep_for(std::chrono::duration<double>(sleep_s));
    return true;
}

bool SimulatedPcmDevice::recover(long)
{
    written_ = 0;
    start_s_ = -1;
    dry_ = false;
    return true;
}

// ------------------------------------------------------------------------------------------------ the sink

struct AlsaPcmSink::Impl {
    std::unique_ptr<PcmDevice> dev;
    PcmDevice::Params params;
    Info info;
    uint32_t ahead = 0, period = 0;
    std::vector<int16_t> buf;
};

AlsaPcmSink::AlsaPcmSink() {}
AlsaPcmSink::~AlsaPcmSink() { stop(); }

std::string AlsaPcmSink::pcm_name_from_environment()
{
    const char* e = std::getenv("MIDIBN_ALSA_PCM");
    return (e && *e) ? std::string(e) : std::string("default");
}

AlsaPcmSink::Info AlsaPcmSink::info() const
{
    std::lock_guard<std::mutex> lock(impl_pointer_lock_);   // start() and stop() replace impl_ while the window may ask for the info
    return impl_ ? impl_->info : Info();
}

bool AlsaPcmSink::start(int rate, bool float32, int ahead_ms, RenderFn render, std::string& error, std::string& detail)
{
    stop();
    if (float32) { error = "The sound output cannot play this sound format."; detail = "ALSA sink: 16-bit only"; return false; }
    render_ = std::move(render);
    std::unique_ptr<Impl> impl(new Impl());
    impl->dev = factory_ ? factory_() : make_alsa_pcm_device(pcm_name_from_environment());
    if (!impl->dev) { error = "The computer's sound output could not be opened, so the built-in synth cannot be heard."; detail = "no device"; return false; }
    uint32_t ahead = static_cast<uint32_t>(std::max(20, ahead_ms)) * static_cast<uint32_t>(rate) / 1000u;
    uint32_t period = std::max<uint32_t>(64, ahead / 4);
    if (!impl->dev->open(rate, ahead * 2, period, impl->params, error, detail)) return false;
    if (impl->params.rate != rate) {
        error = "The computer's sound output runs at a different rate than the synth and cannot convert it.";
        char b[96];
        std::snprintf(b, sizeof(b), "device rate %d Hz, synth rate %d Hz", impl->params.rate, rate);
        detail = b;
        impl->dev->close();
        return false;
    }
    const uint32_t buffer = impl->params.buffer_frames;
    if (buffer <= period * 2) period = std::max<uint32_t>(32, buffer / 4);
    if (ahead + period > buffer) ahead = buffer > period ? buffer - period : buffer / 2;
    impl->ahead = ahead;
    impl->period = period;
    impl->dev->set_wake_level(buffer - ahead + period);   // wake when the device holds `ahead - period` frames: time to refill
    impl->buf.assign(static_cast<size_t>(period) * 2, 0);
    impl->info.device = impl->params.name;
    impl->info.rate = rate;
    impl->info.is_float = false;
    impl->info.ahead_frames = ahead;
    impl->info.device_buffer_frames = buffer;
    impl->info.period_us = static_cast<uint32_t>(static_cast<uint64_t>(period) * 1000000ull / static_cast<uint64_t>(rate));
    {
        std::lock_guard<std::mutex> lock(impl_pointer_lock_);
        impl_ = std::move(impl);
    }
    stop_ = false;
    ended_ = false;
    underruns_ = 0;
    frames_ = 0;
    wakeups_ = 0;
    running_ = true;
    thread_ = std::thread([this] { run(impl_.get()); });
    return true;
}

void AlsaPcmSink::run(Impl* impl)
{
    PcmDevice& dev = *impl->dev;
    const uint32_t buffer = impl->params.buffer_frames;
    const int wake_ms = std::max(2, static_cast<int>(static_cast<uint64_t>(impl->period) * 1000ull / static_cast<uint64_t>(impl->params.rate)));
    bool dry_seen = false;

    // Writes one rendered chunk completely. Returns 0 on success, otherwise the error (-EPIPE: ran dry; others: the device is gone).
    auto write_chunk = [&](uint32_t frames) -> long {
        render_(impl->buf.data(), frames);
        uint32_t done = 0;
        int stalls = 0;
        while (done < frames && !stop_.load()) {
            const long n = dev.write(impl->buf.data() + static_cast<size_t>(done) * 2, frames - done);
            if (n > 0) { done += static_cast<uint32_t>(n); frames_ += static_cast<uint64_t>(n); stalls = 0; continue; }
            if (n == -EAGAIN || n == 0) {
                if (++stalls > 200) return -EIO;   // the device accepts nothing for a long time
                dev.wait(wake_ms);
                continue;
            }
            return n;
        }
        return 0;
    };
    // Brings the device to `ahead` frames of sound (the first time, and again after it ran dry).
    auto fill_to = [&](uint32_t queued) -> long {
        while (queued < impl->ahead && !stop_.load()) {
            const uint32_t chunk = std::min(impl->period, impl->ahead - queued);
            const long r = write_chunk(chunk);
            if (r != 0) return r;
            queued += chunk;
        }
        return 0;
    };
    auto recover_and_prime = [&](long error) -> bool {
        underruns_++;
        if (!dev.recover(error)) return false;
        if (fill_to(0) != 0) return false;
        return dev.start();
    };

    long r = fill_to(0);
    if (r == 0 && !dev.start()) r = -ENODEV;
    if (r == -EPIPE || r == -ESTRPIPE) { if (!recover_and_prime(r)) r = -ENODEV; else r = 0; }
    if (r != 0 && !stop_.load()) { ended_ = true; running_ = false; return; }

    while (!stop_.load()) {
        dev.wait(wake_ms * 2);
        if (stop_.load()) break;
        wakeups_++;
        const long w = dev.writable();
        if (w < 0) {
            if (w == -EPIPE || w == -ESTRPIPE) { if (!recover_and_prime(w)) { ended_ = true; break; } dry_seen = false; continue; }
            ended_ = true;
            break;
        }
        const uint32_t queued = buffer > static_cast<uint32_t>(w) ? buffer - static_cast<uint32_t>(w) : 0;
        if (queued == 0) {   // the card holds nothing: it ran dry even though ALSA did not report it
            if (!dry_seen) underruns_++;
            dry_seen = true;
        } else {
            dry_seen = false;
        }
        // A device whose wait() returns at once although it is full would make this loop spin: rest a moment when there is nothing to do.
        if (queued >= impl->ahead) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        const long f = fill_to(queued);
        if (f == -EPIPE || f == -ESTRPIPE) { if (!recover_and_prime(f)) { ended_ = true; break; } continue; }
        if (f != 0 && !stop_.load()) { ended_ = true; break; }
    }
    running_ = false;
}

void AlsaPcmSink::stop()
{
    if (!impl_) return;
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (impl_->dev) impl_->dev->close();
    {
        std::unique_ptr<Impl> old;
        std::lock_guard<std::mutex> lock(impl_pointer_lock_);
        old.swap(impl_);
    }
    running_ = false;
}

} // namespace synths
} // namespace midibn
