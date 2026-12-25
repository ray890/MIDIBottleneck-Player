// JNI entry points of the built-in synthesizer route (Sonivox). Java side: org.midibottleneck.core.route.SynthMidiRoute.
//
// Like the other routes it ends in the shared midibn::android::BatchingOutput; attaching makes it the output the engine
// sends through (route_targets.h: current_route_output()). Sends, batching, SysEx, reset and panic then run through
// RouteNative (nativeSendShort ... nativePanic) exactly as for the USB routes.
#include <jni.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>   // pread, lseek for reading an SF2 soundfont

#include "sf2_to_dls.h"   // SF2 -> DLS conversion

#include "midibn/midi_output.h"
#include "route_targets.h"
#include "sonivox_route_target.h"
#include "test_switch_override.h"
#include "utf8_text.h"

namespace {

// UTF-8 to a Java string through UTF-16 (NewStringUTF mishandles 4-byte sequences: utf8_text.h).
jstring to_java(JNIEnv* env, const std::string& text) {
    const std::u16string u = midibn::android::utf8_to_utf16(text);
    return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

} // namespace

extern "C" {

// Starts the synthesizer and its audio output and attaches it to the engine. Returns null or an error text.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeAttach(JNIEnv* env, jclass, jboolean deferStartWait)
{
    std::unique_ptr<midibn::android::RouteTarget> target = midibn::android::make_sonivox_route_target(deferStartWait == JNI_TRUE);   //
    if (!target) return to_java(env, "The built-in synthesizer is not available in this build.");
    std::shared_ptr<midibn::android::BatchingOutput> output(new midibn::android::BatchingOutput(std::move(target)));
    midibn::platform::OutputStatus status = output->open(0);
    if (!status.ok()) return to_java(env, status.message);
    midibn::android::set_current_route_output(output);
    return nullptr;
}

// Latency and counters of the open synthesizer as one sentence; null when it is not open.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeStatus(JNIEnv* env, jclass)
{
    const std::string text = midibn::android::sonivox_route_status_text();
    return text.empty() ? nullptr : to_java(env, text);
}

// ---- Synth settings (the player's "Synth settings" page). Any thread: they only write atomics; the audio thread applies them
// to Sonivox before its next buffer. They belong to the process, not to an open synth, so they can be set while the synth is
// closed and apply when it opens. Nothing is saved.

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetVolume(JNIEnv*, jclass, jint percent)
{
    midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    const int before = s.volume_percent.load();
    s.set_volume_percent(percent);
    if (s.volume_percent.load() != before) midibn::android::sonivox_route_volume_changed();   // any volume change restarts every meter statistic
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetVoiceLimit(JNIEnv*, jclass, jint voices)
{
    midibn::android::global_synth_settings().set_voice_limit(voices);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetReverbOn(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_reverb_on(on != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetReverbPreset(JNIEnv*, jclass, jint preset)
{
    midibn::android::global_synth_settings().set_reverb_preset(preset);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetReverbAmount(JNIEnv*, jclass, jint percent)
{
    midibn::android::global_synth_settings().set_reverb_amount(percent);
}

// "Sound buffer" (1 Normal, 2 Larger, 4 Largest) and "Sound output" (0 Automatic, 1 AAudio, 2 OpenSL ES). They only store the value;
// nativeApplyOutput() then restarts a running audio output with them.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetBufferScale(JNIEnv*, jclass, jint scale)
{
    midibn::android::global_synth_settings().set_buffer_scale(scale);
}

// "Mode": 0 default of the output, 1 Low delay with effects, 2 Lowest delay (no effects). Stores only; nativeApplyOutput() restarts.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetOutputMode(JNIEnv*, jclass, jint mode)
{
    midibn::android::global_synth_settings().set_output_mode(mode);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetSoundOutput(JNIEnv*, jclass, jint output)
{
    midibn::android::global_synth_settings().set_sound_output(output);
}

// Restarts the audio output of the open synth when "Sound buffer" or "Sound output" differ from what runs. Null when nothing was to do
// or it worked; otherwise one plain sentence. Call it off the UI thread (starting a stream takes a moment).
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeApplyOutput(JNIEnv* env, jclass)
{
    std::string error;
    if (midibn::android::sonivox_route_apply_output_settings(error)) return nullptr;
    return to_java(env, error);
}

// The audio session id of the open synth's output (for equalizer apps); 0 when none is open or the output has none.
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSessionId(JNIEnv*, jclass)
{
    return midibn::android::sonivox_route_session_id();
}

// why the sound output could not be started again; null when the sound works or the synth is not open.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeOutputProblem(JNIEnv* env, jclass)
{
    std::string why;
    return midibn::android::sonivox_route_output_problem(why) == 0 ? nullptr : to_java(env, why);
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeOutputEnded(JNIEnv*, jclass)
{
    std::string why;
    return midibn::android::sonivox_route_output_problem(why) == 2 ? JNI_TRUE : JNI_FALSE;
}

// A sentence about the audio output ("AAudio could not be started ..., so OpenSL ES is used."); null when there is nothing to say.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeOutputNote(JNIEnv* env, jclass)
{
    midibn::android::SynthRouteInfo info;
    if (!midibn::android::sonivox_route_info(info) || info.output.note.empty()) return nullptr;
    return to_java(env, info.output.note);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeResetSettings(JNIEnv*, jclass)
{
    const int volumeBefore = midibn::android::global_synth_settings().volume_percent.load();
    midibn::android::global_synth_settings().reset();
    midibn::android::sonivox_auto_buffer().set_on(false);
    if (midibn::android::global_synth_settings().volume_percent.load() != volumeBefore) midibn::android::sonivox_route_volume_changed();   //
    midibn::android::set_sonivox_event_delay_buffers(1);   // the fixed delay's default (one buffer)
}

// The voice maximum the library was compiled with (MAX_SYNTH_VOICES); the voice limit slider's upper end.
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeMaxVoices(JNIEnv*, jclass)
{
    return midibn::android::SonivoxSynth::max_voices();
}

// The output limiter (default on): loud audio is limited instead of clipped.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetLimiterOn(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_limiter_on(on != JNI_FALSE);
}

// the values of the player's "Test switches (experimental)" screen (debug builds). Each argument is -1 (not set in the
// app: the adb property debug.midibn.* applies, or the default) or the value: waitLimit 0/1 (the old 2 counts as off), renderWait 0/1, offs 0/1 (sub-toggle A),
// stuck 0/1/2 (sub-toggle B), target 30..95 percent, waitFloor 1/2/4/8 (messages every block always
// lets through under "Keep each audio block on time"; the Drop modes' time limit switch of an earlier change is retired). The synth's render thread reads them within about 3 seconds, also during
// playback (sonivox_synth.cpp poll_test_switches). Java declaration in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetTestSwitches(JNIEnv*, jclass, jint waitLimit, jint renderWait, jint offs, jint stuck, jint target, jint waitFloor)
{
    midibn::android::TestSwitchOverride& o = midibn::android::test_switch_override();
    o.wait_limit.store(waitLimit < 0 ? -1 : (waitLimit == 1 ? 1 : 0));   // the retired 2 counts as off
    o.wait_floor.store(waitFloor <= 0 ? -1 : midibn::android::SonivoxSynth::wait_floor_choice(waitFloor));
    o.render_wait.store(renderWait < 0 ? -1 : (renderWait != 0 ? 1 : 0));
    o.offs.store(offs < 0 ? -1 : (offs != 0 ? 1 : 0));
    o.stuck.store(stuck < 0 ? -1 : (stuck > 2 ? 2 : stuck));
    o.target.store(target < 0 ? -1 : (target < 30 ? 30 : (target > 95 ? 95 : target)));
}

// "Keep up under heavy load" (default on): when the synth cannot keep up with real time it mutes voices that are already fading
// out, the quietest first, each with a 5.8 ms linear fade. The Java declaration (added with the Synth page):
//     private static native void nativeSetOverloadReliefOn(boolean on);   in org.midibottleneck.core.route.SynthMidiRoute
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetOverloadReliefOn(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_overload_relief_on(on != JNI_FALSE);
}

// "Automatic voice limit" (project decision of 12-10; default off): the limit in force is lowered while the synth cannot keep up and raised
// again slowly, never above the user's Voice limit (SynthSettings::set_auto_voices). Read by the render thread at every call.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetAutoVoices(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_auto_voices(on != JNI_FALSE);
}

// "Automatic" beside Sound buffer (default off). nativeAutoBufferRaises moves when the sound buffer was raised by itself:
// the app then saves the new value.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetAutoBuffer(JNIEnv*, jclass, jboolean on)
{
    midibn::android::sonivox_auto_buffer().set_on(on != JNI_FALSE);
}
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeAutoBufferRaises(JNIEnv*, jclass)
{
    return static_cast<jint>(midibn::android::sonivox_auto_buffer().raises());
}

// "Stop and jump": true = Cut at once (default), false = Let notes fade out. The render thread reads it at every
// block, so it takes effect at once, also while playing. Java declaration in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetStopCut(JNIEnv*, jclass, jboolean cut)
{
    midibn::android::global_synth_settings().set_stop_cut(cut != JNI_FALSE);
}

// "Faster release fade" (PERFORMANCE): true = released notes fade 4 times faster. The render thread reads it at every block.
// Java declaration in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetFastRelease(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_fast_release(on != JNI_FALSE);
}

// "Catch up evenly when behind" (provisional name; the evenly-later catch-up in % per second (0 = off, the default;
// the box sets 25), with the default largest lag. The render thread reads it at every block. Java: SynthMidiRoute.setSmoothCatchup.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetSmoothCatchup(JNIEnv*, jclass, jint pct)
{
    midibn::android::global_synth_settings().set_smooth_catchup(pct, midibn::android::SynthSettings::kSmoothMaxMsDefault);
}

// "Mono (faster)" and "16,000 Hz (faster, duller)" (provisional names): -1 automatic (the processor class
// decides; Pentium-class and later = both off), 0 off, 1 on. When that is another Sonivox build, the open synth restarts at once (its
// notes stop) and the next DLS load parses with that build. Null on success, otherwise one plain sentence. Java: SynthMidiRoute.setSpeed.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetSpeed(JNIEnv* env, jclass, jint mono, jint rate16k)
{
    midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    s.set_mono(mono);
    s.set_rate16k(rate16k);
    std::string error;
    const bool ok = midibn::android::sonivox_route_apply_output_settings(error);
    // after the restart (whose init() also does it): a bank loaded while the synth is closed is parsed by the build that will play it
    s.dls.set_library(midibn::android::SonivoxSynth::library_for(s.mono_on(), s.rate16k_on()));
    if (ok) return nullptr;
    return to_java(env, error.empty() ? std::string("The built-in synthesizer could not be started again.") : error);
}

// true when the loaded DLS bank was parsed by another Sonivox build than the one the settings choose (after "Mono" or
// "16,000 Hz" changed): the built-in sounds play until the app loads the bank again (SynthHooks.reloadBankIfNeeded).
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeBankNeedsReload(JNIEnv*, jclass)
{
    const midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    return s.dls.loaded() && s.dls.parsed_by_other(midibn::android::SonivoxSynth::library_for(s.mono_on(), s.rate16k_on())) ? JNI_TRUE : JNI_FALSE;
}

// "Voices per key": how many voices one key may use at once (2 = Sonivox's own limit, the default; 0 = no limit; clamped to
// 0..65535). Applied by the synth between render blocks. Java declaration in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetSameKeyLimit(JNIEnv*, jclass, jint limit)
{
    midibn::android::global_synth_settings().set_same_key_limit(limit);
}

JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeGetSameKeyLimit(JNIEnv*, jclass)
{
    return midibn::android::global_synth_settings().same_key_limit.load();
}

// ---- the synth event buffer (size, when full, who empties it, hand-over timing). They take effect at once, also in
// a synth that is playing. Java declarations in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventBufferSize(JNIEnv*, jclass, jint size)
{
    midibn::android::global_synth_settings().set_evbuf_size(size);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventBufferWait(JNIEnv*, jclass, jboolean wait)
{
    midibn::android::global_synth_settings().set_evbuf_wait(wait != JNI_FALSE);
}

// Stop: a sender waiting for room in the event buffer (Wait) returns at once.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeReleaseWaitingSenders(JNIEnv*, jclass)
{
    midibn::android::sonivox_route_release_waiting_senders();
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventBufferSameThread(JNIEnv*, jclass, jboolean same)
{
    midibn::android::global_synth_settings().set_evbuf_same_thread(same != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventBufferOmniTiming(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_evbuf_omni_timing(on != JNI_FALSE);
}

// all the event buffer choices at once. whenFull: 0 drop the newest, 1 wait, 2 drop the oldest, 3 drop but keep note-offs;
// waitLimitMs: 500 / 2000 / 10000 or 0 = no limit; intake: 0 immediately, 1 once per audio block, 2 steadily; stepUs: 500 to 50000;
// timing: 0 Even, 1 Bursts.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventBufferSettings(JNIEnv*, jclass, jint whenFull, jint waitLimitMs, jint intake, jint stepUs, jint timing)
{
    midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    s.set_evbuf_when_full(whenFull);
    s.set_evbuf_wait_limit_ms(waitLimitMs);
    s.set_evbuf_intake(intake);
    s.set_evbuf_step_us(stepUs);
    s.set_evbuf_timing(timing);
}

// "Keep each audio block on time" (with every "When full" choice). The render thread reads it at every block, so it
// takes effect at once, also while playing. Java declaration in org.midibottleneck.core.route.SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetKeepBlockOnTime(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_keep_block_on_time(on != JNI_FALSE);
}

// "Per-block time limit in Wait" (off by default) and an earlier change "Cheaper voice cutting when behind" (on by
// default): both read by the render thread at every block, so they take effect at once. Java declarations in SynthMidiRoute.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetWaitBlockLimit(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_wait_block_limit(on != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetCheapStealWhenBehind(JNIEnv*, jclass, jboolean on)
{
    midibn::android::global_synth_settings().set_cheap_steal_when_behind(on != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetStealRule(JNIEnv*, jclass, jint rule)
{
    midibn::android::global_synth_settings().set_steal_rule(static_cast<int>(rule));   // held to 0..3 by the setter
}

// {size, 0, 0, 0, when full, wait limit ms, intake, step us, timing, keep each audio block on time (0/1)}: what is set
// now (slots 1 to 3 are the old yes/no values, kept 0).
JNIEXPORT jintArray JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeGetEventBuffer(JNIEnv* env, jclass)
{
    const midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    jint values[10] = {s.evbuf_size.load(), s.evbuf_when_full.load() == 1 ? 1 : 0, s.evbuf_intake.load() == 1 ? 1 : 0, s.evbuf_intake.load() == 2 ? 1 : 0,
        s.evbuf_when_full.load(), s.evbuf_wait_limit_ms.load(), s.evbuf_intake.load(), s.evbuf_step_us.load(), s.evbuf_timing.load(),
        s.keep_block_on_time.load() ? 1 : 0};
    jintArray result = env->NewIntArray(10);
    if (result) env->SetIntArrayRegion(result, 0, 10, values);
    return result;
}

// {volume percent, voice limit (never above the build maximum), reverb on (0/1), reverb preset, reverb amount percent, build maximum of voices,
//  sound buffer (1, 2 or 4 times normal), sound output (0 Automatic, 1 AAudio, 2 OpenSL ES), limiter on (0/1), output mode (0 default of
//  the output, 1 with effects, 2 no effects), stop cut (1 Cut at once, 0 Let notes fade out), ... (see the end of the list)}
JNIEXPORT jintArray JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeGetSettings(JNIEnv* env, jclass)
{
    const midibn::android::SynthSettings& s = midibn::android::global_synth_settings();
    const int maxv = midibn::android::SonivoxSynth::max_voices();
    jint values[17] = {s.volume_percent.load(), std::min(s.voice_limit.load(), maxv), s.reverb_on.load() ? 1 : 0,
                      s.reverb_preset.load(), s.reverb_amount.load(), maxv, s.buffer_scale.load(), s.sound_output.load(),
                      s.limiter_on.load() ? 1 : 0, s.output_mode.load(), s.stop_cut.load() ? 1 : 0, s.same_key_limit.load(), s.fast_release.load() ? 1 : 0,
                      s.smooth_catchup_pct.load(), s.mono_on() ? 1 : 0, s.rate16k_on() ? 1 : 0, s.auto_voices.load() ? 1 : 0};   // [11]: 0 = no limit; [12]: 1 = Faster release fade; [13]: % per second (0 = off); [14], [15]: 1 = Mono / 16,000 Hz plays (automatic resolved); [16]: 1 = Automatic voice limit
    jintArray result = env->NewIntArray(17);
    if (result) env->SetIntArrayRegion(result, 0, 17, values);
    return result;
}

// ---- DLS sound bank. The bank is read on the calling (background) thread into memory of its own and handed to the audio thread,
// which installs it before its next buffer (see dls_bank.h); the audio is never paused. Not saved: gone when the process ends.

namespace {
// Reads a DLS bank from an open file descriptor (not closed here). Null on success; "NOT_SEEKABLE" when the descriptor cannot be
// read at an offset (the caller copies the document to a cache file and tries again); otherwise one plain sentence.
bool load_dls_file(int fd, const std::string& label, midibn::android::DlsBank::LoadMode mode, std::string& error)
{
    error.clear();
    // an SF2 soundfont is read whole, turned into a DLS bank in memory and loaded from there (as on Windows and Linux);
    // a file that is neither kind says so. A descriptor that cannot be read at an offset goes on to load_fd, which reports it.
    uint8_t head[12];
    if (pread(fd, head, sizeof(head), 0) == static_cast<ssize_t>(sizeof(head))) {
        if (midibn::sf2::is_sf2(head, sizeof(head))) {
            // no longer read whole and no 192 MB cap; read by position (headers and presets by the
            // converter, samples by Sonivox straight into its own memory), so a load holds about one copy of the samples.
            const off_t end = lseek(fd, 0, SEEK_END);
            if (end <= 0) { error = "The file could not be read."; return false; }
            // read through a window. Sonivox reads sample data 32 bytes at a time, so without it a 1 GB bank cost
            // about 33 million kernel calls (107 s on an LG G6, most of it in the kernel). Requests of 4 KB or more go direct.
            std::vector<uint8_t> window(64 * 1024);   // for the headers; samples come in requests of up to 128 KB (sf2::ImageReader)
            uint64_t window_at = 0;
            size_t window_len = 0;
            const auto read_file = [fd](uint64_t offset, uint8_t* out, size_t count) -> ssize_t {
                ssize_t got;
                do { got = pread(fd, out, count, static_cast<off_t>(offset)); } while (got < 0 && errno == EINTR);
                return got;
            };
            const midibn::sf2::ReadAtFn read_at = [&](uint64_t offset, void* buffer, size_t count) -> bool {
                uint8_t* out = static_cast<uint8_t*>(buffer);
                while (count) {
                    if (offset >= window_at && offset < window_at + window_len) {
                        const size_t at = static_cast<size_t>(offset - window_at);
                        const size_t n = std::min(count, window_len - at);
                        std::memcpy(out, window.data() + at, n);
                        out += n; offset += n; count -= n;
                    } else if (count >= 4096) {   // samples: only the bytes asked for
                        const ssize_t got = read_file(offset, out, count);
                        if (got <= 0) return false;
                        out += got; offset += static_cast<uint64_t>(got); count -= static_cast<size_t>(got);
                    } else {
                        const ssize_t got = read_file(offset, window.data(), window.size());
                        if (got <= 0) return false;
                        window_at = offset; window_len = static_cast<size_t>(got);
                    }
                }
                return true;
            };
            // a soundfont too large for the free memory loads the instruments that fit; nativeDlsNotice says which were left out
            if (midibn::android::global_synth_settings().dls.load_sf2(read_at, static_cast<uint64_t>(end), label, error, 0, mode)) return true;
            if (error.rfind(midibn::android::DlsBank::kNoMemory, 0) != 0) error = "Sonivox could not use this SF2 soundfont after converting it. Details: " + error;
            return false;
        }
        if (std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "DLS ", 4) != 0)
        {
            error = "This file is neither a DLS sound bank (.dls) nor an SF2 soundfont (.sf2).";
            return false;
        }
    }
    const midibn::android::DlsBank::LoadResult result = midibn::android::global_synth_settings().dls.load_fd(fd, label, error, mode);
    if (result == midibn::android::DlsBank::kLoaded) return true;
    if (result == midibn::android::DlsBank::kNotSeekable) error = "NOT_SEEKABLE";
    else if (error.empty()) error = "The sound bank could not be loaded.";
    return false;
}
} // namespace

// Null on success, else as above. with `old` (SynthMidiRoute.OldBank, may be null), a bank that does not fit whole
// beside the loaded one is loaded after letting that one go; old.reload() brings it back when the new one still fails (it calls back
// into this function with no `old`). Without `old`, as before: the loaded bank stays until the new one has loaded.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeLoadDls(JNIEnv* env, jclass, jint fd, jstring name, jobject old)
try {
    using midibn::android::DlsBank;
    const midibn::android::AutoBufferLoad loading;   //
    std::string label;
    if (name) {
        const char* chars = env->GetStringUTFChars(name, nullptr);
        if (chars) { label = chars; env->ReleaseStringUTFChars(name, chars); }
    }
    std::string error;
    if (!old) return load_dls_file(fd, label, DlsBank::kWhatFits, error) ? nullptr : to_java(env, error);
    const auto reload_old = [&](std::string&) -> bool {
        jclass type = env->GetObjectClass(old);
        jmethodID reload = type ? env->GetMethodID(type, "reload", "()Z") : nullptr;
        const jboolean ok = reload ? env->CallBooleanMethod(old, reload) : JNI_FALSE;
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
        return ok == JNI_TRUE;
    };
    DlsBank::RoomResult room;
    if (midibn::android::global_synth_settings().dls.load_making_room(
            [&](DlsBank::LoadMode mode, std::string& e) { return load_dls_file(fd, label, mode, e); }, reload_old, error, &room))
        return nullptr;
    const std::string added = DlsBank::room_text(room);
    return to_java(env, added.empty() ? error : error + " " + added);
} catch (const std::bad_alloc&) {
    // a C++ exception that reaches Java ends the app. load_making_room catches a failed memory request, but a load without
    // `old` (the first bank, or the old one coming back) does not go through it.
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("There is not enough free memory to load this sound bank.");
} catch (const std::length_error&) {   // more than one block of memory can be
    return env->ExceptionCheck() ? nullptr : env->NewStringUTF("There is not enough free memory to load this sound bank.");
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeUseBuiltInSounds(JNIEnv*, jclass)
{
    midibn::android::global_synth_settings().dls.clear();
}

// plain words about a partial soundfont load (which instruments were left out); null when the bank was loaded whole.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeDlsNotice(JNIEnv* env, jclass)
{
    const std::string notice = midibn::android::global_synth_settings().dls.notice();
    if (notice.empty()) return nullptr;
    return to_java(env, notice);
}

// File name of the loaded bank; null when the built-in sounds are in use.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeDlsName(JNIEnv* env, jclass)
{
    midibn::android::DlsBank& bank = midibn::android::global_synth_settings().dls;
    if (!bank.loaded()) return nullptr;
    return to_java(env, bank.name());
}

// {peak 0..100 percent of full scale, buffers with clipped samples, clipped samples}; null when the synth is not open.
JNIEXPORT jintArray JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeMeter(JNIEnv* env, jclass)
{
    midibn::android::SynthStats stats;
    if (!midibn::android::sonivox_route_stats(stats)) return nullptr;
    const unsigned long long cap = 2000000000ull;
    jint values[3] = {static_cast<jint>(std::min<unsigned long long>(100, (static_cast<unsigned long long>(stats.peak) * 100 + 16383) / 32768)),
                      static_cast<jint>(std::min<unsigned long long>(cap, stats.clipped_buffers)),
                      static_cast<jint>(std::min<unsigned long long>(cap, stats.clipped_samples))};
    jintArray result = env->NewIntArray(3);
    if (result) env->SetIntArrayRegion(result, 0, 3, values);
    return result;
}

// the player's statistics reset (a seek, a new playback, Reset statistics): the open synth's worst-call figures start
// again, so "Slowest block" is the worst since then. False when no synth is open.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeRestartWorstRender(JNIEnv*, jclass)
{
    return midibn::android::sonivox_route_restart_worst_render() ? JNI_TRUE : JNI_FALSE;
}

// Everything the "Synth statistics" section shows, as 112 numbers in the order SynthMidiRoute.STAT_* names; null when the synth is
// not open.
JNIEXPORT jlongArray JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeStatistics(JNIEnv* env, jclass)
{
    midibn::android::SynthRouteInfo info;
    if (!midibn::android::sonivox_route_info(info)) return nullptr;
    const midibn::android::SynthStats& s = info.stats;
    const midibn::android::SonivoxRouteTarget::OutputInfo& o = info.output;
    midibn::android::MidiInLatency lat;
    midibn::android::sonivox_route_midi_in_latency(lat);   // all zero when nothing was measured
    const jlong values[116] = {
        static_cast<jlong>(s.voices), static_cast<jlong>(s.voice_limit), info.max_voices, info.sample_rate, info.frames_per_buffer,
        info.buffer_count, static_cast<jlong>(info.queue_ms * 10.0 + 0.5), static_cast<jlong>(info.ring_capacity),
        static_cast<jlong>(info.ring_pending), static_cast<jlong>(s.overflow_writes), static_cast<jlong>(s.overflow_bytes),
        static_cast<jlong>(s.not_running_writes), static_cast<jlong>(s.discarded_bytes), static_cast<jlong>(s.bytes_in),
        static_cast<jlong>(s.bytes_rendered), static_cast<jlong>(s.blocks_rendered), static_cast<jlong>(s.slow_buffers),
        static_cast<jlong>(s.render_calls), static_cast<jlong>(s.render_us), static_cast<jlong>(s.max_render_us),
        static_cast<jlong>(s.drain_us), static_cast<jlong>(s.max_drain_us), static_cast<jlong>(s.eas_us),
        static_cast<jlong>(s.render_errors), static_cast<jlong>(s.peak), static_cast<jlong>(s.clipped_buffers),
        static_cast<jlong>(s.clipped_samples), static_cast<jlong>(s.clip_level_milli > s.limit_level_milli ? s.clip_level_milli : s.limit_level_milli), static_cast<jlong>(info.library_version),   // (limiter on: the limit level is the height above full scale)
        // the audio output: 0 unknown / 1 OpenSL ES / 2 AAudio, session id (0 none), frames per callback, queue frames, under-runs
        // (-1 = this output cannot count them), the "Sound output" setting used, the "Sound buffer" scale
        static_cast<jlong>(o.kind == midibn::android::kSoundAAudio ? 2 : (o.kind == midibn::android::kSoundOpenSles ? 1 : 0)),
        static_cast<jlong>(o.session_id), static_cast<jlong>(o.callback_frames), static_cast<jlong>(o.queue_frames),
        static_cast<jlong>(o.underruns), static_cast<jlong>(o.requested), static_cast<jlong>(o.buffer_scale),
        // limiter on (0/1), blocks it held the level down in, notes stolen, notes that could not start, program changes whose instrument
        // is missing in the loaded bank, bank fallbacks, program changes with no sound, peak voices, timed events (0/1), the fixed event delay
        // in microseconds, events applied late, the worst lateness in microseconds (STAT_LIMITER_ON ...)
        s.limiter_on ? 1 : 0, static_cast<jlong>(s.limited_blocks), static_cast<jlong>(s.notes_stolen), static_cast<jlong>(s.notes_dropped),
        static_cast<jlong>(s.dls_missing), static_cast<jlong>(s.bank_fallbacks), static_cast<jlong>(s.no_instrument),
        static_cast<jlong>(s.peak_voices), s.timed_events ? 1 : 0, static_cast<jlong>(s.event_delay_us),
        static_cast<jlong>(s.late_events), static_cast<jlong>(s.late_max_us),
        // overload relief: part of the synth (0/1), active now (0/1), voices shed, buffers it was active in (STAT_GOVERNOR_ON ...)
        s.governor_on ? 1 : 0, s.governor_active ? 1 : 0, static_cast<jlong>(s.voices_shed), static_cast<jlong>(s.governor_buffers),
        // (STAT_DELAY_BUFFERS ...): the fixed delay in buffers, native rate asked (0/1), stream rate, low-latency path
        // (0/1), measured output latency (-1 = not measurable), then the measured MIDI In latency (notes, last, average, best, worst,
        // and the last note's three stages)
        o.delay_buffers, o.native_rate ? 1 : 0, o.stream_rate, o.low_latency ? 1 : 0, o.presentation_latency_us,
        lat.notes, lat.last_us, lat.average_us, lat.best_us, lat.worst_us, lat.to_engine_out_us, lat.to_block_us, lat.block_to_speaker_us,
        // (STAT_EVBUF_SIZE ...): the event buffer: size, messages waiting now, most waiting at once, accepted, accepted after
        // a wait, total wait of the player in microseconds, longest wait in microseconds, refused because full (Drop), refused after
        // the 2 s limit (Wait), refused because the wait was cut short or the message was unusable, handed to the synth, then the mode
        // in force: waits when full (0/1), the audio thread empties it (0/1), hand-over like OmniMIDI (0/1)
        static_cast<jlong>(s.evbuf.size), static_cast<jlong>(s.evbuf.fill), static_cast<jlong>(s.evbuf.peak_fill), static_cast<jlong>(s.evbuf.queued),
        static_cast<jlong>(s.evbuf.waited), static_cast<jlong>(s.evbuf.wait_total_us), static_cast<jlong>(s.evbuf.wait_max_us),
        // "Refused, other" counts only messages really not played, each once (a Stop/Pause refusal kept and sent later is not)
        static_cast<jlong>(s.evbuf.dropped), static_cast<jlong>(s.evbuf.timed_out), static_cast<jlong>(s.refused_other()),
        static_cast<jlong>(s.evbuf.delivered), s.evbuf_wait ? 1 : 0, s.evbuf_same_thread ? 1 : 0, s.evbuf_omni_timing ? 1 : 0,
        // (STAT_EVBUF_WHEN_FULL ...): when full (0 drop newest, 1 wait, 2 drop oldest, 3 keep note-offs), wait limit in ms
        // (0 = none), intake (0 immediately, 1 once per block, 2 steadily), the step in microseconds, timing (0 Even, 1 Bursts), oldest
        // dropped, note-offs kept in the reserve, times the synth's own queue was full and the message stayed in the buffer
        static_cast<jlong>(s.ev_when_full), static_cast<jlong>(s.ev_wait_limit_ms), static_cast<jlong>(s.ev_intake), static_cast<jlong>(s.ev_step_us),
        static_cast<jlong>(s.ev_timing), static_cast<jlong>(s.evbuf.dropped_oldest), static_cast<jlong>(s.evbuf.kept_releases), static_cast<jlong>(s.ev_synth_holds),
        // (STAT_QUEUE_LIMIT ...): the synth's own queue in messages: the size in force, the size set (differs while it is not applied
        // yet), waiting now, most waiting at once; then the messages it dropped in the Drop modes, nine counts in this order: queue full
        // (all, note-ons, releases), oldest beyond the size (all, note-ons, releases), too late (all, note-ons, releases); then the lateness
        // limit in force in milliseconds (0 = off)
        static_cast<jlong>(s.queue_limit), static_cast<jlong>(s.queue_wanted), static_cast<jlong>(s.queue_pending), static_cast<jlong>(s.queue_peak),
        static_cast<jlong>(s.queue_drops[0][0]), static_cast<jlong>(s.queue_drops[0][1]), static_cast<jlong>(s.queue_drops[0][2]),
        static_cast<jlong>(s.queue_drops[1][0]), static_cast<jlong>(s.queue_drops[1][1]), static_cast<jlong>(s.queue_drops[1][2]),
        static_cast<jlong>(s.queue_drops[2][0]), static_cast<jlong>(s.queue_drops[2][1]), static_cast<jlong>(s.queue_drops[2][2]),
        static_cast<jlong>(s.late_drop_ms),
        // (STAT_OUTPUT_MODE ...): the "Mode" setting used (0 default of the output, 1 with effects, 2 no effects), what the system
        // says about effects (1 can apply, 0 skipped, -1 not known), AAudio direct (mmap) lane (1 in use, 0 not, -1 not known)
        static_cast<jlong>(o.output_mode), static_cast<jlong>(o.effects_granted), static_cast<jlong>(o.direct_lane),
        // (STAT_OUTPUT_LOST ...): the system ended the sound output and it is not back yet (0/1); messages dropped in a Drop mode because there was no sound output
        s.output_lost ? 1 : 0, static_cast<jlong>(s.no_output_drops),
        // (STAT_RW_HOLDS ...): the experimental render wait: holds, total time held in microseconds (the status line reads them)
        static_cast<jlong>(s.rw_holds), static_cast<jlong>(s.rw_held_us),
        // (STAT_GAPS_SLOW ...): sound gaps by reason: slow block, output ran dry, then the newest reason (0 none, 1 slow, 2 too little, 3 dry)
        static_cast<jlong>(o.gaps_slow), static_cast<jlong>(o.gaps_dry), static_cast<jlong>(o.last_gap_reason),
        // (STAT_MAX_RENDER_PERMILLE): the worst render call as thousandths of its own length (1000 = a call that used all of its time)
        static_cast<jlong>(s.max_render_permille),
        // (STAT_USER_VOICE_LIMIT ...): the user's own Voice limit, "Automatic voice limit" on (0/1), times it lowered the limit
        static_cast<jlong>(s.user_voice_limit), s.auto_voices_on ? 1 : 0, static_cast<jlong>(s.auto_voice_lowered),
        // (STAT_LATE_NOW_US): how late the sound is now, microseconds (the worst of about the last half second)
        static_cast<jlong>(s.late_now_us)};
    jlongArray result = env->NewLongArray(116);
    if (result) env->SetLongArrayRegion(result, 0, 116, values);
    return result;
}

// "Synthesizer queue size" in messages (1 to 400,000; 0 = the size the synth was made with). it is
// stored and applied at once, keeping the messages that wait (SonivoxSynth::apply_queue_size). Never from the sending thread.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetQueueMessages(JNIEnv*, jclass, jint messages)
{
    midibn::android::global_synth_settings().set_queue_messages(messages);
    midibn::android::sonivox_route_apply_queue_size();
}

// prototype (not a user setting yet): in the Drop modes a message whose place in the audio is already more than this many
// milliseconds behind is dropped by the chosen rule. 0 = off (the default). Wait ignores it.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetLateDropMs(JNIEnv*, jclass, jint ms)
{
    midibn::android::global_synth_settings().set_late_drop_ms(ms);
}

// file playback's fixed delay in the built-in synth, in audio buffers (0 to 4, default 1). Stored only;
// nativeApplyOutput() restarts a running output with it.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetEventDelayBuffers(JNIEnv*, jclass, jint buffers)
{
    midibn::android::set_sonivox_event_delay_buffers(buffers);
}

// the AAudio queue in milliseconds while playing live (0 = the normal queue). Stored only; nativeApplyOutput() restarts the output.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetLiveQueueMs(JNIEnv*, jclass, jint ms)
{
    midibn::android::set_sonivox_live_queue_ms(ms);
}

// "Live notes skip the song's queue" (default on). Takes effect at the next audio block; no restart.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetLiveSkipsQueue(JNIEnv*, jclass, jboolean skip)
{
    midibn::android::global_synth_settings().set_live_skips_queue(skip != JNI_FALSE);
}

JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeLiveQueueMs(JNIEnv*, jclass)
{
    return midibn::android::sonivox_live_queue_ms();
}

JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeEventDelayBuffers(JNIEnv*, jclass)
{
    return midibn::android::sonivox_event_delay_buffers();
}

// The tap on CLIP: lowers the volume setting so the highest clipped level just fits (SonivoxSynth::volume_after_clip) and returns the
// new volume percent. the volume changed, so every meter statistic starts again. -1: nothing had clipped (volume unchanged); -2: the synth is not open.
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_route_SynthMidiRoute_nativeClipFix(JNIEnv*, jclass)
{
    midibn::android::SynthStats before;
    if (!midibn::android::sonivox_route_take_clip(before)) return -2;
    midibn::android::SynthSettings& settings = midibn::android::global_synth_settings();
    // Limiter on: the output never clips, so the height that counts is the highest pre-limiter height of the limited buffers (limit_level_milli).
    const uint32_t level = before.clip_level_milli > before.limit_level_milli ? before.clip_level_milli : before.limit_level_milli;
    if (level <= 1000) return -1;
    const int now = settings.volume_percent.load();
    const int fixed = midibn::android::SonivoxSynth::volume_after_clip(now, level);
    settings.set_volume_percent(fixed);
    if (settings.volume_percent.load() != now) midibn::android::sonivox_route_volume_changed();
    return settings.volume_percent.load();
}

} // extern "C"
