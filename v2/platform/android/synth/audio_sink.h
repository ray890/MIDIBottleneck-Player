// Where the built-in synthesizer's audio goes. The real sinks are OpenSL ES (opensles_audio_sink.cpp) and AAudio
// (aaudio_audio_sink.cpp), both Android only; the tests use a fake that pulls audio by hand. The sink owns the audio thread:
// it calls `render` from there, once per buffer, and stop() returns only after the last call has finished.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace midibn {
namespace android {

struct AudioConfig {
    int sample_rate = 22050;
    int channels = 2;
    size_t frames_per_buffer = 256;   // one buffer of the queue
    int buffer_count = 3;             // buffers queued ahead
    // true = open the output at the phone's own rate (48,000 Hz on most phones) and convert the synth's
    // sample_rate to it (stream_resampler.h), so Android can give the stream its fast, low-latency path. AAudio only; OpenSL ES
    // ignores it. frames_per_buffer and buffer_count stay in frames of sample_rate (the same length in milliseconds).
    bool native_rate = false;
    // With native_rate: the synth is asked for audio in whole pieces of this many frames (its block; 0 = exactly what is needed).
    size_t pull_frames = 0;
    // the synth's "output limiter is on" flag (read on the audio thread after each render), or null. While it is
    // true, a sink that converts the rate applies a final limiter after the conversion (stream_resampler.h), so the limiter
    // stays the last stage (decision 015). Must outlive the sink.
    const std::atomic<bool>* limiter_on = nullptr;
    // Debug measurement only (files/latencylog "queue=N"): the AAudio queue in frames of the stream's rate; 0 = buffers x frames.
    int queue_override = 0;
    // the AAudio queue in milliseconds (the option "smaller sound queue while playing live"); 0 = buffers x frames. OpenSL ES ignores it.
    int queue_ms = 0;
    // "Mode": true = "Low delay with effects" (phone sound effects such as an equalizer app can work on the sound);
    // false = "Lowest delay (no effects)" (the shortest path; Android may skip the effects). The route target resolves the saved
    // setting to this flag.
    bool effects = true;
    // Debug measurement only (files/latencylog): a SinkVariant that overrides `effects`; kVariantFromSetting = no override.
    // A variant meant for the other sink kind is ignored by this one.
    int variant = 0;
};

// the measurement variants (the words in the flag file files/latencylog). OpenSL ES knows Latency and LatencyEffects;
// AAudio knows Session, NoSession, NoSessionExclusive and NoPerformanceMode.
enum SinkVariant {
    kVariantFromSetting = 0,
    kVariantLatency = 1,              // "latency": OpenSL ES SL_ANDROID_PERFORMANCE_LATENCY
    kVariantLatencyEffects = 2,       // "latency-effects": OpenSL ES SL_ANDROID_PERFORMANCE_LATENCY_EFFECTS
    kVariantSession = 3,              // "session": AAudio low latency, shared, with its own session id
    kVariantNoSession = 4,            // "no-session": AAudio low latency, shared, no session id
    kVariantNoSessionExclusive = 5,   // "no-session-exclusive": AAudio low latency, exclusive, no session id
    kVariantNoPerformanceMode = 6     // "none": AAudio no performance mode, with a session id
};
// The variant named by a whole word of `text` (words are separated by white space or commas); kVariantFromSetting when none.
inline int parse_sink_variant(const char* text)
{
    static const struct { const char* word; int variant; } kWords[] = {
        {"latency", kVariantLatency}, {"latency-effects", kVariantLatencyEffects}, {"session", kVariantSession},
        {"no-session", kVariantNoSession}, {"no-session-exclusive", kVariantNoSessionExclusive}, {"none", kVariantNoPerformanceMode}};
    if (!text) return kVariantFromSetting;
    const char* p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') ++p;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ',') ++p;
        const size_t length = static_cast<size_t>(p - start);
        for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); ++i) {
            const char* w = kWords[i].word;
            size_t n = 0;
            while (w[n]) ++n;
            if (n == length) {
                size_t k = 0;
                while (k < n && w[k] == start[k]) ++k;
                if (k == n) return kWords[i].variant;
            }
        }
    }
    return kVariantFromSetting;
}
inline const char* sink_variant_name(int variant)
{
    switch (variant) {
        case kVariantLatency: return "latency";
        case kVariantLatencyEffects: return "latency-effects";
        case kVariantSession: return "session";
        case kVariantNoSession: return "no-session";
        case kVariantNoSessionExclusive: return "no-session-exclusive";
        case kVariantNoPerformanceMode: return "none";
        default: return "setting";
    }
}

// What the system really granted for "effects" (AudioSink::effects_granted()).
enum { kEffectsUnknown = -1, kEffectsNo = 0, kEffectsYes = 1 };

// what AAudio asks for, as pure functions (checked in synth_tests.cpp). With effects the stream runs at the synth's
// own rate (22,050 Hz), so Android cannot give it a fast track (those skip phone-wide effects such as an equalizer app).
struct AAudioOpenPlan {
    bool want_session, want_low_latency, native_rate;
    // The capacity asked: in frames of the stream's own rate; at the phone's rate (not known yet) room for 96 kHz.
    int64_t capacity_frames;
};
inline AAudioOpenPlan aaudio_open_plan(const AudioConfig& c)
{
    AAudioOpenPlan p;
    const bool exclusive_variant = c.variant == kVariantNoSessionExclusive;
    p.want_session = (c.variant == kVariantSession || c.variant == kVariantNoPerformanceMode) ? true
        : ((c.variant == kVariantNoSession || exclusive_variant) ? false : c.effects);
    p.want_low_latency = c.variant != kVariantNoPerformanceMode;
    p.native_rate = c.native_rate && !(c.variant == kVariantFromSetting && c.effects);
    const int64_t sr = c.sample_rate > 0 ? c.sample_rate : 22050;
    p.capacity_frames = static_cast<int64_t>(c.frames_per_buffer) * c.buffer_count * (p.native_rate ? 96000 : sr) / sr;
    return p;
}
// The queue length asked, in frames of the stream's own rate (out_rate Hz).
inline int64_t aaudio_queue_frames(const AudioConfig& c, int64_t out_rate)
{
    const int64_t sr = c.sample_rate > 0 ? c.sample_rate : 22050;
    if (c.queue_override > 0) return c.queue_override;
    if (c.queue_ms > 0) return static_cast<int64_t>(c.queue_ms) * out_rate / 1000;
    return static_cast<int64_t>(c.frames_per_buffer) * c.buffer_count * out_rate / sr;
}
// True = keep Android's whole capacity as the queue (not a shorter one asked). Only for a track that is not fast and whose
// capacity was asked at the queue's own size (the with-effects path): a phone's mixer takes a whole step at once and a shorter
// queue ran dry. A no-effects request that Android answered with a normal track keeps the length chosen (its capacity was
// asked with room for 96 kHz, so it is far longer than the choice).
inline bool aaudio_keep_whole_capacity(const AudioConfig& c, bool fast)
{
    return !fast && c.queue_override <= 0 && !aaudio_open_plan(c).native_rate;
}
// What the system granted for effects: a fast track or the direct (mmap) lane skip them.
inline int aaudio_effects_granted(bool fast, int lane, bool can_read_mode)
{
    return (lane == 1 || fast) ? kEffectsNo : (can_read_mode ? kEffectsYes : kEffectsUnknown);
}

class AudioSink {
public:
    typedef std::function<void(int16_t* out, size_t frames)> RenderFn;   // interleaved 16-bit

    virtual ~AudioSink() {}
    virtual const char* name() const = 0;
    // Starts playback; `render` is called from the sink's audio thread. False with a plain sentence in `error`.
    virtual bool start(const AudioConfig& config, RenderFn render, std::string& error) = 0;
    // Stops playback and waits until `render` is no longer running. Safe to call twice.
    virtual void stop() = 0;

    // What the sink really got from the system (shown in the statistics; "unknown" is 0 or -1, never a guess).
    // Audio session id of the output, for equalizer apps; 0 = none (OpenSL ES has no way to read it).
    virtual int session_id() const { return 0; }
    // Frames the system asks for per callback (AAudio) or per queued buffer (OpenSL ES), at the synth's rate; 0 = unknown.
    virtual int callback_frames() const { return 0; }
    // Size of the queue between the player and the speaker, in frames at the synth's rate (AudioConfig::sample_rate); 0 = unknown.
    virtual int queue_frames() const { return 0; }
    // Under-runs (audio the player delivered too late): AAudio's own count; OpenSL ES, which has none, counts them from the play
    // position (playhead_gap_counter.h). -1 = this sink cannot count them. Not for the audio thread.
    virtual long long underruns() const { return -1; }
    // how long after a gap underruns() may report it, in ms (0 = at once, as AAudio's count; OpenSL ES's own
    // counting needs a few looks). "Why the sound gapped" looks back this far for a slow block.
    virtual int underrun_delay_ms() const { return 0; }
    // The rate the system stream really runs at (Hz); 0 = unknown.
    virtual int stream_rate() const { return 0; }
    // True when the system granted its low-latency mode (AAudio's performance mode LOW_LATENCY); false when not or unknown.
    virtual bool low_latency() const { return false; }
    // Measured delay from handing a frame to the system until the system says it leaves the speaker (AAudio's presentation
    // timestamp), in microseconds, updated about five times a second; -1 = this sink cannot measure it (OpenSL ES), or not yet.
    virtual int presentation_latency_us() const { return -1; }
    // Whether phone effects can apply to this output, as far as the system says (kEffectsYes / kEffectsNo), or
    // kEffectsUnknown when the sink cannot tell. OpenSL ES: the performance mode read back from the player; AAudio: effects can
    // apply unless the stream is a fast track or on the direct (mmap) lane (aaudio_effects_granted above).
    virtual int effects_granted() const { return kEffectsUnknown; }
    // AAudio only: 1 = the direct (mmap) lane is in use, 0 = not, -1 = not known (OpenSL ES, or the phone does not say).
    virtual int direct_lane() const { return -1; }
    // (audit). True while the system has ended the output stream (device change, audio service restart) and the
    // sink is still trying to open a new one. False when the output works, when the sink cannot tell, and after stop().
    virtual bool stream_lost() const { return false; }
    // moves when the system ended the output stream and when a new one plays (the phone changed its sound output).
    virtual unsigned stream_changes() const { return 0; }
    // 1 once the system has played (not only taken) sound from this output since start(); 0 before; -1 = this
    // sink cannot tell. Not for the audio thread.
    virtual int has_played() const { return -1; }
};

// The "Sound output" choice of the Synth settings page.
enum SoundOutput { kSoundAutomatic = 0, kSoundAAudio = 1, kSoundOpenSles = 2 };
// The "Sound buffer" choice: 1 = Normal (the player's own length), 2 = Larger, 4 = Largest.
static const int kBufferScaleMax = 4;

#ifdef __ANDROID__
// OpenSL ES output (API 23 and newer, both flavors).
std::unique_ptr<AudioSink> make_opensles_audio_sink();
// AAudio output (Android 8.1 and newer). The system library is looked up when the sink starts, so the Android 6 build links and
// runs unchanged; start() says in plain words when AAudio is not there.
std::unique_ptr<AudioSink> make_aaudio_audio_sink();
// True when this phone has AAudio on a version of Android where it is usable (8.1, API 27, and newer).
bool aaudio_usable();
// What "Automatic" means on this build: true = AAudio where usable (decided by the measurements, DD-181).
bool automatic_prefers_aaudio();
// The sink for a SoundOutput choice (Automatic resolves as above). `resolved` (optional) receives kSoundAAudio or kSoundOpenSles.
std::unique_ptr<AudioSink> make_audio_sink(int choice, int* resolved = nullptr);
#endif

} // namespace android
} // namespace midibn
