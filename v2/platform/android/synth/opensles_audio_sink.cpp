// OpenSL ES audio output for the built-in synthesizer (Android only; OpenSL ES exists from API 9, so one code path serves
// both flavors). A PCM buffer queue with a few small buffers: every time the system finishes one, the callback fills
// it with the next stretch of audio and queues it again. The callback runs on a thread the system owns and never waits
// for the player's output thread.
#ifdef __ANDROID__

#include "audio_sink.h"
#include "playhead_gap_counter.h"

#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <android/log.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

namespace midibn {
namespace android {

namespace {

class OpenSlesSink : public AudioSink {
public:
    ~OpenSlesSink() override { stop(); }

    const char* name() const override { return "OpenSL ES"; }

    bool start(const AudioConfig& config, RenderFn render, std::string& error) override
    {
        stop();
        {
            std::lock_guard<std::mutex> guard(gap_mutex_);
            gap_counter_.reset();   // a new output counts from 0, as AAudio's does
        }
        config_ = config;
        render_ = std::move(render);
        const size_t samples = config.frames_per_buffer * static_cast<size_t>(config.channels);
        buffers_.assign(static_cast<size_t>(config.buffer_count), std::vector<int16_t>(samples, 0));
        next_ = 0;
        stopping_.store(false);

        if (slCreateEngine(&engineObject_, 0, nullptr, 0, nullptr, nullptr) != SL_RESULT_SUCCESS) return fail("the engine could not be created", error);
        if ((*engineObject_)->Realize(engineObject_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return fail("the engine could not be started", error);
        if ((*engineObject_)->GetInterface(engineObject_, SL_IID_ENGINE, &engine_) != SL_RESULT_SUCCESS) return fail("the engine interface is missing", error);
        if ((*engine_)->CreateOutputMix(engine_, &mixObject_, 0, nullptr, nullptr) != SL_RESULT_SUCCESS) return fail("the output mix could not be created", error);
        if ((*mixObject_)->Realize(mixObject_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return fail("the output mix could not be started", error);

        SLDataLocator_AndroidSimpleBufferQueue queue = {SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, static_cast<SLuint32>(config.buffer_count)};
        SLDataFormat_PCM format;
        std::memset(&format, 0, sizeof(format));
        format.formatType = SL_DATAFORMAT_PCM;
        format.numChannels = static_cast<SLuint32>(config.channels);
        format.samplesPerSec = static_cast<SLuint32>(config.sample_rate) * 1000u;   // milliHertz
        format.bitsPerSample = SL_PCMSAMPLEFORMAT_FIXED_16;
        format.containerSize = SL_PCMSAMPLEFORMAT_FIXED_16;
        format.channelMask = config.channels == 1 ? SL_SPEAKER_FRONT_CENTER : (SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT);
        format.endianness = SL_BYTEORDER_LITTLEENDIAN;
        SLDataSource source = {&queue, &format};
        SLDataLocator_OutputMix mix = {SL_DATALOCATOR_OUTPUTMIX, mixObject_};
        SLDataSink sink = {&mix, nullptr};
        const SLInterfaceID ids[2] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION};
        const SLboolean required[2] = {SL_BOOLEAN_TRUE, SL_BOOLEAN_FALSE};
        if ((*engine_)->CreateAudioPlayer(engine_, &playerObject_, &source, &sink, 2, ids, required) != SL_RESULT_SUCCESS)
            return fail("the audio player could not be created", error);

        // Ask for a low-latency path, always one of the two low-latency modes (never PERFORMANCE_NONE, which may land on the
        // phone's deep-buffer stream with 40 ms steps). With effects: SL_ANDROID_PERFORMANCE_LATENCY_EFFECTS, the fast
        // path that keeps the phone's sound effects (an equalizer app). Without: SL_ANDROID_PERFORMANCE_LATENCY, the shortest path;
        // Android may then skip the effects. The system may refuse either (older Android, or a sample rate it must convert);
        // the granted mode is read back below.
        const bool effects = config.variant == kVariantLatencyEffects ? true : (config.variant == kVariantLatency ? false : config.effects);
        SLAndroidConfigurationItf configuration = nullptr;
        if ((*playerObject_)->GetInterface(playerObject_, SL_IID_ANDROIDCONFIGURATION, &configuration) != SL_RESULT_SUCCESS) configuration = nullptr;
        if (configuration) {
            SLuint32 mode = effects ? SL_ANDROID_PERFORMANCE_LATENCY_EFFECTS : SL_ANDROID_PERFORMANCE_LATENCY;
            (*configuration)->SetConfiguration(configuration, SL_ANDROID_KEY_PERFORMANCE_MODE, &mode, sizeof(mode));
        }
        if ((*playerObject_)->Realize(playerObject_, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS) return fail("the audio player could not be started", error);
        int granted = kEffectsUnknown;
        long granted_mode = -1;
        if (configuration) {
            SLuint32 got = 0, size = sizeof(got);
            if ((*configuration)->GetConfiguration(configuration, SL_ANDROID_KEY_PERFORMANCE_MODE, &size, &got) == SL_RESULT_SUCCESS) {
                granted_mode = static_cast<long>(got);
                if (got == SL_ANDROID_PERFORMANCE_LATENCY_EFFECTS) granted = kEffectsYes;
                else if (got == SL_ANDROID_PERFORMANCE_LATENCY) granted = kEffectsNo;
            }
        }
        effects_granted_.store(granted);
        __android_log_print(ANDROID_LOG_INFO, "midibn-mode", "OpenSL ES output started: variant %s, effects asked %s, performance mode granted %ld (%s), effects %s",
            sink_variant_name(config.variant), effects ? "yes" : "no", granted_mode,
            granted_mode == static_cast<long>(SL_ANDROID_PERFORMANCE_LATENCY_EFFECTS) ? "LATENCY_EFFECTS" : (granted_mode == static_cast<long>(SL_ANDROID_PERFORMANCE_LATENCY) ? "LATENCY" : "other or not known"),
            granted == kEffectsYes ? "can apply" : (granted == kEffectsNo ? "skipped" : "not known"));
        if ((*playerObject_)->GetInterface(playerObject_, SL_IID_PLAY, &play_) != SL_RESULT_SUCCESS) return fail("the play interface is missing", error);
        if ((*playerObject_)->GetInterface(playerObject_, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &queue_) != SL_RESULT_SUCCESS) return fail("the buffer queue is missing", error);
        if ((*queue_)->RegisterCallback(queue_, &OpenSlesSink::on_buffer_done, this) != SL_RESULT_SUCCESS) return fail("the buffer callback could not be set", error);

        // Fill and queue every buffer once, then play: the callback keeps the queue full from here on.
        for (int i = 0; i < config.buffer_count; ++i) fill_and_enqueue();
        if ((*play_)->SetPlayState(play_, SL_PLAYSTATE_PLAYING) != SL_RESULT_SUCCESS) return fail("playback could not be started", error);
        {
            std::lock_guard<std::mutex> guard(gap_mutex_);
            looking_ = true;
        }
        return true;
    }

    void stop() override
    {
        {
            // no look at the position from here on (underruns() holds this lock while it reads it)
            std::lock_guard<std::mutex> guard(gap_mutex_);
            looking_ = false;
        }
        stopping_.store(true);
        if (play_) (*play_)->SetPlayState(play_, SL_PLAYSTATE_STOPPED);
        // Destroying the player waits for a running callback to finish and guarantees none starts afterwards.
        if (playerObject_) { (*playerObject_)->Destroy(playerObject_); playerObject_ = nullptr; }
        play_ = nullptr;
        queue_ = nullptr;
        if (mixObject_) { (*mixObject_)->Destroy(mixObject_); mixObject_ = nullptr; }
        if (engineObject_) { (*engineObject_)->Destroy(engineObject_); engineObject_ = nullptr; }
        engine_ = nullptr;
        effects_granted_.store(kEffectsUnknown);
    }

    // OpenSL ES has no call to read the audio session id (SL_IID_ANDROIDCONFIGURATION has no such key), so session_id() stays 0.
    int effects_granted() const override { return effects_granted_.load(); }
    int callback_frames() const override { return static_cast<int>(config_.frames_per_buffer); }
    int queue_frames() const override { return static_cast<int>(config_.frames_per_buffer) * config_.buffer_count; }

    // the play position (ms played) has moved
    int has_played() const override
    {
        std::lock_guard<std::mutex> guard(gap_mutex_);
        if (!looking_ || !play_) return -1;
        SLmillisecond position = 0;
        if ((*play_)->GetPosition(play_, &position) != SL_RESULT_SUCCESS) return -1;
        return position > 0 ? 1 : 0;
    }
    // OpenSL ES gives no count of under-runs, so the player counts the gaps itself from the play position
    // (playhead_gap_counter.h says how and why the buffer queue cannot tell). Each call is one look; the route target's helper
    // thread calls this every 25 ms while the output is open (and the screen when it shows the figures), never the audio callback.
    long long underruns() const override
    {
        std::lock_guard<std::mutex> guard(gap_mutex_);
        if (looking_ && play_) {
            SLmillisecond position = 0;
            if ((*play_)->GetPosition(play_, &position) == SL_RESULT_SUCCESS) {
                const int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                gap_counter_.observe(now_us, static_cast<int64_t>(position));
            }
        }
        return gap_counter_.gaps();
    }
    // A gap is recognised up to three windows of the counter after it happened ("Why the sound gapped" looks back this far).
    int underrun_delay_ms() const override { return static_cast<int>(3 * PlayheadGapCounter::kWindowUs / 1000 + 100); }

private:
    bool fail(const char* what, std::string& error)
    {
        error = std::string("The audio output for the built-in synthesizer failed: ") + what + ".";
        stop();
        return false;
    }

    void fill_and_enqueue()
    {
        std::vector<int16_t>& buffer = buffers_[next_];
        next_ = (next_ + 1) % buffers_.size();
        render_(buffer.data(), config_.frames_per_buffer);
        (*queue_)->Enqueue(queue_, buffer.data(), static_cast<SLuint32>(buffer.size() * sizeof(int16_t)));
    }

    static void on_buffer_done(SLAndroidSimpleBufferQueueItf, void* context)
    {
        OpenSlesSink* self = static_cast<OpenSlesSink*>(context);
        if (self->stopping_.load(std::memory_order_acquire)) return;
        self->fill_and_enqueue();
    }

    AudioConfig config_;
    RenderFn render_;
    std::vector<std::vector<int16_t>> buffers_;
    size_t next_ = 0;
    std::atomic<bool> stopping_{false};
    std::atomic<int> effects_granted_{kEffectsUnknown};
    // the gap count (looks are serialised by gap_mutex_; the audio callback never takes it)
    mutable std::mutex gap_mutex_;
    mutable PlayheadGapCounter gap_counter_;
    bool looking_ = false;   // guarded by gap_mutex_: the player exists and is playing
    SLObjectItf engineObject_ = nullptr, mixObject_ = nullptr, playerObject_ = nullptr;
    SLEngineItf engine_ = nullptr;
    SLPlayItf play_ = nullptr;
    SLAndroidSimpleBufferQueueItf queue_ = nullptr;
};

} // namespace

std::unique_ptr<AudioSink> make_opensles_audio_sink() { return std::unique_ptr<AudioSink>(new OpenSlesSink()); }

} // namespace android
} // namespace midibn

#endif // __ANDROID__
