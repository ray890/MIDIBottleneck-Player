#include "sonivox_route_target.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace midibn {
namespace android {

const char* const kSonivoxDeviceName = "Built-in synth (Sonivox)";

namespace {

std::mutex g_status_lock;
SonivoxRouteTarget* g_open_target = nullptr;
const void* g_ended_target = nullptr;   // the target whose synth ended in a failed restart (until it is opened or closed), and why
std::string g_ended_why;

// ---- -----------------------------------------------------------------------------------------------------
std::atomic<int> g_delay_buffers{1};
std::atomic<int> g_live_queue_ms{0};   // 0 = the normal queue; else the AAudio queue in ms while playing live
std::atomic<int> g_stream_rate_mode{0};
std::atomic<bool (*)()> g_live_query{nullptr};
std::atomic<bool> g_trace_log{false};   // logcat lines per probed note (debug: the file files/latencylog exists)

int64_t steady_us()
{
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// The probe: one key press at a time is followed from its arrival in native code to the speaker. States: 0 idle, 1 arrived
// (waiting for the engine's write), 2 written (waiting for the audio callback that applies it).
std::atomic<int> g_probe_state{0}, g_probe_note{-1};
std::atomic<int64_t> g_probe_in_us{0}, g_probe_write_us{0};
std::atomic<uint64_t> g_probe_mark{0};
// Results since the synth was opened.
std::mutex g_result_lock;   // taken by the render thread only once per probed note (a key press), never while it waits
MidiInLatency g_result;
long long g_result_sum = 0;

// The first note-on (velocity > 0) in a chunk of MIDI bytes; -1 when none. Running status is not followed (a probe only).
int first_note_on(const uint8_t* data, size_t length)
{
    for (size_t i = 0; i + 2 < length; ++i)
        if ((data[i] & 0xF0) == 0x90 && data[i + 1] < 0x80 && data[i + 2] > 0 && data[i + 2] < 0x80) return data[i + 1];
    return -1;
}
bool has_note_on(const uint8_t* data, size_t length, int note)
{
    for (size_t i = 0; i + 2 < length; ++i)
        if ((data[i] & 0xF0) == 0x90 && data[i + 1] == note && data[i + 2] > 0 && data[i + 2] < 0x80) return true;
    return false;
}

// Debug builds: the file <app files folder>/latencylog turns on the logcat lines; "rate=native" / "rate=22050" in it overrides
// the stream rate (for the measurement of both). Read at each open; no system setting is involved.
int g_queue_override = 0;   // "queue=N" in the flag file (debug measurement): AAudio queue in stream frames
int g_variant = 0;         // a word of the flag file (latency, latency-effects, session, no-session, no-session-exclusive, none) overrides "Mode"

int read_latency_flag_file()
{
    g_trace_log = false;
    g_queue_override = 0;
    g_variant = 0;
#ifdef __ANDROID__
    char name[256] = {0};
    FILE* cmd = std::fopen("/proc/self/cmdline", "rb");
    if (cmd) { std::fread(name, 1, sizeof(name) - 1, cmd); std::fclose(cmd); }
    if (!name[0]) return 0;
    char path[400];
    std::snprintf(path, sizeof(path), "/data/data/%s/files/latencylog", name);
    FILE* flag = std::fopen(path, "rb");
    if (!flag) return 0;
    g_trace_log = true;
    char text[160] = {0};
    std::fread(text, 1, sizeof(text) - 1, flag);
    std::fclose(flag);
    if (const char* q = std::strstr(text, "queue=")) g_queue_override = std::atoi(q + 6);
    g_variant = parse_sink_variant(text);
    if (std::strstr(text, "rate=native")) return 1;
    if (std::strstr(text, "rate=22050")) return 2;
#endif
    return 0;
}

// whether the output is asked for effects. Mode 1 = Low delay with effects, 2 = Lowest delay (no effects), 0 = not chosen:
// the default, with effects for both outputs (decided 2026-11-17; SynthTab.defaultMode states the same). `aaudio` is kept so
// a later per-output default stays a one-line change.
bool effects_for_mode(int output_mode, bool aaudio) { (void)aaudio; return output_mode != 2; }

// Two Sonivox blocks (11.6 ms) per buffer, three buffers queued: about 35 ms ahead of the speaker (Normal). A smaller buffer
// means less delay and finer note timing but a bigger risk of dropouts on a slow phone; "Larger" and "Largest" are 2 and 4 times.
// rate and block = the synth's library build (16,000 Hz: 64 frames per block, so a buffer is 8 ms instead of 11.6 ms).
AudioConfig config_for_scale(int scale, int rate = SonivoxSynth::kSampleRate, int block = SonivoxSynth::kBlockFrames)
{
    AudioConfig config;
    config.sample_rate = rate;
    config.channels = SonivoxSynth::kChannels;
    config.frames_per_buffer = 2 * block * static_cast<size_t>(scale < 1 ? 1 : (scale > kBufferScaleMax ? kBufferScaleMax : scale));
    config.buffer_count = 3;
    config.pull_frames = block;
    return config;
}

} // namespace

SonivoxRouteTarget::SonivoxRouteTarget(std::unique_ptr<AudioSink> sink, size_t ring_bytes)
    : synth_(ring_bytes), sink_(std::move(sink)), config_(config_for_scale(1))
{
}

SonivoxRouteTarget::SonivoxRouteTarget(SinkFactory factory, size_t ring_bytes)
    : synth_(ring_bytes), factory_(std::move(factory)), config_(config_for_scale(1)), manage_delay_(true)
{
}

SonivoxRouteTarget::~SonivoxRouteTarget() { close(); }

AudioConfig SonivoxRouteTarget::audio_config() const
{
    std::lock_guard<std::mutex> guard(info_mutex_);
    return config_;
}

std::vector<platform::OutputDeviceInfo> SonivoxRouteTarget::devices() const
{
    platform::OutputDeviceInfo info;
    info.device_id = 0;
    info.name = kSonivoxDeviceName;
    return std::vector<platform::OutputDeviceInfo>(1, info);
}

bool SonivoxRouteTarget::start_sink_locked(std::string& error)
{
    sink_generation_.fetch_add(1, std::memory_order_acq_rel);   // (review P3-1): a new sink counts its sound gaps from 0
    SynthSettings& settings = synth_.settings();
    const int scale = settings.buffer_scale.load(), requested = settings.sound_output.load();
    AudioConfig config = config_for_scale(scale, synth_.sample_rate(), synth_.block_frames());
    // the stream rate (the phone's own rate is the low-latency path) and the fixed delay of file playback,
    // which follows the buffer length in use (it stayed at the largest buffer seen before: the bug of prompt 015).
    const int file_mode = read_latency_flag_file();
    const int mode = file_mode != 0 ? file_mode : g_stream_rate_mode.load();
    config.native_rate = mode == 1 || (mode == 0 && stream_rate_automatic_native());
    config.queue_override = g_queue_override;
    config.queue_ms = g_live_queue_ms.load();
    config.variant = g_variant;   // the measurement variant of the flag file (0 = none: the setting decides)
    const int output_mode = settings.output_mode.load();
    config.effects = effects_for_mode(output_mode, false);   // the sink kind is known below: it decides the default (mode 0)
    const int delay_buffers = manage_delay_ ? g_delay_buffers.load() : (synth_.timed_events() ? 1 : 0);
    const int delay_frames = delay_buffers * static_cast<int>(config.frames_per_buffer);
    if (manage_delay_) {   // the real route (and tests that ask for it); the sink is stopped here, the render thread does not run
        synth_.set_timed_events(delay_buffers > 0);
        synth_.set_event_delay_frames(delay_frames > 0 ? delay_frames : 0);
    }
    g_probe_state = 0;
    SonivoxRouteTarget* self = this;
    const AudioSink::RenderFn render = [self](int16_t* out, size_t frames) {
        const int64_t start = steady_us();
        self->synth_.render(out, frames);
        if (self->auto_buffer_.on()) self->auto_buffer_.rendered(steady_us() - start, static_cast<int64_t>(frames) * 1000000 / self->synth_.sample_rate());
        self->after_render(start);
    };
    config.limiter_on = synth_.limiter_in_force();   // a rate-converting sink limits after the conversion too
    std::string note;
    int kind = 0;
    if (factory_) {
        sink_ = factory_(requested, &kind);
        if (!sink_) { error = "The built-in synthesizer has no audio output on this device."; return false; }
        if (requested == kSoundAAudio && kind != kSoundAAudio) note = "AAudio is not available on this phone, so OpenSL ES is used.";
        config.effects = effects_for_mode(output_mode, kind == kSoundAAudio);
        if (!sink_->start(config, render, error)) {
            if (kind != kSoundAAudio) return false;
            // AAudio was chosen (or Automatic picked it) but would not start: the player keeps working with OpenSL ES and says so.
            const std::string why = error;
            error.clear();
            sink_ = factory_(kSoundOpenSles, &kind);
            config.effects = effects_for_mode(output_mode, false);
            if (!sink_ || !sink_->start(config, render, error)) return false;
            note = "AAudio could not be started (" + why + ") so OpenSL ES is used.";
        }
    } else {
        if (!sink_) { error = "The built-in synthesizer has no audio output on this device."; return false; }
        if (!sink_->start(config, render, error)) return false;
    }
    OutputInfo info;
    info.kind = kind;
    info.name = sink_->name();
    info.requested = requested;
    info.buffer_scale = scale;
    info.note = note;
    info.delay_buffers = delay_buffers;
    info.queue_ms = config.queue_ms;
    info.delay_frames = delay_frames;
    info.stream_rate = sink_->stream_rate();
    // AAudio "with effects" runs at the synth's own rate even when the phone's rate is asked for: "converted" only when it is.
    info.native_rate = config.native_rate && kind == kSoundAAudio && (info.stream_rate <= 0 || info.stream_rate != static_cast<int>(config.sample_rate));
    info.wants_native = config.native_rate && kind == kSoundAAudio;
    info.synth_rate = static_cast<int>(config.sample_rate);
    info.low_latency = sink_->low_latency();
    info.output_mode = output_mode;
    info.effects = config.effects;
    info.effects_granted = sink_->effects_granted();
    info.direct_lane = sink_->direct_lane();
    std::lock_guard<std::mutex> guard(info_mutex_);
    config_ = config;
    info_ = info;
    info_.session_id = sink_->session_id();
    info_.callback_frames = sink_->callback_frames();
    info_.queue_frames = sink_->queue_frames();
    return true;
}

// (measured on the LG G6 12-24): the sound output opens at Play and first takes 8 callbacks (its queue) within 8 ms, then
// calls back no more for 125 to 155 ms while the device starts. What the player sent meanwhile was played at that late callback: the
// song's first notes came up to 129 ms late (counted as "Late messages"), so the first beat was that much too short. As FM since
// open() returns only once the output has played sound and the next callback after that has come. At most kWaitMs;
// no wait on a sink that cannot tell. Without SendScope, because the restart in apply_output_settings waits for the senders inside it
// while it holds sink_mutex_.
void SonivoxRouteTarget::wait_until_playing()
{
    constexpr int kWaitMs = 1500, kStepMs = 2;
    const int64_t end = steady_us() + static_cast<int64_t>(kWaitMs) * 1000;
    uint64_t seen = 0;
    bool played = false;
    while (steady_us() < end && open_) {
        if (!played) {
            int p;
            {
                std::lock_guard<std::mutex> sink_guard(sink_mutex_);
                p = sink_ ? sink_->has_played() : -1;
            }
            if (p < 0) return;   // this sink cannot tell: no wait
            if (p > 0) { played = true; seen = synth_.blocks_rendered_count(); }
        } else if (synth_.blocks_rendered_count() != seen) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kStepMs));
    }
}

bool SonivoxRouteTarget::open(uint32_t device_id, std::string& error)
{
    close();
    if (device_id != 0) { error = "No such MIDI device."; return false; }
    if (!sink_ && !factory_) { error = "The built-in synthesizer has no audio output on this device."; return false; }
    if (!synth_.init(error)) return false;
    reset_message_split();
    {
        std::lock_guard<std::mutex> guard(g_result_lock);
        g_result = MidiInLatency();
        g_result_sum = 0;
    }
    {
        std::lock_guard<std::mutex> sink_guard(sink_mutex_);
        if (!start_sink_locked(error)) {
            synth_.shutdown();
            if (error.empty()) error = "The audio output for the built-in synthesizer could not be started.";
            return false;
        }
    }
    lost_.store(false);
    open_ = true;
    const bool defer = defer_start_wait_.load(std::memory_order_relaxed);
    start_wait_owed_.store(defer, std::memory_order_release);
    start_watchdog();
    synth_.set_output_probe(&SonivoxRouteTarget::probe_thunk, this);
    {
        std::lock_guard<std::mutex> guard(g_status_lock);
        g_open_target = this;
    }
    // last and without a lock, so a sound setting changed during the wait reaches this output (it is found by
    // g_open_target) and the watchdog already looks after an output that does not start.
    if (!defer) wait_until_playing();
    return true;
}

void SonivoxRouteTarget::close()
{
    {
        // the lock comes before the look at open_. A change of engine (sonivox_route_apply_output_settings) holds it while
        // open_ is false and the synth is shut down: a close that looked first returned at once, and the change then opened the output
        // again behind it.
        std::lock_guard<std::mutex> guard(g_status_lock);
        if (g_open_target == this) g_open_target = nullptr;
        if (g_ended_target == this) g_ended_target = nullptr;
    }
    if (!open_ && !synth_.is_ready()) return;
    synth_.set_output_probe(nullptr, nullptr);
    stop_watchdog();
    open_ = false;
    lost_.store(false);
    {
        std::lock_guard<std::mutex> sink_guard(sink_mutex_);
        if (sink_) sink_->stop();   // returns after the last render call
    }
    synth_.shutdown();
}

bool SonivoxRouteTarget::apply_output_settings(std::string& error)
{
    if (!open_) return true;
    SynthSettings& settings = synth_.settings();
    // "Mono (faster)" or "16,000 Hz (faster, duller)" now chooses another Sonivox build: the synth restarts (its
    // notes stop; init() picks the build and tells the DLS bank, which the app loads again, see nativeBankNeedsReload) and the sound
    // output starts at the new rate. The caller holds g_status_lock (sonivox_route_apply_output_settings), so close()/open() are not used.
    if (synth_.library() != SonivoxSynth::library_for(settings.mono_on(), settings.rate16k_on())) {
        // (thread-safety review): this runs on the app's thread while the sending thread may be inside write(). From
        // here on its calls do nothing (SendScope); the restart waits for one already inside, after shutdown(), which releases a
        // sender waiting for room in the event buffer (the stage stops) and a held one (the render gate ends when not ready). The
        // sending thread takes none of the locks held here (g_status_lock, sink_mutex_), so the wait cannot deadlock. The audio
        // thread is stopped (sink_->stop()) before the Sonivox build (lib_) changes, as in close().
        restarting_.store(true);
        synth_.set_output_probe(nullptr, nullptr);
        stop_watchdog();
        open_ = false;
        lost_.store(false);
        {
            std::lock_guard<std::mutex> sink_guard(sink_mutex_);
            if (sink_) sink_->stop();   // returns after the last render call
            synth_.shutdown();
            while (senders_.load() != 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            bool ok = synth_.init(error);
            if (ok) {
                reset_message_split();
                ok = start_sink_locked(error);
                if (!ok) synth_.shutdown();
            }
            if (!ok) {
                if (g_open_target == this) g_open_target = nullptr;
                if (error.empty()) error = "The built-in synthesizer could not be started again.";
                g_ended_target = this;
                g_ended_why = error;
                error = error + " There is no sound until the output is opened again.";
                restarting_.store(false);   // writes find the synth not ready and are counted, as after close()
                return false;
            }
        }
        restarting_.store(false);   //
        open_ = true;
        start_watchdog();
        synth_.set_output_probe(&SonivoxRouteTarget::probe_thunk, this);
        return true;
    }
    std::lock_guard<std::mutex> sink_guard(sink_mutex_);
    if (!open_ || !sink_) return true;
    {
        std::lock_guard<std::mutex> guard(info_mutex_);
        if (info_.buffer_scale == settings.buffer_scale.load() && info_.requested == settings.sound_output.load() &&
            info_.output_mode == settings.output_mode.load() &&
            info_.queue_ms == g_live_queue_ms.load() &&
            (!manage_delay_ || info_.delay_buffers == g_delay_buffers.load())) return true;
    }
    // The synthesizer is not stopped: Sonivox keeps its notes, the MIDI waits in the ring while the new output starts, and the
    // first buffer of the new output plays on from where the old one stopped. Nothing is reset, so no note can stay stuck.
    sink_->stop();
    if (!start_sink_locked(error)) {
        if (error.empty()) error = "The audio output for the built-in synthesizer could not be started.";
        {
            std::lock_guard<std::mutex> guard(info_mutex_);
            info_.problem = error;
        }
        // lost from now on, not only after stall_ms (the messages of that time were lost without a count); the watchdog tries again
        wd_blocks_ = synth_.blocks_rendered_count();
        awaiting_blocks_ = true;
        lost_.store(true, std::memory_order_relaxed);
        error = error + " It is tried again by itself.";
        return false;
    }
    return true;
}

bool SonivoxRouteTarget::probe_thunk(void* self) { return static_cast<SonivoxRouteTarget*>(self)->output_lost(); }

// (audit): the sound output counts as lost while the sink says its stream is gone and it is reopening it, or while
// the audio thread makes no block for stall_ms() with the output open (OpenSL ES tells nothing; AAudio can die without a callback).
// This function only reads a flag: the sending thread and the screen's thread never wait for the output. The helper thread
// watchdog_loop() decides, and repairs a silent stall by stopping and starting the sink again (the synthesizer keeps running,
// nothing is reset), at most once per stall time; the output stays "lost" until the first new block proves it is back.
bool SonivoxRouteTarget::output_lost()
{
    return open_.load(std::memory_order_relaxed) && lost_.load(std::memory_order_relaxed);
}

void SonivoxRouteTarget::watchdog_loop()
{
    std::unique_lock<std::mutex> wait_lock(wd_mutex_);
    while (!wd_stop_) {
        wd_cv_.wait_for(wait_lock, std::chrono::milliseconds(wd_period_ms_.load()));   // a helper's own rhythm, never the sender's
        if (wd_stop_) break;
        wait_lock.unlock();
        {
            const int64_t now_ms = steady_us() / 1000;
            const uint64_t blocks = synth_.blocks_rendered_count();
            if (blocks != wd_blocks_) {
                wd_blocks_ = blocks;
                wd_progress_ms_ = now_ms;
                awaiting_blocks_ = false;
            }
            bool stalled = false;
            bool sink_lost = false;
            {
                std::lock_guard<std::mutex> sink_guard(sink_mutex_);
                sink_lost = sink_ && sink_->stream_lost();
                // while the sink itself is reopening (AAudio's own retries), no block is made; the stall time starts only when
                // it is back, so the watchdog does not stop a stream AAudio has just reopened. "Lost" stays shown until its first block.
                if (sink_lost) { wd_progress_ms_ = now_ms; awaiting_blocks_ = true; }
                stalled = now_ms - wd_progress_ms_ > stall_ms_.load();
                if (stalled && sink_ && !sink_lost && open_.load() && !wd_stop_) {
                    std::string error;
                    sink_->stop();
                    if (!start_sink_locked(error)) {   // the reason is kept for the page
                        std::lock_guard<std::mutex> guard(info_mutex_);
                        info_.problem = error;
                    }
                    wd_blocks_ = synth_.blocks_rendered_count();
                    wd_progress_ms_ = now_ms;
                    awaiting_blocks_ = true;
                    wd_restarts_.fetch_add(1);
                }
            }
            lost_.store(sink_lost || stalled || awaiting_blocks_, std::memory_order_relaxed);
            poll_gaps();
            if (auto_buffer_.due(10)) auto_buffer_tick();
        }
        wait_lock.lock();
    }
}

// the watchdog thread, four times a second while the box is on (SonivoxLinuxOutput::auto_buffer_tick; here the setting is
// one of three lengths). A raise restarts the sound output only, as choosing the value does (apply_output_settings): notes play on.
void SonivoxRouteTarget::auto_buffer_tick()
{
    SynthSettings& settings = synth_.settings();
    std::unique_lock<std::mutex> sink_guard(sink_mutex_, std::try_to_lock);
    if (!sink_guard.owns_lock() || !open_.load() || !sink_ || sink_->stream_lost() || awaiting_blocks_) return;
    const long long gaps = sink_->underruns();
    if (gaps < 0) return;   // this output cannot count them
    const int scale = settings.buffer_scale.load(), rate = synth_.sample_rate();
    {
        std::lock_guard<std::mutex> guard(info_mutex_);
        if (info_.buffer_scale != scale) return;   // the user has just chosen another one: it is about to be applied
    }
    const AudioConfig normal = config_for_scale(1, rate, synth_.block_frames());
    const int normal_ms = static_cast<int>(static_cast<int64_t>(normal.frames_per_buffer) * normal.buffer_count * 1000 / rate);
    AutoSoundBuffer::Reading r;
    r.now_ms = steady_us() / 1000;
    r.gaps = static_cast<uint64_t>(gaps);
    r.devices = (static_cast<uint64_t>(sink_generation_.load()) << 32) + sink_->stream_changes();
    r.setting_ms = normal_ms * scale;
    r.ahead_ms = static_cast<int>(static_cast<int64_t>(sink_->queue_frames()) * 1000 / rate);
    r.sounding = synth_.stats().voices > 0;
    if (auto_buffer_.step(r) == 0) return;
    const int next = AutoBufferWatch::next_scale(scale, normal_ms, r.ahead_ms);
    if (next == 0) return;
    int now = scale;
    if (!settings.buffer_scale.compare_exchange_strong(now, next)) return;
    settings.set_buffer_scale(next);
    std::string error;
    sink_->stop();
    if (!start_sink_locked(error)) {   // the watchdog tries again after its stall time
        std::lock_guard<std::mutex> guard(info_mutex_);
        info_.problem = error;
    }
    wd_blocks_ = synth_.blocks_rendered_count();
    wd_progress_ms_ = r.now_ms;
    awaiting_blocks_ = true;
    auto_buffer_.raised();
}

// a new under-run of the output since the last look is a sound gap. If a block took longer to make than it lasts since the
// last look (the synth's slow-block count grew) the gap was a slow block; otherwise the output ran dry. Never waits for the sink.
void SonivoxRouteTarget::poll_gaps()
{
    long long under = -1;
    int delay_ms = 0;
    uint32_t generation = 0;
    if (sink_mutex_.try_lock()) {
        if (sink_) { under = sink_->underruns(); delay_ms = sink_->underrun_delay_ms(); }
        generation = sink_generation_.load(std::memory_order_acquire);
        sink_mutex_.unlock();
    }
    const uint64_t slow = synth_.slow_buffers_count();
    // when the slow-block count last grew (the watchdog's clock), for a sink that reports a gap a little late (OpenSL ES)
    const int64_t now_ms = steady_us() / 1000;
    if (slow > gap_prev_slow_seen_) { gap_prev_slow_seen_ = slow; gap_last_slow_ms_ = now_ms; }
    if (under < 0) return;   // (review P3-2): the sink was busy (or counts nothing): the slow blocks wait for the next look
    if (generation != gap_prev_generation_) {
        // (review P3-1): a new sink (Sound buffer, output, mode or delay changed, or the watchdog repaired a stall)
        // counts its under-runs from 0, and "Sound gaps" with it: the reasons start again too, and every gap of the new sink counts.
        gap_prev_generation_ = generation;
        gap_prev_underruns_ = 0;
        gaps_slow_.store(0, std::memory_order_relaxed); gaps_dry_.store(0, std::memory_order_relaxed); last_gap_reason_.store(0, std::memory_order_relaxed);
    }
    if (under > gap_prev_underruns_) {
        const uint64_t grew = static_cast<uint64_t>(under - gap_prev_underruns_);
        if (gap_from_slow_block(slow, gap_prev_slow_, delay_ms, now_ms, gap_last_slow_ms_)) { gaps_slow_.fetch_add(grew, std::memory_order_relaxed); last_gap_reason_.store(1, std::memory_order_relaxed); }
        else { gaps_dry_.fetch_add(grew, std::memory_order_relaxed); last_gap_reason_.store(3, std::memory_order_relaxed); }
    }
    gap_prev_underruns_ = under;
    gap_prev_slow_ = slow;
}

void SonivoxRouteTarget::start_watchdog()
{
    stop_watchdog();   // (review P3-6): the old watchdog is gone before its fields are set again
    gap_prev_generation_ = sink_generation_.load(std::memory_order_acquire);
    gap_prev_underruns_ = 0; gap_prev_slow_ = gap_prev_slow_seen_ = synth_.slow_buffers_count(); gap_last_slow_ms_ = -1;
    gaps_slow_.store(0, std::memory_order_relaxed); gaps_dry_.store(0, std::memory_order_relaxed); last_gap_reason_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> guard(wd_mutex_);
        wd_stop_ = false;
    }
    wd_blocks_ = synth_.blocks_rendered_count();
    wd_progress_ms_ = steady_us() / 1000;
    awaiting_blocks_ = false;
    auto_buffer_.opened();
    wd_thread_ = std::thread([this] { watchdog_loop(); });
}

void SonivoxRouteTarget::stop_watchdog()
{
    {
        std::lock_guard<std::mutex> guard(wd_mutex_);
        wd_stop_ = true;
    }
    wd_cv_.notify_all();
    if (wd_thread_.joinable()) wd_thread_.join();
}

SonivoxRouteTarget::OutputInfo SonivoxRouteTarget::output_info() const
{
    OutputInfo copy;
    {
        std::lock_guard<std::mutex> guard(info_mutex_);
        copy = info_;
    }
    copy.gaps_slow = gaps_slow_.load(std::memory_order_relaxed);
    copy.gaps_dry = gaps_dry_.load(std::memory_order_relaxed);
    copy.last_gap_reason = last_gap_reason_.load(std::memory_order_relaxed);
    // The live numbers come from the sink itself; not waited for while the output is being restarted.
    if (sink_mutex_.try_lock()) {
        if (sink_) { copy.session_id = sink_->session_id(); copy.underruns = sink_->underruns(); copy.presentation_latency_us = sink_->presentation_latency_us(); }
        // AAudio opens a new stream by itself when the device changes (headphones, Bluetooth); its rate, mode and queue may be
        // others than at the start, which were shown until the next restart. Without a stream (being replaced) the last ones stay.
        if (sink_ && !sink_->stream_lost() && sink_->stream_rate() > 0 && sink_->queue_frames() > 0) {
            copy.stream_rate = sink_->stream_rate();
            copy.native_rate = copy.wants_native && copy.stream_rate != copy.synth_rate;
            copy.low_latency = sink_->low_latency();
            copy.effects_granted = sink_->effects_granted();
            copy.direct_lane = sink_->direct_lane();
            copy.callback_frames = sink_->callback_frames();
            copy.queue_frames = sink_->queue_frames();
        }
        sink_mutex_.unlock();
    }
    return copy;
}

// ---- one MIDI message at a time (audit O18-1) -------------------------------------------------------------------
// The player batches messages: one write can carry a burst of up to 1,000 bytes (hundreds of messages), and a long System
// Exclusive message comes in pieces. The synth's event buffer and its internal queue decide per message (keep, hold, or drop by
// the "when full" rule; "Drop but keep note-offs" must recognise every release), so write() splits the bytes into single
// messages first. Order is kept: the messages are handed over one after another, exactly as they arrived.

namespace {
// Bytes of a message with this status byte (status 0x80-0xFF); 0 for System Exclusive (F0, collected to F7).
size_t message_bytes(uint8_t status)
{
    if (status < 0xF0) {
        const uint8_t kind = status & 0xF0;
        return (kind == 0xC0 || kind == 0xD0) ? 2 : 3;
    }
    switch (status) {
    case 0xF0: return 0;
    case 0xF1: case 0xF3: return 2;   // time code quarter frame, song select
    case 0xF2: return 3;              // song position
    default: return 1;                // F4-F7 and the real-time bytes F8-FF
    }
}
} // namespace

void SonivoxRouteTarget::reset_message_split()
{
    run_n_ = 0;
    for (int s = 0; s < 2; ++s) {
        sysex_[s].clear();
        in_sysex_[s] = false;
        running_[s] = 0;
        part_n_[s] = part_need_[s] = 0;
    }
    clear_held();   //
}

size_t SonivoxRouteTarget::sysex_whole_limit(bool live) const
{
    // Never more than half the byte ring of the internal queue: a message that could never fit would stay first in the event
    // buffer for good (in Wait mode the player would wait forever).
    // a live message also fits the live queue (skip mode): pieces of at most half of one record.
    size_t half = synth_.ring_capacity() / 2;
    if (live && synth_.live_piece_limit() < half) half = synth_.live_piece_limit();
    return half < kSysExWholeMax ? half : kSysExWholeMax;
}

void SonivoxRouteTarget::push_one(const uint8_t* data, size_t length, bool live)
{
    // Live MIDI In: applied at the next audio block, not a fixed delay later like file playback.
    if (live) { synth_.push_live(data, length); return; }
    if (!held_lengths_.empty()) { hold(data, length); return; }   // behind the kept messages, in order
    // a short message that starts with a status byte joins the run; anything else (a System Exclusive piece) goes alone
    // after the run before it.
    if (length >= 1 && length <= 3 && data[0] >= 0x80 && data[0] != 0xF0) {
        uint8_t* store = &run_bytes_[run_n_ * 3];
        std::memcpy(store, data, length);
        run_msgs_[run_n_].data = store;
        run_msgs_[run_n_].length = length;
        if (++run_n_ == kRunMax) flush_run();
        return;
    }
    flush_run();
    if (!held_lengths_.empty()) { hold(data, length); return; }   // the run before it was cut by Stop or Pause
    bool released = false;
    // a drop is counted inside (per message); playback goes on. refused at Stop or Pause: kept.
    if (!synth_.push(data, length, &released) && released) hold(data, length);
}

void SonivoxRouteTarget::flush_run()
{
    if (run_n_ == 0) return;
    const size_t n = run_n_;
    run_n_ = 0;
    size_t released_at = n;
    synth_.push_batch(run_msgs_, n, &released_at);   // refusals are counted inside, per message; playback goes on
    // cut where Stop or Pause released the wait: that message and the rest of the run are kept, in order.
    for (size_t k = released_at; k < n; ++k) hold(run_msgs_[k].data, run_msgs_[k].length);
}

void SonivoxRouteTarget::hold(const uint8_t* data, size_t length)
{
    held_bytes_.insert(held_bytes_.end(), data, data + length);
    held_lengths_.push_back(static_cast<uint32_t>(length));
}

// the kept messages go first, through the same path (each one decided again; Stop or Pause again keeps the rest).
void SonivoxRouteTarget::push_held()
{
    if (held_lengths_.empty()) return;
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> lengths;
    bytes.swap(held_bytes_);
    lengths.swap(held_lengths_);
    size_t at = 0;
    for (uint32_t length : lengths) {
        push_one(bytes.data() + at, length, false);
        at += length;
    }
}

void SonivoxRouteTarget::push_messages(const uint8_t* data, size_t length, bool live)
{
    const int s = live ? 1 : 0;
    std::vector<uint8_t>& sx = sysex_[s];
    for (size_t i = 0; i < length; ++i) {
        const uint8_t b = data[i];
        if (b >= 0xF8) {                       // real time: a message of its own, even inside another one; nothing else changes
            push_one(&b, 1, live);
            continue;
        }
        if (in_sysex_[s]) {
            if (b < 0x80) {
                sx.push_back(b);
                const size_t limit = sysex_whole_limit(live);
                if (sx.size() >= limit) {      // too long to hand over whole: this piece now, the rest follows in order
                    push_one(sx.data(), sx.size(), live);
                    sx.clear();
                }
                continue;
            }
            if (b == 0xF7) {                   // the end: the whole message
                sx.push_back(b);
                push_one(sx.data(), sx.size(), live);
                sx.clear();
                in_sysex_[s] = false;
                continue;
            }
            // Any other status byte ends a System Exclusive message without its F7: what came is handed over as it was (the synth
            // ends it the same way), then this byte starts the next message.
            if (!sx.empty()) push_one(sx.data(), sx.size(), live);
            sx.clear();
            in_sysex_[s] = false;
        }
        if (b == 0xF0) {
            in_sysex_[s] = true;
            sx.assign(1, b);
            running_[s] = 0;
            part_n_[s] = 0;                    // an unfinished short message is not a message
            continue;
        }
        if (b >= 0x80) {
            part_n_[s] = 0;
            const size_t need = message_bytes(b);
            running_[s] = b < 0xF0 ? b : 0;    // a system message cancels running status
            if (b == 0xF7) continue;           // an end of System Exclusive without a start: nothing to hand over
            if (need <= 1) { push_one(&b, 1, live); continue; }
            part_[s][0] = b;
            part_n_[s] = 1;
            part_need_[s] = static_cast<uint8_t>(need);
            continue;
        }
        // A data byte.
        if (part_n_[s] == 0) {
            if (running_[s] == 0) continue;    // no status to belong to: not a MIDI message (Sonivox ignores it too)
            part_[s][0] = running_[s];         // running status, written out
            part_n_[s] = 1;
            part_need_[s] = static_cast<uint8_t>(message_bytes(running_[s]));
        }
        part_[s][part_n_[s]++] = b;
        if (part_n_[s] >= part_need_[s]) {
            push_one(part_[s], part_n_[s], live);
            part_n_[s] = 0;
        }
    }
}

bool SonivoxRouteTarget::write(const uint8_t* data, size_t length, std::string&)
{
    if (start_wait_owed_.load(std::memory_order_relaxed) && start_wait_owed_.exchange(false, std::memory_order_acq_rel))
        wait_until_playing();   // owed by a live output change's open
    SendScope scope(*this);   // the synth restarts in place right now (apply_output_settings); its notes stop anyway
    if (!scope.inside()) { synth_.count_write_while_stopped(); return true; }
    bool (*live)() = g_live_query.load(std::memory_order_relaxed);
    const bool is_live = live && live();
    if (!is_live) push_held();   // what Stop or Pause refused earlier goes first
    push_messages(data, length, is_live);
    if (!is_live) flush_run();   // nothing stays behind the write: the probe below, a stop or a reset all see every message handed over
    if (g_probe_state.load(std::memory_order_acquire) == 1 && has_note_on(data, length, g_probe_note.load())) {
        g_probe_write_us = steady_us();
        g_probe_mark = synth_.stats().bytes_in;   // the note's bytes are counted in; the probe waits until this many are rendered
        g_probe_state.store(2, std::memory_order_release);
    }
    return true;
}

void SonivoxRouteTarget::after_render(int64_t callback_us)
{
    if (g_probe_state.load(std::memory_order_acquire) != 2) return;
    const SynthStats s = synth_.stats();
    const int64_t in_us = g_probe_in_us.load();
    if (s.bytes_rendered < g_probe_mark.load()) {
        if (callback_us - in_us > 2000000) g_probe_state = 0;   // never applied (discarded by a reset): give up
        return;
    }
    // The note was handed to Sonivox in this callback's first block (a due chunk), or later in it for a timed one.
    const int64_t write_us = g_probe_write_us.load();
    const int presented = sink_ ? sink_->presentation_latency_us() : -1;
    const int to_engine = static_cast<int>(write_us - in_us);
    const int to_block = static_cast<int>(callback_us > write_us ? callback_us - write_us : 0);
    const int note = g_probe_note.load();
    g_probe_state = 0;
    if (presented >= 0) {
        const int total = to_engine + to_block + presented;
        std::lock_guard<std::mutex> guard(g_result_lock);
        MidiInLatency& r = g_result;
        r.notes += 1;
        r.last_us = total;
        g_result_sum += total;
        r.average_us = static_cast<int>(g_result_sum / r.notes);
        r.best_us = r.notes == 1 || total < r.best_us ? total : r.best_us;
        r.worst_us = total > r.worst_us ? total : r.worst_us;
        r.to_engine_out_us = to_engine;
        r.to_block_us = to_block;
        r.block_to_speaker_us = presented;
    }
#ifdef __ANDROID__
    if (g_trace_log.load()) {
        __android_log_print(ANDROID_LOG_INFO, "midibn-lat",
            "note %d: arrival->engine write %.2f ms, write->audio callback %.2f ms, callback->speaker %s%.2f ms (%s), total %.2f ms; in_us %lld",
            note, to_engine / 1000.0, to_block / 1000.0, presented >= 0 ? "" : "unknown ", presented >= 0 ? presented / 1000.0 : 0.0,
            sink_ ? sink_->name() : "?", presented >= 0 ? (to_engine + to_block + presented) / 1000.0 : (to_engine + to_block) / 1000.0,
            static_cast<long long>(in_us));
    }
#else
    (void)note;
#endif
}

double SonivoxRouteTarget::queue_latency_ms() const
{
    // the queue of the stream that plays now (output_info), not of the first one: AAudio may have opened another by itself
    const int queue = output_info().queue_frames;
    const AudioConfig config = audio_config();
    const double frames = queue > 0 ? queue : static_cast<double>(config.frames_per_buffer) * config.buffer_count;
    return 1000.0 * frames / config.sample_rate;
}

std::string SonivoxRouteTarget::status_text() const
{
    const SynthStats s = synth_.stats();
    const AudioConfig config = audio_config();
    const OutputInfo out = output_info();
    char text[560];
    std::snprintf(text, sizeof(text),
        "Built-in synth (Sonivox) through %s: %d Hz stereo, %d buffers of %.1f ms (%.0f ms queued, plus the phone's own audio delay). "
        "Messages dropped because the send ring was full: %llu writes (%llu bytes); dropped while stopped: %llu; "
        "slow buffers: %llu; longest buffer %llu us; render errors: %llu; voices sounding: %u.",
        out.name, config.sample_rate, config.buffer_count,
        1000.0 * static_cast<double>(config.frames_per_buffer) / config.sample_rate, queue_latency_ms(),
        static_cast<unsigned long long>(s.overflow_writes), static_cast<unsigned long long>(s.overflow_bytes),
        static_cast<unsigned long long>(s.not_running_writes), static_cast<unsigned long long>(s.slow_buffers),
        static_cast<unsigned long long>(s.max_render_us), static_cast<unsigned long long>(s.render_errors),
        static_cast<unsigned>(s.voices));
    // what the system granted and the measured delay to the speaker.
    char more[300];
    std::snprintf(more, sizeof(more), " Output stream %d Hz%s%s; file playback's fixed delay %d buffer%s; delay to the speaker %s.",
        out.stream_rate, out.native_rate ? " (converted from 22050 Hz)" : "", out.low_latency ? ", low-latency path" : ", normal path",
        out.delay_buffers, out.delay_buffers == 1 ? "" : "s",
        out.presentation_latency_us >= 0 ? (std::to_string(out.presentation_latency_us / 1000) + " ms (measured)").c_str() : "not measurable");
    std::string lost;   //
    if (lost_.load(std::memory_order_relaxed)) lost = " SOUND OUTPUT STOPPED BY ANDROID: trying to open it again.";
    if (s.no_output_drops > 0) lost += " Dropped because there was no sound output: " + std::to_string(s.no_output_drops) + ".";
    return std::string(text) + more + lost;
}

std::string SonivoxRouteTarget::describe() const
{
    char text[200];
    std::snprintf(text, sizeof(text), "Built-in synthesizer (Sonivox), about %.0f ms of audio queued.", queue_latency_ms());
    return text;
}

std::unique_ptr<RouteTarget> make_sonivox_route_target(bool defer_start_wait)
{
#ifdef __ANDROID__
    SonivoxRouteTarget* target = new SonivoxRouteTarget(SonivoxRouteTarget::SinkFactory(
        [](int choice, int* resolved) { return make_audio_sink(choice, resolved); }));   // the default 64 KiB timed queue is the bound on what the synth is handed (a 1 MiB queue let everything through and Sonivox fell behind)
    target->synth().set_overload_governor(true);   // counted in the Synth status ("Voices shed to keep up"); off in the offline tests (DD-260)
    target->synth().use_settings(&global_synth_settings());   // the Synth settings page; read again at every open
    target->set_defer_start_wait(defer_start_wait);   //
    return std::unique_ptr<RouteTarget>(target);
#else
    (void)defer_start_wait;
    return nullptr;
#endif
}

std::string sonivox_route_status_text()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    return g_open_target ? g_open_target->status_text() : std::string();
}

void sonivox_route_release_waiting_senders()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (g_open_target) g_open_target->synth().release_waiting_senders();
}

bool sonivox_route_apply_queue_size()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    return g_open_target ? g_open_target->synth().apply_queue_size() : true;
}

bool sonivox_route_stats(SynthStats& out)
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (!g_open_target) return false;
    out = g_open_target->synth().stats();
    return true;
}

bool sonivox_route_info(SynthRouteInfo& out)
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (!g_open_target) return false;
    SonivoxSynth& synth = g_open_target->synth();
    synth.apply_queue_size();   // a new "Synthesizer queue size" takes effect here once the internal queue is empty (never from push)
    const AudioConfig c = g_open_target->audio_config();
    out.stats = synth.stats();
    out.ring_capacity = synth.ring_capacity();
    out.ring_pending = synth.pending_bytes();
    out.sample_rate = c.sample_rate;
    out.channels = c.channels;
    out.frames_per_buffer = static_cast<int>(c.frames_per_buffer);
    out.buffer_count = c.buffer_count;
    out.queue_ms = g_open_target->queue_latency_ms();
    out.library_version = SonivoxSynth::library_version();
    out.max_voices = SonivoxSynth::max_voices();
    out.output = g_open_target->output_info();
    out.output.lost = g_open_target->output_lost();   //
    out.stats.output_lost = out.output.lost;
    return true;
}

bool sonivox_route_take_clip(SynthStats& before)
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (!g_open_target) return false;
    before = g_open_target->synth().stats();
    return true;   // the caller resets the meter when the tap really changes the volume (sonivox_route_volume_changed)
}

bool sonivox_route_volume_changed()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (!g_open_target) return false;
    g_open_target->synth().reset_meter();
    return true;
}

bool sonivox_route_restart_worst_render()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (!g_open_target) return false;
    g_open_target->synth().restart_worst_render();
    return true;
}

bool sonivox_route_apply_output_settings(std::string& error)
{
    // Under the status lock, so a close() cannot destroy the target meanwhile. The statistics poll waits for the restart (a
    // moment, once, when the user changes the setting).
    std::lock_guard<std::mutex> guard(g_status_lock);
    return g_open_target ? g_open_target->apply_output_settings(error) : true;
}

int sonivox_route_session_id()
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    return g_open_target ? g_open_target->output_info().session_id : 0;
}

// ---- ---------------------------------------------------------------------------------------------------

int sonivox_route_output_problem(std::string& why)
{
    std::lock_guard<std::mutex> guard(g_status_lock);
    if (g_open_target) {
        if (!g_open_target->output_lost()) return 0;
        why = g_open_target->output_info().problem;
        return why.empty() ? 0 : 1;
    }
    if (!g_ended_target) return 0;
    why = g_ended_why;
    return 2;
}

void set_sonivox_event_delay_buffers(int buffers)
{
    g_delay_buffers = buffers < 0 ? 0 : (buffers > kEventDelayBuffersMax ? kEventDelayBuffersMax : buffers);
}

int sonivox_event_delay_buffers() { return g_delay_buffers.load(); }

void set_sonivox_live_queue_ms(int ms) { g_live_queue_ms = ms < 0 ? 0 : (ms > kLiveQueueMsMax ? kLiveQueueMsMax : ms); }

int sonivox_live_queue_ms() { return g_live_queue_ms.load(); }

void set_sonivox_stream_rate_mode(int mode) { g_stream_rate_mode = mode < 0 || mode > 2 ? 0 : mode; }

// What "automatic" means for the stream rate: decided by the measurement on the Sony XQ-DQ72 (android-midi-in-latency-stages.md).
bool stream_rate_automatic_native() { return true; }

void set_sonivox_live_send_query(bool (*query)()) { g_live_query = query; }

void sonivox_probe_input(const uint8_t* data, size_t length)
{
    const int64_t now = steady_us();
    const int state = g_probe_state.load(std::memory_order_acquire);
    if (state != 0 && now - g_probe_in_us.load() < 1000000) return;   // one key press at a time (a stale one is dropped after 1 s)
    const int note = first_note_on(data, length);
    if (note < 0) return;
    g_probe_note = note;
    g_probe_in_us = now;
    g_probe_state.store(1, std::memory_order_release);
}

bool sonivox_route_midi_in_latency(MidiInLatency& out)
{
    std::lock_guard<std::mutex> guard(g_result_lock);
    if (g_result.notes == 0) return false;
    out = g_result;
    return true;
}

} // namespace android
} // namespace midibn
