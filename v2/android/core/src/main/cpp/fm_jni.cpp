// JNI entry points of the FM route ("Built-in synth (FM)", the FM-1 firmware's synthesizer). Java side:
// org.midibottleneck.core.route.FmMidiRoute (the settings page is S6). Like SynthMidiRoute it ends in the shared BatchingOutput;
// attaching makes it the output the engine sends through. The settings belong to the process (fm_route_instance()), so they can be
// read and set while the route is closed; nativeRevision() moves at every change so the app knows to save.
#include <jni.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "fm_route_target.h"
#include "midibn/midi_output.h"
#include "route_targets.h"
#include "utf8_text.h"

namespace {

using midibn::android::fm_route_instance;
using midibn::android::FmRouteTarget;

// UTF-8 to a Java string through UTF-16 (NewStringUTF mishandles 4-byte sequences: utf8_text.h).
jstring to_java(JNIEnv* env, const std::string& text) {
    const std::u16string u = midibn::android::utf8_to_utf16(text);
    return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

jobjectArray to_java_strings(JNIEnv* env, const std::vector<std::string>& list) {
    jclass string_class = env->FindClass("java/lang/String");
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(list.size()), string_class, nullptr);
    for (size_t i = 0; i < list.size(); ++i) {
        jstring s = to_java(env, list[i]);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), s);
        env->DeleteLocalRef(s);
    }
    env->DeleteLocalRef(string_class);
    return array;
}

jintArray to_java_ints(JNIEnv* env, const std::vector<jint>& list) {
    jintArray array = env->NewIntArray(static_cast<jsize>(list.size()));
    if (!list.empty()) env->SetIntArrayRegion(array, 0, static_cast<jsize>(list.size()), list.data());
    return array;
}

} // namespace

extern "C" {

#define FM_JNI(ret, name) JNIEXPORT ret JNICALL Java_org_midibottleneck_core_route_FmMidiRoute_##name

// Starts FM and its audio output and attaches it to the engine. Returns null or an error text.
// deferStartWait: a live output change, whose open the UI thread waits for: the wait for the sound output's
// start-up is made by the first message sent instead (FmRouteTarget::set_defer_start_wait).
FM_JNI(jstring, nativeAttach)(JNIEnv* env, jclass, jboolean deferStartWait)
{
    std::unique_ptr<midibn::android::RouteTarget> target = midibn::android::make_fm_route_target();
    if (!target) return to_java(env, "The built-in synthesizer (FM) is not available in this build.");
    std::shared_ptr<midibn::android::BatchingOutput> output(new midibn::android::BatchingOutput(std::move(target)));
    midibn::android::fm_route_instance().set_defer_start_wait(deferStartWait == JNI_TRUE);
    midibn::platform::OutputStatus status = output->open(0);
    midibn::android::fm_route_instance().set_defer_start_wait(false);
    if (!status.ok()) return to_java(env, status.message);
    midibn::android::set_current_route_output(output);
    return nullptr;
}

// What FM runs on as one sentence (rate, sound output); null when it is not open.
FM_JNI(jstring, nativeStatus)(JNIEnv* env, jclass)
{
    FmRouteTarget& t = fm_route_instance();
    if (!t.is_open()) return nullptr;
    const FmRouteTarget::OutputInfo o = t.output_info();
    std::string text = t.describe();
    if (o.name && *o.name) {
        text += " Output: ";
        text += o.name;
        if (o.stream_rate > 0) text += ", " + std::to_string(o.stream_rate) + " Hz";
        text += ".";
    }
    return to_java(env, text);
}

// A sentence about the audio output (AAudio fallback) or the last refused rate change; null when there is nothing to say.
FM_JNI(jstring, nativeOutputNote)(JNIEnv* env, jclass)
{
    FmRouteTarget& t = fm_route_instance();
    std::string note = t.output_info().note;
    const std::string rate = t.rate_note();
    if (!rate.empty()) note = note.empty() ? rate : note + " " + rate;
    return note.empty() ? nullptr : to_java(env, note);
}

// ---- settings (the rows of fm_rows(): id, value). Any thread; saved by the app when nativeRevision() moves.
FM_JNI(jint, nativeGetSetting)(JNIEnv*, jclass, jint id) { return fm_route_instance().setting(static_cast<uint16_t>(id)); }
FM_JNI(void, nativeSetSetting)(JNIEnv*, jclass, jint id, jint value) { fm_route_instance().put_setting(static_cast<uint16_t>(id), value); }
FM_JNI(void, nativeResetSettings)(JNIEnv*, jclass) { fm_route_instance().auto_buffer().set_on(false); fm_route_instance().reset_settings(); }
// "Automatic" beside Sound buffer (default off); a raise moves nativeRevision, so the app saves it.
FM_JNI(void, nativeSetAutoBuffer)(JNIEnv*, jclass, jboolean on) { fm_route_instance().auto_buffer().set_on(on != JNI_FALSE); }
FM_JNI(void, nativeGmReset)(JNIEnv*, jclass) { fm_route_instance().send_gm_reset(); }
FM_JNI(jint, nativeRevision)(JNIEnv*, jclass) { return static_cast<jint>(fm_route_instance().settings_revision()); }

// The rows as 7 ints each: id, kind (0 tick box, 1 number, 2 list), lo, hi, default, group, option count.
FM_JNI(jintArray, nativeRows)(JNIEnv* env, jclass)
{
    std::vector<jint> v;
    for (const midibn::synths::FmRow& r : midibn::synths::fm_rows()) {
        v.push_back(r.id); v.push_back(r.kind); v.push_back(r.lo); v.push_back(r.hi); v.push_back(r.def); v.push_back(r.group);
        v.push_back(static_cast<jint>(r.opts.size()));
    }
    return to_java_ints(env, v);
}
FM_JNI(jobjectArray, nativeRowLabels)(JNIEnv* env, jclass)
{
    std::vector<std::string> v;
    for (const midibn::synths::FmRow& r : midibn::synths::fm_rows()) v.push_back(r.label ? r.label : "");
    return to_java_strings(env, v);
}
// The list options of every row, one after the other in row order (the option counts are in nativeRows).
FM_JNI(jintArray, nativeOptionValues)(JNIEnv* env, jclass)
{
    std::vector<jint> v;
    for (const midibn::synths::FmRow& r : midibn::synths::fm_rows()) for (const auto& o : r.opts) v.push_back(o.first);
    return to_java_ints(env, v);
}
FM_JNI(jobjectArray, nativeOptionTexts)(JNIEnv* env, jclass)
{
    std::vector<std::string> v;
    for (const midibn::synths::FmRow& r : midibn::synths::fm_rows()) for (const auto& o : r.opts) v.push_back(o.second ? o.second : "");
    return to_java_strings(env, v);
}
FM_JNI(jobjectArray, nativeGroupNames)(JNIEnv* env, jclass)
{
    std::vector<std::string> v;
    for (const char* g : midibn::synths::fm_group_names()) v.push_back(g ? g : "");
    return to_java_strings(env, v);
}
// The sound sets in a Sound tab's order: 3 ints each (General MIDI mode 0/1, row id, value) and the labels.
FM_JNI(jintArray, nativeSoundChoices)(JNIEnv* env, jclass)
{
    std::vector<jint> v;
    for (const midibn::synths::FmSoundChoice& c : midibn::synths::fm_sound_choices()) { v.push_back(c.gm_mode); v.push_back(c.row); v.push_back(c.value); }
    return to_java_ints(env, v);
}
FM_JNI(jobjectArray, nativeSoundChoiceLabels)(JNIEnv* env, jclass)
{
    std::vector<std::string> v;
    for (const midibn::synths::FmSoundChoice& c : midibn::synths::fm_sound_choices()) v.push_back(c.label ? c.label : "");
    return to_java_strings(env, v);
}

// ---- a bank of FM sounds from a file (FmCore::load_bank_file). Paths are UTF-8 bytes. Any thread but the sound's.
static std::string from_bytes(JNIEnv* env, jbyteArray bytes)
{
    std::string s(static_cast<size_t>(env->GetArrayLength(bytes)), '\0');
    if (!s.empty()) env->GetByteArrayRegion(bytes, 0, static_cast<jsize>(s.size()), reinterpret_cast<jbyte*>(&s[0]));
    return s;
}
FM_JNI(jstring, nativeLoadBankFile)(JNIEnv* env, jclass, jbyteArray path)
{
    std::string error;
    const midibn::android::AutoBufferLoad loading;   //
    return fm_route_instance().load_bank_file(from_bytes(env, path), error) ? nullptr : to_java(env, error);
}
FM_JNI(void, nativeRestoreBankFile)(JNIEnv* env, jclass, jbyteArray path) { fm_route_instance().restore_bank_file(from_bytes(env, path)); }
// path, name, format, error, "dx7" or "", then the notes
FM_JNI(jobjectArray, nativeBankFile)(JNIEnv* env, jclass)
{
    const midibn::synths::FmBankState st = fm_route_instance().bank_file();
    std::vector<std::string> v = {st.path, st.name, st.format, st.error, st.dx7 ? "dx7" : ""};
    v.insert(v.end(), st.notes.begin(), st.notes.end());
    return to_java_strings(env, v);
}
FM_JNI(jint, nativeBankFileMax)(JNIEnv*, jclass) { return static_cast<jint>(midibn::kFmBankFileMax); }
FM_JNI(jint, nativeFileChoice)(JNIEnv*, jclass) { return fm_route_instance().file_choice(); }
FM_JNI(jint, nativeSetFromFile)(JNIEnv*, jclass) { return midibn::synths::kFmSetFromFile; }

// ---- voices and rate
FM_JNI(void, nativeSetVoiceLimit)(JNIEnv*, jclass, jint voices) { fm_route_instance().set_voice_limit(voices); }
FM_JNI(jint, nativeVoiceLimit)(JNIEnv*, jclass) { return fm_route_instance().voice_limit(); }
// in force, refused at, refused count, restored count, the engine's maximum, the pool (6 ints; counts clamp to int)
FM_JNI(jintArray, nativeVoiceInfo)(JNIEnv* env, jclass)
{
    const FmRouteTarget::VoiceInfo i = fm_route_instance().voice_info();
    auto clamp = [](uint64_t x) { return static_cast<jint>(x > 0x7fffffffULL ? 0x7fffffffULL : x); };
    return to_java_ints(env, {i.in_force, i.refused_at, clamp(i.refused), clamp(i.restored), clamp(i.engine_max), clamp(i.pool)});
}
FM_JNI(jint, nativeSampleRate)(JNIEnv*, jclass) { return static_cast<jint>(fm_route_instance().sample_rate()); }
FM_JNI(void, nativeSetSampleRate)(JNIEnv*, jclass, jint hz) { fm_route_instance().put_setting(midibn::synths::kFmRateHz, hz); }
FM_JNI(jstring, nativeRateNote)(JNIEnv* env, jclass)
{
    const std::string n = fm_route_instance().rate_note();
    return n.empty() ? nullptr : to_java(env, n);
}

// ---- statistics
FM_JNI(jobjectArray, nativeStatistics)(JNIEnv* env, jclass) { return to_java_strings(env, fm_route_instance().statistics()); }
FM_JNI(void, nativeResetCounters)(JNIEnv*, jclass) { fm_route_instance().reset_counters(); fm_route_instance().meter_reset(); }
// ---- the level meter (FmCore::meter_reading): measured only between nativeMeterWatch(true) and (false)
FM_JNI(void, nativeMeterWatch)(JNIEnv*, jclass, jboolean on) { fm_route_instance().meter_watch(on == JNI_TRUE); }
FM_JNI(void, nativeMeterReset)(JNIEnv*, jclass) { fm_route_instance().meter_reset(); }
// running (0/1), limiter acts (0/1), level, highest level (1 << 24 = 0 dB), blocks above 0 dB (5 ints, clamped). The UI thread only.
FM_JNI(jintArray, nativeMeter)(JNIEnv* env, jclass)
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const FmRouteTarget::MeterReading r = fm_route_instance().meter_reading(static_cast<uint32_t>(ms));
    auto clamp = [](uint64_t x) { return static_cast<jint>(x > 0x7fffffffULL ? 0x7fffffffULL : x); };
    return to_java_ints(env, {r.running ? 1 : 0, r.limiter ? 1 : 0, clamp(r.level), clamp(r.peak), clamp(r.over)});
}
// running (0/1), busy percent, voices, peak, limit, in force, fresh (7 ints; all zero while closed): fresh = 1 when a block was timed since the last call
FM_JNI(jintArray, nativeLoad)(JNIEnv* env, jclass)
{
    const FmRouteTarget::LoadReading r = fm_route_instance().load_reading();
    return to_java_ints(env, {r.running ? 1 : 0, r.busy_pct, static_cast<jint>(r.voices), static_cast<jint>(r.voices_peak),
                              static_cast<jint>(r.voice_limit), static_cast<jint>(r.voice_in_force), r.fresh ? 1 : 0});
}
// dropped (late-skipped), in, blocks, slow blocks (clamped to int)
FM_JNI(jintArray, nativeCounts)(JNIEnv* env, jclass)
{
    FmRouteTarget& t = fm_route_instance();
    auto clamp = [](uint64_t x) { return static_cast<jint>(x > 0x7fffffffULL ? 0x7fffffffULL : x); };
    return to_java_ints(env, {clamp(t.messages_dropped()), clamp(t.messages_in()), clamp(t.blocks()), clamp(t.slow_blocks())});
}

} // extern "C"
