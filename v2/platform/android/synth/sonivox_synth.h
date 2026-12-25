// Built-in software synthesizer for Android: a thin, thread-aware wrapper around Sonivox EAS (Android's own synth;
// Apache 2.0; v2/android/third_party/sonivox). No Android classes here, so the tests run on any host.
//
// Threads. Sonivox is not thread-safe, so exactly one thread touches it: the audio render thread (render()).
//   * The engine's output thread calls push() and discard_pending(). They are lock-free (a single-producer
//     single-consumer byte ring plus atomics) and never wait for the render thread, however long it takes.
//   * The render thread calls render(): it drains the ring into EAS_WriteMIDIStream, then EAS_Render.
//   * init() and shutdown() run while no render thread is active (the audio sink starts after init and has stopped
//     before shutdown). render() and shutdown() share a mutex only so a late call cannot race the teardown; push()
//     and discard_pending() never take it.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dls_bank.h"
#include "sv_lib_table.h"
#include "midibn/synth_event_buffer.h"
#include "midibn/synth_event_stage.h"
#include "midibn/overload_smooth.h"   // SmoothLag (test-only "evenly later" catch-up)
#include "midibn/auto_voice_cap.h"    // the automatic voice limit's rule
#include "midibn/late_now.h"         //
#include "timed_event_queue.h"

namespace midibn {
namespace android {

// The user's synth settings (the "Synth settings" page). Written by any thread through the setters (atomics); the render
// thread reads them before the next buffer and applies them to Sonivox, so Sonivox is never called from another thread.
// Nothing is saved: the values live as long as this object (the process, for the real one), and a synth that opens later
// starts with whatever is set.
struct SynthSettings {
    static const int kVolumeMax = 200;     // percent; 100 = the synth's normal level, above 100 amplifies (and may clip)
    static const int kPresetCount = 4;     // Sonivox reverb presets: 0 large hall, 1 hall, 2 chamber, 3 room
    static const int kAmountMax = 100;     // percent of the reverb's own wet level

    // Android's normal voice limit: what the synth starts with, even when the build allows more (max_voices()).
    // DD-648 (project decision): 512 on Android (was 64), 1,024 on Windows and Linux (was 256); "Voices per key" starts at 0 = no limit (was 2).
    static const int kDefaultVoices = 512, kDefaultVoicesPc = 1024, kDefaultSameKey = 0;

    // The synth event buffer (the common design of internal design notes): the
    // messages wait here, up to evbuf_size of them, before the synth takes them.
    static const int kEvBufMax = 65536;       // the pass-through size the desktop outputs give the synth's own stage; the user's size is not limited by it
    static const int kEvBufHardMax = 0x7FFFFFFF;   // the stage cuts a size to what the memory allows (max_event_buffer_size())
    static const int kEvBufDefault = 4096;    // OmniMIDI's own default

    SynthSettings() : volume_percent(100), voice_limit(kDefaultVoices), reverb_on(false), reverb_preset(1), reverb_amount(85), buffer_scale(1), sound_output(0), output_mode(0), limiter_on(true), overload_relief_on(true), evbuf_size(kEvBufDefault), evbuf_when_full(2), evbuf_wait_limit_ms(2000), evbuf_intake(same_thread_default() ? 1 : 0), evbuf_step_us(1000), evbuf_timing(0), evbuf_version(1), version(1) {}
    // The starting value of "who empties the event buffer": false (a separate event thread) for the app. The offline tests set it to
    // true before they start so that a message pushed is in the synth by the next render() call (no thread to wait for).
    static bool& same_thread_default() { static bool value = false; return value; }

    // Setters clamp to the valid range. voice_limit is clamped by the synth to its build maximum when applied.
    void set_volume_percent(int v) { volume_percent.store(clamp(v, 0, kVolumeMax)); bump(); }
    void set_voice_limit(int v) { voice_limit.store(clamp(v, 1, 1 << 20)); bump(); }
    // "Voices per key": how many voices one key (channel and note) may use at once. 2 (default) = Sonivox's own limit,
    // 0 = no limit, 1 = a repeated key cuts the previous one. Clamped to 0..65535; applied by the synth between render blocks.
    void set_same_key_limit(int v) { same_key_limit.store(clamp(v, 0, 65535)); bump(); }
    void set_reverb_on(bool on) { reverb_on.store(on); bump(); }
    // project decision): which Sonivox build plays. -1 = automatic (the processor class decides, see speed_cpu_class), 0 off, 1 on.
    // Read when the synth starts (init): changing either one restarts the synth (the output's own code does that).
    void set_mono(int v) { mono.store(v < 0 ? -1 : (v ? 1 : 0)); bump(); }
    void set_rate16k(int v) { rate16k.store(v < 0 ? -1 : (v ? 1 : 0)); bump(); }
    // The processor class for the automatic choice: 3 = 386, 4 = 486, 5 = Pentium or later (the default; desktop, Linux and Android
    // never set it). Decision made on the user's behalf (from Trial 20): 386 both on, 486 16,000 Hz on, Pentium and later off.
    static std::atomic<int>& speed_cpu_class() { static std::atomic<int> c{5}; return c; }
    bool mono_on() const { const int v = mono.load(); return v >= 0 ? v != 0 : speed_cpu_class().load() <= 3; }
    bool rate16k_on() const { const int v = rate16k.load(); return v >= 0 ? v != 0 : speed_cpu_class().load() <= 4; }
    void set_reverb_preset(int p) { reverb_preset.store(clamp(p, 0, kPresetCount - 1)); bump(); }
    void set_reverb_amount(int a) { reverb_amount.store(clamp(a, 0, kAmountMax)); bump(); }
    // Audio output choices. They are read when the audio output is (re)started, not by the render thread: the route target compares them
    // with what runs and restarts the output when they differ (restart_audio).
    void set_buffer_scale(int s) { buffer_scale.store(s <= 1 ? 1 : (s <= 2 ? 2 : 4)); bump(); }      // 1 Normal, 2 Larger, 4 Largest
    void set_sound_output(int o) { sound_output.store(clamp(o, 0, 2)); bump(); }                    // 0 Automatic, 1 AAudio, 2 OpenSL ES
    // "Mode" of the sound output: 1 = Low delay with effects, 2 = Lowest delay (no effects), 0 = not chosen: the default,
    // with effects for both outputs (decided 2026-11-17; before that OpenSL ES was without). The route target resolves it. The output restarts when it changes (as for sound_output).
    void set_output_mode(int m) { output_mode.store(clamp(m, 0, 2)); bump(); }
    // The optional limiter at Sonivox's final 16-bit step (default on; off = the library's plain saturation, unchanged). Loud audio is
    // then limited (gain drops within about two samples, recovers in about 100 ms) instead of clipped.
    void set_limiter_on(bool on) { limiter_on.store(on); bump(); }
    // "Keep up under heavy load" (the overload relief, DD-260): when the synth cannot keep up with real time it mutes voices that
    // are already fading out, the quietest first (each one fades out over one block, 5.8 ms, linearly: no click). Default ON.
    // Only has an effect on a synth that has the governor (the real route); read by the render thread without a version bump.
    void set_overload_relief_on(bool on) { overload_relief_on.store(on); }
    // "Automatic voice limit" (project decision of 12-10; default off): when making the sound falls 24 ms behind the
    // sound it makes, the voice limit in force is lowered for a while (midibn/auto_voice_cap.h: the oldest voices end, as with a
    // lowered Voice limit), and raised again, never above voice_limit, when there is time to spare. Every Stop, jump and new
    // song starts again from voice_limit. Works beside "Keep up under heavy load" (which only mutes fading voices): that one acts
    // first, at 80 % smoothed, on voices already let go; this one lowers the limit only when the synth falls behind for
    // longer, not after one late call. Off = the voice limit in force is voice_limit exactly as before. Read by the render thread at every call.
    void set_auto_voices(bool on) { auto_voices.store(on); }
    // "Stop and jump": true (default) = Cut at once: all notes off / all sound off (the Stop, a jump, a cleared backlog)
    // end every sounding note at once, each voice fading out over one block (5.8 ms, linearly: no click); false = Let notes fade
    // out: the notes are let go and end with their own release. The reverb tail is an effect and dies away on its own either way.
    // Read by the render thread at every block without a version bump (MIDIBN_SetNotesOffFade), so it takes effect at once.
    void set_stop_cut(bool cut) { stop_cut.store(cut); }
    // "Faster release fade" (the Performance section): true = released notes fade 4 times faster, so they free
    // their voice sooner (less mixing in dense passages; shorter tails, audible on piano and pads); false (default) = Sonivox's own
    // release. Read by the render thread at every block without a version bump (MIDIBN_SetFastRelease), so it takes effect at once.
    void set_fast_release(bool on) { fast_release.store(on); }
    // project decision): "Cheaper voice cutting when behind" (provisional name), on by
    // default ("Merge it."): while every voice is busy and the synth is behind, Sonivox picks the voice to cut by the cheaper
    // rule of an earlier change (MIDIBN_SetBehind). Off: never "behind", so Sonivox's own rule always (the old behaviour). Read at every block.
    void set_cheap_steal_when_behind(bool on) { cheap_steal_when_behind.store(on); }
    // project decision): "Voice cutting" (provisional name), which voice a new note cuts when every voice is busy: 0 Least audible (default, the
    // rule), 1 Sonivox original, 2 Oldest note, 3 Quietest. Handed to this engine's Sonivox at every block
    // (MIDIBN_SetStealRule), so it takes effect at the next cut; another engine has its own SynthSettings.
    static constexpr int kStealRuleCount = 4;
    void set_steal_rule(int v) { steal_rule.store(clamp(v, 0, kStealRuleCount - 1)); }
    // Event buffer. Not part of `version` (they are read by the sending thread, not the render thread): the synth looks at them
    // before each message it takes in, so a change takes effect at once. Sizes 1 and 2 hold one waiting message (the strongest
    // slowdown); size N holds N-1. Every size follows the When-full rule, so size 1 waits in Wait like size 2.
    void set_evbuf_size(int n) { evbuf_size.store(clamp(n, 1, kEvBufHardMax)); evbuf_bump(); }
    // When full: 0 Drop the newest (default), 1 Wait, 2 Drop the oldest, 3 Drop but keep note-offs (the numbers of output::WhenFull).
    void set_evbuf_when_full(int m) { evbuf_when_full.store(clamp(m, 0, 4)); evbuf_bump(); }
    // How long a waiting sender waits at most: 500, 2000 (default), 10000 ms, or 0 = no limit (Stop, Pause and closing still release it).
    void set_evbuf_wait_limit_ms(int ms) { evbuf_wait_limit_ms.store(ms <= 0 ? 0 : (ms < 50 ? 50 : (ms > 10000 ? 10000 : ms))); evbuf_bump(); }   // W4: any value from 50 ms to 10 s (0 = no limit)
    // Take events: 0 immediately (an event thread), 1 once per audio block (the render thread), 2 steadily, every step (an event thread).
    void set_evbuf_intake(int i) { evbuf_intake.store(clamp(i, 0, 2)); evbuf_bump(); }
    void set_evbuf_step_us(int us) { evbuf_step_us.store(clamp(us, 500, 50000)); evbuf_bump(); }
    // Timing: 0 Even (the default), 1 Bursts.
    void set_evbuf_timing(int t) { evbuf_timing.store(clamp(t, 0, 1)); evbuf_bump(); }
    // "Keep each audio block on time" (project decision of 11-18: every "When full" choice,
    // default output::kKeepBlockOnTimeDefault): each audio
    // block hands messages over only while the hand-over time so far plus the previous block's measured mixing time still fits
    // in the block (option A). Read by the render thread at every block, so it takes effect at once, also while playing.
    void set_keep_block_on_time(bool on) { keep_block_on_time.store(on); }
    // project decision): "Per-block time limit in Wait" (provisional name). With
    // "When full" = Wait and "Keep each audio block on time" off, each block stops handing messages over at the Drop choices' time
    // limit; the rest waits for the next block, in order; nothing is dropped. The box wins while it is on. Read at every block.
    void set_wait_block_limit(bool on) { wait_block_limit.store(on); }
    // The older two-way choices, kept for callers that still use them: Wait / Drop, and the audio thread.
    void set_evbuf_wait(bool wait) { set_evbuf_when_full(wait ? 1 : 0); }
    void set_evbuf_same_thread(bool same) { set_evbuf_intake(same ? 1 : 0); }
    void set_evbuf_omni_timing(bool on) { if (on) set_evbuf_intake(2); }   // the old key: steadily (Java maps it once to every 1 ms)
    // the synth's own (internal) queue behind the event buffer, in messages (kQueueMin to kQueueMax; 0 = the size the synth
    // was made with). Applied at once, also while messages wait (SonivoxSynth::apply_queue_size).
    static const int kQueueMin = 1;   // was 64; applied live now (apply_queue_size)
    static const int kQueueMax = 400000;
    void set_queue_messages(int n) { queue_messages.store(n <= 0 ? 0 : clamp(n, kQueueMin, kQueueMax)); }
    // The rule for a full internal queue: -1 (default) = the event buffer's "when full" setting; 0 to 3 = that rule (the desktop
    // outputs set it, because their own event buffer is in front and the synth's event buffer is only a pass-through).
    void set_queue_rule(int m) { queue_rule.store(m < 0 ? -1 : clamp(m, 0, 4)); }
    // Prototype, default off: in the Drop modes the audio thread drops a message whose place in the audio is already more than this
    // many milliseconds behind (0 = off). Releases are kept in "Drop but keep note-offs". Wait ignores it.
    static const int kLateDropMaxMs = 10000;
    void set_late_drop_ms(int ms) { late_drop_ms.store(clamp(ms, 0, kLateDropMaxMs)); }
    // "evenly later" catch-up; (project decision to "Make the Sonivox catch-up a real setting,
    // at 25 %?"): a settings-window box (name PROVISIONAL, see kSmoothCatchupOn), off by default until the user decides. Messages that
    // reach the audio thread after their place keep their written spacing on a timeline shifted by a lag, which shrinks by this % of
    // the sound made (0 = off), never more than smooth_max_ms. Saved as sonivox.smooth_catchup (% per second) and sonivox.smooth_max_ms.
    void set_smooth_catchup(int pct, int max_ms) { smooth_max_ms.store(clamp(max_ms, 0, kSmoothMaxMsLimit)); smooth_catchup_pct.store(clamp(pct, 0, 100)); }
    // the box's on value (Trial 20: 25 % removed the batching on the 486 for about +95 ms lag and no extra processor time),
    // the default largest lag, and the off default. The box is ticked when the % is above 0; ticking it sets kSmoothCatchupOn.
    static const int kSmoothCatchupOn = 25;
    static const int kSmoothCatchupDefault = 0;
    static const int kSmoothMaxMsDefault = 1000;
    static const int kSmoothMaxMsLimit = 5000;
    // the percentage the box applies when ticked, changeable for testing by the hand-written settings key
    // sonivox.smooth_catchup_on_pct (no control). 1..100 (the same top as the saved percentage; 0 would be "off", which is the box);
    // a missing or invalid key keeps kSmoothCatchupOn. The key is saved back only if it was in the file (smooth_on_pct_from_file).
    static const int kSmoothOnPctMin = 1;
    static const int kSmoothOnPctMax = 100;
    void set_smooth_on_pct(int pct, bool from_file) { smooth_on_pct.store(clamp(pct, kSmoothOnPctMin, kSmoothOnPctMax)); smooth_on_pct_from_file.store(from_file); }
    void set_smooth_catchup_on(bool on) { smooth_catchup_pct.store(on ? smooth_on_pct.load() : 0); }
    bool smooth_catchup_on() const { return smooth_catchup_pct.load() > 0 && smooth_max_ms.load() > 0; }
    void set_live_skips_queue(bool skip) { live_skips_queue.store(skip); }
    void reset() { evbuf_size = kEvBufDefault; evbuf_when_full = 2; evbuf_wait_limit_ms = 2000; evbuf_intake = same_thread_default() ? 1 : 0; evbuf_step_us = 1000; evbuf_timing = 0; keep_block_on_time = output::kKeepBlockOnTimeDefault; wait_block_limit = false; evbuf_bump(); volume_percent = 100; voice_limit = kDefaultVoices; same_key_limit = kDefaultSameKey;reverb_on = false; mono = -1; rate16k = -1; reverb_preset = 1; reverb_amount = 85; buffer_scale = 1; sound_output = 0; output_mode = 0; limiter_on = true; overload_relief_on = true; auto_voices = false; stop_cut = true; fast_release = false; cheap_steal_when_behind = true; steal_rule = 0; smooth_catchup_pct = kSmoothCatchupDefault; smooth_max_ms = kSmoothMaxMsDefault; bump(); }

    std::atomic<int> volume_percent;
    std::atomic<int> voice_limit;       // kDefaultVoices until the user changes it; the synth caps it at max_voices() when applying
    std::atomic<int> same_key_limit{kDefaultSameKey};   // "Voices per key": 0 = no limit, until the user changes it (DD-648); 2 = Sonivox's own limit
    std::atomic<bool> reverb_on;
    std::atomic<int> mono{-1};          // "Mono (faster)": -1 automatic, 0 off, 1 on (see set_mono)
    std::atomic<int> rate16k{-1};       // "16,000 Hz (faster, duller)": -1 automatic, 0 off, 1 on
    std::atomic<int> reverb_preset;
    std::atomic<int> reverb_amount;
    std::atomic<int> buffer_scale;      // 1, 2 or 4 times the normal audio buffer (256 frames)
    std::atomic<int> sound_output;      // 0 Automatic, 1 AAudio, 2 OpenSL ES
    std::atomic<int> output_mode;       // 0 default of the output, 1 Low delay with effects, 2 Lowest delay (no effects); see set_output_mode
    std::atomic<bool> limiter_on;       // the output limiter (see set_limiter_on)
    std::atomic<bool> overload_relief_on;   // "Keep up under heavy load" (see set_overload_relief_on)
    std::atomic<bool> auto_voices{false};   // "Automatic voice limit" (see set_auto_voices); default off
    std::atomic<bool> fast_release{false};   // "Faster release fade" (see set_fast_release)
    std::atomic<bool> cheap_steal_when_behind{true};   // "Cheaper voice cutting when behind" (on by default)
    std::atomic<int> steal_rule{0};         // "Voice cutting" (see set_steal_rule); 0 Least audible, the default
    std::atomic<bool> stop_cut{true};       // "Stop and jump": true Cut at once (default), false Let notes fade out (see set_stop_cut)
    std::atomic<int> evbuf_size;            // messages that can wait for the synth (1 to kEvBufMax)
    std::atomic<int> evbuf_when_full;       // 0 drop newest events, 1 wait, 2 drop oldest events (default), 3 drop newest notes, 4 drop oldest notes
    std::atomic<int> evbuf_wait_limit_ms;   // 50 to 10000 ms, or 0 = no limit
    std::atomic<int> evbuf_intake;          // 0 immediately, 1 once per audio block, 2 steadily
    std::atomic<int> evbuf_step_us;         // the step of "steadily" (500 to 50000)
    std::atomic<int> evbuf_timing;          // 0 Even, 1 Bursts
    std::atomic<bool> keep_block_on_time{output::kKeepBlockOnTimeDefault};   // "Keep each audio block on time" (every "When full" choice)
    std::atomic<bool> wait_block_limit{false};   // "Per-block time limit in Wait" (off by default)
    std::atomic<uint32_t> evbuf_version;    // changes whenever an event buffer setting changes (read by the sending thread)
    std::atomic<int> queue_messages{0};     // wanted size of the internal queue in messages (0 = as made)
    std::atomic<int> queue_rule{-1};        // -1 = follow evbuf_when_full
    std::atomic<int> late_drop_ms{0};       // prototype: 0 = off
    std::atomic<int> smooth_catchup_pct{kSmoothCatchupDefault}; // % per second, 0 = off (the default)
    std::atomic<int> smooth_on_pct{kSmoothCatchupOn};   // what ticking the box sets (not changed by reset(); load_settings sets it)
    std::atomic<bool> smooth_on_pct_from_file{false};   // the hand-written key was in the settings file, so it is saved back
    std::atomic<int> smooth_max_ms{kSmoothMaxMsDefault};   // the largest lag (ms)
    // true (default) = live MIDI In has its own queue, read first at every audio block (never waits for the fixed delay);
    // false = live MIDI In joins the song queue and keeps its timed place. Only a setter: not part of reset().
    std::atomic<bool> live_skips_queue{true};
    std::atomic<uint32_t> version;     // changes whenever a field changes

    // The DLS sound bank the user loaded (empty = Sonivox's built-in sounds). It has its own generation counter; the render
    // thread installs it. Not part of reset(): "Use built-in sounds" is its own button. Not saved.
    DlsBank dls;

private:
    static int clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
    void bump() { version.fetch_add(1, std::memory_order_release); }
    void evbuf_bump() { evbuf_version.fetch_add(1, std::memory_order_release); }
};

// The settings of the real synth (one per process). Tests use the synth's own settings instead.
SynthSettings& global_synth_settings();

struct SynthStats {
    uint64_t bytes_in = 0;          // bytes accepted into the ring
    uint64_t overflow_writes = 0;   // writes dropped because the ring was full
    uint64_t overflow_bytes = 0;    // bytes in those writes
    uint64_t discarded_bytes = 0;   // bytes thrown away unread by discard_pending (reset)
    uint64_t not_running_writes = 0;// writes dropped because no audio was running
    uint64_t bytes_rendered = 0;    // bytes handed to Sonivox
    uint64_t blocks_rendered = 0;   // Sonivox blocks (128 frames each) rendered
    uint64_t slow_buffers = 0;      // render() calls that took longer than the audio they produced
    uint64_t max_render_us = 0;     // longest render() call
    uint64_t max_render_permille = 0; // the worst render() call as thousandths of its OWN length (1000 = a call that used all of its time), whatever length the output asks for
    uint64_t render_errors = 0;     // EAS errors
    uint64_t drain_us = 0;          // total time spent handing MIDI to Sonivox (parsing, note starts, voice stealing)
    uint64_t eas_us = 0;            // total time inside EAS_Render (mixing the voices)
    uint64_t max_drain_us = 0;      // longest single hand-over of MIDI before one block
    uint64_t handover_cut_blocks = 0; // Drop modes: blocks whose hand-over stopped at the time the block had left (the rest went first in the next block)
    uint32_t voices = 0;            // voices sounding after the last render (release tails included)
    // Level meter. Clipping is counted where Sonivox saturates: samples at the 16-bit limits (32767 or -32768) in the
    // rendered audio before the player's own fine gain. the peak is the REAL height of the mix, measured inside Sonivox
    // before it saturates to 16 bits (limiter off) or before the limiter (limiter on), so it can be above full scale.
    uint32_t peak = 0;              // 0 up to far above 32768 (32768 = 0 dB): loudest sample of the last few buffers (falls 10 percent per buffer)
    uint64_t clipped_buffers = 0;   // render() calls that had at least one clipped sample
    uint64_t clipped_samples = 0;   // clipped samples (left and right counted separately)
    // Clip level: the measured height of the highest clipped peak (before the player's fine gain), in thousandths of full scale
    // (1000 = just at the limit, 2000 = +6 dB, 0 = nothing clipped since the last clear_clip()). Measured, not estimated, not capped.
    uint32_t clip_level_milli = 0;
    // Limit level (limiter on): the highest pre-limiter height of the buffers the limiter limited, same units as clip_level_milli; 0 = none since the last reset.
    uint32_t limit_level_milli = 0;
    // (limiter on): output samples the limiter put at its ceiling (+-32766), and the largest gain change within one
    // 128-frame block in hundredths of a dB (a steady loud tone: 0); both since the last reset, like limit_level_milli.
    uint64_t ceiling_hits = 0;
    uint32_t gain_swing_centi_db = 0;
    uint64_t render_us = 0;         // total time of all render() calls
    uint64_t render_calls = 0;      // render() calls (audio buffers)
    uint32_t voice_limit = 0;       // the voice limit in force inside Sonivox (0 until the first buffer)
    uint32_t user_voice_limit = 0;  // the user's own Voice limit (at most the build's maximum)
    bool auto_voices_on = false;    // "Automatic voice limit" is on (voice_limit may then be below the user's own limit)
    uint64_t auto_voice_lowered = 0;   // times the automatic voice limit lowered the limit in force (since the synth opened)
    uint32_t same_key_limit = 2;    // voices per key in force inside Sonivox (2 = Sonivox's own limit, 0 = no limit)
    // Live counters from inside Sonivox (since the synth opened; the three program-change counters leave out the setup of the
    // 16 channels when the synth or a sound bank is installed).
    uint64_t limited_blocks = 0;    // 128-frame blocks in which the output limiter was holding the level down
    bool limiter_on = false;        // the limiter is switched on
    uint64_t notes_stolen = 0;      // notes that took over a sounding voice (voice limit reached)
    uint64_t notes_dropped = 0;     // notes that could not start at all
    uint64_t dls_missing = 0;       // program changes whose instrument is not in the loaded sound bank (built-in sound used)
    uint64_t bank_fallbacks = 0;    // program changes whose bank/variation was missing (the basic sound of the program is used)
    uint64_t no_instrument = 0;     // program changes with no sound at all for that program (program 0 used)
    uint32_t peak_voices = 0;       // most voices sounding after any block
    // Event timing (see "Timed events" below).
    bool timed_events = true;       // events are applied at their place in the audio (false: at the start of the next buffer)
    uint32_t event_delay_us = 0;    // the fixed delay events get (0 until the first buffer)
    uint64_t late_events = 0;       // events applied later than their place because they reached the audio thread too late
    uint64_t late_max_us = 0;       // the worst of those
    uint64_t late_now_us = 0;       // how late the sound is now (the worst of about the last half second, midibn/late_now.h)
    // Overload governor (see "Overload governor" below).
    bool governor_on = false;       // the governor is part of this synth (it can act)
    bool governor_active = false;   // the synth is overloaded right now and voices in their release are being shed
    uint64_t voices_shed = 0;       // voices in their release that were muted early to keep up with real time (never a sounding note)
    uint64_t governor_buffers = 0;  // audio buffers during which the governor was active and shed (not those under 60 %)
    // The event buffer. overflow_writes above now counts only what was refused BEHIND the buffer (the synth's own
    // timed queue was full); what the buffer itself refused is in evbuf (dropped = full in Drop mode, timed_out = waited the
    // limit, aborted/invalid).
    output::SynthEventBufferStats evbuf;
    bool evbuf_wait = false;        // the mode in force (true = Wait)
    bool evbuf_same_thread = false; // taken once per audio block
    bool evbuf_omni_timing = false; // taken steadily (kept under the old name for the older callers)
    int ev_when_full = 0, ev_wait_limit_ms = 2000, ev_intake = 0, ev_step_us = 1000, ev_timing = 0;
    uint64_t ev_synth_holds = 0;    // times the synth's own queue was full and the message stayed in the event buffer (nothing lost)
    // the synth's own (internal) queue in messages, and what it dropped in the Drop modes.
    uint32_t queue_limit = 0;       // the size in force (messages)
    uint32_t queue_wanted = 0;      // the size set; differs from queue_limit while it is not applied yet (0 = none set)
    uint32_t queue_pending = 0;     // messages waiting in it now
    uint32_t queue_peak = 0;        // most messages waiting in it at once
    int late_drop_ms = 0;           // the lateness limit in force (0 = off)
    uint64_t live_dropped = 0;      // live MIDI In messages dropped because the live queue was full (also counted in queue_drops)
    uint64_t live_waits = 0;        // times the live sender had to wait for room (Wait mode, or a release in a Drop mode)
    enum { kDropFull = 0, kDropOldest = 1, kDropLate = 2 };   // why: the queue was full (newest), the oldest beyond the size, too late
    enum { kAll = 0, kNoteOns = 1, kNoteOffs = 2 };          // what: every message, of which note-ons, of which releases (note-offs, pedal up, all notes off)
    uint64_t queue_drops[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    uint64_t no_output_drops = 0;   // messages dropped because the sound output was lost (Drop modes, and Wait once its limit is used up; not counted anywhere else)
    bool output_lost = false;       // the system ended the sound output and it has not come back yet
    // (test only, not shown): render wait, the Wait sub-mode where mixing time is a reason to wait (see
    // SonivoxSynth::set_render_wait_for_test). Counted on the sending side.
    bool render_wait_on = false;    // the switch in force
    uint64_t rw_holds = 0;          // messages the render gate held before they went into the event buffer
    uint64_t rw_held_us = 0;        // total time held
    uint64_t rw_longest_us = 0;     // the longest single hold
    uint64_t rw_gave_up = 0;        // "Keep waiting" (and the safety limit of the others): let through at the Wait limit (never dropped)
    uint64_t rw_continued = 0;      // times the song went on past notes that cost too much on their own ("let the song continue")
    uint64_t rw_released = 0;       // held messages refused because Stop, Pause or a seek released the sender (as the event buffer's own wait)
    uint64_t rw_admitted = 0;       // song note starts the sender put into the event buffer
    uint64_t rw_applied = 0;        // song note starts the audio thread handed to Sonivox
    uint64_t queue_dropped() const { return queue_drops[kDropFull][kAll] + queue_drops[kDropOldest][kAll] + queue_drops[kDropLate][kAll]; }
    // the event buffer counts every message Stop or Pause let go of (evbuf.aborted). In Wait the route now keeps such a
    // message and sends it at the next write, so it is played in the end. These two make the shown figure honest:
    uint64_t aborted_kept = 0;          // of evbuf.aborted: refusals the caller kept to send again (not lost when they were counted)
    uint64_t kept_thrown_away = 0;      // kept messages finally thrown away unsent (a reset: a jump, a new song, closing), each once
    // "Refused, other" (part of Not played): the messages really not played for another reason, each once: Stop/Pause refusals that
    // were not kept, kept messages finally thrown away, and unusable messages.
    uint64_t refused_other() const
    {
        const uint64_t lost_aborted = evbuf.aborted > aborted_kept ? evbuf.aborted - aborted_kept : 0;
        return lost_aborted + kept_thrown_away + evbuf.invalid;
    }
};

// (review P2-2): a System Exclusive message too long to hand over whole comes in pieces; only the first starts with F0,
// the later ones are bare data bytes. When a piece is dropped, the rest of that message is dropped too: Sonivox would otherwise read
// the bare data bytes with the last channel status (running status) and play random notes that are never released. One of these per
// place that drops, used by the one thread that hands messages on there (messages pass each place in order).
struct SysExPieces {
    static bool is_piece(const uint8_t* d, size_t n) { return n > 0 && (d[0] == 0xF0 || d[0] < 0x80); }
    static bool continues(const uint8_t* d, size_t n) { return n > 0 && d[0] < 0x80; }
    static bool ends(const uint8_t* d, size_t n) { return n > 0 && d[n - 1] == 0xF7; }
    bool skipping = false;
    // This message was dropped here: when it is a piece that does not end its System Exclusive message, the rest is dropped too.
    void dropped(const uint8_t* d, size_t n) { if (is_piece(d, n) && !ends(d, n)) skipping = true; }
    // Before handing a message on: true = drop it (a later piece of a message that already lost a piece here).
    bool skip(const uint8_t* d, size_t n)
    {
        if (n == 0 || d[0] >= 0xF8) return false;                 // a marker or a real-time byte: no part of any message
        if (!continues(d, n)) { skipping = false; return false; } // a status byte (F0 included) starts a new message
        if (!skipping) return false;
        if (ends(d, n)) skipping = false;                        // the last piece of the broken message
        return true;
    }
    void reset() { skipping = false; }
};

class SonivoxSynth {
public:
    // the standard build's rate and block; the build in use (mono and/or 16,000 Hz, chosen by init from the settings) gives
    // sample_rate() and block_frames(). The synth's output is always stereo (kChannels): a mono build's samples go to both channels.
    static const int kSampleRate = 22050;   // the standard build (-D_SAMPLE_RATE_22050)
    static const int kChannels = 2;
    static const size_t kDefaultRingBytes = 256u << 10;   // about 23,800 short messages: never the limit of the event buffer in front of it
    static const int kBlockFrames = 128;    // the standard build's frames per Render call (BUFFER_SIZE_IN_MONO_SAMPLES); also the largest
    int sample_rate() const { return rate_; }
    int block_frames() const { return block_; }
    // The table for these settings (all four come from the one standard build with its mono path).
    static const MIDIBN_SvLib* library_for(bool mono, bool rate16k);
    const MIDIBN_SvLib* library() const { return lib_; }

    // ring_bytes: size of the event queue (rounded up to a power of two; headers of 8 bytes per pushed chunk count too).
    explicit SonivoxSynth(size_t ring_bytes = kDefaultRingBytes);
    ~SonivoxSynth();
    SonivoxSynth(const SonivoxSynth&) = delete;
    SonivoxSynth& operator=(const SonivoxSynth&) = delete;

    // Starts Sonivox and opens its MIDI stream. False with a plain sentence in `error`.
    bool init(std::string& error);
    // Stops Sonivox. The audio must not be rendering any more (or render() must not be called again).
    void shutdown();
    bool is_ready() const { return ready_.load(std::memory_order_acquire); }
    // (audit). The owner of the audio output tells the synth whether the output is lost: `probe(context)` is
    // called from the sending thread before every message and must be cheap. While it returns true, Wait mode holds the message
    // (until the output is back, or Stop, Pause or a seek releases the waiting senders) and the Drop modes drop it and count it
    // in SynthStats::no_output_drops, never as "queue full". When the output returns after drops, every channel is silenced
    // first (all notes off, sustain pedal up) so no note stays stuck. nullptr = no probe.
    void set_output_probe(bool (*probe)(void*), void* context) { probe_context_.store(context); output_probe_.store(probe); }
    // a write the route refused because the synth was restarting (counted with the writes made while it was not running).
    void count_write_while_stopped() { not_running_writes_.fetch_add(1, std::memory_order_relaxed); }
    // Sonivox blocks rendered so far (cheap; the audio thread counts them). A watchdog compares it over time.
    uint64_t blocks_rendered_count() const { return blocks_rendered_.load(std::memory_order_relaxed); }
    // Blocks that took longer to make than they last so far (cheap; "Why the sound gapped" reads it beside the output's gaps).
    uint64_t slow_buffers_count() const { return slow_buffers_.load(std::memory_order_relaxed); }

    // ---- send side (one thread) ---------------------------------------------------------------------------------
    // Queues MIDI bytes for the render thread. Never blocks. False when the bytes were dropped (ring full, or the
    // synth is not ready); the counters say which.
    // `released` (if given) is set when the message was refused because Stop or Pause released the wait (Wait mode);
    // the caller then keeps it (and what follows) for later, so it is not treated as dropped (a System Exclusive piece does not
    // start the skipping of the rest of its message).
    bool push(const uint8_t* data, size_t length, bool* released = nullptr);
    // (review P1-2): the desktop outputs (Windows, Linux) hand over a live MIDI In message that joined their own event
    // buffer ("Live notes skip the song's queue" off). It goes in as push() does, but tagged live, as push_live does on the phone when
    // it joins: counted as a joined live message until the render thread writes it (to the live stream), so a later skipping live
    // message (push_live) waits behind it and a release never overtakes its own press. Only from the thread that calls push().
    bool push_joined_live(const uint8_t* data, size_t length);
    // no joined live message is waiting anywhere in this synth (the event buffer, the song queue): a live message
    // sent now through push_live skips. Any thread.
    bool joined_live_idle() const
    {
        return joined_live_.load(std::memory_order_acquire) <= 0 && joining_.load(std::memory_order_acquire) == 0;
    }
    // a run of short messages, each starting with a status byte (not F0, never a bare data byte), at the cost of one
    // push; every message is decided separately. Returns the number accepted.
    // `released_at` (if given): the run ends at the first message refused because Stop or Pause released the wait; it
    // receives that index (`count` when none), and that message and the rest are left to the caller to keep for later.
    size_t push_batch(const output::SynthEventBuffer::BatchMessage* msgs, size_t count, size_t* released_at = nullptr);
    // the caller threw away `n` messages it had kept after a Stop or Pause (see `released` above) without sending them
    // (a reset). Counted once each under SynthStats::kept_thrown_away. Same thread as push().
    void count_kept_thrown_away(uint64_t n) { if (n) kept_thrown_away_.fetch_add(n, std::memory_order_relaxed); }
    // The core's reset: bytes queued but not yet read by the render thread are skipped. Never blocks.
    void discard_pending();
    // Stop: a sender waiting for room in the event buffer (Wait mode) returns at once, "refused" and counted as aborted, instead of
    // after the 2 s limit. Pushes that would wait are refused for a short moment (kReleaseHoldMs) so the sender that is being
    // stopped cannot start waiting again; after that waiting works as before (the next Play). Any thread.
    void release_waiting_senders();
    // Playing resumes: a sender may wait again; the 100 ms hold of release_waiting_senders() is cancelled.
    void resume_waiting_senders();
    static const int kReleaseHoldMs = 100;

    // ---- render side (one thread) -------------------------------------------------------------------------------
    // Writes `frames` stereo frames (interleaved 16-bit, 2 * frames values) to `out`. Silence when not ready.
    void render(int16_t* out, size_t frames);

    // ---- settings ------------------------------------------------------------------------------------------------
    // Any thread. The settings object read by the render thread: the synth's own by default; the real route points it at
    // global_synth_settings() before init. Set it only while the synth is closed.
    SynthSettings& settings() { return *settings_; }
    void use_settings(SynthSettings* s) { settings_ = s ? s : &own_settings_; }
    // The voice maximum this Sonivox build was compiled with (MAX_SYNTH_VOICES).
    static int max_voices();
    // The Sonivox library version as reported by the library itself (a.b.c.d packed in four bytes).
    static uint32_t library_version();

    // Test hook: called inside render() while the render lock is held, once per call, before the work.
    void set_render_hook(std::function<void()> hook) { hook_ = std::move(hook); }

    SynthStats stats() const;
    // true while the output limiter is in force (set by the render thread when it applies the setting).
    const std::atomic<bool>* limiter_in_force() const { return &limiter_state_; }
    // Any thread: the clip counters and the clip level start again from zero (used by reset_meter()).
    void clear_clip();
    // only the two highest-level figures (clip level, limiter height) start again; the clipped and limited counts stay.
    void clear_peak_levels();
    // the volume changed in any way (slider, number box, reset, CLIP tap or hold): every meter statistic starts again from zero.
    // Any thread; a count added at the very moment may be lost.
    void reset_meter();
    // "Reset statistics" of the player: every counter and maximum the page shows starts again from zero (not the state: voices sounding,
    // the voice limit, the limiter). Any thread; a count added at the very moment may be lost.
    void reset_statistics();
    // the player's statistics reset (a seek, a new playback, Reset statistics): only the worst values (the
    // slowest call, the latest message, the longest hand-over, the most waiting, the highest levels) start again from zero. Any thread; a call finishing at that moment may be lost.
    void restart_worst_render();
    // The volume (percent) that brings a clip level (SynthStats::clip_level_milli) just under full scale: percent * 1000 / level,
    // times 0.97 for a margin, rounded down to a whole percent (the setting's step), at least 1. Unchanged when level <= 1000.
    static int volume_after_clip(int percent, uint32_t clip_level_milli);
    size_t ring_capacity() const { return queue_.capacity(); }
    // the longest piece of a live System Exclusive message handed over at once (half of one live queue record, so a
    // piece in Wait always finds room).
    size_t live_piece_limit() const { return live_.max_record_bytes() / 2; }
    // Buffered bytes not yet read, headers included (an estimate; send side).
    size_t pending_bytes() const;

    // ---- the internal queue's size and its "full" rule --------------------------------------------------
    // The size in force, in messages: how many overdue messages (time come, not yet taken by Sonivox) the synth tolerates. Any thread.
    size_t queue_limit() const { return queue_limit_.load(std::memory_order_acquire); }
    size_t pending_records() const { return queue_.pending_records(); }
    size_t count_overdue(int64_t block_start_us);   // render thread, render_lock_ held
    // tests only: every count_overdue also walks the whole line from the front, as before the running count, and counts
    // here every time the two differ (0 = the running count was always exact). Costly: never in a timing test.
    static inline bool verify_overdue_count_for_test_ = false;
    static inline std::atomic<uint64_t> overdue_count_mismatches_for_test_{0};
    // Byte ring for a size in messages (the ring is only the hard memory bound; the size counts overdue messages, not
    // messages scheduled ahead, so the ring must also hold a dense file flow waiting out the fixed delay: never under kMinRingBytes,
    // 128 KiB plus room for one longest System Exclusive message; the ring rounds that up to a power of two: really at least 256 KiB
    // (about 380,000 short messages: an 8-byte header and 3 bytes each); during a size change the new ring is allocated before the
    // old one is freed, so 8 MiB for a moment.
    static size_t ring_bytes_for(size_t messages) { return std::max<size_t>(messages * 16, min_ring_bytes_for_test_ ? min_ring_bytes_for_test_ : size_t(kMinRingBytes)) + kSysExRoom; }
    static constexpr size_t kMinRingBytes = 128u << 10;
    static inline size_t min_ring_bytes_for_test_ = 0;   // tests only: a smaller floor, so a test can fill the ring (0 = kMinRingBytes)
    void silence_all_channels_for_test() { silence_all_channels(); }   // tests only: the release of every note after a lost release
    // the desktop outputs' panic (Windows and Linux built-in Sonivox), from the thread that pushes: the same in-band
    // "release every note" marker as above, so its releases always take effect, in order, and are never dropped (see silence_at_marker).
    void release_every_note() { silence_all_channels(); }
    // the overdue backlog as the push side can judge it (any thread; atomics only, no lock). The audio thread publishes
    // the clock time of its last callback. While callbacks come on time the synth takes everything that is due, so nothing is
    // overdue: 0. When the last callback is older than the stall limit, the audio thread is really stalled and every waiting
    // message older than the overdue age (timed: the fixed delay plus one block; untimed: one callback plus one block) is overdue;
    // they are counted from the push times the push side recorded (a coarse history, one entry a millisecond). The push side
    // compares this with queue_limit(): Wait holds, the Drop modes drop; as soon as the synth catches up it is 0 again.
    size_t overdue_records() const;
    // The same, but only worked out when the queue holds more records than the size (it cannot be above the size otherwise).
    size_t overdue_beyond_size() const { return queue_.pending_records() > queue_limit() ? overdue_records() : 0; }
    // in the Drop modes the synth "cannot accept" more once it is behind and more than the size of messages wait, whether
    // the audio thread is stalled or merely slower than the sender (any thread; atomics only). The sender then applies the full-queue
    // rule (full_queue_verdict; the newest are dropped on the sender's side, "Drop the oldest" pushes and the audio thread
    // drops the oldest beyond the size before handing anything over), so the backlog stays at the size while the hand-over time limit
    // is cutting blocks (fable-report). Wait does not use it.
    // (review P2-1): "behind" is what the audio thread itself found in its last block (behind_: its hand-over was cut by the
    // time limit with due messages left, or the block began with messages overdue on the audio timeline), not a wall-clock guess from
    // the sender's side: one late audio call that the audio timeline absorbs, or messages merely waiting out the fixed delay, never
    // make it true. Once the synth is behind, every waiting message counts against the size (otherwise the messages pushed during the
    // last delay would all turn overdue at once beyond the size and the audio thread would have to drop them after all).
    bool backlog_full() const { return behind_.load(std::memory_order_acquire) && queue_.pending_records() > queue_limit(); }
    // (review P2-1): Wait's counterpart. While Wait's hand-over is cut by a time limit ("Keep each audio block on time", or
    // the measurement switch) and the audio thread found itself behind in its last block, more than the size waiting makes the sender
    // hold (the message stays in the event buffer; nothing is lost), as the Drop modes drop there. So the size means the same in Wait
    // as in the Drop modes. Plain Wait (no time limit) hands over everything due in every block and is unchanged.
    bool wait_backlog_full() const
    {
        return queue_rule() == static_cast<int>(output::WhenFull::Wait) && wait_behind_.load(std::memory_order_acquire) &&
               queue_.pending_records() > queue_limit();
    }
    // The sender's check: true when the rule in force drops this message on the sender's side now (Drop newest events and Drop but
    // keep note-offs, while backlog_full). The Drop-oldest modes always hand the message over (the audio thread drops the oldest),
    // so they skip the check (review P2-3 b); Wait never drops.
    bool sender_side_full() const
    {
        const int rule = queue_rule();
        return (rule == static_cast<int>(output::WhenFull::Drop) || rule == static_cast<int>(output::WhenFull::KeepNoteOffs)) && backlog_full();
    }
    // What the panel shows as "waiting now": the push side's figure during a stall, otherwise what the audio thread counted at the
    // start of its last block (it stays shown until the next block counts again, so a block that dropped messages still shows why).
    size_t overdue_shown() const;
    // Tests only: every byte handed to Sonivox is also appended here (render thread; set before init, read after the renders).
    void set_render_tap_for_test(std::vector<uint8_t>* tap) { render_tap_ = tap; }
    static const size_t kSysExRoom = 131072;
    // Applies settings().queue_messages if it differs from the size in force, at once (waiting messages are kept). The new memory is
    // allocated before any lock and only swapped under them. Not on the audio thread. True when the wanted size is in force.
    bool apply_queue_size();
    // What a message that finds the internal queue full gets, by the rule (output::WhenFull numbers): push it, drop it, or hold it
    // (it stays in the event buffer in front). "All notes off" and "all sound off" are never dropped; they and the releases in
    // "Drop but keep note-offs" go into the spare memory (held in front only when it is really full); Wait always holds; "Drop the oldest" pushes (the audio thread trims the oldest).
    enum class QueueVerdict { Push, Drop, Hold };
    static QueueVerdict full_queue_verdict(int when_full, const uint8_t* d, size_t n);
    // The rule in force (settings().queue_rule, or the event buffer's "when full").
    int queue_rule() const;
    // Counts one message dropped by the internal queue's rule (why: SynthStats::kDropFull, kDropOldest, kDropLate). Any thread.
    void count_queue_drop(int why, const uint8_t* d, size_t n);
    // the Windows outputs drop messages for a lost sound output on their own side (before their event buffer) and count
    // them here, under the same "no sound output" figure as Android's own drops.
    void count_no_output_drops(uint64_t n) { no_output_drops_.fetch_add(n, std::memory_order_relaxed); }
    static bool is_note_on(const uint8_t* d, size_t n) { return n >= 3 && (d[0] & 0xF0) == 0x90 && d[2] != 0; }
    static bool is_never_dropped(const uint8_t* d, size_t n) { return n >= 3 && (d[0] & 0xF0) == 0xB0 && (d[1] == 120 || d[1] == 123); }

    // ---- event timing (see "Timed events" in the draft; DD-239) -------------------------------------------------
    // true (default): every pushed chunk is stamped with the monotonic clock on arrival and applied at its exact place in the
    // audio, a fixed delay later (one callback by default), so note timing does not depend on the buffer size beyond one
    // Sonivox block (5.8 ms). false: the old behaviour (a chunk takes effect at the start of the next callback).
    // Set while the audio is stopped.
    void set_timed_events(bool on) { timed_ = on; }
    bool timed_events() const { return timed_; }
    // Fixed delay in frames; 0 (default) = one callback (the largest callback seen so far, at least one block).
    void set_event_delay_frames(int frames) { event_delay_frames_override_ = frames < 0 ? 0 : frames; }
    // Test hook: the clock (microseconds) used for arrival stamps and callback times. Set while the synth is closed.
    void set_time_source(std::function<uint64_t()> clock) { clock_ = std::move(clock); }
    // how the clock-to-sound mapping treats several callbacks made in one wake-up of the sound thread (Windows 9x
    // wakes every 62.5 ms and makes about 3 buffers at once). 0 = as before (default for now; an A/B test switch, hidden ini key
    // sonivox.burst_mapping), 1 = steady: the re-anchoring limit grows by the sound made in the largest wake-up, so the later
    // buffers of a burst no longer make the mapping jump up and back down, 2 = only the first callback of a wake-up moves the
    // mapping (comparison only). A callback that starts less than 2 ms after the previous one ended belongs to the same wake-up.
    void set_burst_mapping(int mode) { burst_mapping_ = mode < 0 || mode > 2 ? 0 : mode; }
    int burst_mapping() const { return burst_mapping_; }
    // the Drop modes' hand-over time limit per block (on by default; tests that render faster or slower than real time
    // and count every message may switch it off). Set before rendering.
    void set_handover_time_limit(bool on) { handover_time_limit_ = on; }
    // tests only: -1 (default) = "behind" is measured as in the product; 0 or 1 = forced off or on (the cheaper rule for choosing the voice to cut).
    void set_behind_for_test(int forced) { behind_forced_ = forced; }
    // (review P2-2), tests only: the clock (nanoseconds) the hand-over time limit reads instead of the steady clock (the
    // callback's start, the mixing time of a block, the deadline), so a test decides where a block is cut whatever the machine's
    // speed. Set before rendering; empty = the steady clock.
    void set_handover_clock_for_test(std::function<int64_t()> clock) { handover_clock_ = std::move(clock); }
    // tests only: a call's whole time (what the automatic voice limit and the overload relief see) also comes from that clock.
    void set_call_time_from_handover_clock_for_test(bool on) { call_time_from_clock_ = on; }
    // tests only: how late each note start was handed over, in microseconds (timed events).
    void set_late_tap_for_test(std::vector<int32_t>* tap) { late_tap_ = tap; }
    // (project decision), measurements only: apply
    // the hand-over time limit in Wait too (nothing is dropped; what is left waits for the next block). Not a user setting; off.
    void set_wait_time_limit_for_test(bool on) { wait_time_limit_ = on; wait_limit_counts_mix_ = false; test_pins_wait_limit_ = true; }
    // (project decision, option A), measurements only: the Wait time limit "counting the mixing time": each
    // block of Wait hands messages over only while (the hand-over time so far in this block + the mixing time measured on the
    // previous block) still fits in the block's own length. 0 = off, 1 = on as above (set_wait_time_limit_for_test), 2 = this.
    void set_wait_time_limit_mode_for_test(int mode) { wait_time_limit_ = mode != 0; wait_limit_counts_mix_ = mode == 2; test_pins_wait_limit_ = true; }
    // (the user's question a test switch of the debug builds): how many messages every block always
    // hands over before the time budget counting the mixing time is first looked at: 1, 2, 4 or 8 (the default). Other values
    // are brought to the nearest of those. On Android the debug test switch debug.midibn.wait_floor sets it (poll_test_switches).
    static int wait_floor_choice(int n) { return n <= 1 ? 1 : (n <= 2 ? 2 : (n <= 4 ? 4 : 8)); }
    void set_wait_floor_for_test(int n) { wait_floor_ = wait_floor_choice(n); test_pins_wait_floor_ = true; }
    int wait_floor() const { return wait_floor_; }
    // tests only: called while a block mixes (between the two readings of the hand-over clock that measure the mixing),
    // so a test can make mixing "cost" time on its own clock. Empty = nothing. Set before rendering.
    void set_mix_cost_for_test(std::function<void()> f) { mix_cost_for_test_ = std::move(f); }
    // (the user's requests), an experiment, not a user setting (off): "render time becomes an
    // additional wait cause". In Wait only, for the song's messages only (never live MIDI In), the sender is held before the event
    // buffer while the mixing time of a block is near `target_percent` of the block length, so new notes start only as fast as the
    // phone can mix them; nothing is dropped, nothing reordered, no voice is cut. offs_never_wait (sub-toggle A): only a note start
    // can make the song wait (false: any message may). stuck (sub-toggle B, when the notes already sounding leave no room on their
    // own): 0 = let the song continue, 1 = keep waiting (up to the Wait limit), 2 = wait while it helps (while the load falls).
    // On Android the same switch comes from the adb properties debug.midibn.render_wait* (poll_test_switches). Any thread.
    void set_render_wait_for_test(bool on, bool offs_never_wait = true, int stuck = 2, int target_percent = 70)
    {
        rw_offs_.store(offs_never_wait); rw_stuck_.store(stuck < 0 || stuck > 2 ? 2 : stuck);
        rw_target_.store(target_percent < 30 ? 30 : (target_percent > 95 ? 95 : target_percent)); rw_on_.store(on);
    }
    // Tests and measuring programs only: the Sonivox instance (EAS_DATA_HANDLE), for its MIDIBN_ read functions.
    void* eas_for_test() const { return eas_; }
    // Tests only: a fixed mixing cost per voice (nanoseconds) instead of the learned one (0 = learn). Set before rendering.
    void set_render_wait_cost_for_test(int64_t cost_ns) { rw_fixed_cost_ns_ = cost_ns; }

    // ---- overload governor (DD-260) ---------------------------------------------------------------------
    // When the buffers take more than 80 % of the real time they make (added up over the last 50 ms of sound), the synth is
    // overloaded once the sound also falls behind or messages wait past their time. The governor then mutes, buffer by buffer, voices that are
    // already in their release (the note was let go; only the fade-out is left), the quietest first, up to an eighth of the
    // sounding voices per buffer, until the sound is in time again and that load is below 80 %; a buffer that itself took under 60 % of its time sheds nothing.
    // Sounding notes are never touched. Everything it does is
    // counted (SynthStats::voices_shed, governor_buffers, governor_active). Not overloaded = it does nothing, the audio is
    // identical to a synth without it. Default off here (the offline tests pull audio faster than real time and must stay
    // repeatable); the real route turns it on (sonivox_route_target.cpp). Set while the audio is stopped.
    // it also forgets the load measured so far. Before, the relief switched off while it worked stayed "working now", and
    // switched on again it muted fading notes at the first slow call, without an overload.
    void set_overload_governor(bool on) { governor_ = on; governor_stop(); }
    bool overload_governor() const { return governor_; }
    // Test hook: each call's load (render time / audio time) that is used instead of the measured one (negative = measure).
    // Lets a test force the governor on without depending on the speed of the machine.
    void set_load_override(double load) { load_override_ = load; }

private:
    void apply_settings();          // render thread, render_lock_ held: pushes changed settings into Sonivox
    void apply_gain(int16_t* out, size_t frames);
    void update_meter(const int16_t* out, size_t frames, size_t clipped, double real_peak, double real_clip);   // heights: 16-bit scale, 32768 = full scale, before any saturation

    TimedEventQueue queue_;                           // event buffer's consumer -> audio thread: timestamped chunks of MIDI bytes
    // the live MIDI In queue (skip mode), second Sonivox stream (shares the synth), counters, switch safety.
    TimedEventQueue live_{16384};
    std::mutex live_push_lock_;
    void* live_stream_ = nullptr;                     // EAS_HANDLE, opened on the same synth as stream_
    std::atomic<uint64_t> live_drops_{0}, live_waits_{0};
    std::atomic<int64_t> joined_live_{0};             // joined live records still in the event buffer or the song queue
    std::atomic<int> joining_{0};                     // push_live calls inside the join path now
    std::atomic<bool> live_lost_release_{false};      // a live release could not be queued: the render thread silences all channels
    std::atomic<int64_t> live_lost_since_ms_{0};      // when the live path first saw the sound output lost (0 = not lost); its 2 s count from here
    uint64_t evicted_records_seen_ = 0;               // render thread: SynthEventBuffer::evicted_live_records() last seen
    uint64_t discarded_records_seen_ = 0;             // render thread: SynthEventBuffer::discarded_live_records() last seen
    uint64_t queue_discarded_seen_ = 0;               // render thread: queue_.discarded_live_records() last seen
    void dec_joined_live(int64_t n);                  // never below zero
    uint64_t evicted_seen_ = 0;                       // render thread: SynthEventBuffer::evicted_live_releases() last seen
    int64_t heal_seen_ = 0;                           // render thread (heal_joined_live)
    bool push_live_join(const uint8_t* data, size_t length);
    bool push_live_skip(const uint8_t* data, size_t length);
    bool push_tagged(const uint8_t* data, size_t length, uint32_t source, bool* released = nullptr);   // push() and push_joined_live() (source 1 = live)
    void drain_live(void);                            // render thread: the live queue into live_stream_
    void heal_joined_live();                          // render thread
    // ---- the event buffer in front of queue_ ----
    // push() (engine thread) -> stage_ (the event buffer) -> [its event thread, or the render thread at the start of each render()
    // when the intake is "once per audio block"] -> queue_ -> render thread. queue_ has one producer at a time (the stage's consumer),
    // plus push_live() (join mode) under queue_push_lock_ (held for one push only).
    output::SynthEventStage stage_;                   // the event buffer and its consumer (the common code of the desktop synths)
    std::mutex queue_push_lock_;
    std::mutex ev_config_lock_;                       // engine thread / init: applying the event buffer settings
    std::atomic<bool> release_pending_{false};        // release_waiting_senders() was called: the event buffer's waits stay aborted until push() resumes them
    std::atomic<int64_t> release_ms_{0};              // steady-clock milliseconds of that call
    uint32_t ev_applied_version_ = 0xFFFFFFFFu;
    void sync_event_settings(bool force);
    bool deliver_event(const output::BufferedEvent& ev);
    // the internal queue's size in messages and its drop counts.
    std::atomic<size_t> queue_limit_{0};
    std::atomic<uint32_t> queue_peak_{0};
    std::atomic<uint64_t> queue_drops_[3][3];
    std::mutex queue_size_lock_;                      // one apply_queue_size() at a time
    std::atomic<size_t> overdue_{0};                  // what the audio thread counted at the start of its last block (see overdue_shown())
    std::atomic<int64_t> last_block_us_{0};           // clock time of the audio thread's last callback (0 = none yet)
    std::atomic<int64_t> stall_us_{30000};            // a gap since the last callback above this is a real stall
    std::atomic<int64_t> overdue_age_us_{0};          // when stalled, a waiting message older than this is overdue
    std::atomic<uint64_t> push_total_{0};             // records put into the timed queue, ever
    static constexpr size_t kPushHistory = 512;       // entries of the push history (one a millisecond, so half a second)
    std::atomic<int64_t> hist_time_[kPushHistory];    // clock time of the entry
    std::atomic<uint64_t> hist_total_[kPushHistory];  // push_total_ at the end of that millisecond
    std::atomic<uint32_t> hist_index_{0};
    void note_pushed(int64_t time_us);                // under queue_push_lock_, after a successful push
    // (review P2-2): System Exclusive pieces after a dropped one are dropped too, at each place that drops: the sender
    // (event buffer refusals; push()), the take (the full internal queue; deliver_event, under queue_push_lock_) and the audio
    // thread (Drop the oldest, the lateness limit). The audio thread also never hands Sonivox a piece whose start it did not hand
    // over (sysex_open_: Sonivox is inside a System Exclusive message that we started), whatever dropped the start.
    SysExPieces send_pieces_, take_pieces_, render_pieces_;
    bool sysex_open_ = false;
    bool render_skips_piece(const uint8_t* head, size_t n, size_t length, bool live, bool from_live_queue, const uint8_t* whole = nullptr);   // render thread: drop this record?
    void note_render_drop(const uint8_t* head, size_t length, bool live, bool from_live_queue);
    // the live stream has its own piece-safety state at each of the three places (send, take, render).
    SysExPieces live_send_pieces_, live_take_pieces_, live_render_pieces_;
    bool live_sysex_open_ = false;
    std::mutex live_piece_lock_;
    bool push_live_routed(const uint8_t* data, size_t length);
    std::atomic<bool> ready_;

    // Timed events (render thread, render_lock_ held, except the settings). The audio is made in blocks of kBlockFrames. A chunk
    // is applied before the block that is nearest to its place in the audio: place = arrival time (on the monotonic clock) mapped
    // to audio time + a fixed delay. The mapping is the audio position minus the clock time at the start of a callback, kept at
    // the largest value seen (a late callback does not move it) and re-anchored after a stall.
    bool timed_ = true;
    int event_delay_frames_override_ = 0;     // 0 = one callback (the largest seen); tests may fix it
    std::function<uint64_t()> clock_;         // microseconds; empty = std::chrono::steady_clock
    uint64_t out_frames_ = 0;                 // frames handed to the sink since init
    uint64_t block_index_ = 0;                // next Sonivox block to start (its first frame is block_index_ * kBlockFrames)
    bool anchored_ = false;
    int64_t offset_us_ = 0;                   // audio time (us) minus clock time (us)
    midibn::smooth::SmoothLag smooth_lag_;    // render thread only (apply_due_events)
public:
    // the catch-up's figures (render thread's copy; read after the sound stopped, or approximately while playing)
    midibn::smooth::SmoothLag smooth_lag() const { return smooth_lag_; }
private:
    int64_t first_callback_us_ = 0;           // clock time of the first callback: chunks older than this are not "late"
    int64_t callback_us_ = 0;                 // clock time of the callback being rendered
    int64_t callback_len_us_ = 0;             // its length
    int burst_mapping_ = 0;                   // (set_burst_mapping)
    int64_t prev_end_us_ = -1;                // clock time the previous callback ended (-1: none yet)
    int64_t wake_audio_us_ = 0;               // sound made so far in the current wake-up
    int64_t max_wake_audio_us_ = 0;           // the most sound made in one wake-up since the mapping was anchored
    bool wake_counted_ = false;               // the current wake-up counts for max_wake_audio_us_ (not the first fill)
    // the hand-over time limit of the Drop modes (render thread). The callback's steady-clock start, the steady-clock
    // moment by which the whole callback should be done, and the mixing time of one block (smoothed). See apply_due_events.
    int64_t callback_start_ns_ = 0;
    int64_t callback_end_ns_ = 0;
    int64_t mix_ns_avg_ = 0;
    size_t blocks_left_ = 0;                  // blocks still to render in this callback (this one included)
    bool handover_time_limit_ = true;       // tests: false = the hand-over never stops at the time limit (set_handover_time_limit)
    bool wait_time_limit_ = false;          // measurements only: the time limit in Wait too (set_wait_time_limit_for_test)
    bool wait_limit_counts_mix_ = false;    // with wait_time_limit_, the per-block budget counting the previous block's mixing
    int64_t last_mix_ns_ = 0;               // the mixing time measured on the last block rendered (0 = none measured yet)
    // "behind" for the cheaper rule for choosing the voice to cut: hand-over plus mixing time of the last kBehindWindow
    // blocks (about 0.1 s of sound) above their length, AND a voice was cut in those blocks (every voice busy). Render thread only.
    static const int kBehindWindow = 17;
    int64_t behind_ns_[kBehindWindow] = {0};
    int64_t behind_sum_ns_ = 0;
    uint32_t behind_stolen_[kBehindWindow] = {0};
    uint32_t behind_stolen_prev_ = 0;
    uint32_t behind_pos_ = 0;
    int behind_forced_ = -1;                // tests only (set_behind_for_test)
    // Tests only: a value set by a *_for_test setter is not overwritten by the periodic look at the Android test switches
    // (properties, the app Test switches screen): a test must not depend on what a phone has left set. Never set by the product.
    bool test_pins_wait_limit_ = false;
    bool test_pins_wait_floor_ = false;
    int wait_floor_ = 8;                    // messages every block always hands over under the mixing budget (1, 2, 4, 8)
    bool floor_logged_ = false;             // the test switch debug.midibn.wait_floor was written to the log
    std::function<void()> mix_cost_for_test_;   // tests only (set_mix_cost_for_test)
    uint32_t switch_poll_calls_ = 0;        // callbacks until the next look at the Android test switch (poll_test_switches)
    bool switch_logged_ = false;
    bool switch_from_app_ = false;          // the last state came from the app's Test switches screen (not from the adb property)
    void poll_test_switches();              // render thread: the property debug.midibn.wait_limit (Android only)
    bool call_time_from_clock_ = false;         // tests only
    std::vector<int32_t>* late_tap_ = nullptr;  // tests only
    std::function<int64_t()> handover_clock_;   // tests only (set_handover_clock_for_test); empty = the steady clock
    int64_t limit_clock_ns() const;           // the clock the time limit reads
    std::atomic<uint64_t> handover_cut_blocks_{0};   // blocks whose hand-over stopped at the time limit (the rest waited for the next block)
    std::atomic<bool> behind_{false};         // the audio thread's verdict after its last block (see backlog_full)
    std::atomic<bool> wait_behind_{false};    // the same, only for Wait with its hand-over time-limited (see wait_backlog_full)
    // (review P1-1): count_overdue's walk, kept from block to block (render thread). The overdue records are a run at the
    // front of the timed queue: count_overdue walks on only over the records that became overdue since the last block. The count of
    // overdue records = ov_counted_ (overdue records walked since the last restart) - ov_taken_ (of those, taken from the front since).
    uint64_t ov_pos_ = 0, ov_number_ = 0;     // the first record not yet walked (queue position and record number)
    uint64_t ov_counted_ = 0, ov_taken_ = 0;
    uint64_t ov_skips_ = 0;                   // queue_.skip_count() at the last restart
    int64_t ov_limit_ = 0;                    // the last walk's limit: a record stamped before it (and not before the first callback) is overdue
    int64_t ov_first_ = 0;                    // first_callback_us_ at the last restart
    bool ov_timed_ = true, ov_valid_ = false;
    // the catch-up's lag at the start of this block (render thread; 0 while the catch-up is off). A timed record the
    // catch-up has moved later on purpose is measured against its moved place: is_overdue_ts and count_overdue add it.
    int64_t ov_lag_us_ = 0;
    // Where the walk stood after each of the last kOvMarks blocks: when the limit moves back (the audio timeline's anchor moved forward,
    // or the fixed delay grew), the walk goes back to the newest mark whose limit is not above the new one, instead of to the front.
    struct OvMark { uint64_t pos, number, counted; int64_t limit; };
    static constexpr size_t kOvMarks = 64;
    OvMark ov_marks_[kOvMarks] = {};
    size_t ov_mark_next_ = 0, ov_mark_count_ = 0;
    void note_taken(uint32_t ts32);           // render thread: the front record is being taken (handed over or dropped)
    // ---- render wait (set_render_wait_for_test) ----
    std::atomic<bool> rw_on_{false}, rw_offs_{true};
    std::atomic<int> rw_stuck_{2}, rw_target_{70};
    bool rw_logged_ = false;                  // render thread: the switch state was written to the log
    bool rw_from_app_ = false;                // render thread: the last state came from the app's Test switches screen
    void poll_render_wait_switches();         // render thread (Android): the four properties
    // Audio thread -> sender (published once per callback, lock-free).
    std::atomic<uint64_t> rw_applied_{0};     // song note starts handed to Sonivox (render thread; counted always)
    std::atomic<int64_t> rw_limit_{0};        // the sender may put note starts into the event buffer while its count is below this
    std::atomic<int64_t> rw_room_{0};         // note starts the sounding voices leave room for (<= 0: they cost too much on their own)
    std::atomic<int64_t> rw_load_ns_{0}, rw_cost_pub_ns_{0};
    std::atomic<uint32_t> rw_voices_{0};
    std::atomic<uint64_t> rw_seq_{0};         // callbacks published (0 = nothing yet: the gate is open)
    int64_t rw_base_ns_ = 0, rw_cost_ns_ = 15000; // render thread: learned mixing time with no voices, and per voice
    uint32_t rw_silent_calls_ = 0;            // render thread: callbacks in a row with no voice (the base is learned after 16)
    int64_t rw_fixed_cost_ns_ = 0;            // tests (set_render_wait_cost_for_test)
    void publish_render_wait(uint32_t voices); // render thread, after a callback
    // Sender side (the one sending thread).
    std::atomic<uint64_t> rw_admitted_{0};
    bool rw_continuing_ = false;              // the song goes on past costly notes until the load is back under the target
    std::atomic<uint64_t> rw_holds_{0}, rw_held_us_{0}, rw_longest_us_{0}, rw_gave_up_{0}, rw_continued_{0}, rw_released_{0};
    std::atomic<uint64_t> aborted_kept_{0}, kept_thrown_away_{0};   // (see SynthStats::refused_other)
    int64_t rw_log_ms_ = 0;                   // when the sender last wrote its summary (Android)
    uint64_t rw_log_holds_ = 0, rw_log_held_us_ = 0, rw_log_longest_us_ = 0;
    bool render_gate_active() const;
    bool rw_needs_check(const uint8_t* d, size_t n) const;
    bool rw_blocks(const uint8_t* d, size_t n, uint64_t admitted);   // true: this message must wait now
    bool render_gate_wait(const uint8_t* d, size_t n);               // waits; false = released by Stop/Pause/seek (refuse it)
    void rw_note_pushed(const uint8_t* d, size_t n) { if (is_note_on(d, n)) rw_admitted_.store(rw_admitted_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
    // the sender's count, never below the note starts already handed to Sonivox (a note start can reach Sonivox
    // without passing rw_note_pushed, e.g. on the lost-output path); below it, the room would look larger by the difference.
    uint64_t rw_admitted_now()
    {
        const uint64_t applied = rw_applied_.load(std::memory_order_acquire);
        uint64_t admitted = rw_admitted_.load(std::memory_order_relaxed);
        if (admitted < applied) { admitted = applied; rw_admitted_.store(applied, std::memory_order_relaxed); }
        return admitted;
    }
    void rw_log_summary(bool force);
    size_t overdue_estimate() const;          // overdue_records() without the stall condition
    std::vector<uint8_t>* render_tap_ = nullptr;   // tests only
    bool is_overdue_ts(uint32_t ts32, int64_t block_start_us) const;   // render thread: a waiting record's stamp says overdue (see count_overdue)
    size_t max_callback_frames_ = 0;
    int64_t delay_us_ = 0;
    std::atomic<uint64_t> late_events_, late_max_us_;
    midibn::LateNow late_now_;
    std::atomic<uint32_t> event_delay_us_stat_;
    // Overload governor (render thread, except the atomics which stats() reads).
    bool governor_ = false;
    double load_override_ = -1.0;
    bool governor_active_ = false;
    // the load is the calls' render time over their sound time, added up over the last kGovernorWindowNs of sound
    // (a sliding window of the most recent calls), not a per-call average. The old average (0.6 old + 0.4 new per call) passed 80 %
    // after one 300 % call of 5.8 ms; on the Sony it shed 13,962 voices in 28 buffers around one 111.7 % block while the render
    // time averaged about 20 % (project decision of 12-13). 50 ms is my judgement: with the other calls at 20 %, one
    // 5.8 ms call must take over 5x its time to reach 80 %, while a steady 150 % reaches it after about 23 ms of sound (4 calls)
    // and 300 % after about 11 ms (2 calls), against 2 and 1 calls before. No decision until the window is full.
    static const int64_t kGovernorWindowNs = 50000000;
    static const int kGovernorRing = 64;      // calls kept; at the smallest calls (under 0.8 ms) the window is shorter
    struct GovernorCall { int64_t busy_ns, len_ns; };
    GovernorCall gov_ring_[kGovernorRing] = {};
    int gov_first_ = 0, gov_count_ = 0;
    int64_t gov_busy_ns_ = 0, gov_len_ns_ = 0;
    int64_t gov_behind_ns_ = 0;   // what the calls took longer than their sound and later calls have not made up for yet
    static const int64_t kGovernorBehindMostNs = 50000000;   // at most this: an output that ran dry has no more to make up for
    void governor_window_reset() { gov_first_ = gov_count_ = 0; gov_busy_ns_ = gov_len_ns_ = gov_behind_ns_ = 0; }
    std::atomic<uint64_t> voices_shed_{0}, governor_buffers_{0};
    std::atomic<bool> governor_state_{false};
    void governor_stop() { governor_active_ = false; governor_state_.store(false, std::memory_order_relaxed); governor_window_reset(); }
    // no block asked for during this long (the playback device is gone, the PC slept): the load before it says nothing any
    // more. An output's own buffer is at most half a second. 1 s is my judgement.
    static const int64_t kGovernorGapUs = 1000000;
    // "Automatic voice limit" (render thread, except the atomics).
    midibn::AutoVoiceCap auto_cap_;
    bool auto_cap_was_on_ = false;
    // what the voices left no time for in this call, for the rule (midibn::AutoVoiceCap::Held). Render thread, only while the box is on.
    midibn::AutoVoiceCap::Held held_;
    int64_t held_msgs_ = 0;                          // messages newly held back or dropped since the last call (below 0: caught up)
    size_t held_overdue_seen_ = 0;                   // the overdue count of the last block
    uint64_t held_drops_seen_ = 0;                   // the messages dropped for want of time or room, as counted then
    int64_t hand_ns_sum_ = 0, hand_n_sum_ = 0;       // the measured time of handing messages over, and how many (older ones fade)
    void held_restart() { held_ = midibn::AutoVoiceCap::Held(); held_msgs_ = 0; held_overdue_seen_ = 0; held_drops_seen_ = queue_dropped_total(); hand_ns_sum_ = hand_n_sum_ = 0; }
    uint64_t queue_dropped_total() const { return queue_drops_[0][SynthStats::kAll].load(std::memory_order_relaxed) + queue_drops_[1][SynthStats::kAll].load(std::memory_order_relaxed) + queue_drops_[2][SynthStats::kAll].load(std::memory_order_relaxed); }
    std::atomic<bool> auto_cap_restart_{false};      // a Stop, jump or new song reached the synth: start again from the user's limit
    std::atomic<uint64_t> auto_cap_steps_{0}, auto_cap_lowered_{0};   // steps taken (tests: 0 while off) and lowerings
    void apply_voice_limit(void* data);   // render thread: the voice limit in force (the user's, or the automatic one)
    void run_auto_voices(uint64_t render_us, uint64_t budget_us, uint32_t sounding_voices);
    // (the user's measured up to 5.2 ms of a 5.8 ms block for growing the voice tables on the
    // render thread when the limit was raised while playing): the render thread applies a new limit at once WITHOUT growing the
    // tables (SetStreamPolyphonyKeepRoom) and asks this worker for room for twice the limit (as SetStreamPolyphony reserves). The
    // worker allocates and sets it up (PrepareVoiceRoom); the render thread adopts it at the start of a later call (copies the tables
    // in use into it and switches, AdoptVoiceRoom) and the worker frees the old tables. Until then a note that needs a voice past the
    // room grows the tables itself, as before, so the sound never depends on when the room arrives. The render thread only ever
    // try_locks room_lock_ (the worker holds it just to hand a pointer over), so it never waits for the worker.
    void service_voice_room(void* data);   // render thread, render_lock_ held, from apply_voice_limit
    void voice_room_loop();                // the worker thread
    void start_voice_room_worker();        // init (never the render thread)
    void stop_voice_room_worker();         // the destructor
    std::thread room_thread_;
    std::mutex room_lock_;
    std::condition_variable room_cv_;
    bool room_stop_ = false;                                                    // room_lock_
    int room_want_ = 0;  const MIDIBN_SvLib* room_want_lib_ = nullptr;          // room_lock_: a request (voices), for this build
    void* room_ready_ = nullptr;  const MIDIBN_SvLib* room_ready_lib_ = nullptr;  // room_lock_: prepared, not yet adopted
    void* room_free_ = nullptr;  const MIDIBN_SvLib* room_free_lib_ = nullptr;    // room_lock_: adopted (holds the old tables) or unused
    bool room_failed_ = false;                                                  // room_lock_: the last request ran out of memory
    bool room_worker_ok_ = false;   // the worker is running (set before any render can see it; if it could not start, notes grow the tables as before)
    bool room_out_ = false;         // render thread: a request is with the worker
    EAS_I32 room_cap_ = 0;          // render thread: the tables' room as last read (0 = read it again)
    int room_asked_ = 0;            // render thread: the voices of the last request
    int room_gave_up_ = 0;          // render thread: a request that ran out of memory (not asked again until the limit changes)
    std::atomic<uint32_t> room_adopted_{0};   // rooms adopted (tests)
public:
    uint64_t auto_cap_steps_for_test() const { return auto_cap_steps_.load(); }
    // tests only: the room in the voice tables now (0 before init), and how many rooms the worker made were adopted.
    int voice_room_for_test();
    uint32_t voice_rooms_adopted_for_test() const { return room_adopted_.load(); }
private:
    void run_governor(uint64_t render_us, uint64_t budget_us, uint32_t sounding_voices);
    uint64_t now_us() const;
    int64_t expand_ts(uint32_t ts32, int64_t now) const;
    // Hands to Sonivox every chunk whose place is before `block_start_us + half a block` (all of them when not timed).
    void apply_due_events(int64_t block_start_us);
#ifdef MIDIBN_WIN98_BUILD
public:
    // Windows 98 timing log (trial 8): per timed note-on, where it was played against its place (microseconds, rendered
    // minus intended; about +-2.9 ms is the block rounding). Render thread only: filled in apply_due_events, taken by the output's
    // render callback on the same thread after render() returns.
    struct W98NoteTiming {
        uint32_t notes = 0, late = 0;
        int64_t err_min_us = 0, err_max_us = 0, err_sum_us = 0;
    };
    W98NoteTiming take_w98_note_timing() { const W98NoteTiming t = w98_notes_; w98_notes_ = W98NoteTiming(); return t; }
    int64_t w98_offset_us() const { return offset_us_; }
    uint64_t w98_held_back_blocks() const { return handover_cut_blocks_.load(std::memory_order_relaxed); }   // timing log
    int64_t w98_delay_us() const { return delay_us_; }
private:
    W98NoteTiming w98_notes_;
#endif
    // Limiter and counters
    bool limiter_applied_ = false;
    // Sonivox's five counters (cut-off notes, notes not started, three of program changes) as last read, and what is shown:
    // added up in 64 bits since the last reset; the program changes also only since the synth or a sound bank was set up.
    uint32_t counter_seen_[5] = {0, 0, 0, 0, 0};
    uint64_t counter_total_[5] = {0, 0, 0, 0, 0};
    std::atomic<bool> counters_restart_{false};   // reset_statistics asks; read_counters (sound thread) starts them again
    std::atomic<uint64_t> limited_blocks_, notes_stolen_, notes_dropped_, dls_missing_, bank_fallbacks_, no_instrument_;
    std::atomic<uint32_t> peak_voices_;
    std::atomic<bool> limiter_state_;
    void read_counters();   // the library counts since it opened; shown is what came since the last reset or bank
    void rebase_counters();

    std::mutex render_lock_;
    void* eas_ = nullptr;          // EAS_DATA_HANDLE
    void* stream_ = nullptr;       // EAS_HANDLE
    std::vector<int16_t> carry_;   // one block, for buffers that are not a multiple of the block size
    std::vector<int16_t> mono_buf_;   // one block of a mono build, then spread to both channels
    const MIDIBN_SvLib* lib_ = &midibn_sv_lib_std;   // the library build in use (chosen by init)
    int rate_ = kSampleRate, block_ = kBlockFrames;
    size_t carry_pos_ = 0, carry_len_ = 0;                 // frames
    std::vector<uint8_t> scratch_;
    std::function<void()> hook_;

    SynthSettings own_settings_;
    SynthSettings* settings_ = &own_settings_;
    uint32_t applied_version_ = 0;     // render thread: settings version last applied (0 = nothing applied yet)
    int applied_voices_ = 0;
    int applied_same_key_ = -1;        // -1 = not applied to this Sonivox instance yet
    // Volume. The user's percent is split into Sonivox's own master volume (before its final saturation, 1 dB steps, so a
    // lower volume gives headroom) and a small remaining gain on the finished buffer (ramped, so no click and exact silence at
    // 0 percent). Total gain = gain_ * 10^((master_applied_ - 90) / 20).
    int master_applied_ = 90;          // Sonivox master volume now in effect (90 = the library's default after EAS_Init)
    float gain_ = 1.0f;                // render thread: the output gain reached so far (ramps to gain_target_)
    float gain_target_ = 1.0f;
    uint32_t applied_dls_gen_ = 0xFFFFFFFFu;   // DLS bank generation installed in Sonivox (0xFFFFFFFF = none looked at yet)
    // Optional diagnostic log (Android only, off unless the file files/synthlog exists in the app's data folder): one logcat line
    // about every two seconds of audio with the real MIDI rate, render time per buffer and late buffers. Render thread only.
    bool log_enabled_ = false;
    uint64_t log_buffers_ = 0, log_late_ = 0, log_us_ = 0, log_max_us_ = 0, log_bytes_ = 0, log_drain_us_ = 0, log_eas_us_ = 0;
    void log_window(uint64_t render_us, uint64_t budget_us);
    std::atomic<uint32_t> peak_hold_;
    std::atomic<bool> limiter_rebase_{false};   // reset_meter(): the render thread takes Sonivox limiter total as the new zero
    uint64_t limiter_base_ = 0;                 // render thread only
    std::atomic<uint64_t> clipped_buffers_, clipped_samples_;
    bool reverb_wet_pending_ = false;  // re-apply the wet level after the next block: a preset change resets it inside Sonivox
    int reverb_amount_ = 85;
    std::atomic<uint32_t> voices_;

    std::atomic<uint64_t> bytes_in_, overflow_writes_, overflow_bytes_, not_running_writes_;
    std::atomic<uint64_t> no_output_drops_{0};                    //
    std::atomic<bool (*)(void*)> output_probe_{nullptr};          //
    std::atomic<void*> probe_context_{nullptr};
    std::atomic<bool> silence_after_loss_{false};                 // fallback only (no marker slot was free): silence all channels when the sound is back
    // the newest thing pushed into the event buffer is a "release every note" marker (cleared before any other push),
    // so a later drop while the sound is lost needs no second marker.
    std::atomic<bool> panic_is_newest_{false};
    void before_push() { if (panic_is_newest_.load(std::memory_order_relaxed)) panic_is_newest_.store(false); }
    void release_after_lost_drop();                               // see sonivox_synth.cpp
    enum class LostVerdict { Carry, Handled, Drop, DropMode };   // Carry: push as usual; Handled: not sent, nothing counted; Drop: drop and count; DropMode: drop all but releases
    // the sending threads, (see the .cpp); release_fits: false when a release finds the event buffer full
    LostVerdict lost_gate(bool live, bool releases_only, bool release_fits = true);
    static bool passes_when_lost(const uint8_t* d, size_t n);
    bool output_is_lost() const;
    void drop_for_lost_output(size_t count);
    bool lost_release_finds_no_room(size_t length);              // see sonivox_synth.cpp
    void silence_at_marker();                                     // the event consumer's side of silence_all_channels
    // channels whose release (silence_at_marker) the full timed queue could not take yet (0..16, the last ones; one
    // record per channel: all notes off, then sustain up). Written under queue_push_lock_; read without it only as a hint (render thread's retry).
    std::atomic<uint32_t> silence_owed_{0};
    bool push_owed_silence_locked();                              // under queue_push_lock_: true when nothing is owed any more
    void silence_all_channels();                                 // sending thread: all notes off + sustain up on every channel, in order
    std::atomic<uint64_t> bytes_rendered_, blocks_rendered_, slow_buffers_, max_render_us_, max_render_permille_, render_errors_;
    std::atomic<uint64_t> drain_us_, eas_us_, max_drain_us_, render_us_total_, render_calls_;
    std::atomic<uint32_t> clip_level_milli_, limit_level_milli_, voice_limit_applied_, same_key_applied_;
    std::atomic<uint64_t> ceiling_hits_{0};          // see Stats
    std::atomic<uint32_t> gain_swing_centi_db_{0};
    uint64_t limiter_seen_ = 0;   // render thread: Sonivox limiter block total at the end of the last buffer

public:
    // (live MIDI In sender thread): with settings().live_skips_queue (default) the chunk goes into the live queue and is
    // written to Sonivox at the start of the next block, whatever the song queue holds (never waits for the fixed delay). Otherwise
    // it joins the song queue (push path, tagged live) and keeps its timed place. Full live queue: Wait waits for room (nothing is
    // lost), the Drop modes drop presses and count them, releases and all-notes-off use the last quarter and wait at most a block.
    bool push_live(const uint8_t* data, size_t length);
};

} // namespace android
} // namespace midibn
