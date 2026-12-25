// AAudio audio output for the built-in synthesizer (Android only). AAudio is part of the NDK (no library is added) but exists on the
// phone only from Android 8.0 (API 26), and Android 8.0 itself has bugs, so the player uses it from 8.1 (API 27). The player
// still builds for Android 6 (API 23): the system library libaaudio.so is therefore opened with dlopen when the sink starts and its
// functions are looked up by name; nothing is linked, and on a phone without it start() fails with a plain sentence (the caller
// then uses OpenSL ES). The audio session id (equalizer apps) needs Android 9 (API 28); on 8.1 the stream has none.
//
// Style: the data callback. The system calls `onData` on its own audio thread whenever it needs `numFrames` of audio; it is
// the same render function the OpenSL ES sink calls. If the system closes the stream by itself (headphones plugged or removed,
// the audio service restarted) the error callback starts a helper thread that opens a new stream, so the sound comes back
// without the player noticing.
#ifdef __ANDROID__

#include "audio_sink.h"
#include "stream_resampler.h"

#include <aaudio/AAudio.h>
#include <time.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/system_properties.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace midibn {
namespace android {

namespace {

// The functions of libaaudio.so, looked up by name (so nothing needs API 26 at build time).
struct AAudioApi {
    aaudio_result_t (*createStreamBuilder)(AAudioStreamBuilder**) = nullptr;
    void (*setDirection)(AAudioStreamBuilder*, aaudio_direction_t) = nullptr;
    void (*setSharingMode)(AAudioStreamBuilder*, aaudio_sharing_mode_t) = nullptr;
    void (*setFormat)(AAudioStreamBuilder*, aaudio_format_t) = nullptr;
    void (*setChannelCount)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setSampleRate)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setPerformanceMode)(AAudioStreamBuilder*, aaudio_performance_mode_t) = nullptr;
    void (*setFramesPerDataCallback)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setDataCallback)(AAudioStreamBuilder*, AAudioStream_dataCallback, void*) = nullptr;
    void (*setErrorCallback)(AAudioStreamBuilder*, AAudioStream_errorCallback, void*) = nullptr;
    void (*setSessionId)(AAudioStreamBuilder*, aaudio_session_id_t) = nullptr;                    // API 28, optional
    aaudio_result_t (*openStream)(AAudioStreamBuilder*, AAudioStream**) = nullptr;
    aaudio_result_t (*deleteBuilder)(AAudioStreamBuilder*) = nullptr;
    aaudio_result_t (*requestStart)(AAudioStream*) = nullptr;
    aaudio_result_t (*requestStop)(AAudioStream*) = nullptr;
    aaudio_result_t (*close)(AAudioStream*) = nullptr;
    int32_t (*setBufferSizeInFrames)(AAudioStream*, int32_t) = nullptr;
    int32_t (*getBufferSizeInFrames)(AAudioStream*) = nullptr;
    int32_t (*getFramesPerDataCallback)(AAudioStream*) = nullptr;
    int32_t (*getXRunCount)(AAudioStream*) = nullptr;
    int32_t (*getSessionId)(AAudioStream*) = nullptr;                                             // API 28, optional
    const char* (*convertResultToText)(aaudio_result_t) = nullptr;
    // (all API 26, optional): what the system really granted, and the presentation timestamp.
    aaudio_result_t (*getTimestamp)(AAudioStream*, clockid_t, int64_t*, int64_t*) = nullptr;
    int64_t (*getFramesWritten)(AAudioStream*) = nullptr;
    int32_t (*getSampleRate)(AAudioStream*) = nullptr;
    aaudio_performance_mode_t (*getPerformanceMode)(AAudioStream*) = nullptr;
    aaudio_sharing_mode_t (*getSharingMode)(AAudioStream*) = nullptr;
    void (*setBufferCapacityInFrames)(AAudioStreamBuilder*, int32_t) = nullptr;
    int32_t (*getBufferCapacityInFrames)(AAudioStream*) = nullptr;   // optional
    bool (*isMMapUsed)(AAudioStream*) = nullptr;   // not in the public NDK header; looked up by name (Oboe does the same), optional
    bool ok = false;
};

int device_api_level()
{
    char value[PROP_VALUE_MAX] = {0};
    __system_property_get("ro.build.version.sdk", value);
    return std::atoi(value);
}

const AAudioApi& api()
{
    static AAudioApi loaded;
    static std::once_flag once;
    std::call_once(once, []() {
        if (device_api_level() < 27) return;   // AAudio of Android 8.0 is not trusted; 8.1 and newer only
        void* lib = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        AAudioApi a;
#define MIDIBN_AAUDIO_SYM(field, name) a.field = reinterpret_cast<decltype(a.field)>(dlsym(lib, name))
        MIDIBN_AAUDIO_SYM(createStreamBuilder, "AAudio_createStreamBuilder");
        MIDIBN_AAUDIO_SYM(setDirection, "AAudioStreamBuilder_setDirection");
        MIDIBN_AAUDIO_SYM(setSharingMode, "AAudioStreamBuilder_setSharingMode");
        MIDIBN_AAUDIO_SYM(setFormat, "AAudioStreamBuilder_setFormat");
        MIDIBN_AAUDIO_SYM(setChannelCount, "AAudioStreamBuilder_setChannelCount");
        MIDIBN_AAUDIO_SYM(setSampleRate, "AAudioStreamBuilder_setSampleRate");
        MIDIBN_AAUDIO_SYM(setPerformanceMode, "AAudioStreamBuilder_setPerformanceMode");
        MIDIBN_AAUDIO_SYM(setFramesPerDataCallback, "AAudioStreamBuilder_setFramesPerDataCallback");
        MIDIBN_AAUDIO_SYM(setDataCallback, "AAudioStreamBuilder_setDataCallback");
        MIDIBN_AAUDIO_SYM(setErrorCallback, "AAudioStreamBuilder_setErrorCallback");
        MIDIBN_AAUDIO_SYM(setSessionId, "AAudioStreamBuilder_setSessionId");
        MIDIBN_AAUDIO_SYM(openStream, "AAudioStreamBuilder_openStream");
        MIDIBN_AAUDIO_SYM(deleteBuilder, "AAudioStreamBuilder_delete");
        MIDIBN_AAUDIO_SYM(requestStart, "AAudioStream_requestStart");
        MIDIBN_AAUDIO_SYM(requestStop, "AAudioStream_requestStop");
        MIDIBN_AAUDIO_SYM(close, "AAudioStream_close");
        MIDIBN_AAUDIO_SYM(setBufferSizeInFrames, "AAudioStream_setBufferSizeInFrames");
        MIDIBN_AAUDIO_SYM(getBufferSizeInFrames, "AAudioStream_getBufferSizeInFrames");
        MIDIBN_AAUDIO_SYM(getFramesPerDataCallback, "AAudioStream_getFramesPerDataCallback");
        MIDIBN_AAUDIO_SYM(getXRunCount, "AAudioStream_getXRunCount");
        MIDIBN_AAUDIO_SYM(getSessionId, "AAudioStream_getSessionId");
        MIDIBN_AAUDIO_SYM(convertResultToText, "AAudio_convertResultToText");
        MIDIBN_AAUDIO_SYM(getTimestamp, "AAudioStream_getTimestamp");
        MIDIBN_AAUDIO_SYM(getFramesWritten, "AAudioStream_getFramesWritten");
        MIDIBN_AAUDIO_SYM(getSampleRate, "AAudioStream_getSampleRate");
        MIDIBN_AAUDIO_SYM(getPerformanceMode, "AAudioStream_getPerformanceMode");
        MIDIBN_AAUDIO_SYM(getSharingMode, "AAudioStream_getSharingMode");
        MIDIBN_AAUDIO_SYM(setBufferCapacityInFrames, "AAudioStreamBuilder_setBufferCapacityInFrames");
        MIDIBN_AAUDIO_SYM(getBufferCapacityInFrames, "AAudioStream_getBufferCapacityInFrames");
        MIDIBN_AAUDIO_SYM(isMMapUsed, "AAudioStream_isMMapUsed");
#undef MIDIBN_AAUDIO_SYM
        // Required: what is named here. The rest (the session id, API 28; what the system granted; the timestamp) is optional.
        a.ok = a.createStreamBuilder && a.setDirection && a.setSharingMode && a.setFormat && a.setChannelCount && a.setSampleRate &&
               a.setPerformanceMode && a.setFramesPerDataCallback && a.setDataCallback && a.setErrorCallback && a.openStream &&
               a.deleteBuilder && a.requestStart && a.requestStop && a.close && a.setBufferSizeInFrames && a.getBufferSizeInFrames &&
               a.getFramesPerDataCallback && a.getXRunCount;
        loaded = a;
    });
    return loaded;
}

class AAudioSink : public AudioSink {
public:
    ~AAudioSink() override { stop(); }

    const char* name() const override { return "AAudio"; }

    bool start(const AudioConfig& config, RenderFn render, std::string& error) override
    {
        stop();
        const AAudioApi& a = api();
        if (!a.ok) {
            error = "AAudio is not available on this phone (it needs Android 8.1 or newer).";
            return false;
        }
        config_ = config;
        render_ = std::move(render);
        {
            std::lock_guard<std::mutex> guard(lock_);
            stopping_ = false;
            reopen_pending_ = false;
            lost_.store(false);
            underruns_before_ = 0;
        }
        std::string problem;
        bool opened = open_stream(problem);
        for (int i = 0; !opened && i < 2 && ended_at_start(); ++i) opened = open_stream(problem);   // the route changed during the start: again
        if (!opened) {
            error = "The audio output for the built-in synthesizer failed: " + problem;
            return false;
        }
        return true;
    }

    void stop() override
    {
        std::vector<std::thread> helpers;
        AAudioStream* stream = nullptr;
        {
            std::lock_guard<std::mutex> guard(lock_);
            stopping_ = true;
            helpers.swap(helpers_);
        }
        stop_cv_.notify_all();
        for (std::thread& t : helpers) if (t.joinable()) t.join();
        lost_.store(false);   // a stopped sink is not "lost"; the helpers are gone
        {
            std::lock_guard<std::mutex> guard(lock_);
            stream = take_stream_locked();
        }
        close_taken(stream);   // outside the lock: the close waits for a running callback, which may be waiting for the lock
    }

    int session_id() const override { return session_.load(); }
    int callback_frames() const override { return callback_frames_.load(); }
    int queue_frames() const override { return queue_frames_.load(); }
    int stream_rate() const override { return stream_rate_.load(); }
    bool low_latency() const override { return low_latency_.load(); }
    int presentation_latency_us() const override { return latency_us_.load(); }
    int effects_granted() const override { return effects_granted_.load(); }
    int direct_lane() const override { return direct_lane_.load(); }
    bool stream_lost() const override { return lost_.load(); }
    unsigned stream_changes() const override { return stream_changes_.load(); }
    long long underruns() const override
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (!stream_) return underruns_before_;
        const int32_t n = api().getXRunCount(stream_);
        return underruns_before_ + (n > 0 ? n : 0);
    }
    // AAudio's presentation timestamp exists (the stream is running) and its position has moved
    int has_played() const override
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (!stream_ || !api().getTimestamp) return -1;
        int64_t position = 0, time_ns = 0;
        if (api().getTimestamp(stream_, CLOCK_MONOTONIC, &position, &time_ns) != AAUDIO_OK) return 0;   // not running yet
        return position > 0 ? 1 : 0;
    }

private:
    // Opens, configures and starts a stream. Called without the lock held by start(), and by the reopen helper thread.
    bool open_stream(std::string& problem)
    {
        const AAudioApi& a = api();
        {
            std::lock_guard<std::mutex> guard(lock_);
            opening_ = true;
            ended_while_opening_ = false;
        }
        AAudioStreamBuilder* builder = nullptr;
        if (a.createStreamBuilder(&builder) != AAUDIO_OK || !builder) { problem = "the stream builder could not be created."; return false; }
        a.setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        // With effects: low latency asked, shared, a session id of its own (equalizer apps that attach per
        // app use it), and the stream at the synth's own rate (22,050 Hz), so Android cannot make it a "fast" track (a fast track
        // must run at the phone's own rate). That matters because Android applies the phone-wide (session 0) software effects,
        // such as the Poweramp Equalizer, only to tracks that are not fast: the fast mixer adds fast tracks after those effects
        // have run (AudioFlinger checkEffectCompatibility_l: "global effects are applied only to non fast tracks if they are
        // SW"). At the phone's rate the stream got a fast track: the bug of prompt 019, "AAudio-effects is giving no effects".
        // The low-latency request keeps the stream on the phone's main low-latency output (not the slower "deep buffer" one);
        // it is the same track Android gives OpenSL ES "with effects" (LATENCY_EFFECTS at 22,050 Hz), measured on the LG G6.
        // Without effects: low latency, no session id, the phone's own rate, so Android may give the raw fast path or the direct
        // (mmap) lane, both of which skip the phone's effects. Measurement variants from the flag file override this (see
        // audio_sink.h); they keep the rate setting.
        const AAudioOpenPlan plan = aaudio_open_plan(config_);
        const bool exclusive_asked = config_.variant == kVariantNoSessionExclusive;
        const bool want_session = plan.want_session, want_low_latency = plan.want_low_latency, native_rate = plan.native_rate;
        const int variant = config_.variant;
        a.setSharingMode(builder, exclusive_asked ? AAUDIO_SHARING_MODE_EXCLUSIVE : AAUDIO_SHARING_MODE_SHARED);
        a.setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        a.setChannelCount(builder, config_.channels);
        // at the phone's own rate (unspecified = the system's rate) the stream can get the fast mixer path; the
        // synth's 22,050 Hz is then converted here. The callback is then the system's own burst (unspecified), so no block
        // adapter adds a wait; the queue length (below) still follows "Sound buffer".
        a.setSampleRate(builder, native_rate ? AAUDIO_UNSPECIFIED : config_.sample_rate);
        a.setPerformanceMode(builder, want_low_latency ? AAUDIO_PERFORMANCE_MODE_LOW_LATENCY : AAUDIO_PERFORMANCE_MODE_NONE);
        a.setFramesPerDataCallback(builder, native_rate ? AAUDIO_UNSPECIFIED : static_cast<int32_t>(config_.frames_per_buffer));
        if (a.setBufferCapacityInFrames) {
            // Room for "Larger" and "Largest": without it the low-latency stream's capacity is about 32 ms on the Sony XQ-DQ72,
            // so every "Sound buffer" choice got the same queue. At the phone's rate, not known yet: room for 96 kHz.
            // At the synth's rate: the queue itself (Android raises a normal track's capacity to its own minimum).
            a.setBufferCapacityInFrames(builder, static_cast<int32_t>(plan.capacity_frames));
        }
        if (want_session && a.setSessionId) a.setSessionId(builder, AAUDIO_SESSION_ID_ALLOCATE);   // so equalizer apps can attach (Android 9+)
        a.setDataCallback(builder, &AAudioSink::on_data, this);
        a.setErrorCallback(builder, &AAudioSink::on_error, this);
        AAudioStream* stream = nullptr;
        aaudio_result_t result = a.openStream(builder, &stream);
        a.deleteBuilder(builder);
        if (result != AAUDIO_OK || !stream) {
            problem = std::string("the stream could not be opened (") + (a.convertResultToText ? a.convertResultToText(result) : "error") + ").";
            return false;
        }
        // The queue between the player and the speaker: the same length the OpenSL ES sink queues (buffers x frames), as far as
        // the system's capacity allows; the system rounds it to whole bursts.
        const int32_t rate = a.getSampleRate ? a.getSampleRate(stream) : config_.sample_rate;
        const bool resample = rate > 0 && rate != config_.sample_rate;
        if (resample && !resampler_.setup(config_.sample_rate, rate, config_.channels)) {
            a.close(stream);
            problem = "the phone's audio rate (" + std::to_string(rate) + " Hz) cannot be converted.";
            return false;
        }
        resampling_ = resample;
        source_frames_ = 0;
        if (resample) resampler_.reserve(kChunkFrames);
        const int64_t out_rate = rate > 0 ? rate : config_.sample_rate;
        // The queue in frames of the stream's own rate: the same length in milliseconds as buffers x frames of the synth.
        // a track that is not fast (with effects) keeps the whole capacity Android gave it: the phone's mixer takes
        // a whole mixing step (about 20 ms) at once, and a shorter queue ran dry thousands of times a minute on the LG G6.
        const bool fast = a.getPerformanceMode && a.getPerformanceMode(stream) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
        if (aaudio_keep_whole_capacity(config_, fast)) {
            if (a.getBufferCapacityInFrames) a.setBufferSizeInFrames(stream, a.getBufferCapacityInFrames(stream));
        } else {
            a.setBufferSizeInFrames(stream, static_cast<int32_t>(aaudio_queue_frames(config_, out_rate)));
        }
        const int32_t queue = a.getBufferSizeInFrames(stream), per_callback = a.getFramesPerDataCallback(stream);
        const bool exclusive = a.getSharingMode && a.getSharingMode(stream) == AAUDIO_SHARING_MODE_EXCLUSIVE;
        stream_rate_.store(static_cast<int>(out_rate));
        low_latency_.store(fast);
        latency_us_.store(-1);
        next_stamp_us_ = 0;
        int session = 0;
        if (a.getSessionId) { const int32_t id = a.getSessionId(stream); if (id > 0) session = id; }
        const int lane = a.isMMapUsed ? (a.isMMapUsed(stream) ? 1 : 0) : -1;   // 1 direct (mmap) lane, 0 not, -1 not known
        result = a.requestStart(stream);
        if (result != AAUDIO_OK) {
            a.close(stream);
            problem = std::string("the stream could not be started (") + (a.convertResultToText ? a.convertResultToText(result) : "error") + ").";
            return false;
        }
        std::unique_lock<std::mutex> guard(lock_);
        opening_ = false;
        if (stopping_ || ended_while_opening_) {   // closed without the lock: closing can wait for on_error, which takes it
            problem = stopping_ ? "stopped." : "the system ended the stream while it was being started.";
            guard.unlock();
            close_taken(stream);
            return false;
        }
        stream_ = stream;
        stream_changes_.fetch_add(1);
        // Repaired from here on, in the same locked step: a disconnect that comes next must start a new repair (it
        // was ignored while the finished repair had not yet said so, and the output stayed silent).
        reopen_pending_ = false;
        lost_.store(false);
        session_.store(session);
        direct_lane_.store(lane);
        // a fast track (low latency granted) or the direct lane skips the phone-wide software effects; a normal track
        // goes through the phone's mixer where they run. The granted performance mode tells which (AAudio reports the track's own).
        effects_granted_.store(aaudio_effects_granted(fast, lane, a.getPerformanceMode != nullptr));
        callback_frames_.store(per_callback > 0 ? static_cast<int>(static_cast<int64_t>(per_callback) * config_.sample_rate / out_rate) : 0);
        __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "AAudio output started: audio session id %d%s, %d frames per callback, %d frames queued, "
            "stream %d Hz%s, performance mode %s, sharing %s",
            session, session > 0 ? "" : " (none: needs Android 9 or newer)", static_cast<int>(per_callback), static_cast<int>(queue),
            static_cast<int>(out_rate), resample ? " (converted from 22050 Hz)" : "", fast ? "LOW_LATENCY" : "not low-latency",
            exclusive ? "EXCLUSIVE" : "SHARED");
        __android_log_print(ANDROID_LOG_INFO, "midibn-mode", "AAudio output started: variant %s, effects asked %s (session id %s, %s sharing asked, "
            "low latency %s), fast track %s, direct (mmap) lane %s, effects %s", sink_variant_name(variant), config_.effects ? "yes" : "no",
            want_session ? "requested" : "not requested", exclusive_asked ? "exclusive" : "shared", want_low_latency ? "asked" : "not asked",
            fast ? "yes" : "no", lane < 0 ? "not known" : (lane == 1 ? "in use" : "not in use"),
            effects_granted_.load() == kEffectsYes ? "can apply" : (effects_granted_.load() == kEffectsNo ? "skipped" : "not known"));
        // Queue frames are reported in frames of the synth's rate (what the statistics divide by), whatever the stream's rate.
        queue_frames_.store(queue > 0 ? static_cast<int>(static_cast<int64_t>(queue) * config_.sample_rate / out_rate) : 0);
        return true;
    }

    // Detaches the open stream (lock held) and remembers its under-runs; close_taken() then closes it without the lock.
    AAudioStream* take_stream_locked()
    {
        if (!stream_) return nullptr;
        const int32_t n = api().getXRunCount(stream_);
        underruns_before_ += n > 0 ? n : 0;
        AAudioStream* s = stream_;
        stream_ = nullptr;
        session_.store(0);
        direct_lane_.store(-1);
        effects_granted_.store(kEffectsUnknown);
        callback_frames_.store(0);
        queue_frames_.store(0);
        return s;
    }

    // (LG G6, Android 9, 12-24): while a stream that goes through AudioTrack is closed, Android may ask on_data for 0 frames,
    // again and again until the answer is "stop"; close() waits for that thread and never returned (3 of 8 changes of the sound buffer:
    // no sound until the app was ended, one processor core busy). So on_data is told which stream is being closed. Waiting for the state
    // "stopped" before the close did not help (3 of 24). Only one stream of a sink is closed at a time: stop() joins the helpers first.
    void close_taken(AAudioStream* s)
    {
        if (!s) return;
        closing_.store(s);
        api().requestStop(s);
        api().close(s);   // returns after the last data callback
        closing_.store(nullptr);
    }

    static aaudio_data_callback_result_t on_data(AAudioStream* stream, void* user, void* audio, int32_t frames)
    {
        AAudioSink* self = static_cast<AAudioSink*>(user);
        // only for the stream being closed; "stop" would silence one that plays on (0 frames is no fault there)
        if (frames <= 0 && self->closing_.load() == stream) return AAUDIO_CALLBACK_RESULT_STOP;
        self->measure_latency(stream);
        int16_t* out = static_cast<int16_t*>(audio);
        size_t left = frames > 0 ? static_cast<size_t>(frames) : 0;
        if (!self->resampling_) {
            self->render_(out, left);
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }
        // The synth's audio converted to the stream's rate, in pieces of at most kChunkFrames output frames. The synth is asked
        // for whole pieces of config_.pull_frames (its own block), so each of its render calls does exactly the work of the audio
        // it returns (its load figures and the overload relief stay right); what is left over waits in source_ for the next call.
        const int ch = self->config_.channels;
        const size_t pull = self->config_.pull_frames > 0 ? self->config_.pull_frames : 0;
        while (left > 0) {
            const size_t n = left < kChunkFrames ? left : kChunkFrames;
            const size_t need = self->resampler_.input_needed(n);
            if (self->source_.size() < (need + pull) * ch) self->source_.resize((need + pull) * ch);   // only when larger than ever before
            if (pull == 0) {
                if (need > 0) self->render_(self->source_.data(), need);
                self->source_frames_ = need;
            } else {
                while (self->source_frames_ < need) {
                    self->render_(self->source_.data() + self->source_frames_ * ch, pull);
                    self->source_frames_ += pull;
                }
            }
            const bool limit = self->config_.limiter_on && self->config_.limiter_on->load(std::memory_order_relaxed);   //
            self->resampler_.process(self->source_.data(), need, out, n, limit);
            self->source_frames_ -= need;
            if (self->source_frames_ > 0)
                std::memmove(self->source_.data(), self->source_.data() + need * ch, self->source_frames_ * ch * sizeof(int16_t));
            out += n * ch;
            left -= n;
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    // about five times a second, the delay from this moment (a frame handed over now) until the system says that
    // frame leaves the speaker: frames still ahead of it in the system's queue, plus the time of the system's latest presented
    // frame relative to now. Both from AAudio's own timestamp (CLOCK_MONOTONIC); nothing is estimated.
    void measure_latency(AAudioStream* stream)
    {
        const AAudioApi& a = api();
        if (!a.getTimestamp || !a.getFramesWritten) return;
        timespec now_ts;
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        const int64_t now_ns = static_cast<int64_t>(now_ts.tv_sec) * 1000000000LL + now_ts.tv_nsec;
        if (now_ns < next_stamp_us_ * 1000) return;
        next_stamp_us_ = now_ns / 1000 + 200000;
        int64_t position = 0, time_ns = 0;
        if (a.getTimestamp(stream, CLOCK_MONOTONIC, &position, &time_ns) != AAUDIO_OK || time_ns <= 0) return;
        const int64_t written = a.getFramesWritten(stream);
        const int rate = stream_rate_.load();
        if (rate <= 0 || written < position) return;
        const int64_t presented_ns = time_ns + (written - position) * 1000000000LL / rate;   // when frame `written` leaves
        const int64_t latency_us = (presented_ns - now_ns) / 1000;
        if (latency_us >= 0 && latency_us < 2000000) latency_us_.store(static_cast<int>(latency_us));
    }

    // The system ended the stream (disconnected device, audio service restart): open a new one on a helper thread (a stream
    // must not be closed from its own callback).
    static void on_error(AAudioStream*, void* user, aaudio_result_t)
    {
        AAudioSink* self = static_cast<AAudioSink*>(user);
        std::lock_guard<std::mutex> guard(self->lock_);
        if (self->stopping_) return;
        if (self->opening_) { self->ended_while_opening_ = true; return; }   // the stream being started: whoever starts it opens another
        if (self->reopen_pending_) return;                                  // the old stream, already being replaced
        self->reopen_pending_ = true;
        self->lost_.store(true);
        self->stream_changes_.fetch_add(1);
        self->helpers_.emplace_back([self]() {
            AAudioStream* old = nullptr;
            {
                std::lock_guard<std::mutex> g(self->lock_);
                old = self->take_stream_locked();
            }
            self->close_taken(old);
            // (audit): keep trying until a stream opens or stop() is called: three quick tries 200 ms apart, then one
            // try a second, because the system may need longer than 600 ms to settle a new route. The pause ends at once on stop().
            std::string problem;
            for (int attempt = 0;; ++attempt) {
                {
                    std::unique_lock<std::mutex> g(self->lock_);
                    if (self->stopping_) return;
                    if (attempt > 0) {
                        self->stop_cv_.wait_for(g, std::chrono::milliseconds(attempt < 4 ? 200 : 1000), [self]() { return self->stopping_; });
                        if (self->stopping_) return;
                    }
                }
                if (self->open_stream(problem)) return;
            }
        });
    }

    AudioConfig config_;
    RenderFn render_;
    mutable std::mutex lock_;
    AAudioStream* stream_ = nullptr;
    bool ended_at_start() { std::lock_guard<std::mutex> guard(lock_); return ended_while_opening_; }

    bool stopping_ = false, reopen_pending_ = false;
    bool opening_ = false, ended_while_opening_ = false;   // a stream is being started; the system ended it meanwhile
    std::condition_variable stop_cv_;   // wakes a reopen helper's pause when stop() is called
    std::atomic<AAudioStream*> closing_{nullptr};   // the stream close_taken() is closing
    std::atomic<bool> lost_{false};     // the system ended the stream and no new one is open yet
    std::vector<std::thread> helpers_;   // reopen helpers; joined by stop()
    long long underruns_before_ = 0;   // under-runs of streams that were closed already (a reopened stream starts at 0)
    std::atomic<unsigned> stream_changes_{0};   //
    std::atomic<int> session_{0}, callback_frames_{0}, queue_frames_{0};
    //
    static const size_t kChunkFrames = 4096;
    StreamResampler resampler_;          // set up by open_stream (no callback runs then); used by the callback only
    bool resampling_ = false;
    size_t source_frames_ = 0;           // synth frames rendered but not yet converted (fewer than one pull)
    std::vector<int16_t> source_ = std::vector<int16_t>(kChunkFrames * 2);   // synth frames for one piece (grows if ever needed)
    std::atomic<int> stream_rate_{0}, latency_us_{-1};
    std::atomic<bool> low_latency_{false};
    std::atomic<int> direct_lane_{-1}, effects_granted_{kEffectsUnknown};   //
    int64_t next_stamp_us_ = 0;          // callback thread: when to read the timestamp next
};

} // namespace

std::unique_ptr<AudioSink> make_aaudio_audio_sink() { return std::unique_ptr<AudioSink>(new AAudioSink()); }

bool aaudio_usable() { return api().ok; }

} // namespace android
} // namespace midibn

#endif // __ANDROID__
