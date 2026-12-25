#include "sonivox_synth.h"
#include "test_switch_override.h"   // the app's values of the test switches

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstring>
#include <new>
#include <thread>

#ifdef __ANDROID__
#include <android/log.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <sys/system_properties.h>   // the measurement switch debug.midibn.wait_limit (poll_test_switches)
#endif

#ifdef MIDIBN_WIN98_BUILD
#include "w98_sonivox_timing.h"   // every note-on into the timing log
#include "sv_int_gain.h"          // the whole-number volume ramp
#endif
#include "eas.h"          // Sonivox (v2/android/third_party/sonivox/host_src)
#include "eas_reverb.h"   // reverb parameter and preset numbers

// The player's own additions to Sonivox (sonivox_midi_stream.c), compiled with the library.
// every call goes through lib_, the table of the library build in use (sv_lib_table.h).

namespace midibn {
namespace android {

namespace {

const size_t kScratchBytes = 1024;

} // namespace

SynthSettings& global_synth_settings()
{
    static SynthSettings settings;
    return settings;
}

int SonivoxSynth::max_voices() { return static_cast<int>(midibn_sv_lib_std.MaxVoices()); }
const MIDIBN_SvLib* SonivoxSynth::library_for(bool mono, bool rate16k)
{
    // every program that compiles this file links a standard build with the mono path (MIDIBN_SV_MONO_PATH),
    // whose sv_lib_table.c fills all four tables, so the MIDIBN_SV_HAVE_VARIANTS switch is gone.
    if (mono) return rate16k ? &midibn_sv_lib_mono_r16k : &midibn_sv_lib_mono;
    if (rate16k) return &midibn_sv_lib_r16k;
    return &midibn_sv_lib_std;
}
uint32_t SonivoxSynth::library_version() { const S_EAS_LIB_CONFIG* c = midibn_sv_lib_std.Config(); return c ? static_cast<uint32_t>(c->libVersion) : 0; }

SonivoxSynth::SonivoxSynth(size_t ring_bytes)
    : queue_(ring_bytes), ready_(false), late_events_(0), late_max_us_(0), event_delay_us_stat_(0),
      limited_blocks_(0), notes_stolen_(0), notes_dropped_(0), dls_missing_(0), bank_fallbacks_(0), no_instrument_(0), peak_voices_(0),
      limiter_state_(false),
      carry_(static_cast<size_t>(kBlockFrames) * kChannels), scratch_(kScratchBytes),
      bytes_in_(0), overflow_writes_(0), overflow_bytes_(0), not_running_writes_(0),
      bytes_rendered_(0), blocks_rendered_(0), slow_buffers_(0), max_render_us_(0), max_render_permille_(0), render_errors_(0),
      drain_us_(0), eas_us_(0), max_drain_us_(0), render_us_total_(0), render_calls_(0), clip_level_milli_(0), limit_level_milli_(0), voice_limit_applied_(0), same_key_applied_(2)
{
    for (size_t i = 0; i < kPushHistory; ++i) { hist_time_[i].store(0, std::memory_order_relaxed); hist_total_[i].store(0, std::memory_order_relaxed); }
    voices_ = 0;
    peak_hold_ = 0;
    clipped_buffers_ = clipped_samples_ = 0;
    // until a size is set, the size in force is what the ring as made holds of short messages (3 bytes plus the 8-byte
    // header each): 64 KiB about 5,960, 4 MiB about 381,000 (the sizes before P18).
    queue_limit_ = std::max<size_t>(1, queue_.capacity() / (TimedEventQueue::kHeaderBytes + 3));
    for (auto& why : queue_drops_) for (auto& c : why) c = 0;
}

SonivoxSynth::~SonivoxSynth() { shutdown(); stop_voice_room_worker(); }

// the voice-room worker (see sonivox_synth.h). It waits, idle, until the render thread posts a request or a room to free.
void SonivoxSynth::start_voice_room_worker()
{
    if (room_thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> guard(room_lock_);
        room_stop_ = false;
    }
    try { room_thread_ = std::thread([this] { voice_room_loop(); }); room_worker_ok_ = true; }
    catch (...) { room_worker_ok_ = false; }   // no worker: a note past the room grows the tables on the render thread, as before
}

void SonivoxSynth::stop_voice_room_worker()
{
    if (room_thread_.joinable()) {
        { std::lock_guard<std::mutex> guard(room_lock_); room_stop_ = true; }
        room_cv_.notify_one();
        room_thread_.join();
    }
    room_worker_ok_ = false;
    if (room_ready_) { room_ready_lib_->FreeVoiceRoom(room_ready_); room_ready_ = nullptr; }
    if (room_free_) { room_free_lib_->FreeVoiceRoom(room_free_); room_free_ = nullptr; }
}

void SonivoxSynth::voice_room_loop()
{
    std::unique_lock<std::mutex> lk(room_lock_);
    for (;;) {
        room_cv_.wait(lk, [this] { return room_stop_ || room_free_ != nullptr || (room_want_ > 0 && room_ready_ == nullptr); });
        void* to_free = room_free_;
        const MIDIBN_SvLib* free_lib = room_free_lib_;
        room_free_ = nullptr;
        int want = 0;
        const MIDIBN_SvLib* want_lib = room_want_lib_;
        if (room_want_ > 0 && room_ready_ == nullptr) { want = room_want_; room_want_ = 0; }
        if (room_stop_) want = 0;
        const bool stop = room_stop_;
        lk.unlock();
        if (to_free) free_lib->FreeVoiceRoom(to_free);   // the old tables (or an unused room): freed here, not on the render thread
        void* room = want > 0 ? want_lib->PrepareVoiceRoom(want) : nullptr;   // the large part: allocate, zero, set up
        lk.lock();
        if (want > 0) {
            if (room) { room_ready_ = room; room_ready_lib_ = want_lib; }
            else if (room_want_ == 0) room_failed_ = true;   // with a newer request waiting (after a restart) this one no longer counts
        }
        if (stop || room_stop_) return;   // a room made meanwhile is freed by stop_voice_room_worker
    }
}

// Render thread, render_lock_ held (from apply_voice_limit, every call; costs a compare unless a request is out or the room is short).
void SonivoxSynth::service_voice_room(void* data_handle)
{
    if (!room_worker_ok_) return;
    EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(data_handle);
    const int want = std::min(2 * applied_voices_, max_voices());   // as SetStreamPolyphony reserves: twice the limit
    if (!room_out_ && (want <= room_cap_ || want == room_gave_up_)) return;
    if (!room_out_) {   // the room may have grown at a note start since it was last read
        lib_->VoiceTables(data, &room_cap_, nullptr);
        if (want <= room_cap_) return;
    }
    if (!room_lock_.try_lock()) return;   // the worker is handing a pointer over: next call
    bool wake = false;
    if (room_out_ && room_ready_ != nullptr && room_free_ == nullptr) {
        if (room_ready_lib_ == lib_ && lib_->AdoptVoiceRoom(data, room_ready_)) room_adopted_.fetch_add(1, std::memory_order_relaxed);
        room_free_ = room_ready_;   // after adopting it holds the old tables; else it is unused (the room had grown past it, or another build)
        room_free_lib_ = room_ready_lib_;
        room_ready_ = nullptr;
        room_want_ = 0;   // a request posted while a room from before a re-open was ready is answered by it; never prepare it later unasked
        room_out_ = false;
        wake = true;
        lib_->VoiceTables(data, &room_cap_, nullptr);
    } else if (room_out_ && room_failed_) {
        room_failed_ = false;
        room_out_ = false;
        room_gave_up_ = room_asked_;   // what was asked, not what is wanted by now, which was then never tried) out of memory: notes grow the tables as needed (or a voice is cut, as with the full tables' failure)
    }
    if (!room_out_ && want > room_cap_ && want != room_gave_up_) {
        room_want_ = want;
        room_asked_ = want;
        room_want_lib_ = lib_;
        room_failed_ = false;   // left by a request from before a restart; it ended this one before it was tried
        room_out_ = true;
        wake = true;
    }
    room_lock_.unlock();
    if (wake) room_cv_.notify_one();
}

int SonivoxSynth::voice_room_for_test()
{
    std::lock_guard<std::mutex> guard(render_lock_);
    if (!eas_) return 0;
    EAS_I32 cap = 0;
    lib_->VoiceTables(static_cast<EAS_DATA_HANDLE>(eas_), &cap, nullptr);
    return static_cast<int>(cap);
}

int SonivoxSynth::queue_rule() const
{
    const int r = settings_->queue_rule.load(std::memory_order_relaxed);
    return r >= 0 ? r : settings_->evbuf_when_full.load(std::memory_order_relaxed);
}

SonivoxSynth::QueueVerdict SonivoxSynth::full_queue_verdict(int when_full, const uint8_t* d, size_t n)
{
    switch (static_cast<output::WhenFull>(when_full)) {
    case output::WhenFull::Drop: return is_never_dropped(d, n) ? QueueVerdict::Push : QueueVerdict::Drop;
    case output::WhenFull::KeepNoteOffs: return output::is_release_message(d, n) ? QueueVerdict::Push : QueueVerdict::Drop;
    case output::WhenFull::DropOldest: case output::WhenFull::DropOldestNotes: return QueueVerdict::Push;
    default: return QueueVerdict::Hold;   // Wait: nothing is lost
    }
}

void SonivoxSynth::count_queue_drop(int why, const uint8_t* d, size_t n)
{
    if (why < 0 || why > 2) return;
    queue_drops_[why][SynthStats::kAll].fetch_add(1, std::memory_order_relaxed);
    if (is_note_on(d, n)) queue_drops_[why][SynthStats::kNoteOns].fetch_add(1, std::memory_order_relaxed);
    else if (output::is_release_message(d, n)) queue_drops_[why][SynthStats::kNoteOffs].fetch_add(1, std::memory_order_relaxed);
}

bool SonivoxSynth::apply_queue_size()
{
    const int want = settings_->queue_messages.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> one(queue_size_lock_);
    // applied at once, also while messages wait. The size is only a number that push and render read,
    // so it changes now; the ring (the memory bound behind it) is replaced only when its size changes (every size up to 8,192
    // messages uses the same 256 KiB ring), with the waiting messages copied over in order (reconfigure_keeping). A smaller
    // ring that cannot hold what waits now keeps the bigger one until it can (tried again later).
    const size_t ringWanted = TimedEventQueue::ring_size_for(ring_bytes_for(static_cast<size_t>(want > 0 ? want : 1)));
    if (want <= 0 || (static_cast<size_t>(want) == queue_limit_.load(std::memory_order_acquire) && ringWanted == queue_.capacity()))
        return true;
    if (static_cast<size_t>(want) != queue_limit_.load(std::memory_order_acquire)) {
        queue_limit_.store(static_cast<size_t>(want), std::memory_order_release);
        queue_peak_.store(0, std::memory_order_relaxed);
    }
    if (ringWanted == queue_.capacity()) return true;
    // The new memory first, outside the locks the audio thread takes; it is freed (the old ring, after the swap) outside them too.
    std::vector<uint8_t> fresh;
    try { fresh.assign(ringWanted, 0); }
    catch (const std::bad_alloc&) { return false; }
    bool done = false;
    {
        std::lock_guard<std::mutex> render(render_lock_);
        std::lock_guard<std::mutex> push(queue_push_lock_);
        done = queue_.reconfigure_keeping(fresh);
    }
    return done;
}

bool SonivoxSynth::init(std::string& error)
{
    shutdown();
    start_voice_room_worker();   // (once; it stays, idle, until the destructor)
    {   // the build for the "Mono" and "16,000 Hz" settings; a sound bank parsed by another build is parsed again by its owner
        std::lock_guard<std::mutex> guard(render_lock_);
        lib_ = library_for(settings_->mono_on(), settings_->rate16k_on());
        rate_ = lib_->sample_rate;
        block_ = lib_->block_frames;
        mono_buf_.assign(static_cast<size_t>(block_), 0);
    }
    settings_->dls.set_library(lib_);
    const S_EAS_LIB_CONFIG* config = lib_->Config();
    if (!config || config->sampleRate != rate_ || config->numChannels != lib_->channels || block_ > kBlockFrames ||
        config->mixBufferSize != block_) {
        error = "The built-in synthesizer library was built with settings this player does not expect.";
        return false;
    }
    EAS_DATA_HANDLE data = nullptr;
    if (lib_->Init(&data) != EAS_SUCCESS || !data) {
        error = "The built-in synthesizer could not be started.";
        return false;
    }
    EAS_HANDLE stream = nullptr;
    if (lib_->OpenMIDIStream(data, &stream, nullptr) != EAS_SUCCESS || !stream) {
        lib_->Shutdown(data);
        error = "The built-in synthesizer could not open its MIDI input.";
        return false;
    }
    // the second stream, for live MIDI In. It shares the first stream's synthesizer (see sonivox_midi_stream.c).
    EAS_HANDLE live_stream = nullptr;
    if (lib_->OpenMIDIStream(data, &live_stream, stream) != EAS_SUCCESS || !live_stream) {
        lib_->CloseMIDIStream(data, stream);
        lib_->Shutdown(data);
        error = "The built-in synthesizer could not open its live MIDI input.";
        return false;
    }
    // (the user's): the voice limit once now, on this thread, before the render thread can see the new Sonivox,
    // so its voice tables are made at that size here and not inside the audio callback. The first render sets the limit in force
    // again (apply_voice_limit; the automatic voice limit may lower it): with no note started yet, the result is the same.
    {
        int voices = std::min(settings_->voice_limit.load(), max_voices());
        if (voices < 1) voices = 1;
        (void) lib_->SetStreamPolyphony(data, stream, voices);
    }
    {
        std::lock_guard<std::mutex> guard(render_lock_);
        eas_ = data;
        stream_ = stream;
        live_stream_ = live_stream;
        carry_pos_ = carry_len_ = 0;
        applied_version_ = 0;   // the first render applies every setting to the new Sonivox instance
        applied_voices_ = 0;
        room_out_ = false;   // a new Sonivox; a room still with the worker is adopted only if larger (same build)
        room_cap_ = 0;
        room_gave_up_ = 0;
        applied_same_key_ = -1;
        // A new Sonivox instance starts at master volume 90; the first render() moves it to the step the volume needs and
        // rescales gain_ so that the total stays the same (no ramp from an old level).
        master_applied_ = 90;
        gain_ = gain_target_ = static_cast<float>(settings_->volume_percent.load()) / 100.0f;
        applied_dls_gen_ = 0xFFFFFFFFu;
        reverb_wet_pending_ = false;
        out_frames_ = 0;
        block_index_ = 0;
        anchored_ = false;
        offset_us_ = first_callback_us_ = callback_us_ = delay_us_ = callback_len_us_ = 0;
        prev_end_us_ = -1; wake_audio_us_ = max_wake_audio_us_ = 0;   //
        last_block_us_.store(0, std::memory_order_release);   // no callback yet: nothing can be judged stalled
        max_callback_frames_ = 0;
        limiter_applied_ = false;
        limiter_base_ = 0;
        limiter_seen_ = 0;
        limiter_rebase_ = false;
        counters_restart_.store(false, std::memory_order_relaxed);
        for (int i = 0; i < 5; ++i) { counter_seen_[i] = 0; counter_total_[i] = 0; }
        rebase_counters();   // (the 16 channels' first program changes happened inside EAS_OpenMIDIStream)
    }
    // what the last session measured or left open says nothing about this one: the catch-up's delay (the first notes came up to
    // a second late), the mixing time and "behind", an open System Exclusive message of the song, a lost live release (all live notes were cut).
    smooth_lag_ = midibn::smooth::SmoothLag();
    ov_lag_us_ = 0;
    mix_ns_avg_ = last_mix_ns_ = 0;
    held_restart();   //
    for (int i = 0; i < kBehindWindow; ++i) { behind_ns_[i] = 0; behind_stolen_[i] = 0; }
    behind_sum_ns_ = 0;
    behind_stolen_prev_ = 0;
    behind_pos_ = 0;
    send_pieces_.reset(); take_pieces_.reset(); render_pieces_.reset(); sysex_open_ = false;
    live_lost_release_.store(false);
    evicted_seen_ = 0;
    overdue_.store(0);
    voices_ = 0;
    peak_hold_ = 0;
    clipped_buffers_ = clipped_samples_ = 0;
    late_events_ = late_max_us_ = 0;
    late_now_.restart();
    event_delay_us_stat_ = 0;
    limited_blocks_ = notes_stolen_ = notes_dropped_ = dls_missing_ = bank_fallbacks_ = no_instrument_ = 0;
    peak_voices_ = 0;
    limiter_state_ = false;
    voices_shed_ = governor_buffers_ = 0;
    governor_stop();
    auto_cap_was_on_ = false;   // the first call starts the automatic voice limit again from the user's limit
    auto_cap_restart_ = false;
    auto_cap_lowered_ = 0;
    // Fresh queue and counters for this session. (No other thread is using the synth: the audio has not started.)
    queue_.reset_all();
    live_.reset_all();
    live_send_pieces_.reset(); live_take_pieces_.reset(); live_render_pieces_.reset(); live_sysex_open_ = false;
    live_drops_ = live_waits_ = 0;
    joined_live_ = 0;
    evicted_records_seen_ = discarded_records_seen_ = queue_discarded_seen_ = 0;   // the counters they follow start again (reset_all)
    aborted_kept_ = kept_thrown_away_ = 0;   // with the event buffer's own aborted count (reset_all at the stage's start)
    apply_queue_size();                 // the wanted internal queue size (empty now, so always safe)
    queue_peak_ = 0;
    for (auto& why : queue_drops_) for (auto& c : why) c = 0;
    ev_applied_version_ = 0xFFFFFFFFu;   // sync_event_settings(true) below starts the stage with the current settings
    bytes_in_ = overflow_writes_ = overflow_bytes_ = not_running_writes_ = 0;
    no_output_drops_ = 0;
    silence_after_loss_.store(false);
    panic_is_newest_.store(false);
    silence_owed_.store(0);   // (review P3-3): with the other state of the last run
    bytes_rendered_ = blocks_rendered_ = slow_buffers_ = max_render_us_ = max_render_permille_ = render_errors_ = 0;
    drain_us_ = eas_us_ = max_drain_us_ = render_us_total_ = render_calls_ = 0;
    handover_cut_blocks_ = 0;
    behind_.store(false);
    wait_behind_.store(false);   //
    ov_valid_ = false;           // count_overdue's walk starts again from the front
    clip_level_milli_ = 0;
    limit_level_milli_ = 0;
    ceiling_hits_ = 0;
    gain_swing_centi_db_ = 0;
    voice_limit_applied_ = 0;
    same_key_applied_ = 2;
    log_enabled_ = false;
    log_buffers_ = log_late_ = log_us_ = log_max_us_ = log_bytes_ = log_drain_us_ = log_eas_us_ = 0;
#ifdef __ANDROID__
    {
        // The diagnostic log is on when the file <app files folder>/synthlog exists (made with `run-as <package> touch files/synthlog`
        // from a debug build); no system setting is involved.
        char name[256] = {0};
        FILE* cmd = std::fopen("/proc/self/cmdline", "rb");
        if (cmd) { std::fread(name, 1, sizeof(name) - 1, cmd); std::fclose(cmd); }
        if (name[0]) {
            char path[400];
            std::snprintf(path, sizeof(path), "/data/data/%s/files/synthlog", name);
            FILE* flag = std::fopen(path, "rb");
            if (flag) {
                log_enabled_ = true;
                // Optional content: a voice limit to use (a test aid: the settings page is not needed for a measurement run).
                char text[32] = {0};
                std::fread(text, 1, sizeof(text) - 1, flag);
                std::fclose(flag);
                const int limit = std::atoi(text);
                if (limit > 0) settings_->set_voice_limit(limit);
            }
        }
    }
#endif
    sync_event_settings(true);   // the event buffer's size, mode and thread (starts the event thread)
    ready_.store(true, std::memory_order_release);
    return true;
}

void SonivoxSynth::shutdown()
{
    ready_.store(false, std::memory_order_release);
    // A sender waiting for room in the event buffer is released at once (it returns "refused"), then the event thread ends.
    stage_.stop();
    std::lock_guard<std::mutex> guard(render_lock_);
    if (eas_) {
        EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(eas_);
        if (live_stream_) lib_->CloseMIDIStream(data, static_cast<EAS_HANDLE>(live_stream_));   // before the first stream (they share one synth)
        if (stream_ && applied_dls_gen_ != 0xFFFFFFFFu) settings_->dls.uninstall(data, stream_, lib_);   // reference count under the bank's mutex
        if (stream_) lib_->CloseMIDIStream(data, static_cast<EAS_HANDLE>(stream_));
        lib_->Shutdown(data);
    }
    eas_ = nullptr;
    stream_ = nullptr;
    live_stream_ = nullptr;
    governor_stop();   // a closed synth is not overloaded
    voices_.store(0, std::memory_order_relaxed);   // and nothing sounds in it
}

uint64_t SonivoxSynth::now_us() const
{
    if (clock_) return clock_();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// The 32-bit stamp of a chunk back to the 64-bit clock, relative to `now` (never far in the future, see stamp_on_clock).
int64_t SonivoxSynth::expand_ts(uint32_t ts32, int64_t now) const
{
    return stamp_on_clock(ts32, now);
}

static int64_t steady_ns()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Render thread. (project decision, a measurement before deciding): on Android the test-only switch "the
// hand-over time limit in Wait too" can be flipped from a computer without a rebuild and without any visible setting:
//   adb shell setprop debug.midibn.wait_limit 1   (on)      adb shell setprop debug.midibn.wait_limit 0   (off, the default)
//   (the value 2, "counting the mixing time" of an earlier change, is retired: it is the setting "Keep each audio block on time" now)
// It takes effect within about 3 seconds, also during playback, and every change (and the first look, while the property is set) is
// written to the log: adb logcat -d -s midibn-synth | findstr "Wait time limit". Unset or empty: the switch stays as it is (off,
// unless a measurement program set it with set_wait_time_limit_for_test). Not on Windows or Linux.
// the debug builds of the player also have a "Test switches (experimental)" screen. A value set there
// (test_switch_override.h) wins over the property for that switch; until the user sets one, the property applies. When the user
// clears the app's values ("Back to defaults") and no property is set, the switch goes back to its default.
void SonivoxSynth::poll_test_switches()
{
#ifdef __ANDROID__
    char value[PROP_VALUE_MAX] = {0};
    const bool prop_set = __system_property_get("debug.midibn.wait_limit", value) > 0;
    const int app = test_switch_override().wait_limit.load();
    if (!test_pins_wait_limit_) {
    // the third choice of an earlier change (2, counting the mixing time) is retired: it is the real setting "Keep each
    // audio block on time" now (apply_due_events), which wins while it is on. A 2 (from adb or an older build) counts as off.
    const int resolved = resolve_test_switch(app == 1 ? 1 : (app >= 0 ? 0 : -1), prop_set, value[0] == '1' ? 1 : 0);
    if (resolved >= 0) {
        const bool on = resolved != 0;
        const bool mix = false;
        const bool from_app = app >= 0;
        if (on != wait_time_limit_ || mix != wait_limit_counts_mix_ || !switch_logged_ || from_app != switch_from_app_) {
            wait_time_limit_ = on;
            wait_limit_counts_mix_ = mix;
            switch_logged_ = true;
            switch_from_app_ = from_app;
            __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Wait time limit (test switch debug.midibn.wait_limit): %s [set from %s]",
                on ? "ON" : "off", from_app ? "the app" : "adb");
        }
    } else if (switch_from_app_) {   // the app's value was cleared and no property says anything: back to the default
        switch_from_app_ = false;
        wait_time_limit_ = false;
        wait_limit_counts_mix_ = false;
        __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Wait time limit (test switch debug.midibn.wait_limit): off [back to the default]");
    }
    }   // test_pins_wait_limit_
    // "Messages always let through per block" 1 / 2 / 4 / 8 (default 8) for "Keep each audio block on
    // time": adb shell setprop debug.midibn.wait_floor 2, or the debug builds' Test switches screen (whose value wins).
    if (!test_pins_wait_floor_) {
        char fv[PROP_VALUE_MAX] = {0};
        const bool fset = __system_property_get("debug.midibn.wait_floor", fv) > 0;
        const int f = resolve_test_switch(test_switch_override().wait_floor.load(), fset, std::atoi(fv));
        const int want = f > 0 ? wait_floor_choice(f) : 8;
        if (want != wait_floor_ || (f > 0 && !floor_logged_)) {
            wait_floor_ = want;
            floor_logged_ = true;
            __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Messages always let through per block (test switch debug.midibn.wait_floor): %d", want);
        }
    }
    poll_render_wait_switches();
#endif
}

// the Drop modes' test switch debug.midibn.drop_mixlimit is retired: its rule is the setting "Keep each
// audio block on time" now, with every "When full" choice. A property or remembered value left set is ignored.

// render thread (Android): the test-only render wait, switched from a computer like the Wait time limit above:
//   adb shell setprop debug.midibn.render_wait 1          on (0 = off, the default)
//   adb shell setprop debug.midibn.render_wait_offs 0     sub-toggle A: 1 (default) = note-offs never start a wait, 0 = any message may
//   adb shell setprop debug.midibn.render_wait_stuck 1    sub-toggle B: 2 (default) = wait while it helps, 1 = keep waiting,
//                                                         0 = let the song continue
//   adb shell setprop debug.midibn.render_wait_target 60  the mixing time aimed at, percent of a block (30 to 95; default 70)
// Read with the Wait time limit's switch (about every 1.5 to 3 s, also during playback). Every change, and the first look while
// debug.midibn.render_wait is set, is written to the log: adb logcat -d -s midibn-synth | findstr /C:"Render wait". While
// debug.midibn.render_wait is unset the switch stays as it is (off, unless a measurement program set it).
// each of the five values can also come from the app's "Test switches (experimental)" screen, which wins per value.
// The sub-toggles matter only while render wait is on (as before, they are not looked at while it is unset).
void SonivoxSynth::poll_render_wait_switches()
{
#ifdef __ANDROID__
    // Property -> number; set = false when the property is unset or empty or has no number.
    auto prop_get = [](const char* name, bool& set) {
        char v[PROP_VALUE_MAX] = {0};
        set = false;
        if (__system_property_get(name, v) <= 0) return 0;
        char* end = nullptr;
        const long x = std::strtol(v, &end, 10);
        if (end == v) return 0;
        set = true;
        return static_cast<int>(x);
    };
    const TestSwitchOverride& ov = test_switch_override();
    bool set = false;
    int p = prop_get("debug.midibn.render_wait", set);
    const int app_rw = ov.render_wait.load();
    const int raw = resolve_test_switch(app_rw, set, p);
    bool on, offs;
    int stuck, target;
    if (raw < 0) {
        if (!rw_from_app_) return;   // nothing says anything: the switch stays as it is
        // the app's value was cleared and no property is set: back to the defaults
        rw_from_app_ = false;
        on = false; offs = true; stuck = 2; target = 70;
    } else {
        rw_from_app_ = app_rw >= 0;
        on = raw == 1;
        p = prop_get("debug.midibn.render_wait_offs", set);
        int v = resolve_test_switch(ov.offs.load(), set, p);
        offs = v != 0;   // unset (-1): the default, yes
        p = prop_get("debug.midibn.render_wait_stuck", set);
        stuck = resolve_test_switch(ov.stuck.load(), set, p);
        if (stuck < 0 || stuck > 2) stuck = 2;
        p = prop_get("debug.midibn.render_wait_target", set);
        target = resolve_test_switch(ov.target.load(), set, p);
        if (target < 0) target = 70;
        target = target < 30 ? 30 : (target > 95 ? 95 : target);
    }
    if (rw_logged_ && on == rw_on_.load() && offs == rw_offs_.load() && stuck == rw_stuck_.load() && target == rw_target_.load()) return;
    set_render_wait_for_test(on, offs, stuck, target);
    rw_logged_ = true;
    static const char* const kStuck[3] = {"let the song continue", "keep waiting", "wait while it helps"};
    const char* source = rw_from_app_ ? "the app" : (raw < 0 ? "the default" : "adb");
    if (on)
        __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Render wait (test switch debug.midibn.render_wait): ON, target %d %%, "
                            "note-offs start no wait: %s, held notes too costly: %s [set from %s]", target, offs ? "yes" : "no", kStuck[stuck], source);
    else
        __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Render wait (test switch debug.midibn.render_wait): off [set from %s]", source);
#endif
}

// render thread, after a callback: what the sender may let through. The mixing time of a block (L, smoothed as
// for the hand-over time limit: a slower block counts at once, a faster one by an eighth), the voices sounding (V), the cost of
// one voice (learned: (L - base) / V, smoothed; base = the mixing time with no voices) give the voices the target still has room
// for; half of that (the gain, against overshoot) is published as the number of note starts the sender may add beyond those
// already handed to Sonivox. Note starts let through but not yet handed over (waiting out the fixed delay) count against it on
// the sender's side. With no voice sounding one note start is always allowed. Atomics only; nothing here waits or logs.
void SonivoxSynth::publish_render_wait(uint32_t voices)
{
    const int64_t block_ns = static_cast<int64_t>(block_) * 1000000000 / rate_;
    const int64_t load = mix_ns_avg_;
    if (voices == 0) {
        if (++rw_silent_calls_ >= 16) rw_base_ns_ = rw_silent_calls_ == 16 ? load : rw_base_ns_ + (load - rw_base_ns_) / 8;
    } else {
        rw_silent_calls_ = 0;
        if (voices >= 16) {
            const int64_t sample = std::max<int64_t>(load - rw_base_ns_, 0) / static_cast<int64_t>(voices);
            rw_cost_ns_ += (sample - rw_cost_ns_) / 8;
        }
        if (rw_cost_ns_ < 200) rw_cost_ns_ = 200;
    }
    const int64_t cost = rw_fixed_cost_ns_ > 0 ? rw_fixed_cost_ns_ : rw_cost_ns_;
    const int64_t spare_ns = block_ns * rw_target_.load(std::memory_order_relaxed) / 100 - load;
    int64_t room = spare_ns >= 0 ? spare_ns / cost / 2 : -1 - (-spare_ns) / cost / 2;
    if (voices == 0 && room < 1) room = 1;
    const uint64_t applied = rw_applied_.load(std::memory_order_relaxed);
    rw_room_.store(room, std::memory_order_relaxed);
    rw_load_ns_.store(load, std::memory_order_relaxed);
    rw_cost_pub_ns_.store(cost, std::memory_order_relaxed);
    rw_voices_.store(voices, std::memory_order_relaxed);
    rw_limit_.store(static_cast<int64_t>(applied) + room, std::memory_order_relaxed);
    rw_seq_.fetch_add(1, std::memory_order_release);
}

int64_t SonivoxSynth::limit_clock_ns() const
{
    return handover_clock_ ? handover_clock_() : steady_ns();
}

static int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void SonivoxSynth::release_waiting_senders()
{
    release_ms_.store(steady_ms(), std::memory_order_relaxed);
    release_pending_.store(true, std::memory_order_release);
    stage_.release_waiting_sender();
}

void SonivoxSynth::resume_waiting_senders()
{
    release_pending_.store(false, std::memory_order_release);
    stage_.resume_waiting();
}

// ---- the render gate (the sending thread; see set_render_wait_for_test) ----------------------------------------
// It sits in front of the event buffer and holds the sender itself, so nothing can overtake anything (the order is kept by
// construction) and a held message is stamped when it is let through: it plays on time at its new, later place. The player sees
// it as Wait (the push simply takes longer) and its song clock falls behind.
bool SonivoxSynth::render_gate_active() const
{
    if (!rw_on_.load(std::memory_order_relaxed)) return false;
    if (settings_->queue_rule.load(std::memory_order_relaxed) >= 0) return false;      // the desktop outputs' pass-through: not the player's sender
    if (queue_rule() != static_cast<int>(output::WhenFull::Wait)) return false;        // the Drop modes: never
    if (release_pending_.load(std::memory_order_acquire)) return false;               // Stop, Pause, a seek: what they send passes
    return rw_seq_.load(std::memory_order_acquire) != 0;                               // nothing measured yet: open
}

// Which messages can make the song wait: a note start; with sub-toggle A off any message, except "all notes off", "all sound
// off", resets and real-time bytes (they only end things and must never be delayed by the mixing load).
bool SonivoxSynth::rw_needs_check(const uint8_t* d, size_t n) const
{
    if (is_note_on(d, n)) return true;
    if (rw_offs_.load(std::memory_order_relaxed)) return false;
    if (n == 0 || d[0] >= 0xF8 || is_never_dropped(d, n)) return false;
    return !(n >= 5 && d[0] == 0xF0 && d[1] == 0x7E && d[3] == 0x09);   // General MIDI system on/reset
}

// True when this message must wait now. `admitted`: the sender's count of note starts put into the event buffer (those not yet
// handed to Sonivox count against the room). Sub-toggle B = 0 ("let the song continue"): when the notes already sounding leave no
// room on their own, the song goes on (plain Wait) until there is room again.
bool SonivoxSynth::rw_blocks(const uint8_t* d, size_t n, uint64_t admitted)
{
    if (!rw_needs_check(d, n)) return false;
    if (static_cast<int64_t>(admitted) < rw_limit_.load(std::memory_order_relaxed)) return false;
    const int64_t room = rw_room_.load(std::memory_order_relaxed);
    if (rw_continuing_) {
        if (room > 0) rw_continuing_ = false;   // room again: the gate paces again
        else return false;
    }
    if (room <= 0 && rw_stuck_.load(std::memory_order_relaxed) == 0) {
        rw_continuing_ = true;
        rw_continued_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

// Holds the sender until the message may go (true: room, or let through by sub-toggle B or at the Wait limit; never dropped) or
// Stop, Pause or a seek released the sender (false: the caller refuses the message, as the event buffer's own wait does). The gate
// steps aside (true) when it is switched off, the mode is not Wait any more, the synth closes, or the audio thread stalls (the
// existing Wait and lost-output rules then decide). Sleeps about 1 ms between looks; never spins.
bool SonivoxSynth::render_gate_wait(const uint8_t* d, size_t n)
{
    const int64_t block_ns = static_cast<int64_t>(block_) * 1000000000 / rate_;
    const int64_t start_us = steady_ns() / 1000;
    int64_t limit_ms = settings_->evbuf_wait_limit_ms.load(std::memory_order_relaxed);
    if (limit_ms <= 0) limit_ms = 10000;   // "no limit": the setting's largest value, so the song can never stop for good here
    int64_t ref_ms = -1, ref_load = 0;     // B = 2: the load when the current 100 ms window began (-1: no window)
    bool go = true;
    for (;;) {
        if (!ready_.load(std::memory_order_acquire)) break;
        if (release_pending_.load(std::memory_order_acquire)) { go = false; break; }
        if (!render_gate_active()) break;
        const int64_t last = last_block_us_.load(std::memory_order_acquire);
        if (last != 0 && static_cast<int64_t>(now_us()) - last > stall_us_.load(std::memory_order_relaxed)) break;
        // Note starts in flight are at most what still waits in the event buffer and the internal queue: both empty, none (this
        // also repairs the count after a reset or a mode change dropped some).
        uint64_t admitted = rw_admitted_.load(std::memory_order_relaxed);
        const uint64_t applied = rw_applied_.load(std::memory_order_acquire);
        if (admitted < applied || (stage_.buffer().empty() && queue_.pending_records() == 0)) {
            admitted = applied;
            rw_admitted_.store(applied, std::memory_order_relaxed);
        }
        if (!rw_blocks(d, n, admitted)) break;
        const int64_t now_ms = steady_ns() / 1000000;
        if (now_ms - start_us / 1000 >= limit_ms) {
            // (review B-P2-1): after a give-up the song continues past the costly notes until there is room again, so a
            // costly passage costs one Wait-limit pause, not one per note start (each next note of a held chord waited it again).
            rw_continuing_ = true;
            rw_gave_up_.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        if (rw_room_.load(std::memory_order_relaxed) <= 0 && rw_stuck_.load(std::memory_order_relaxed) == 2) {
            // "Wait while it helps": go on waiting while the load falls by at least 2 % of a block per 100 ms (notes fading);
            // once it does not, the song continues past the costly notes until there is room again.
            const int64_t load = rw_load_ns_.load(std::memory_order_relaxed);
            if (ref_ms < 0) { ref_ms = now_ms; ref_load = load; }
            else if (now_ms - ref_ms >= 100) {
                if (ref_load - load < block_ns * 2 / 100) {
                    rw_continuing_ = true;
                    rw_continued_.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                ref_ms = now_ms;
                ref_load = load;
            }
        } else {
            ref_ms = -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const uint64_t held = static_cast<uint64_t>(steady_ns() / 1000 - start_us);
    rw_holds_.fetch_add(1, std::memory_order_relaxed);
    rw_held_us_.fetch_add(held, std::memory_order_relaxed);
    if (held > rw_longest_us_.load(std::memory_order_relaxed)) rw_longest_us_.store(held, std::memory_order_relaxed);
    if (held > rw_log_longest_us_) rw_log_longest_us_ = held;
    rw_log_summary(false);
    return go;
}

// Android: about once a second while something is held, one summary line (the sending thread, never the audio thread).
void SonivoxSynth::rw_log_summary(bool force)
{
#ifdef __ANDROID__
    const int64_t now = steady_ns() / 1000000;
    if (rw_log_ms_ == 0) { rw_log_ms_ = now; if (!force) return; }   // the first hold opens the first window
    if (!force && now - rw_log_ms_ < 1000) return;
    const double window_s = (now - rw_log_ms_) / 1000.0;
    rw_log_ms_ = now;
    const uint64_t holds = rw_holds_.load(std::memory_order_relaxed), held_us = rw_held_us_.load(std::memory_order_relaxed);
    const int64_t block_ns = static_cast<int64_t>(block_) * 1000000000 / rate_;
    const uint64_t admitted = rw_admitted_.load(std::memory_order_relaxed), applied = rw_applied_.load(std::memory_order_relaxed);
    __android_log_print(ANDROID_LOG_INFO, "midibn-synth", "Render wait: load %d %% (target %d %%), voices %u, cost per voice %.1f us, "
        "note starts held %llu times, held %llu ms in the last %.1f s (longest %llu ms), gave up %llu, continued past costly notes %llu, in flight %lld",
        static_cast<int>(rw_load_ns_.load(std::memory_order_relaxed) * 100 / block_ns), rw_target_.load(std::memory_order_relaxed),
        rw_voices_.load(std::memory_order_relaxed), rw_cost_pub_ns_.load(std::memory_order_relaxed) / 1000.0,
        static_cast<unsigned long long>(holds - rw_log_holds_), static_cast<unsigned long long>((held_us - rw_log_held_us_) / 1000), window_s,
        static_cast<unsigned long long>(rw_log_longest_us_ / 1000), static_cast<unsigned long long>(rw_gave_up_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(rw_continued_.load(std::memory_order_relaxed)),
        static_cast<long long>(admitted > applied ? admitted - applied : 0));
    rw_log_holds_ = holds;
    rw_log_held_us_ = held_us;
    rw_log_longest_us_ = 0;
#else
    (void)force;
#endif
}

bool SonivoxSynth::push(const uint8_t* data, size_t length, bool* released)
{
    return push_tagged(data, length, 0, released);
}

// (review P1-2): see the header. The count goes up before the push (a skipping live message must see it) and comes down
// where the phone's joined records come down: refused here, dropped by deliver_event, or written by the render thread.
// (review P3-3): the hand-over is bracketed by joining_, as the phone's join (push_live_join) is, so the render thread's
// heal (heal_joined_live) never takes the count back to zero while this message is between the count and the event buffer.
bool SonivoxSynth::push_joined_live(const uint8_t* data, size_t length)
{
    if (length == 0) return true;
    joining_.fetch_add(1, std::memory_order_acq_rel);
    joined_live_.fetch_add(1, std::memory_order_acq_rel);
    const bool ok = push_tagged(data, length, 1);
    if (!ok) dec_joined_live(1);
    joining_.fetch_sub(1, std::memory_order_acq_rel);
    return ok;
}

bool SonivoxSynth::push_tagged(const uint8_t* data, size_t length, uint32_t source, bool* released)
{
    if (released) *released = false;
    if (length == 0) return true;
    if (!ready_.load(std::memory_order_acquire)) {
        not_running_writes_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    sync_event_settings(false);
    if (release_pending_.load(std::memory_order_acquire) && steady_ms() - release_ms_.load(std::memory_order_relaxed) >= kReleaseHoldMs) {
        release_pending_.store(false, std::memory_order_release);
        stage_.resume_waiting();   // the sender that was stopped is gone: waiting works again for the next Play
    }
    // Into the event buffer. In Wait mode this call does not return until there is room (at most 2 s; Stop and close release it
    // at once): that is the backpressure, the player falls behind instead of skipping. In Drop mode a full buffer refuses the
    // message and counts it (SynthStats::evbuf). The stamp is taken when the message is accepted, after any wait.
    // the rest of a broken System Exclusive message. Only where this event buffer is the user's (Android): on the desktop it is a
    // pass-through in front of which the output's own buffer decides, and a refusal there is a hold that is tried again, not a drop.
    const bool own_sender = settings_->queue_rule.load(std::memory_order_relaxed) < 0;
    // the piece rule comes first, so a piece dropped for the lost output is known to it as well; its later pieces count
    // as "no sound output" while the output is still lost.
    if (own_sender && send_pieces_.skip(data, length)) {
        if (output_is_lost()) no_output_drops_.fetch_add(1, std::memory_order_relaxed); else stage_.count_dropped();
        return false;
    }
    bool lost_now = false;
    if (output_probe_.load(std::memory_order_relaxed)) {   //
        const bool release = passes_when_lost(data, length);
        const LostVerdict v = lost_gate(false, release, !release || !lost_release_finds_no_room(length));
        if (v == LostVerdict::Handled) return false;
        lost_now = output_is_lost();
        if (v == LostVerdict::Drop || (v == LostVerdict::DropMode && !release) || (release && lost_now && lost_release_finds_no_room(length))) {
            drop_for_lost_output(1);
            if (own_sender) send_pieces_.dropped(data, length);
            return false;
        }
    }
    // the render gate (test only, Wait only): held here while the mixing load leaves no room; released by Stop,
    // Pause or a seek, the message is refused as the event buffer's own wait refuses it then.
    if (render_gate_active() && rw_blocks(data, length, rw_admitted_now()) && !render_gate_wait(data, length)) {
        rw_released_.fetch_add(1, std::memory_order_relaxed);
        if (released) *released = true;   // kept by the caller, not dropped
        else if (own_sender) send_pieces_.dropped(data, length);
        return false;
    }
    before_push();
    const output::PushResult r = stage_.push(data, length, source);
    if (!output::accepted(r)) {   // counted inside the buffer
        if (lost_now) release_after_lost_drop();   // refused while lost: every note is released at this place
        if (r == output::PushResult::Aborted && released) {   // kept by the caller
            *released = true;
            aborted_kept_.fetch_add(1, std::memory_order_relaxed);   // counted as aborted, but not lost
            return false;
        }
        if (own_sender) send_pieces_.dropped(data, length);
        return false;
    }
    // a live record (source 1) is never counted as applied (apply_due_events), so it is not counted here either.
    if (source == 0) rw_note_pushed(data, length);   // P19-RENDERWAIT: in flight until handed to Sonivox (counted always, as rw_applied_ is: P19-RWSONY)
    bytes_in_.fetch_add(length, std::memory_order_relaxed);
    return true;
}

// (audit). Called for every message once a probe is set; see LostVerdict. Wait mode: the message is held while the
// output is lost, until it returns (Carry: push the message as usual, nothing was lost), until Stop, Pause or a seek releases the
// waiting senders (Carry too: the message, usually the player's all-notes-off, goes to the event buffer and is applied when the sound
// returns), or until the user's Wait limit is used up (Drop: dropped and counted as "no sound output"; live MIDI In waits at most
// 2 s, as it always did when the audio was not running). Drop modes: DropMode, the caller drops everything except the releases
// (see passes_when_lost) and counts it as "no sound output", not as a full queue. At each such drop the "release every note" marker
// goes into the event buffer at once (release_after_lost_drop), so a note-off lost during the gap cannot leave a note hanging, even
// when nothing more is sent after it. The route's lock keeps a sender out of close(), so the probe's context stays valid while a
// sender is in here.
SonivoxSynth::LostVerdict SonivoxSynth::lost_gate(bool live, bool releases_only, bool release_fits)
{
    bool (*probe)(void*) = output_probe_.load(std::memory_order_relaxed);
    void* context = probe_context_.load(std::memory_order_relaxed);
    if (!probe) return LostVerdict::Carry;
    if (!probe(context)) {
        live_lost_since_ms_.store(0, std::memory_order_relaxed);   // the loss is over: the next one counts its 2 s afresh
        if (silence_after_loss_.exchange(false)) silence_all_channels();
        return LostVerdict::Carry;
    }
    if (queue_rule() != static_cast<int>(output::WhenFull::Wait)) return LostVerdict::DropMode;
    // (A-2): a release (see passes_when_lost) never waits, also in Wait: it goes to the event buffer and is applied when
    // the sound returns, so the all-notes-off that Stop sends never waits, with or without a Wait limit. Order is kept: the sender of
    // a held message is blocked until that message is decided.
    // (review P2-1): but a song's release that finds the event buffer full is held like any other message (Wait loses
    // nothing): until the sound is back (then pushed as usual), Stop, Pause or a seek (then dropped at once by the caller, with the
    // release of every note), or the user's Wait limit (dropped and counted as "no sound output", with the release of every note).
    if (releases_only && (live || release_fits || release_pending_.load(std::memory_order_acquire))) return LostVerdict::Carry;
    const int64_t limit_ms = live ? 2000 : settings_->evbuf_wait_limit_ms.load(std::memory_order_relaxed);   // 0 = no limit
    int64_t start_ms = steady_ms();
    if (live) {
        // (A-1): the 2 s count from the moment the loss was first seen on the live path, not anew for each message. Once
        // they are used up, live messages are dropped and counted at once until the sound returns.
        int64_t since = live_lost_since_ms_.load(std::memory_order_relaxed);
        if (since == 0) {
            int64_t expected = 0;
            const int64_t first = start_ms > 0 ? start_ms : 1;
            if (live_lost_since_ms_.compare_exchange_strong(expected, first)) since = first; else since = expected;
        }
        start_ms = since;
        if (steady_ms() - start_ms >= limit_ms) return LostVerdict::Drop;
    }
    for (;;) {
        if (!ready_.load(std::memory_order_acquire)) return LostVerdict::Handled;
        if (!live && release_pending_.load(std::memory_order_acquire)) return LostVerdict::Carry;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (!probe(context)) {   // back: the message goes in as usual (nothing was lost)
            live_lost_since_ms_.store(0, std::memory_order_relaxed);
            if (silence_after_loss_.exchange(false)) silence_all_channels();
            return LostVerdict::Carry;
        }
        if (limit_ms > 0 && steady_ms() - start_ms >= limit_ms) return LostVerdict::Drop;
    }
}

// The messages a Drop mode still lets through while the output is lost: the ones that end something (note-offs, sustain pedal up,
// all sound off, all notes off) and a reset, so notes are released when the sound returns even if nothing else is sent.
bool SonivoxSynth::passes_when_lost(const uint8_t* d, size_t n)
{
    if (output::is_release_message(d, n) || is_never_dropped(d, n)) return true;
    if (n == 1 && d[0] == 0xFF) return true;                                // system reset
    return n >= 5 && d[0] == 0xF0 && d[1] == 0x7E && d[3] == 0x09;         // General MIDI system on/reset
}

bool SonivoxSynth::output_is_lost() const
{
    bool (*probe)(void*) = output_probe_.load(std::memory_order_relaxed);
    return probe && probe(probe_context_.load(std::memory_order_relaxed));
}

// One message (or more) dropped for the lost output: counted, and every note is released at this place (release_after_lost_drop).
void SonivoxSynth::drop_for_lost_output(size_t count)
{
    no_output_drops_.fetch_add(count, std::memory_order_relaxed);
    release_after_lost_drop();
}

// (review P1-1): a message dropped (or refused) while the sound is lost puts the "release every note" marker into the
// event buffer at once, after everything accepted before it. Before, only a flag was set, acted on when a later message was sent
// after the sound returned; when nothing more was sent (Stop, Pause or the song's end during the loss, its all-notes-off dropped for
// lack of room), notes rang on until the next Play. Not repeated while a marker is still the newest thing in the buffer (keeps its
// spare slots free); any accepted message after it (Stop lets a held note-on through) makes the next drop push a new one. Only
// when all the marker's spare slots are taken does the old way remain: every channel is silenced when the sound is back.
void SonivoxSynth::release_after_lost_drop()
{
    if (panic_is_newest_.load(std::memory_order_acquire)) return;
    if (stage_.push_panic()) panic_is_newest_.store(true, std::memory_order_release);
    else silence_after_loss_.store(true);
}

// (review finding 1): a release while the output is lost goes to the event buffer, but nothing empties that
// buffer until the sound is back. In the Drop modes a release that finds it full is dropped at once and counted as "no sound
// output" (Drop the oldest would throw away an older message, perhaps an earlier release), with the release of every note at that
// place: no note can hang. In Wait it is held (lost_gate) and dropped so only at Stop, Pause, a seek or the Wait
// limit. Keep note-offs is left to the buffer, which keeps a reserve for releases; a release it still refuses is caught by the caller.
bool SonivoxSynth::lost_release_finds_no_room(size_t length)
{
    const output::SynthEventBuffer& b = stage_.buffer();
    return b.when_full() != output::WhenFull::KeepNoteOffs && !b.room_for(length);
}

// one in-band marker in the event buffer instead of 32 messages. The marker keeps its place after everything sent
// before it and is never dropped and never waits, also with a full or tiny event buffer (32 messages did not fit a buffer of size 1
// or 2, so the silencing itself was lost and the note hung). Only when even the marker's spare slots are full (nothing empties the
// buffer) are the messages pushed one by one as before.
void SonivoxSynth::silence_all_channels()
{
    if (stage_.push_panic()) { panic_is_newest_.store(true, std::memory_order_release); return; }
    auto_cap_restart_.store(true, std::memory_order_release);   // (the marker's own path sets it in silence_at_marker)
    before_push();
    for (uint8_t ch = 0; ch < 16; ++ch) {
        const uint8_t pedal_up[3] = {static_cast<uint8_t>(0xB0 | ch), 64, 0};
        const uint8_t notes_off[3] = {static_cast<uint8_t>(0xB0 | ch), 123, 0};
        stage_.push(pedal_up, 3);
        stage_.push(notes_off, 3);
    }
}

// The panic marker reached the synth's own queue (event consumer): sustain pedal up and all notes off on every channel, in order,
// at the marker's place. Not subject to the queue rules (its size and "when full" setting): a lost silencing could leave a note hanging.
// the timed queue's memory (the ring) can still be full here, when the audio thread has not emptied it for a while.
// A release it cannot take is not lost: it is owed (silence_owed_) and pushed first, before any later message (deliver_event holds
// later messages in the event buffer until the owed releases are in), or by the audio thread right after it has emptied the queue
// (render). So the releases always take effect, and always after everything sent before the marker and before everything after it.
void SonivoxSynth::silence_at_marker()
{
    auto_cap_restart_.store(true, std::memory_order_release);   // a Stop, jump or new song: start again from the user's limit
    std::lock_guard<std::mutex> guard(queue_push_lock_);
    silence_owed_.store(16, std::memory_order_release);   // all 16 channels again (also if some were still owed: a second release is harmless)
    push_owed_silence_locked();
}

// One record per channel, all notes off first, then sustain up: a record that starts with "all notes off" is never dropped by the
// audio thread's overdue rule (is_never_dropped), so the sustain up in it is not dropped either (a lone sustain up could be, in the
// Drop modes, and a note held by the pedal would ring on). All notes off under a held pedal leaves the notes held by it; the sustain
// up right after releases them, so every note on the channel ends either way.
bool SonivoxSynth::push_owed_silence_locked()
{
    uint32_t owed = silence_owed_.load(std::memory_order_relaxed);
    if (owed == 0) return true;
    const int64_t stamp = static_cast<int64_t>(now_us());
    while (owed > 0) {
        const uint8_t status = static_cast<uint8_t>(0xB0 | (16 - owed));   // channel 1 first
        const uint8_t msg[6] = {status, 123, 0, status, 64, 0};
        if (!queue_.push(static_cast<uint32_t>(stamp), msg, 6)) break;
        note_pushed(stamp);
        --owed;
    }
    silence_owed_.store(owed, std::memory_order_release);
    return owed == 0;
}

void SonivoxSynth::discard_pending()
{
    // Everything pushed so far (by this same thread) is skipped. Messages still in the event buffer are skipped by its own mark;
    // the marker that follows tells whoever empties the buffer to skip what already reached the timed queue, in order.
    before_push();   // a marker before this place may be skipped; the next drop while lost pushes a new one
    // on Android the route's Stop, jump and new song reach the synth as this reset plus the panic as plain messages (no
    // in-band marker), so the automatic voice limit starts again from the user's limit here too.
    auto_cap_restart_.store(true, std::memory_order_release);
    stage_.discard_pending();
}

size_t SonivoxSynth::pending_bytes() const { return queue_.pending_bytes(); }

// ---- the event buffer in front of the timed queue ----------------------------------------------------------

// Hands one message from the event buffer to the timed queue. A message the timed queue cannot take now (it holds about 380,000
// short messages, so this is rare) stays in the event buffer in every "when full" mode: the buffer's size is the real depth and its
// rule decides what happens to newer messages. Nothing is lost behind it; the holds are counted (SynthStats::ev_synth_holds).
// the size counts only the overdue backlog: messages whose time has come but that Sonivox has not taken yet (the audio
// thread counts them at the start of each block and publishes the figure, overdue_records()). Messages that only wait out the fixed
// delay are scheduled, not refused, and never count. When the overdue count is above the size (or the byte ring, the hard memory
// bound, is full), the rule of the "when full" setting decides (full_queue_verdict): Wait holds the message (nothing is lost), Drop
// drops it and counts it ("all notes off" and "all sound off" are always pushed), Drop but keep note-offs drops everything but
// releases (a release is pushed, in order, so no note hangs; held in front only when the ring is really full), Drop the oldest
// pushes (the audio thread drops the oldest overdue messages beyond the size, see apply_due_events).
bool SonivoxSynth::deliver_event(const output::BufferedEvent& ev)
{
    if (ev.length == 0) return true;   // markers are handled by the stage's reset action
    std::lock_guard<std::mutex> guard(queue_push_lock_);
    // releases owed from a panic marker go in first; until they are all in, this later message waits in the event
    // buffer (held, as for a full queue), so the order is kept.
    if (!push_owed_silence_locked()) return false;
    // a later piece of a System Exclusive message that lost a piece here is dropped too (Wait never drops, so never here).
    // a live message (source 1) is whole and from another sender: the song's piece rule never applies to it.
    const bool from_live = ev.source != 0;
    SysExPieces& take_pieces = from_live ? live_take_pieces_ : take_pieces_;   // the live stream has its own piece state
    if (take_pieces.skip(ev.bytes, ev.length)) {
        count_queue_drop(SynthStats::kDropFull, ev.bytes, ev.length);
        if (from_live) { dec_joined_live(1); live_drops_.fetch_add(1, std::memory_order_relaxed); }
        return true;
    }
    // in the Drop modes the rule below also applies while the audio thread runs but is behind (more than the size waiting
    // and something overdue: backlog_full), not only during a real stall. The newest are dropped here, on the sender's side, by the
    // chosen rule; "Drop the oldest" hands the message over and the audio thread drops the oldest beyond the size at the front of its
    // next block (before any hand-over to Sonivox). So the synth's backlog stays at its size even when the hand-over time limit
    // (apply_due_events) leaves messages for the next block. Plain Wait is unchanged (only a real stall or a full ring holds it); Wait
    // with its hand-over time-limited holds like this too (below).
    // "behind" is the audio thread's own verdict (review P2-1), checked only where the rule drops on this side (P2-3 b).
    // (review P2-1 of the Sonivox review): Wait with its hand-over time-limited holds here likewise (wait_backlog_full), so
    // its line stays at the size too (the message stays first in the event buffer; nothing is lost).
    const bool behind = sender_side_full() || wait_backlog_full();
    if (behind || overdue_beyond_size() > queue_limit_.load(std::memory_order_relaxed) || !queue_.fits(ev.length)) {
        // a live release is kept in every Drop mode (as in skip mode): a lost release would leave a note hanging.
        const int rule = (from_live && output::is_release_message(ev.bytes, ev.length) && queue_rule() != static_cast<int>(output::WhenFull::Wait))
            ? static_cast<int>(output::WhenFull::KeepNoteOffs) : queue_rule();
        switch (full_queue_verdict(rule, ev.bytes, ev.length)) {
        case QueueVerdict::Hold: return false;
        case QueueVerdict::Drop:
            count_queue_drop(SynthStats::kDropFull, ev.bytes, ev.length);
            if (from_live) { dec_joined_live(1); live_drops_.fetch_add(1, std::memory_order_relaxed); }
            take_pieces.dropped(ev.bytes, ev.length);
            return true;
        case QueueVerdict::Push: break;
        }
    }
    // Even: the moment the buffer accepted it; Bursts: the moment of this take (the stage decides).
    const int64_t stamp = static_cast<int64_t>(stage_.event_time_us(ev));
    if (!queue_.push(static_cast<uint32_t>(stamp), ev.bytes, ev.length, from_live)) return false;
    note_pushed(stamp);   // the stamp is the message's age reference, the same as the timed queue uses
    return true;
}

// Under queue_push_lock_ (the only writer): counts a record in and keeps a coarse history of the count, one entry a millisecond,
// for overdue_records(). Atomics only.
void SonivoxSynth::note_pushed(int64_t time_us)
{
    const uint64_t total = push_total_.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint32_t idx = hist_index_.load(std::memory_order_relaxed);
    const size_t slot = idx % kPushHistory;
    if (time_us - hist_time_[slot].load(std::memory_order_relaxed) < 1000 && hist_time_[slot].load(std::memory_order_relaxed) != 0) {
        hist_total_[slot].store(total, std::memory_order_release);   // same millisecond: the entry moves on
        return;
    }
    const size_t next = (idx + 1) % kPushHistory;
    hist_time_[next].store(time_us, std::memory_order_relaxed);
    hist_total_[next].store(total, std::memory_order_release);
    hist_index_.store(idx + 1, std::memory_order_release);
}

// Any thread. See the header. The push side's figure of the overdue backlog: 0 unless the audio thread is really stalled.
size_t SonivoxSynth::overdue_records() const
{
    const int64_t last = last_block_us_.load(std::memory_order_acquire);
    if (last == 0) return 0;
    if (static_cast<int64_t>(now_us()) - last <= stall_us_.load(std::memory_order_relaxed)) return 0;
    return overdue_estimate();
}

// Any thread. The records pushed longer ago than the overdue age and not yet taken (also while the audio thread runs).
// The history is read from the newest entry back, so the cost is about the overdue age in milliseconds (about a dozen entries).
size_t SonivoxSynth::overdue_estimate() const
{
    if (last_block_us_.load(std::memory_order_acquire) == 0) return 0;
    const int64_t now = static_cast<int64_t>(now_us());
    const int64_t cutoff = now - overdue_age_us_.load(std::memory_order_relaxed);
    const uint32_t idx = hist_index_.load(std::memory_order_acquire);
    uint64_t old_total = 0;   // records pushed at or before the cutoff
    for (size_t i = 0; i < kPushHistory; ++i) {
        const size_t slot = (idx - i) % kPushHistory;
        const int64_t t = hist_time_[slot].load(std::memory_order_relaxed);
        if (t <= cutoff) { old_total = hist_total_[slot].load(std::memory_order_acquire); break; }
    }
    const uint64_t total = push_total_.load(std::memory_order_relaxed);
    const uint64_t pending = queue_.pending_records();
    const uint64_t taken = total > pending ? total - pending : 0;
    return old_total > taken ? static_cast<size_t>(old_total - taken) : 0;
}

size_t SonivoxSynth::overdue_shown() const
{
    const int64_t last = last_block_us_.load(std::memory_order_acquire);
    if (last != 0 && static_cast<int64_t>(now_us()) - last > stall_us_.load(std::memory_order_relaxed)) return std::max(overdue_records(), overdue_.load(std::memory_order_acquire));
    return overdue_.load(std::memory_order_acquire);
}

// Render thread, render_lock_ held, at the start of a block: how many records at the front are overdue (see above). A timed record is
// overdue when it is more than one block past its place (the same test as the late-event counter). Without timing a record
// is overdue only when it arrived more than one audio callback plus one block before this callback: merely waiting for the next
// callback is not late, however many messages arrive in one callback. Live MIDI In records (the due flag) and records from before
// the first callback are applied at once and not counted.
bool SonivoxSynth::is_overdue_ts(uint32_t ts32, int64_t block_start_us) const
{
    const int64_t block_us = static_cast<int64_t>(block_) * 1000000 / rate_;
    const int64_t ts = expand_ts(ts32, callback_us_);
    if (ts < first_callback_us_) return false;
    if (!timed_) return ts < callback_us_ - callback_len_us_ - block_us;
    return ts + offset_us_ + delay_us_ + ov_lag_us_ < block_start_us - block_us;   // the place the catch-up moved it to
}

// (review P1-1): the count is kept from block to block. Before, every block walked the whole run of overdue records from the
// front, record by record (about 8 ns each on the PC), and with "Keep each audio block on time" that walk was taken out of the block's
// hand-over time: at sizes 100,000 and 400,000 (a line of 190,000 or 760,000 records) the walk alone used the time and the song moved
// at the 8 messages a block that always go. Now a block walks only the records that became overdue since the last block. The result
// is the same number as the walk from the front: a record is overdue when its stamp is before a limit (the block's place on the audio
// timeline minus the fixed delay and one block, or for untimed events the callback's start minus one callback and one block), and the
// count is the run at the front of the records that pass (records from before the first callback pass but are not counted).
// - The limit only grows from block to block as the clock moves on, so every record already walked stays overdue; records taken from
//   the front (handed over or dropped) are taken off with note_taken().
// - When the limit moves back (the audio timeline's anchor moved forward between callbacks, or the fixed delay grew), the walk goes
//   back to the newest place it stood at with a limit not above the new one (one of the last 64 blocks), and walks on from there.
// - The front passing the walk, records skipped by the engine's reset, a new ring, a new session or a change of timing start the walk
//   again from the front (once).
// A test switch compares every result with the old walk from the front (verify_overdue_count_for_test_).
size_t SonivoxSynth::count_overdue(int64_t block_start_us)
{
    const int64_t block_us = static_cast<int64_t>(block_) * 1000000 / rate_;
    // is_overdue_ts: timed, ts + offset + delay + catch-up lag < block_start - block; untimed, ts < callback - callback length - block.
    // the lag moves the limit back when it is raised (handled like a fixed delay that grew, below) and forward as it shrinks.
    const int64_t limit = timed_ ? block_start_us - block_us - offset_us_ - delay_us_ - ov_lag_us_ : callback_us_ - callback_len_us_ - block_us;
    uint64_t front_pos = 0, front_num = 0;
    queue_.front_mark(front_pos, front_num);   // skips the records the engine's reset discarded first
    bool restart = !ov_valid_ || queue_.skip_count() != ov_skips_ || ov_first_ != first_callback_us_ || ov_timed_ != timed_;
    if (!restart && front_num > ov_number_) {   // everything walked has been taken: walk on from the front
        ov_pos_ = front_pos; ov_number_ = front_num; ov_counted_ = ov_taken_;
    }
    if (!restart && limit < ov_limit_) {
        bool found = false;
        for (size_t i = 0; i < ov_mark_count_; ++i) {
            const OvMark& m = ov_marks_[(ov_mark_next_ + kOvMarks - 1 - i) % kOvMarks];
            if (m.limit > limit) continue;
            if (m.number >= front_num) { ov_pos_ = m.pos; ov_number_ = m.number; ov_counted_ = m.counted; found = true; }
            break;   // an older mark is not further on than this one
        }
        if (!found) restart = true;
    }
    if (restart) {
        ov_pos_ = front_pos; ov_number_ = front_num; ov_counted_ = ov_taken_ = 0;
        ov_skips_ = queue_.skip_count(); ov_first_ = first_callback_us_; ov_timed_ = timed_; ov_valid_ = true;
        ov_mark_count_ = 0;
    }
    const int64_t first = first_callback_us_, now = callback_us_;
    uint64_t counted = ov_counted_;
    const uint64_t end = queue_.end_mark();   // the records pushed so far; the test check below walks the same ones
    queue_.walk_from(ov_pos_, ov_number_, [&](uint32_t ts32, bool) {
        const int64_t ts = expand_ts(ts32, now);
        if (ts < first) return true;       // from before the first callback: applied at once, not counted
        if (ts >= limit) return false;     // not overdue; the records after it are not counted either
        ++counted;
        return true;
    }, end);
    ov_counted_ = counted;
    ov_limit_ = limit;
    ov_marks_[ov_mark_next_] = OvMark{ov_pos_, ov_number_, ov_counted_, limit};
    ov_mark_next_ = (ov_mark_next_ + 1) % kOvMarks;
    if (ov_mark_count_ < kOvMarks) ++ov_mark_count_;
    const size_t overdue = static_cast<size_t>(ov_counted_ - ov_taken_);
    if (verify_overdue_count_for_test_) {
        // the walk from the front covers the same records as the running walk: from the front found above (not
        // skipping again: a discard_pending from the sending thread may have come since) to `end`. Before, it read the queue's end again, and the event thread
        // could push records in between (held messages, already overdue, released after a stall): the walk counted them, the running
        // count only at the next block, and the check reported a mismatch (1 in about 70 runs of test_push_side_judges_a_real_stall).
#ifdef MIDIBN_SVFIXFLAKE_WIDEN
        std::this_thread::sleep_for(std::chrono::microseconds(300));   // stress build only (-DMIDIBN_SVFIXFLAKE_WIDEN): widens that gap
#endif
        size_t full = 0;
        uint64_t check_pos = front_pos, check_number = front_num;
        queue_.walk_from(check_pos, check_number, [&](uint32_t ts32, bool) {
            const int64_t ts = expand_ts(ts32, callback_us_);
            if (ts < first_callback_us_) return true;
            if (!is_overdue_ts(ts32, block_start_us)) return false;
            ++full;
            return true;
        }, end);
        if (full != overdue) overdue_count_mismatches_for_test_.fetch_add(1);
    }
    return overdue;
}

// Render thread, render_lock_ held: the front record (stamp ts32) is being taken from the timed queue. When count_overdue's walk had
// already counted it as overdue, it leaves the count.
void SonivoxSynth::note_taken(uint32_t ts32)
{
    if (ov_valid_ && queue_.front_number() < ov_number_ && expand_ts(ts32, callback_us_) >= first_callback_us_) ++ov_taken_;
}

// Render thread: a record is being dropped (Drop the oldest, too late): when it is a System Exclusive piece that does not end its
// message, the pieces after it are dropped too (render_skips_piece).
// (review P3-4): the record is read from the queue it is in (from_live_queue), as render_skips_piece does: a joined live
// record (live) sits in the song queue, not in the live queue.
void SonivoxSynth::note_render_drop(const uint8_t* head, size_t length, bool live, bool from_live_queue)
{
    uint8_t d[2] = {head[0], head[0]};
    TimedEventQueue& q = from_live_queue ? live_ : queue_;
    if (length > 1) q.copy(length - 1, &d[1], 1);
    (live ? live_render_pieces_ : render_pieces_).dropped(d, 2);
}

// Render thread, just before a record is handed to Sonivox. Mirrors Sonivox's own reading: sysex_open_ is true from an F0 record
// that did not end with F7 until the F7 (or any other status byte). A record that starts with a data byte is a later piece of a
// System Exclusive message: it is handed over only while Sonivox is inside the message we started (and no piece of it was dropped
// here). True = drop it. Also keeps sysex_open_ in step for every record that is handed over.
// the live stream has its own parser in Sonivox, so it has its own state (live = true). The record is read from live_
// (skip mode, from_live_queue) or from the song queue (a joined live record or a song record); both kinds of live record feed the
// one live stream.
// `whole` = the record's bytes in the ring when the caller has them (null: the last byte is copied from the queue).
bool SonivoxSynth::render_skips_piece(const uint8_t* head, size_t n, size_t length, bool live, bool from_live_queue, const uint8_t* whole)
{
    if (n == 0 || head[0] >= 0xF8) return false;   // real-time bytes and markers are no part of any message
    uint8_t last = head[0];
    TimedEventQueue& q = from_live_queue ? live_ : queue_;
    if (whole) last = whole[length - 1];
    else if (length > 1) q.copy(length - 1, &last, 1);
    const bool ends = last == 0xF7;
    SysExPieces& pieces = live ? live_render_pieces_ : render_pieces_;
    bool& open = live ? live_sysex_open_ : sysex_open_;
    if (head[0] < 0x80) {
        const bool drop = pieces.skipping || !open;
        if (drop) { pieces.skipping = !ends; return true; }
        if (ends) open = false;
        return false;
    }
    pieces.skipping = false;
    open = head[0] == 0xF0 && !ends;
    return false;
}

// Applies the event buffer settings (size, when full, wait limit, intake, Even or Bursts) to the stage. Called by the thread that pushes
// (before each message; cheap when nothing changed) and by init(). A change takes effect at once, also while playing.
void SonivoxSynth::sync_event_settings(bool force)
{
    const uint32_t v = settings_->evbuf_version.load(std::memory_order_acquire);
    if (!force && v == ev_applied_version_) return;
    std::lock_guard<std::mutex> config(ev_config_lock_);
    output::EventBufferSettings e;
    e.size = static_cast<uint32_t>(std::max(1, settings_->evbuf_size.load(std::memory_order_relaxed)));
    e.when_full = static_cast<output::WhenFull>(settings_->evbuf_when_full.load(std::memory_order_relaxed));
    e.wait_limit_ms = static_cast<uint32_t>(settings_->evbuf_wait_limit_ms.load(std::memory_order_relaxed));
    e.intake = static_cast<output::IntakeMode>(settings_->evbuf_intake.load(std::memory_order_relaxed));
    e.intake_step_us = static_cast<uint32_t>(settings_->evbuf_step_us.load(std::memory_order_relaxed));
    e.timing = settings_->evbuf_timing.load(std::memory_order_relaxed) ? output::EventTiming::Bursts : output::EventTiming::Even;
    stage_.apply(e);
    if (force) {
        stage_.set_clock([this] { return now_us(); });
        // (review P3-2): the reset no longer sets the count of joined live records to 0. A live record that joined just
        // after the reset (behind this marker in the event buffer, or about to be pushed) would lose its count, and a release sent
        // with "Live notes skip the song's queue" on could then overtake its press. The records really thrown away are taken off the
        // count instead (drain_live: the event buffer's and the song queue's discarded live records).
        stage_.start([this](const output::BufferedEvent& ev) { return deliver_event(ev); },
            [this] { std::lock_guard<std::mutex> guard(queue_push_lock_); queue_.discard_pending(); },
            [this] { silence_at_marker(); });
    }
    ev_applied_version_ = v;
}

void SonivoxSynth::apply_due_events(int64_t block_start_us)
{
    // Render thread, render_lock_ held. Hands to Sonivox every chunk whose place in the audio is before the middle of the block
    // that starts at block_start_us (so each chunk lands on the nearest block start: at most half a block, 2.9 ms, early or late).
    const int64_t half_block_us = static_cast<int64_t>(block_) * 500000 / rate_;
    // the Wait time limit "counting the mixing time" counts this block's hand-over time from here (the live drain and the
    // backlog count below are part of it). The clock is read only while that choice is on.
    // likewise in the Drop modes (with the setting below).
    // the user's setting "Keep each audio block on time" (default off; Wait only) is this budget; it wins over the
    // measurement switch while it is on. Read at every block, so a change applies at once, also while playing.
    // the setting applies with every "When full" choice; in the Drop choices it is the rule of the retired
    // test switch "Drop modes: time limit counting mixing time".
    const bool keep_block = settings_->keep_block_on_time.load(std::memory_order_relaxed);
    const int rule = queue_rule();
    const bool is_wait = rule == static_cast<int>(output::WhenFull::Wait);
    const bool wait_counts_mix = keep_block || (wait_time_limit_ && wait_limit_counts_mix_);
    const bool counts_mix = (is_wait ? wait_counts_mix : keep_block) && handover_time_limit_ && callback_end_ns_ != 0;
    const int64_t block_t0_ns = counts_mix ? limit_clock_ns() : 0;
    // the overdue backlog (time come, not yet taken) is counted and published; only what is beyond the size is dropped, by
    // the rule: Drop the oldest drops the oldest overdue ones, Drop the newest overdue ones, Drop but keep note-offs the newest overdue
    // ones but releases; "all notes off" and "all sound off" always stay. Wait never drops. Records are taken from the front, so the
    // order of what is kept is never changed. Messages merely waiting out the fixed delay are never touched here.
    // live MIDI In first: everything in the live queue goes to the live stream before any song record of this block.
    // (the settings box, off by default): the "evenly later" catch-up shrinks its lag by its share of this block first.
    smooth_lag_.configure(settings_->smooth_catchup_pct.load(std::memory_order_relaxed), settings_->smooth_max_ms.load(std::memory_order_relaxed));
    smooth_lag_.block(2 * half_block_us);
    uint32_t applied_n = 0;   // messages handed to Sonivox for this block (the timing log's BATCHING line)
    drain_live();
    heal_joined_live();
    const size_t size_limit = queue_limit_.load(std::memory_order_relaxed);
    // (project decision of 12-13: enabling the catch-up "causes notes to stop sounding/playing entirely while it's behind until
    // it recovers"): the catch-up holds the backlog back by its lag on purpose, so the overdue count and every drop decision measure
    // lateness against the moved place (ov_lag_us_). Before, they used the written place: everything the lag held counted as overdue,
    // and beyond the size the Drop rules dropped it (Drop the oldest: exactly the messages that were due now), so nothing sounded
    // until the lag was gone. The front record raises the lag first, as the loop below would when it reaches it, so a block that
    // finds the line late spreads it out instead of dropping it. Off (lag 0, shifted does nothing): exactly as before.
    if (timed_ && smooth_lag_.on()) {
        uint32_t fts32;
        size_t flen;
        bool flive = false;
        if (queue_.front(fts32, flen, &flive)) (void)smooth_lag_.shifted(expand_ts(fts32, callback_us_) + offset_us_ + delay_us_, block_start_us, half_block_us);
    }
    ov_lag_us_ = timed_ ? smooth_lag_.lag_us : 0;
    const size_t overdue = count_overdue(block_start_us);
    overdue_.store(overdue, std::memory_order_release);
    if (overdue > queue_peak_.load(std::memory_order_relaxed)) queue_peak_.store(static_cast<uint32_t>(overdue), std::memory_order_relaxed);
    // the time this block may spend handing messages over (Drop modes; a test may switch it off): until the
    // callback's end minus the mixing still to do in it (this block included), and at least a quarter of a block from now, so the
    // song always moves on even when mixing alone fills the callback.
    // Wait too only with the measurement switch (set_wait_time_limit_for_test; off).
    // or with the setting "Per-block time limit in Wait" (off by default), the same switch as a real setting.
    const bool wait_limit = wait_time_limit_ || settings_->wait_block_limit.load(std::memory_order_relaxed);
    const bool time_limited = (rule != static_cast<int>(output::WhenFull::Wait) || wait_limit || keep_block) && callback_end_ns_ != 0 && handover_time_limit_;
    int64_t deadline_ns = 0;
    // (project decision, option A: "Count the mixing too"): in Wait with the switch's third choice, each block
    // hands messages over only while (the hand-over time so far in this block + the mixing time measured on the previous block)
    // still fits in the block's own length (5.8 ms). The previous block's real measured figure, not a smoothed or padded one (the
    // user's words; no fixed margin). No quarter-block minimum as above: the first 8 messages of a block always go (the clock is
    // read every 8th), so the song always moves on even when mixing alone fills the block. Wait still never drops anything.
    // the same budget in the Drop choices while "Keep each audio block on time" is on. What does not fit
    // stays first in line; the block counts as behind, and in the next block the chosen Drop rule drops what is beyond the size.
    const bool mix_budget = counts_mix;
    // under that budget the first wait_floor_ messages (8 unless the debug test switch says 1, 2 or 4)
    // always go; then the clock is read every 8th message as before.
    const size_t floor_n = static_cast<size_t>(wait_floor_);
    if (time_limited) {
        const int64_t block_ns = static_cast<int64_t>(block_) * 1000000000 / rate_;
        if (mix_budget) deadline_ns = block_t0_ns + block_ns - last_mix_ns_;
        else deadline_ns = std::max(callback_end_ns_ - static_cast<int64_t>(blocks_left_) * mix_ns_avg_, limit_clock_ns() + block_ns / 4);
    }
    int64_t block_late_us = 0;   // the worst lateness of this block (messages given now, or the oldest one left waiting)
    bool cut = false;   // this block's hand-over stopped at the time limit with due messages left
    size_t handed = 0;         // records looked at for the hand-over in this block (the clock is read every 8th)
    // for the automatic voice limit: the messages newly held back or dropped, and what handing one over takes.
    const bool measure = auto_cap_was_on_ && time_limited;
    held_.late_ns = 0;
    if (auto_cap_was_on_) {
        const uint64_t drops = queue_dropped_total();
        held_msgs_ += static_cast<int64_t>(overdue) - static_cast<int64_t>(held_overdue_seen_) + (drops > held_drops_seen_ ? static_cast<int64_t>(drops - held_drops_seen_) : 0);
        held_overdue_seen_ = overdue;
        held_drops_seen_ = drops;
    }
    const int64_t hand_t0_ns = measure ? limit_clock_ns() : 0;
    size_t overdue_seen = 0;   // overdue records taken from the front so far in this block
    // prototype (default off): in the Drop modes a message more than this far behind its place is dropped by the rule.
    const int late_ms = settings_->late_drop_ms.load(std::memory_order_relaxed);
    const int64_t late_limit_us = (late_ms > 0 && rule != static_cast<int>(output::WhenFull::Wait)) ? static_cast<int64_t>(late_ms) * 1000 : 0;
    uint32_t ts32;
    size_t length;
    bool live = false;   // a joined live MIDI In record: timed like the song's, but written to the live stream
    auto pop_record = [&]() { if (live) dec_joined_live(1); note_taken(ts32); queue_.pop_front(length); };   // note_taken keeps the count
    // in Drop oldest notes (Drop oldest events keeps nothing) a song's release (note-off, pedal up) among the dropped oldest is not lost: the first one of each
    // note or pedal in this block's dropped part stays in its place and is played now, in order; a repeat of the same key there is
    // dropped (no note-on between them was played, since everything else in that part is dropped). 262 bytes on the stack, per block.
    std::bitset<output::kReleaseKeys> kept_release;
    while (queue_.front(ts32, length, &live)) {
        // the record is read where it lies in the ring; only one that wraps round the ring's end (or is shorter than the
        // 3 bytes looked at, the rest then being 0) is copied first.
        uint8_t spare[3] = {0, 0, 0};
        const uint8_t* const whole = queue_.front_data(length);
        if (!whole || length < sizeof(spare)) queue_.copy(0, spare, sizeof(spare));
        const uint8_t* const head = whole && length >= sizeof(spare) ? whole : spare;
        const size_t n = std::min(length, sizeof(spare));
        if (overdue_seen < overdue && is_overdue_ts(ts32, block_start_us)) {
            const size_t idx = overdue_seen++;   // 0 = the oldest overdue record
            bool drop = false;
            if (!is_never_dropped(head, n) && !(live && output::is_release_message(head, n))) {   // a live release is never dropped
                switch (static_cast<output::WhenFull>(rule)) {
                case output::WhenFull::DropOldest: drop = overdue > size_limit && idx < overdue - size_limit; break;   // events: nothing kept
                case output::WhenFull::DropOldestNotes:
                    drop = overdue > size_limit && idx < overdue - size_limit;
                    if (drop && output::is_release_message(head, n)) {
                        const uint32_t k = output::release_key(head);
                        if (!kept_release.test(k)) { kept_release.set(k); drop = false; }
                    }
                    break;
                case output::WhenFull::Drop: drop = idx >= size_limit; break;
                case output::WhenFull::KeepNoteOffs: drop = idx >= size_limit && !output::is_release_message(head, n); break;
                default: break;   // Wait: nothing is ever dropped
                }
            }
            if (drop) {
                count_queue_drop(output::drops_oldest(static_cast<output::WhenFull>(rule)) ? SynthStats::kDropOldest : SynthStats::kDropFull, head, n);
                note_render_drop(head, length, live, false);
                pop_record();
                continue;
            }
        }
        if (timed_) {
            const int64_t ts = expand_ts(ts32, callback_us_);
            // with the catch-up on, its lag moves the place (and a message that would be late raises the lag, so the ones
            // after it keep their spacing instead of all going in this block); off, lag_us is 0: as before.
            const int64_t base = ts + offset_us_ + delay_us_;
            if (base + smooth_lag_.lag_us >= block_start_us + half_block_us) break;   // not yet: a later block
            if (smooth_lag_.on()) (void)smooth_lag_.shifted(base, block_start_us, half_block_us);
        }
        // in the Drop modes the hand-over stops when the time this block may use is gone, so the block (and the sound) stays
        // on time; what is left stays first in line for the next block, where the rule drops what is beyond the size. Not a cap: the
        // synth takes every message it can within the time; Wait never stops here (Wait is unchanged).
        if (time_limited) {
            if ((mix_budget ? (handed >= floor_n && ((handed - floor_n) & 7) == 0) : (handed & 7) == 0) && limit_clock_ns() >= deadline_ns) {
                handover_cut_blocks_.fetch_add(1, std::memory_order_relaxed);
                cut = true;
                if (measure) {   // how late the oldest one left is (untimed: how long before this callback it arrived)
                    const int64_t ts = expand_ts(ts32, callback_us_);
                    const int64_t late = timed_ ? block_start_us - (ts + offset_us_ + delay_us_ + smooth_lag_.lag_us) : callback_us_ - ts;
                    held_.late_ns = late > 0 ? late * 1000 : 1;
                }
                if (timed_) {   // the first message left behind shows with its age, by the rule of Late messages below (it is
                                // counted there once, when it is played); not a note the lateness limit will drop: it never sounds
                    const int64_t ts = expand_ts(ts32, callback_us_), place = ts + offset_us_ + delay_us_, late = block_start_us - place;
                    const bool drops = late_limit_us > 0 && late - smooth_lag_.lag_us > late_limit_us && !is_never_dropped(head, n) && !output::is_release_message(head, n);
                    if (ts >= first_callback_us_ && late > 2 * half_block_us && !drops) {
                        block_late_us = std::max(block_late_us, late);
                        if (static_cast<uint64_t>(late) > late_max_us_.load(std::memory_order_relaxed)) late_max_us_.store(static_cast<uint64_t>(late), std::memory_order_relaxed);
                    }
                }
                break;
            }
            ++handed;
        }
        if (timed_) {
            const int64_t ts = expand_ts(ts32, callback_us_);
            const int64_t place = ts + offset_us_ + delay_us_;
#ifdef MIDIBN_WIN98_BUILD
            {   // Windows 98 timing log (trial 8): rendered minus intended, per note-on
                uint8_t h[3] = {0, 0, 0};
                const size_t hn = std::min(length, queue_.copy(0, h, sizeof(h)));
                if (!live && is_note_on(h, hn)) {
                    const int64_t err = block_start_us - place;
                    W98NoteTiming& w = w98_notes_;
                    if (w.notes == 0 || err < w.err_min_us) w.err_min_us = err;
                    if (w.notes == 0 || err > w.err_max_us) w.err_max_us = err;
                    w.err_sum_us += err;
                    ++w.notes;
                    if (err > 2 * half_block_us) ++w.late;
                    w98timing::note_on(block_start_us, place, h[1]);   //
                }
            }
#endif
            if (ts >= first_callback_us_ && place < block_start_us - 2 * half_block_us) {   // more than one block after its place
                const uint64_t late = static_cast<uint64_t>(block_start_us - place);
                // the lateness limit counts from the place the catch-up moved the message to (lag 0 while it is off).
                if (late_limit_us > 0 && block_start_us - (place + smooth_lag_.lag_us) > late_limit_us) {
                    const bool keep = is_never_dropped(head, n) ||
                        output::is_release_message(head, n);   // a release is never dropped
                    if (!keep) {
                        count_queue_drop(SynthStats::kDropLate, head, n);   // "dropped, too late"; not counted as a late event
                        note_render_drop(head, length, live, false);
                        pop_record();
                        continue;
                    }
                }
                // The chunk reached the audio thread after its place had passed (a late callback, or a delay too short): it is
                // applied now, and counted with how late it was.
                late_events_.fetch_add(1, std::memory_order_relaxed);
                if (late > late_max_us_.load(std::memory_order_relaxed)) late_max_us_.store(late, std::memory_order_relaxed);
                block_late_us = std::max(block_late_us, static_cast<int64_t>(late));   //
            }
        }
        {
            // the last safety check: never hand Sonivox a piece whose start it did not get.
            if (render_skips_piece(head, n, length, live, false, whole)) {
                count_queue_drop(output::drops_oldest(static_cast<output::WhenFull>(rule)) ? SynthStats::kDropOldest : SynthStats::kDropFull, head, n);
                pop_record();
                continue;
            }
            // a song's note start handed to Sonivox (counted before the record leaves the queue, so an empty queue
            // means every one is counted; see render_gate_wait).
            if (late_tap_ && timed_ && is_note_on(head, n)) late_tap_->push_back(static_cast<int32_t>(block_start_us - (expand_ts(ts32, callback_us_) + offset_us_ + delay_us_)));   // tests only
            if (!live && is_note_on(head, n)) rw_applied_.store(rw_applied_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
            ++applied_n;
        }
        size_t offset = 0;
        while (offset < length) {
            const bool in_place = whole && length <= scratch_.size();   // one write, as the copy would have been
            const size_t count = in_place ? length : queue_.copy(offset, scratch_.data(), scratch_.size());
            if (count == 0) break;
            const uint8_t* const src = in_place ? whole : scratch_.data();
            EAS_RESULT result = lib_->WriteMIDIStream(static_cast<EAS_DATA_HANDLE>(eas_), static_cast<EAS_HANDLE>(live ? live_stream_ : stream_),
                                                    const_cast<EAS_U8*>(src), static_cast<EAS_I32>(count));   // (only read)
            if (result != EAS_SUCCESS) render_errors_.fetch_add(1, std::memory_order_relaxed);
            bytes_rendered_.fetch_add(count, std::memory_order_relaxed);
            if (render_tap_) render_tap_->insert(render_tap_->end(), src, src + count);   // tests only
            offset += count;
        }
        pop_record();
    }
    if (measure && applied_n >= 8) {   // an interruption counts at most as one block; about the last 20,000 messages count
        const int64_t took = limit_clock_ns() - hand_t0_ns, most = static_cast<int64_t>(block_) * 1000000000 / rate_;
        hand_ns_sum_ += took < 0 ? 0 : std::min(took, most);
        hand_n_sum_ += applied_n;
        if (hand_n_sum_ > 20000) { hand_ns_sum_ /= 2; hand_n_sum_ /= 2; }
    }
    late_now_.block(static_cast<int64_t>(block_) * 1000000 / rate_, block_late_us);   
    // (review P2-1): the audio thread's own verdict for the sender (backlog_full): behind when this block's hand-over was
    // cut with due messages left, or when it began with messages overdue on the audio timeline. A late audio call that the timeline
    // absorbs, and messages merely waiting out the fixed delay, never set it.
    behind_.store(cut || overdue > 0, std::memory_order_release);
    // (review P2-1): the same verdict for Wait, only while Wait's hand-over is time-limited (see wait_backlog_full).
    wait_behind_.store(is_wait && time_limited && (cut || overdue > 0), std::memory_order_release);
#ifdef MIDIBN_WIN98_BUILD
    w98timing::block_messages(applied_n);   //
#else
    (void)applied_n;
#endif
}

void SonivoxSynth::apply_settings()
{
    // Render thread, render_lock_ held, before the MIDI of this buffer is read.
    const uint32_t version = settings_->version.load(std::memory_order_acquire);
    if (version == applied_version_) return;
    applied_version_ = version;
    EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(eas_);

    // Volume: Sonivox's master volume (1 dB steps, applied to the mix before Sonivox saturates it to 16 bits) takes the part
    // of the volume that is a whole number of decibels, rounded so that what is left for the finished buffer is a small
    // reduction (never an increase). A lower volume therefore gives the loud passages headroom instead of just turning
    // clipped audio down. At 0 percent the master stays where it is and the ramped gain brings the output to exact silence.
    const int percent = settings_->volume_percent.load();
    int master = master_applied_;
    bool fine_reset = false;     // the library's fine-gain ramp must start from gain_ (limiter just switched on, or the master step moved)
    if (percent > 0) {
        const double db = 20.0 * std::log10(static_cast<double>(percent) / 100.0);
        master = 90 + static_cast<int>(std::ceil(db - 1e-9));
        master = master < 0 ? 0 : (master > 100 ? 100 : master);
    }
    if (master != master_applied_) {
        if (lib_->SetMasterVolume(data, master) == EAS_SUCCESS) {
            gain_ *= static_cast<float>(std::pow(10.0, (master_applied_ - master) / 20.0));   // the total does not jump
            master_applied_ = master;
            fine_reset = true;
        } else {
            render_errors_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    gain_target_ = static_cast<float>(static_cast<double>(percent) / 100.0 / std::pow(10.0, (master_applied_ - 90) / 20.0));

    const bool limiter = settings_->limiter_on.load();
    if (limiter != limiter_applied_) {
        lib_->SetLimiter(data, limiter ? 1 : 0);
        limiter_applied_ = limiter;
        limiter_state_.store(limiter, std::memory_order_relaxed);
        if (limiter) fine_reset = true;
    }
    // With the limiter on, the whole volume is applied inside Sonivox before the limiter (the master step, then the finer gain),
    // so the limiter really is the last stage and the volume cannot lower the level after it (apply_gain does nothing then).
    if (limiter_applied_) {
        const long target = std::lround(static_cast<double>(gain_target_) * 65536.0);
        lib_->SetFineGain(data, static_cast<EAS_I32>(target), fine_reset ? static_cast<EAS_I32>(std::lround(static_cast<double>(gain_) * 65536.0)) : -1);
    }

    // "Voices per key" (0 = no limit): takes effect for the notes that start from now on.
    {
        const int same_key = settings_->same_key_limit.load();
        if (same_key != applied_same_key_) {
            lib_->SetSameKeyLimit(data, static_cast<EAS_I32>(same_key));
            applied_same_key_ = same_key;
            same_key_applied_.store(static_cast<uint32_t>(same_key), std::memory_order_relaxed);
        }
    }
    // (the voice limit: apply_voice_limit, at every call, because the automatic voice limit changes it without a settings version)

    // Reverb. Sonivox starts with it bypassed. Changing the preset makes Sonivox reload that preset's own wet level inside
    // the next block, so the wet level is set again right after that block (render()).
    reverb_amount_ = settings_->reverb_amount.load();
    if (lib_->has_reverb) {   // the mono builds have no reverb (Sonivox's reverb is stereo only): the settings wait
        EAS_RESULT r = lib_->SetParameter(data, EAS_MODULE_REVERB, EAS_PARAM_REVERB_PRESET, settings_->reverb_preset.load());
        r |= lib_->SetParameter(data, EAS_MODULE_REVERB, EAS_PARAM_REVERB_BYPASS, settings_->reverb_on.load() ? 0 : 1);
        r |= lib_->SetParameter(data, EAS_MODULE_REVERB, EAS_PARAM_REVERB_WET, reverb_amount_ * 32767 / SynthSettings::kAmountMax);
        if (r != EAS_SUCCESS) render_errors_.fetch_add(1, std::memory_order_relaxed);
        reverb_wet_pending_ = true;
    }
}

void SonivoxSynth::apply_gain(int16_t* out, size_t frames)
{
    // The master volume: a gain on the finished buffer, ramped across it so a slider move makes no click. (Limiter on: Sonivox
    // applies it before the limiter; here only the gain reached so far is read back, so switching the limiter off continues from it.)
    if (limiter_applied_) {
        gain_ = static_cast<float>(lib_->FineGain(static_cast<EAS_DATA_HANDLE>(eas_))) / 65536.0f;
        return;
    }
    if (gain_ == 1.0f && gain_target_ == 1.0f) return;
    const float from = gain_, to = gain_target_;
#if defined(MIDIBN_WIN98_BUILD)
    // whole-number ramp (sv_int_gain.h); no floating point per sample on a 386 without a maths chip
    sv_int_gain_ramp(out, frames, kChannels, static_cast<int32_t>(std::lround(static_cast<double>(from) * 65536.0)),
                     static_cast<int32_t>(std::lround(static_cast<double>(to) * 65536.0)));
    gain_ = to;
    return;
#endif
    const size_t total = frames * kChannels;
    for (size_t i = 0; i < total; ++i) {
        const float g = from + (to - from) * static_cast<float>(i / kChannels + 1) / static_cast<float>(frames);
        float v = static_cast<float>(out[i]) * g;
        v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
        out[i] = static_cast<int16_t>(v < 0 ? v - 0.5f : v + 0.5f);
    }
    gain_ = to;
}

void SonivoxSynth::update_meter(const int16_t* out, size_t frames, size_t clipped, double real_peak, double real_clip)
{
    uint32_t peak = 0;
    for (size_t i = 0, n = frames * kChannels; i < n; ++i) {
        const uint32_t a = static_cast<uint32_t>(out[i] < 0 ? -static_cast<int>(out[i]) : out[i]);
        if (a > peak) peak = a;
    }
    // The real height (above 32768 when the mix was louder than full scale) replaces the clamped 16-bit peak whenever it is higher.
    if (real_peak > static_cast<double>(peak)) peak = real_peak >= 4294967295.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(real_peak + 0.5);
    // Peak hold: jumps up at once, falls 10 percent per buffer (about a tenth of a second per halving of the level).
    const uint32_t held = peak_hold_.load(std::memory_order_relaxed);
    const uint32_t fallen = held - (held + 9) / 10;
    peak_hold_.store(peak > fallen ? peak : fallen, std::memory_order_relaxed);
    if (clipped) {
        // The measured height of the clipped peak (see SynthStats::clip_level_milli): measures the mix inside Sonivox
        // before it saturates, so this is a real value, no longer an estimate from the share of clipped samples, and no longer
        // capped at +12 dB.
        const double level = real_clip / 32768.0;
        uint32_t milli = level >= 4294967.0 ? 4294967000u : static_cast<uint32_t>(std::ceil(level * 1000.0));
        if (milli < 1001) milli = 1001;   // clipped at all means above the limit
        if (milli > clip_level_milli_.load(std::memory_order_relaxed)) clip_level_milli_.store(milli, std::memory_order_relaxed);   // (a clear at the same moment may lose one buffer: harmless)
        clipped_buffers_.fetch_add(1, std::memory_order_relaxed);
        clipped_samples_.fetch_add(clipped, std::memory_order_relaxed);
    }
}

void SonivoxSynth::render(int16_t* out, size_t frames)
{
    using clock = std::chrono::steady_clock;
    const clock::time_point t0 = clock::now();
    std::lock_guard<std::mutex> guard(render_lock_);
    if (hook_) hook_();
    // a block is asked for, so the sound is back: the next loss counts its 2 s afresh, also when no message came in between
    if (live_lost_since_ms_.load(std::memory_order_relaxed) != 0) live_lost_since_ms_.store(0, std::memory_order_relaxed);
    if (!eas_) {
        std::memset(out, 0, frames * kChannels * sizeof(int16_t));
        return;
    }
    EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(eas_);
    apply_settings();
    apply_voice_limit(data);
    // "Stop and jump": Cut at once (the library's own all-notes-off) or Let notes fade out; read at every callback.
    lib_->SetNotesOffFade(data, settings_->stop_cut.load(std::memory_order_relaxed) ? 0 : 1);
    // "Faster release fade" (Performance section): read at every callback, so it takes effect at once, also while playing.
    lib_->SetFastRelease(data, settings_->fast_release.load(std::memory_order_relaxed) ? 1 : 0);
    // "Voice cutting": read at every callback (one byte stored in this engine's voice manager), in force at the next cut.
    lib_->SetStealRule(data, static_cast<EAS_I32>(settings_->steal_rule.load(std::memory_order_relaxed)));
    if (switch_poll_calls_-- == 0) { switch_poll_calls_ = 255; poll_test_switches(); }   // about every 1.5 to 3 s
    {
        // A DLS bank was loaded or removed (on another thread): install it here, the only thread that touches Sonivox.
        const uint32_t generation = settings_->dls.generation();
        if (generation != applied_dls_gen_) {
            if (applied_dls_gen_ == 0xFFFFFFFFu && !settings_->dls.loaded()) applied_dls_gen_ = generation;   // nothing to do yet
            else { applied_dls_gen_ = settings_->dls.install(eas_, stream_, lib_); rebase_counters(); }
        }
    }
    // ---- where this callback sits on the audio timeline (for timed events) ----
    const int64_t rate = rate_;
    callback_us_ = static_cast<int64_t>(now_us());
    if (prev_end_us_ >= 0 && callback_us_ - prev_end_us_ > kGovernorGapUs) governor_stop();   //
    callback_len_us_ = static_cast<int64_t>(frames) * 1000000 / rate;
    last_block_us_.store(callback_us_, std::memory_order_release);   // tells the push side the audio thread is running
    if (frames > max_callback_frames_) max_callback_frames_ = frames;
    {
        const int64_t buffer_us = static_cast<int64_t>(frames) * 1000000 / rate;
        const int64_t out_us = static_cast<int64_t>(out_frames_) * 1000000 / rate;
        const int64_t candidate = out_us - callback_us_;
        // wake-ups of the sound thread. A callback that starts less than 2 ms after the previous one ended was made in
        // the same wake-up (the thread did not wait for the device in between): it renders ahead, so its candidate is higher than
        // the first one's by the sound made before it in that wake-up.
        const bool follower = prev_end_us_ >= 0 && callback_us_ - prev_end_us_ < 2000;
        wake_audio_us_ = (follower ? wake_audio_us_ : 0) + buffer_us;
        if (!follower) wake_counted_ = anchored_;   // the wake-up that anchors the mapping (the output's first fill) is not counted
        int64_t stall_limit_us = 3 * std::max<int64_t>(buffer_us, 10000);
        if (burst_mapping_ == 1) {
            // Steady: the mapping still follows the highest value (so a note that arrives between two wake-ups still reaches its
            // place), but a first callback of a wake-up that sits lower by up to the largest wake-up's extra sound is not a stall.
            // Before, with 62.5 ms wake-ups of 3 to 6 buffers of 20 ms (Windows 9x), that drop (40 to 100 ms) passed the 60 ms
            // stall limit, so the mapping jumped down and up again every few wake-ups and the notes waiting for the next buffers
            // came about 40 ms late. With one callback per wake-up (every other system) the limit is unchanged.
            if (wake_counted_ && wake_audio_us_ > max_wake_audio_us_) max_wake_audio_us_ = wake_audio_us_;
            stall_limit_us += std::max<int64_t>(0, max_wake_audio_us_ - buffer_us);
        }
        if (!anchored_) {
            anchored_ = true;
            offset_us_ = candidate;
            first_callback_us_ = callback_us_;
        } else if (burst_mapping_ == 2 && follower) {
            // comparison mode: the later callbacks of a wake-up leave the mapping as it is
        } else if (candidate >= offset_us_) {
            offset_us_ = candidate;                       // the audio is not behind the clock: follow it up at once
        } else if (offset_us_ - candidate > stall_limit_us) {
            offset_us_ = candidate;                       // the output stalled (or was restarted): start again from here
        } else {
            offset_us_ = std::max(candidate, offset_us_ - buffer_us / 5000);   // a late callback changes nothing; slow drift is followed
        }
        const int64_t delay_frames = event_delay_frames_override_ > 0 ? event_delay_frames_override_
                                                                     : static_cast<int64_t>(std::max<size_t>(max_callback_frames_, block_));
        delay_us_ = delay_frames * 1000000 / rate;
        event_delay_us_stat_.store(static_cast<uint32_t>(delay_us_), std::memory_order_relaxed);
        // for the push side's judgement of a stall: the same limit as the clock re-anchoring above (a gap beyond it is a
        // real stall), and how old a waiting message is when it counts as overdue (timed: the delay plus one block; untimed: one
        // callback plus one block).
        const int64_t block_us = static_cast<int64_t>(block_) * 1000000 / rate;
        stall_us_.store(3 * std::max<int64_t>(buffer_us, 10000), std::memory_order_relaxed);
        overdue_age_us_.store(timed_ ? delay_us_ + block_us : buffer_us + block_us, std::memory_order_relaxed);
    }
    // "Same thread as the audio": the messages that wait in the event buffer when this callback starts are taken here (at most
    // "size" of them, so a small size slows the player down much more than with the separate event thread). The render thread
    // never waits: a full timed queue counts as overflow.
    stage_.on_audio_block();
    {
        // the window of this callback for the Drop modes' hand-over time limit (see apply_due_events): it should end
        // within its own length (minus a tenth for the work after the blocks), counted from when it started.
        // a test's own clock when one is set (set_handover_clock_for_test).
        const int64_t start_ns = handover_clock_ ? handover_clock_() : std::chrono::duration_cast<std::chrono::nanoseconds>(t0.time_since_epoch()).count();
        callback_start_ns_ = start_ns;
        callback_end_ns_ = start_ns + static_cast<int64_t>(frames) * 900000000 / rate;
        const size_t carried = carry_len_ - std::min(carry_pos_, carry_len_);
        blocks_left_ = frames > carried ? (frames - carried + block_ - 1) / block_ : 0;
    }
    size_t done = 0;
    while (done < frames) {
        // Whole frames left over from the last block first.
        if (carry_pos_ < carry_len_) {
            const size_t n = std::min(frames - done, carry_len_ - carry_pos_);
            std::memcpy(out + done * kChannels, carry_.data() + carry_pos_ * kChannels, n * kChannels * sizeof(int16_t));
            carry_pos_ += n;
            done += n;
            continue;
        }
        const clock::time_point td0 = clock::now();
        // MIDI whose place in the audio is at this block (all that arrived, when events are not timed) takes effect in it.
        apply_due_events(static_cast<int64_t>(block_index_ * block_) * 1000000 / rate);
        const uint64_t drain_us = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - td0).count());
        drain_us_.fetch_add(drain_us, std::memory_order_relaxed);
        if (drain_us > max_drain_us_.load(std::memory_order_relaxed)) max_drain_us_.store(drain_us, std::memory_order_relaxed);   // only this thread writes it
        int16_t* target = (frames - done >= static_cast<size_t>(block_)) ? out + done * kChannels : carry_.data();
        EAS_I32 generated = 0;
        const clock::time_point te0 = clock::now();
        const int64_t test_te0 = handover_clock_ ? handover_clock_() : 0;   // a test's clock (set_handover_clock_for_test)
        // a mono build renders one channel; each sample is then written to both (everything after the synth is stereo)
        const bool mono = lib_->channels == 1;
        EAS_RESULT result = lib_->Render(data, mono ? mono_buf_.data() : target, block_, &generated);
        if (mix_cost_for_test_) mix_cost_for_test_();   // tests only: mixing "costs" time on the test's clock
        {
            const int64_t real_mix_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - te0).count();
            eas_us_.fetch_add(static_cast<uint64_t>(real_mix_ns / 1000), std::memory_order_relaxed);
            const int64_t mix_ns = handover_clock_ ? handover_clock_() - test_te0 : real_mix_ns;
            // smoothed over about 8 blocks, but a slower block counts at once (the limit must not trust a stale low figure)
            // (review P3-2) measured on the LG G6 and kept: "the larger of the last two" kept about 1.5 % more messages in
            // Drop newest and Drop but keep note-offs but gave about twice as many late audio calls (31 against 13 in six runs).
            mix_ns_avg_ = mix_ns > mix_ns_avg_ ? mix_ns : mix_ns_avg_ + (mix_ns - mix_ns_avg_) / 8;
            held_.voice_ns += mix_ns;   //
            last_mix_ns_ = mix_ns;   // the next block's budget counts this block's mixing as measured
            {
                // (project decision): tell Sonivox whether the synth is behind, for its cheaper rule for choosing
                // the voice to cut (used only while every voice is busy). Same definition as the offline measurements: hand-over plus
                // mixing time of the last 17 blocks over their length, and at least one voice was cut in those blocks.
                EAS_U32 vc[5] = {0, 0, 0, 0, 0};
                lib_->VoiceCounters(data, vc);
                const uint32_t stolen_now = static_cast<uint32_t>(vc[0]);
                const int64_t block_ns = static_cast<int64_t>(drain_us) * 1000 + mix_ns;
                behind_sum_ns_ += block_ns - behind_ns_[behind_pos_];
                behind_ns_[behind_pos_] = block_ns;
                behind_stolen_[behind_pos_] = stolen_now - behind_stolen_prev_;
                behind_stolen_prev_ = stolen_now;
                behind_pos_ = (behind_pos_ + 1) % kBehindWindow;
                uint32_t cut = 0;
                for (int k = 0; k < kBehindWindow; ++k) cut += behind_stolen_[k];
                const int64_t window_ns = static_cast<int64_t>(kBehindWindow) * block_ * 1000000000LL / rate;
                // the setting off = never behind, so Sonivox's own rule always (also over the test hook)
                const bool cheap = settings_->cheap_steal_when_behind.load(std::memory_order_relaxed);
                lib_->SetBehind(data, !cheap ? 0 : behind_forced_ >= 0 ? behind_forced_ : ((behind_sum_ns_ > window_ns && cut > 0) ? 1 : 0));
            }
            if (blocks_left_ > 0) --blocks_left_;
        }
        if (result != EAS_SUCCESS || generated != block_) {
            render_errors_.fetch_add(1, std::memory_order_relaxed);
            std::memset(target, 0, static_cast<size_t>(block_) * kChannels * sizeof(int16_t));
        } else if (mono) {
            const int16_t* m = mono_buf_.data();
            for (int i = 0; i < block_; ++i) target[2 * i] = target[2 * i + 1] = m[i];
        }
        blocks_rendered_.fetch_add(1, std::memory_order_relaxed);
        ++block_index_;
        if (reverb_wet_pending_) {
            reverb_wet_pending_ = false;
            if (lib_->SetParameter(data, EAS_MODULE_REVERB, EAS_PARAM_REVERB_WET, reverb_amount_ * 32767 / SynthSettings::kAmountMax) != EAS_SUCCESS)
                render_errors_.fetch_add(1, std::memory_order_relaxed);
        }
        if (target == carry_.data()) {
            carry_pos_ = 0;
            carry_len_ = block_;
        } else {
            done += block_;
        }
    }
    // releases a full timed queue could not take at the panic marker are pushed now that this callback has emptied
    // it, even when no later message comes to push them. Never waits: if the sending side holds the lock, it pushes them itself;
    // if the reset action holds it (it does not push them), the next callback tries again.
    if (silence_owed_.load(std::memory_order_acquire) != 0 && queue_push_lock_.try_lock()) {
        push_owed_silence_locked();
        queue_push_lock_.unlock();
    }
    // Clipping is what Sonivox's own saturation did: count the samples at the 16-bit limits before the fine gain.
    size_t clipped = 0;
    for (size_t i = 0, n = frames * kChannels; i < n; ++i)
        if (out[i] >= 32767 || out[i] <= -32768) ++clipped;
    // the real height of the mix, taken inside Sonivox before it saturates to 16 bits (limiter off) or before the limiter
    // (limiter on; the whole volume is already in it). With the limiter off the finer part of the volume comes after the saturation,
    // so the height at the output is the pre-saturation height times that gain (the larger end of the ramp across this buffer).
    const double pre = static_cast<double>(lib_->TakePrePeak(static_cast<EAS_DATA_HANDLE>(eas_)));
    const double pre_scale = limiter_applied_ ? 1.0 : static_cast<double>(std::max(gain_, gain_target_));
    const double pre_clip = pre;   // the height of the clipped mix before the fine gain: what clip_level_milli is about
    apply_gain(out, frames);
    update_meter(out, frames, clipped, pre * pre_scale, pre_clip);
    if (limiter_applied_) {
        // Limit level: the highest pre-limiter height of the buffers in which Sonivox's limiter acted (its block total rose).
        const uint64_t lim_total = lib_->LimiterBlocks(static_cast<EAS_DATA_HANDLE>(eas_));
        if (lim_total > limiter_seen_) {
            const double level = pre / 32768.0;
            uint32_t milli = level >= 4294967.0 ? 4294967000u : static_cast<uint32_t>(std::ceil(level * 1000.0));
            if (milli < 1001) milli = 1001;
            if (milli > limit_level_milli_.load(std::memory_order_relaxed)) limit_level_milli_.store(milli, std::memory_order_relaxed);
        }
        limiter_seen_ = lim_total;
        // the limiter's ceiling hits and its largest gain change within one block in this buffer
        EAS_U32 hits = 0;
        EAS_I32 ratio = 65536;
        lib_->TakeLimiterStats(static_cast<EAS_DATA_HANDLE>(eas_), &hits, &ratio);
        if (hits) ceiling_hits_.fetch_add(hits, std::memory_order_relaxed);
        if (ratio > 0 && ratio < 65536) {
            const uint32_t cdb = static_cast<uint32_t>(std::ceil(-2000.0 * std::log10(ratio / 65536.0)));
            if (cdb > gain_swing_centi_db_.load(std::memory_order_relaxed)) gain_swing_centi_db_.store(cdb, std::memory_order_relaxed);
        }
    }
    out_frames_ += frames;
    prev_end_us_ = static_cast<int64_t>(now_us());   // where this callback ended (wake-ups, see above)
    const uint32_t active = static_cast<uint32_t>(lib_->StreamActiveVoices(static_cast<EAS_HANDLE>(stream_)));
    voices_.store(active, std::memory_order_relaxed);
    if (active > peak_voices_.load(std::memory_order_relaxed)) peak_voices_.store(active, std::memory_order_relaxed);
    if (rw_on_.load(std::memory_order_relaxed)) publish_render_wait(active);   // (test only, off)
    read_counters();
    uint64_t us = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - t0).count());
    if (call_time_from_clock_ && handover_clock_) us = static_cast<uint64_t>((handover_clock_() - callback_start_ns_) / 1000);   // tests only
    uint64_t seen = max_render_us_.load(std::memory_order_relaxed);
    while (us > seen && !max_render_us_.compare_exchange_weak(seen, us, std::memory_order_relaxed)) {}
    const uint64_t budget_us = static_cast<uint64_t>(frames) * 1000000u / rate_;
    if (budget_us) {   // the worst call as a share of ITS OWN length (an output may ask for 128 frames per call or for a whole buffer)
        const uint64_t permille = us * 1000u / budget_us;
        uint64_t seen_ratio = max_render_permille_.load(std::memory_order_relaxed);
        while (permille > seen_ratio && !max_render_permille_.compare_exchange_weak(seen_ratio, permille, std::memory_order_relaxed)) {}
    }
    render_us_total_.fetch_add(us, std::memory_order_relaxed);
    render_calls_.fetch_add(1, std::memory_order_relaxed);
    if (us > budget_us) slow_buffers_.fetch_add(1, std::memory_order_relaxed);
    if (governor_) {
        if (settings_->overload_relief_on.load(std::memory_order_relaxed)) {
            run_governor(us, budget_us, active);
        } else if (governor_active_ || gov_count_) {   // switched off: stop at once, forget the measured load
            governor_stop();
        }
    }
    run_auto_voices(us, budget_us, active);
    if (log_enabled_) log_window(us, budget_us);
}

// render thread, render_lock_ held, before a call's work. The voice limit in force: the user's limit (capped at the build's
// maximum) exactly as before while "Automatic voice limit" is off; while on, the smaller of that and the automatic limit.
void SonivoxSynth::apply_voice_limit(void* data_handle)
{
    EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(data_handle);
    int voices = std::min(settings_->voice_limit.load(), max_voices());
    if (voices < 1) voices = 1;
    const bool on = settings_->auto_voices.load(std::memory_order_relaxed);
    if (on != auto_cap_was_on_ || auto_cap_restart_.exchange(false, std::memory_order_acq_rel)) { auto_cap_.reset(voices); held_restart(); }   // on, off, a new song
    auto_cap_was_on_ = on;
    if (on) {
        if (auto_cap_.user_limit() != voices) { auto_cap_.reset(voices); }   // the user's limit changed: in force at once
        voices = std::min(voices, auto_cap_.cap());
    }
    if (voices != applied_voices_) {
        // in force at once, as before, but the tables are not grown here (service_voice_room asks the worker)
        if (lib_->SetStreamPolyphonyKeepRoom(data, static_cast<EAS_HANDLE>(stream_), voices) == EAS_SUCCESS) { applied_voices_ = voices; room_gave_up_ = 0; voice_limit_applied_.store(static_cast<uint32_t>(voices), std::memory_order_relaxed); }
        else render_errors_.fetch_add(1, std::memory_order_relaxed);
    }
    service_voice_room(data_handle);
}

// render thread, after a call: one step of the automatic voice limit (midibn/auto_voice_cap.h), on the call's whole time
// against the sound it made (the same measure "Keep up under heavy load" uses; the test hook set_load_override stands in for it).
// every call is a step; the rule itself tells a late call from a load that lasts (it needed a 50 ms window here before).
// The new limit takes effect at the start of the next call. Off: nothing is done (no step is taken).
void SonivoxSynth::run_auto_voices(uint64_t render_us, uint64_t budget_us, uint32_t sounding_voices)
{
    if (!auto_cap_was_on_ || budget_us == 0) { held_.voice_ns = 0; return; }
    // (project decision of 12-24): with "Keep each audio block on time" the messages wait instead of the call taking longer.
    held_.owed_ns = hand_n_sum_ > 0 ? held_msgs_ * (hand_ns_sum_ / hand_n_sum_) : 0;
    held_msgs_ = 0;
    const int64_t block_ns = static_cast<int64_t>(budget_us) * 1000;
    const int64_t busy_ns = load_override_ >= 0.0 ? static_cast<int64_t>(load_override_ * static_cast<double>(block_ns)) : static_cast<int64_t>(render_us) * 1000;
    const int before = auto_cap_.cap();
    auto_cap_.step(busy_ns, block_ns, static_cast<int>(sounding_voices), auto_cap_.user_limit(), held_);
    held_.voice_ns = 0;
    auto_cap_steps_.fetch_add(1, std::memory_order_relaxed);
    if (auto_cap_.cap() < before) auto_cap_lowered_.fetch_add(1, std::memory_order_relaxed);
}

// Render thread, render_lock_ held, after a buffer. The load is the calls' render time over their sound time, added up over the
// last kGovernorWindowNs of sound (a single slow call, for example one that waited for the CPU, must not start it;
// a load that lasts does). While on, a call that itself kept well within its time (under 60 %) sheds nothing, so the window's memory of
// the overload does not go on shedding after the load has dropped.
// (project decision of 12-24: relief "happening unnecessarily ... given it's not very dense"): the share of the time alone
// does not say that the sound is in danger. A phone may slow its processor while it is not fully needed (not measured on the Sony); the share then stays near 70 % however
// few voices sound, and the relief, once on, went on muting (on until under 60 %). Now it also looks at whether the sound is late: calls
// that took longer than their sound and have not been made up for yet, or messages more than a block past their time.
// On: above 80 % and late. Off: under 60 %, or no longer late and under 80 %. While no longer late, only a call of 80 % or more sheds.
void SonivoxSynth::run_governor(uint64_t render_us, uint64_t budget_us, uint32_t sounding_voices)
{
    if (budget_us == 0) return;
    const int64_t len_ns = static_cast<int64_t>(budget_us) * 1000;
    const double call_load = load_override_ >= 0.0 ? load_override_ : static_cast<double>(render_us) / static_cast<double>(budget_us);
    const int64_t busy_ns = load_override_ >= 0.0 ? static_cast<int64_t>(load_override_ * static_cast<double>(len_ns)) : static_cast<int64_t>(render_us) * 1000;
    if (gov_count_ == kGovernorRing) {   // the ring is full: the oldest call leaves
        gov_busy_ns_ -= gov_ring_[gov_first_].busy_ns; gov_len_ns_ -= gov_ring_[gov_first_].len_ns;
        gov_first_ = (gov_first_ + 1) % kGovernorRing; --gov_count_;
    }
    gov_ring_[(gov_first_ + gov_count_) % kGovernorRing] = {busy_ns, len_ns};
    ++gov_count_; gov_busy_ns_ += busy_ns; gov_len_ns_ += len_ns;
    while (gov_count_ > 1 && gov_len_ns_ - gov_ring_[gov_first_].len_ns >= kGovernorWindowNs) {   // keep just enough calls to cover the window
        gov_busy_ns_ -= gov_ring_[gov_first_].busy_ns; gov_len_ns_ -= gov_ring_[gov_first_].len_ns;
        gov_first_ = (gov_first_ + 1) % kGovernorRing; --gov_count_;
    }
    gov_behind_ns_ += busy_ns - len_ns;
    if (gov_behind_ns_ < 0) gov_behind_ns_ = 0;
    if (gov_behind_ns_ > kGovernorBehindMostNs) gov_behind_ns_ = kGovernorBehindMostNs;
    const bool late = gov_behind_ns_ > 0 || overdue_.load(std::memory_order_relaxed) > 0;
    if (gov_len_ns_ >= kGovernorWindowNs || gov_count_ == kGovernorRing) {   // no decision until the window is full
        const double load = static_cast<double>(gov_busy_ns_) / static_cast<double>(gov_len_ns_);
        if (!governor_active_ && load > 0.80 && late) governor_active_ = true;
        else if (governor_active_ && (load < 0.60 || (!late && load < 0.80))) governor_active_ = false;
    }
    governor_state_.store(governor_active_, std::memory_order_relaxed);
    if (!governor_active_ || call_load < (late ? 0.60 : 0.80)) return;
    governor_buffers_.fetch_add(1, std::memory_order_relaxed);
    const EAS_I32 limit = static_cast<EAS_I32>(std::max<uint32_t>(8, sounding_voices / 8));
    const EAS_I32 shed = lib_->ShedReleasingVoices(static_cast<EAS_DATA_HANDLE>(eas_), static_cast<EAS_HANDLE>(stream_), limit, nullptr);
    if (shed > 0) voices_shed_.fetch_add(static_cast<uint64_t>(shed), std::memory_order_relaxed);
}

void SonivoxSynth::read_counters()
{
    // Render thread: copies Sonivox's live counters (voice stealing, instrument fallbacks, limiter) into atomics for stats().
    EAS_DATA_HANDLE data = static_cast<EAS_DATA_HANDLE>(eas_);
    EAS_U32 c[5] = {0, 0, 0, 0, 0};
    lib_->VoiceCounters(data, c);
    if (counters_restart_.exchange(false, std::memory_order_relaxed)) {   //
        for (int i = 0; i < 5; ++i) { counter_seen_[i] = static_cast<uint32_t>(c[i]); counter_total_[i] = 0; }
    }
    // Sonivox counts in 32 bits; what came since the last look is added up in 64, so a long dense play does not start again at 0
    for (int i = 0; i < 5; ++i) { counter_total_[i] += static_cast<uint32_t>(c[i] - counter_seen_[i]); counter_seen_[i] = static_cast<uint32_t>(c[i]); }
    notes_stolen_.store(counter_total_[0], std::memory_order_relaxed);
    notes_dropped_.store(counter_total_[1], std::memory_order_relaxed);
    dls_missing_.store(counter_total_[2], std::memory_order_relaxed);
    bank_fallbacks_.store(counter_total_[3], std::memory_order_relaxed);
    no_instrument_.store(counter_total_[4], std::memory_order_relaxed);
    {
        // "limited buffers" counts from the last meter reset (a volume change or Reset statistics); Sonivox keeps its own running total.
        const uint64_t total = lib_->LimiterBlocks(data);
        if (limiter_rebase_.exchange(false, std::memory_order_relaxed)) limiter_base_ = total;
        if (total < limiter_base_) limiter_base_ = 0;
        limited_blocks_.store(total - limiter_base_, std::memory_order_relaxed);
    }
}

void SonivoxSynth::rebase_counters()
{
    // The program-change counters: what happened while the 16 channels were set up (open, sound bank installed) is not counted.
    EAS_U32 c[5] = {0, 0, 0, 0, 0};
    lib_->VoiceCounters(static_cast<EAS_DATA_HANDLE>(eas_), c);
    for (int i = 2; i < 5; ++i) { counter_seen_[i] = static_cast<uint32_t>(c[i]); counter_total_[i] = 0; }
}

void SonivoxSynth::log_window(uint64_t render_us, uint64_t budget_us)
{
#ifdef __ANDROID__
    ++log_buffers_;
    if (render_us > budget_us) ++log_late_;
    log_us_ += render_us;
    if (render_us > log_max_us_) log_max_us_ = render_us;
    if (log_buffers_ < 172) return;   // about two seconds of 256-frame buffers at 22,050 Hz
    const uint64_t bytes = bytes_rendered_.load(std::memory_order_relaxed), drain = drain_us_.load(std::memory_order_relaxed),
                   eas = eas_us_.load(std::memory_order_relaxed);
    const double seconds = static_cast<double>(log_buffers_) * static_cast<double>(budget_us) / 1e6;
    if (bytes < log_bytes_) log_bytes_ = 0;   // reset_statistics came between: counted from its zero
    if (drain < log_drain_us_) log_drain_us_ = 0;
    if (eas < log_eas_us_) log_eas_us_ = 0;
    __android_log_print(ANDROID_LOG_INFO, "midibn-synth",
        "%.0f MIDI bytes/s (about %.0f events/s), %llu buffers, %llu late, render avg %.2f ms max %.2f ms of %.2f ms, parse %.2f ms + mix %.2f ms per buffer, %u voices, dropped writes %llu, "
        "blocks that held messages back %llu (P19-KEEPDROP2: total since the stage started)",
        static_cast<double>(bytes - log_bytes_) / seconds, static_cast<double>(bytes - log_bytes_) / 3.0 / seconds,
        static_cast<unsigned long long>(log_buffers_), static_cast<unsigned long long>(log_late_),
        static_cast<double>(log_us_) / log_buffers_ / 1000.0, static_cast<double>(log_max_us_) / 1000.0, static_cast<double>(budget_us) / 1000.0,
        static_cast<double>(drain - log_drain_us_) / log_buffers_ / 1000.0, static_cast<double>(eas - log_eas_us_) / log_buffers_ / 1000.0,
        static_cast<unsigned>(voices_.load(std::memory_order_relaxed)), static_cast<unsigned long long>(overflow_writes_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(handover_cut_blocks_.load(std::memory_order_relaxed)));
    log_bytes_ = bytes; log_drain_us_ = drain; log_eas_us_ = eas;
    log_buffers_ = log_late_ = log_us_ = log_max_us_ = 0;
#else
    (void) render_us; (void) budget_us;
#endif
}

SynthStats SonivoxSynth::stats() const
{
    SynthStats s;
    s.bytes_in = bytes_in_.load(std::memory_order_relaxed);
    s.overflow_writes = overflow_writes_.load(std::memory_order_relaxed);
    s.overflow_bytes = overflow_bytes_.load(std::memory_order_relaxed);
    s.discarded_bytes = queue_.discarded_bytes();
    s.not_running_writes = not_running_writes_.load(std::memory_order_relaxed);
    s.no_output_drops = no_output_drops_.load(std::memory_order_relaxed);
    s.bytes_rendered = bytes_rendered_.load(std::memory_order_relaxed);
    s.blocks_rendered = blocks_rendered_.load(std::memory_order_relaxed);
    s.slow_buffers = slow_buffers_.load(std::memory_order_relaxed);
    s.max_render_us = max_render_us_.load(std::memory_order_relaxed);
    s.max_render_permille = max_render_permille_.load(std::memory_order_relaxed);
    s.render_errors = render_errors_.load(std::memory_order_relaxed);
    s.drain_us = drain_us_.load(std::memory_order_relaxed);
    s.eas_us = eas_us_.load(std::memory_order_relaxed);
    s.max_drain_us = max_drain_us_.load(std::memory_order_relaxed);
    s.handover_cut_blocks = handover_cut_blocks_.load(std::memory_order_relaxed);
    s.voices = voices_.load(std::memory_order_relaxed);
    s.peak = peak_hold_.load(std::memory_order_relaxed);
    s.clipped_buffers = clipped_buffers_.load(std::memory_order_relaxed);
    s.clipped_samples = clipped_samples_.load(std::memory_order_relaxed);
    s.clip_level_milli = clip_level_milli_.load(std::memory_order_relaxed);
    s.limit_level_milli = limit_level_milli_.load(std::memory_order_relaxed);
    s.ceiling_hits = ceiling_hits_.load(std::memory_order_relaxed);
    s.gain_swing_centi_db = gain_swing_centi_db_.load(std::memory_order_relaxed);
    s.render_us = render_us_total_.load(std::memory_order_relaxed);
    s.render_calls = render_calls_.load(std::memory_order_relaxed);
    s.voice_limit = voice_limit_applied_.load(std::memory_order_relaxed);
    s.same_key_limit = same_key_applied_.load(std::memory_order_relaxed);
    s.limited_blocks = limited_blocks_.load(std::memory_order_relaxed);
    s.limiter_on = limiter_state_.load(std::memory_order_relaxed);
    s.notes_stolen = notes_stolen_.load(std::memory_order_relaxed);
    s.notes_dropped = notes_dropped_.load(std::memory_order_relaxed);
    s.dls_missing = dls_missing_.load(std::memory_order_relaxed);
    s.bank_fallbacks = bank_fallbacks_.load(std::memory_order_relaxed);
    s.no_instrument = no_instrument_.load(std::memory_order_relaxed);
    s.peak_voices = peak_voices_.load(std::memory_order_relaxed);
    s.timed_events = timed_;
    s.event_delay_us = event_delay_us_stat_.load(std::memory_order_relaxed);
    s.late_events = late_events_.load(std::memory_order_relaxed);
    s.late_max_us = late_max_us_.load(std::memory_order_relaxed);
    s.late_now_us = static_cast<uint64_t>(late_now_.us());
    s.governor_on = governor_ && settings_->overload_relief_on.load(std::memory_order_relaxed);
    s.auto_voices_on = settings_->auto_voices.load(std::memory_order_relaxed);   //
    s.user_voice_limit = static_cast<uint32_t>(std::max(1, std::min(settings_->voice_limit.load(), max_voices())));
    s.auto_voice_lowered = auto_cap_lowered_.load(std::memory_order_relaxed);
    // "working now" only while sound is being made (last_block_us_: when the last block was asked for)
    s.governor_active = governor_state_.load(std::memory_order_relaxed)
        && static_cast<int64_t>(now_us()) - last_block_us_.load(std::memory_order_acquire) <= kGovernorGapUs;
    s.voices_shed = voices_shed_.load(std::memory_order_relaxed);
    s.governor_buffers = governor_buffers_.load(std::memory_order_relaxed);
    s.evbuf = stage_.stats();
    s.live_dropped = live_drops_.load(std::memory_order_relaxed);
    s.live_waits = live_waits_.load(std::memory_order_relaxed);
    const output::EventBufferSettings es = stage_.settings();
    s.evbuf.size = es.size;   // the size as the user counts it (N holds N-1)
    s.evbuf_wait = es.when_full == output::WhenFull::Wait;   // every size waits in Wait, 1 included (project decision of 11-20)
    s.evbuf_same_thread = es.intake == output::IntakeMode::PerBlock;
    s.evbuf_omni_timing = es.intake == output::IntakeMode::Steady;
    s.ev_when_full = static_cast<int>(es.when_full);
    s.ev_wait_limit_ms = static_cast<int>(es.wait_limit_ms);
    s.ev_intake = static_cast<int>(es.intake);
    s.ev_step_us = static_cast<int>(es.intake_step_us);
    s.ev_timing = es.timing == output::EventTiming::Bursts ? 1 : 0;
    s.ev_synth_holds = stage_.synth_queue_full_holds();
    s.queue_limit = static_cast<uint32_t>(queue_limit_.load(std::memory_order_acquire));
    s.queue_wanted = static_cast<uint32_t>(std::max(0, settings_->queue_messages.load(std::memory_order_relaxed)));
    s.queue_pending = static_cast<uint32_t>(overdue_shown());   // / OVFIX: overdue messages, not scheduled ones
    s.queue_peak = queue_peak_.load(std::memory_order_relaxed);
    s.late_drop_ms = settings_->late_drop_ms.load(std::memory_order_relaxed);
    for (int w = 0; w < 3; ++w) for (int k = 0; k < 3; ++k) s.queue_drops[w][k] = queue_drops_[w][k].load(std::memory_order_relaxed);
    // (test only; not shown, so "Reset statistics" leaves them)
    s.render_wait_on = rw_on_.load(std::memory_order_relaxed);
    s.rw_holds = rw_holds_.load(std::memory_order_relaxed);
    s.rw_held_us = rw_held_us_.load(std::memory_order_relaxed);
    s.rw_longest_us = rw_longest_us_.load(std::memory_order_relaxed);
    s.rw_gave_up = rw_gave_up_.load(std::memory_order_relaxed);
    s.rw_continued = rw_continued_.load(std::memory_order_relaxed);
    s.rw_released = rw_released_.load(std::memory_order_relaxed);
    s.rw_admitted = rw_admitted_.load(std::memory_order_relaxed);
    s.rw_applied = rw_applied_.load(std::memory_order_relaxed);
    // read after evbuf (above); a refusal being kept at the very moment of reading can show for one refresh, never stays
    s.aborted_kept = aborted_kept_.load(std::memory_order_relaxed);
    s.kept_thrown_away = kept_thrown_away_.load(std::memory_order_relaxed);
    return s;
}

// see the header.
void SonivoxSynth::reset_statistics()
{
    const auto z = std::memory_order_relaxed;
    reset_meter();
    bytes_in_.store(0, z); overflow_writes_.store(0, z); overflow_bytes_.store(0, z); not_running_writes_.store(0, z); no_output_drops_.store(0, z);
    bytes_rendered_.store(0, z); blocks_rendered_.store(0, z); slow_buffers_.store(0, z); max_render_us_.store(0, z); max_render_permille_.store(0, z);
    render_errors_.store(0, z); drain_us_.store(0, z); eas_us_.store(0, z); max_drain_us_.store(0, z); handover_cut_blocks_.store(0, z);
    render_us_total_.store(0, z); render_calls_.store(0, z); limited_blocks_.store(0, z);
    notes_stolen_.store(0, z); notes_dropped_.store(0, z); dls_missing_.store(0, z); bank_fallbacks_.store(0, z); no_instrument_.store(0, z);
    counters_restart_.store(true, z);   // else the next block showed the old totals again
    peak_voices_.store(voices_.load(z), z);
    late_events_.store(0, z); late_max_us_.store(0, z); voices_shed_.store(0, z); governor_buffers_.store(0, z);
    queue_peak_.store(0, z);
    for (auto& why : queue_drops_) for (auto& c : why) c.store(0, z);
}

void SonivoxSynth::clear_clip()
{
    clipped_buffers_.store(0, std::memory_order_relaxed);
    clipped_samples_.store(0, std::memory_order_relaxed);
    clip_level_milli_.store(0, std::memory_order_relaxed);
    limit_level_milli_.store(0, std::memory_order_relaxed);
    ceiling_hits_.store(0, std::memory_order_relaxed);
    gain_swing_centi_db_.store(0, std::memory_order_relaxed);
}

// see the header.
void SonivoxSynth::restart_worst_render()
{
    max_render_us_.store(0, std::memory_order_relaxed);
    max_render_permille_.store(0, std::memory_order_relaxed);
    // the other worst values too: the Android player's reset could only show the worst since the synth was opened
    late_max_us_.store(0, std::memory_order_relaxed);
    max_drain_us_.store(0, std::memory_order_relaxed);
    queue_peak_.store(0, std::memory_order_relaxed);
    late_now_.clear();
    // the clipped and limited counts too (the Live tab's meter shows the synth's own). Not reset_meter(): the level of now stays.
    clear_clip();
    limited_blocks_.store(0, std::memory_order_relaxed);
    limiter_rebase_.store(true, std::memory_order_relaxed);
}

void SonivoxSynth::clear_peak_levels()
{
    clip_level_milli_.store(0, std::memory_order_relaxed);
    limit_level_milli_.store(0, std::memory_order_relaxed);
    ceiling_hits_.store(0, std::memory_order_relaxed);
    gain_swing_centi_db_.store(0, std::memory_order_relaxed);
}

void SonivoxSynth::reset_meter()
{
    // the synth volume changed in any way: every meter statistic starts again (level hold, clipped buffers and samples,
    // highest clip level, limited buffers).
    clear_clip();
    peak_hold_.store(0, std::memory_order_relaxed);
    limited_blocks_.store(0, std::memory_order_relaxed);
    limiter_rebase_.store(true, std::memory_order_relaxed);
}

int SonivoxSynth::volume_after_clip(int percent, uint32_t clip_level_milli)
{
    if (clip_level_milli <= 1000 || percent <= 1) return percent;
    const uint64_t v = static_cast<uint64_t>(percent) * 1000u * 97u / (static_cast<uint64_t>(clip_level_milli) * 100u);
    int result = static_cast<int>(v);
    if (result >= percent) result = percent - 1;
    return result < 1 ? 1 : result;
}

// live MIDI In. Skip mode (the default): the message goes into the live queue (live_), which the render thread writes to
// the second Sonivox stream at the start of every block, before the song queue, so a played key never waits for the song's fixed
// delay or for the song's backlog. Join mode, or skip mode while joined live messages are still waiting in the song queue (a
// release must never overtake its own press): the message goes through the song's event buffer and queue, tagged live, and keeps
// its timed place. Either way the live messages of one sender keep their order, and every release is kept (see push_live_skip).
bool SonivoxSynth::push_live(const uint8_t* data, size_t length)
{
    if (length == 0) return true;
    if (!ready_.load(std::memory_order_acquire)) {
        not_running_writes_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // a later piece of a live System Exclusive message that lost a piece is dropped too, so Sonivox never reads the
    // data bytes of a message whose start it did not get as notes (it would use the running status of the last key).
    {
        std::lock_guard<std::mutex> guard(live_piece_lock_);
        if (live_send_pieces_.skip(data, length)) {
            live_drops_.fetch_add(1, std::memory_order_relaxed);
            if (output_is_lost()) no_output_drops_.fetch_add(1, std::memory_order_relaxed);   // cut by the lost output
            else count_queue_drop(SynthStats::kDropFull, data, length);
            return false;
        }
    }
    const bool ok = push_live_routed(data, length);
    if (!ok) {
        { std::lock_guard<std::mutex> guard(live_piece_lock_); live_send_pieces_.dropped(data, length); }
        // A lost release must not leave a note hanging: the render thread silences the live channels at the next block.
        if (output::is_release_message(data, length)) live_lost_release_.store(true, std::memory_order_release);
    }
    return ok;
}

bool SonivoxSynth::push_live_routed(const uint8_t* data, size_t length)
{
    // while the sound output is lost, Wait holds and the Drop modes drop and count (merge note: placed here so that a
    // dropped live SysEx piece and a dropped live release take push_live's usual "not sent" path: later pieces skipped, fallback).
    if (output_probe_.load(std::memory_order_relaxed)) {
        const LostVerdict v = lost_gate(true, passes_when_lost(data, length));
        if (v == LostVerdict::Handled) return false;
        if (v == LostVerdict::Drop || (v == LostVerdict::DropMode && !passes_when_lost(data, length))) {
            drop_for_lost_output(1);
            return false;
        }
    }
    if (settings_->live_skips_queue.load(std::memory_order_relaxed) && joined_live_.load(std::memory_order_acquire) <= 0 &&
        joining_.load(std::memory_order_acquire) == 0)
        return push_live_skip(data, length);
    return push_live_join(data, length);
}

bool SonivoxSynth::push_live_join(const uint8_t* data, size_t length)
{
    joining_.fetch_add(1, std::memory_order_acq_rel);
    joined_live_.fetch_add(1, std::memory_order_acq_rel);   // before the push: a skip release must see it
    sync_event_settings(false);
    if (release_pending_.load(std::memory_order_acquire) && steady_ms() - release_ms_.load(std::memory_order_relaxed) >= kReleaseHoldMs) {
        release_pending_.store(false, std::memory_order_release);
        stage_.resume_waiting();
    }
    before_push();
    const output::PushResult r = stage_.push(data, length, 1);
    const bool ok = output::accepted(r);
    if (ok) bytes_in_.fetch_add(length, std::memory_order_relaxed);
    else dec_joined_live(1);   // refused (and counted) by the event buffer
    joining_.fetch_sub(1, std::memory_order_acq_rel);
    return ok;
}

bool SonivoxSynth::push_live_skip(const uint8_t* data, size_t length)
{
    const size_t need = TimedEventQueue::kHeaderBytes + length;
    // (review P3-4): a refused live message is counted once, as a full-queue drop (count_queue_drop), as a dropped press
    // is; it used to be counted in overflow_writes_ as well, and "Not played" adds both, so it went up by two.
    if (length > live_.max_record_bytes()) {   // could never fit: refused and counted, nothing waits for it
        live_drops_.fetch_add(1, std::memory_order_relaxed);
        count_queue_drop(SynthStats::kDropFull, data, length);
        return false;
    }
    const bool wait_mode = queue_rule() == static_cast<int>(output::WhenFull::Wait);
    const bool priority = is_never_dropped(data, length) || output::is_release_message(data, length);
    // Presses may not take the last quarter of the live queue: it is kept for releases and "all notes off".
    auto try_push = [&](bool keep_reserve) {
        std::lock_guard<std::mutex> guard(live_push_lock_);
        const size_t room = live_.free_bytes();
        if (room < need) return false;
        if (keep_reserve && room - need < live_.capacity() / 4) return false;
        return live_.push(static_cast<uint32_t>(now_us()), data, length, true);
    };
    bool ok = try_push(!wait_mode && !priority);
    if (!ok) {
        if (!wait_mode && !priority) {   // a press in a Drop mode: dropped and counted
            live_drops_.fetch_add(1, std::memory_order_relaxed);
            count_queue_drop(SynthStats::kDropFull, data, length);
            return false;
        }
        live_waits_.fetch_add(1, std::memory_order_relaxed);
        // Wait mode: until there is room (the render thread empties this queue at every block). A release or "all notes off" in a
        // Drop mode: at most one block. Neither waits when the audio is not running (no block for 2 s) or the synth is closed.
        const int64_t block_us = static_cast<int64_t>(block_) * 1000000 / rate_;
        const int64_t start_us = now_us();
        uint64_t seen = blocks_rendered_.load(std::memory_order_relaxed);
        int64_t progress_ms = steady_ms();
        for (;;) {
            if (!ready_.load(std::memory_order_acquire)) { not_running_writes_.fetch_add(1, std::memory_order_relaxed); return false; }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            if ((ok = try_push(false))) break;
            if (!wait_mode && now_us() - start_us >= block_us) break;
            const uint64_t blocks = blocks_rendered_.load(std::memory_order_relaxed);
            if (blocks != seen) { seen = blocks; progress_ms = steady_ms(); }
            else if (steady_ms() - progress_ms > 2000) break;
        }
        if (!ok) {
            live_drops_.fetch_add(1, std::memory_order_relaxed);
            count_queue_drop(SynthStats::kDropFull, data, length);
            // A lost release must not leave a note hanging: the render thread silences every channel at the next block.
            if (output::is_release_message(data, length)) live_lost_release_.store(true, std::memory_order_release);
            return false;
        }
    }
    bytes_in_.fetch_add(length, std::memory_order_relaxed);
    return true;
}

// Render thread, render_lock_ held, at the start of every block: the live queue goes into the live stream, all of it.
void SonivoxSynth::drain_live()
{
    // a joined live release thrown away by Drop the oldest in the event buffer
    const uint64_t evicted = stage_.buffer().evicted_live_releases();
    if (evicted < evicted_seen_) evicted_seen_ = evicted;   // the buffer was reset
    if (evicted != evicted_seen_) { evicted_seen_ = evicted; live_lost_release_.store(true, std::memory_order_release); }
    // any joined live record thrown away there will never be delivered: it is no longer in flight
    // (review P3-2): so is one skipped at a reset (Stop, a jump), in the event buffer or in the song queue. Each counter
    // only grows (a lower value means it was reset with its buffer: nothing is taken off then).
    auto take_off = [this](uint64_t total, uint64_t& seen) {
        if (total < seen) seen = total;
        if (total != seen) { dec_joined_live(static_cast<int64_t>(total - seen)); seen = total; }
    };
    take_off(stage_.buffer().evicted_live_records(), evicted_records_seen_);
    take_off(stage_.buffer().discarded_live_records(), discarded_records_seen_);
    take_off(queue_.discarded_live_records(), queue_discarded_seen_);
    uint32_t ts;
    size_t length;
    bool live = false;
    while (live_.front(ts, length, &live)) {
        uint8_t head[3] = {0, 0, 0};
        const size_t hn = std::min(length, live_.copy(0, head, sizeof(head)));
        if (render_skips_piece(head, hn, length, true, true)) {   // a piece whose start Sonivox's live stream did not get
            live_drops_.fetch_add(1, std::memory_order_relaxed);
            count_queue_drop(SynthStats::kDropFull, head, hn);
            live_.pop();
            continue;
        }
        size_t offset = 0;
        while (offset < length) {
            const size_t count = live_.copy(offset, scratch_.data(), scratch_.size());
            if (count == 0) break;
            EAS_RESULT result = lib_->WriteMIDIStream(static_cast<EAS_DATA_HANDLE>(eas_), static_cast<EAS_HANDLE>(live_stream_),
                                                    scratch_.data(), static_cast<EAS_I32>(count));
            if (result != EAS_SUCCESS) render_errors_.fetch_add(1, std::memory_order_relaxed);
            bytes_rendered_.fetch_add(count, std::memory_order_relaxed);
            if (render_tap_) render_tap_->insert(render_tap_->end(), scratch_.data(), scratch_.data() + count);   // tests only
            offset += count;
        }
        live_.pop();
    }
    // A lost release: silence all live notes, but only after every joined live message in flight has been written to the live
    // stream (a press still waiting for its place would otherwise sound after the silencing and hang).
    if (live_lost_release_.load(std::memory_order_acquire) && joined_live_.load(std::memory_order_acquire) <= 0 &&
        joining_.load(std::memory_order_acquire) == 0 && live_lost_release_.exchange(false, std::memory_order_acq_rel)) {
        // Sustain off and sostenuto off first (a held pedal would keep the released notes ringing), then all notes off.
        static const uint8_t kSilence[3] = {64, 66, 123};
        for (uint8_t ch = 0; ch < 16; ++ch) {
            for (uint8_t cc : kSilence) {
                uint8_t off[3] = {static_cast<uint8_t>(0xB0 | ch), cc, 0};
                lib_->WriteMIDIStream(static_cast<EAS_DATA_HANDLE>(eas_), static_cast<EAS_HANDLE>(live_stream_), off, 3);
                if (render_tap_) render_tap_->insert(render_tap_->end(), off, off + 3);
            }
        }
    }
}

// Render thread: the count of joined live messages in flight can stay above zero when the event buffer dropped one of them (Drop the
// oldest). When nothing is waiting anywhere, and has not been for two blocks in a row, it goes back to zero.
void SonivoxSynth::heal_joined_live()
{
    const int64_t n = joined_live_.load(std::memory_order_acquire);
    if (n <= 0) { heal_seen_ = 0; return; }
    if (joining_.load(std::memory_order_acquire) != 0 || !stage_.buffer().empty() || queue_.pending_records() != 0) { heal_seen_ = 0; return; }
    if (heal_seen_ != n) { heal_seen_ = n; return; }
    dec_joined_live(n);
    heal_seen_ = 0;
}

// the count of joined live records in flight never goes below zero (only records that were counted are taken off).
void SonivoxSynth::dec_joined_live(int64_t n)
{
    int64_t cur = joined_live_.load(std::memory_order_acquire);
    while (cur > 0 && !joined_live_.compare_exchange_weak(cur, cur > n ? cur - n : 0, std::memory_order_acq_rel)) {}
}

// push() for a run of short messages that each begin with a status byte (80-EF, F1-FF; never a System Exclusive piece:
// not F0, not a bare data byte). The checks that are the same for every message of the run are made once (running, settings, the
// stop-release hold), and the event buffer takes the run with one clock reading and one publish; each message is still decided on
// its own there (see SynthEventBuffer::push_batch_stamped). Returns how many were accepted. For such messages the System Exclusive
// piece rule has nothing to do except to end a skipping state (SysExPieces::skip does that for the first message; it cannot drop any).
size_t SonivoxSynth::push_batch(const output::SynthEventBuffer::BatchMessage* msgs, size_t count, size_t* released_at)
{
    if (released_at) *released_at = count;
    if (count == 0) return 0;
    if (!ready_.load(std::memory_order_acquire)) {
        not_running_writes_.fetch_add(count, std::memory_order_relaxed);
        return 0;
    }
    sync_event_settings(false);
    if (release_pending_.load(std::memory_order_acquire) && steady_ms() - release_ms_.load(std::memory_order_relaxed) >= kReleaseHoldMs) {
        release_pending_.store(false, std::memory_order_release);
        stage_.resume_waiting();
    }
    // a short message ends the skipping of a broken System Exclusive message's pieces (on every path, lost or not)
    if (settings_->queue_rule.load(std::memory_order_relaxed) < 0) send_pieces_.skip(msgs[0].data, msgs[0].length);
    if (output_probe_.load(std::memory_order_relaxed)) {   //
        bool all_releases = true;  // (A-2): a batch of releases only (Stop's panic) never waits in Wait
        for (size_t i = 0; i < count && all_releases; ++i) all_releases = passes_when_lost(msgs[i].data, msgs[i].length);
        const LostVerdict v = lost_gate(false, all_releases);
        if (v == LostVerdict::Handled) return 0;
        if (v == LostVerdict::Drop) { drop_for_lost_output(count); return 0; }
        // also in Wait while the output is still lost (a batch of releases, or Stop's release of the waiting
        // senders), each message on its own, so a release that finds the event buffer full is decided as in push().
        if (v == LostVerdict::DropMode || output_is_lost()) {
            // Each message on its own: the releases go on (in order), the rest is dropped and counted (Drop modes only).
            // every drop puts the release of every note at its own place (review P1-1), and in Wait a release that
            // finds the buffer full is held like in push() (review P2-1); once the Wait limit is used up in this batch, not again.
            size_t accepted = 0, bytes = 0, dropped = 0;
            bool gave_up = false;
            for (size_t i = 0; i < count; ++i) {
                const bool release = passes_when_lost(msgs[i].data, msgs[i].length);
                if (v == LostVerdict::DropMode && !release) { ++dropped; release_after_lost_drop(); continue; }
                if (release && lost_release_finds_no_room(msgs[i].length)) {
                    LostVerdict h = LostVerdict::Drop;
                    if (v != LostVerdict::DropMode && !gave_up) h = lost_gate(false, true, false);
                    if (h == LostVerdict::Handled) break;   // closing: the rest is not sent
                    if (h == LostVerdict::Drop) gave_up = true;
                    if (h == LostVerdict::Drop || (output_is_lost() && lost_release_finds_no_room(msgs[i].length))) {
                        ++dropped;
                        release_after_lost_drop();
                        continue;
                    }
                }
                before_push();
                const output::PushResult r = stage_.push(msgs[i].data, msgs[i].length);
                if (output::accepted(r)) { ++accepted; bytes += msgs[i].length; continue; }
                if (output_is_lost()) release_after_lost_drop();   // refused (counted inside the buffer) while lost
                if (r == output::PushResult::Aborted && released_at) {   // kept by the caller
                    *released_at = i;
                    aborted_kept_.fetch_add(1, std::memory_order_relaxed);   //
                    break;
                }
            }
            if (dropped) no_output_drops_.fetch_add(dropped, std::memory_order_relaxed);
            bytes_in_.fetch_add(bytes, std::memory_order_relaxed);
            return accepted;
        }
    }
    size_t bytes = 0;
    if (render_gate_active()) {
        // the batch is split at each message that must wait: what is before it is pushed, then the sender waits
        // there, then goes on from that message. Order is kept.
        size_t accepted = 0, i = 0;
        bool let_through = false;   // the first message of this part was let through by the gate after a wait
        while (i < count) {
            size_t j = i;
            uint64_t admitted = rw_admitted_now();
            for (; j < count; ++j) {
                if (!(let_through && j == i) && rw_blocks(msgs[j].data, msgs[j].length, admitted)) break;
                if (is_note_on(msgs[j].data, msgs[j].length)) ++admitted;
            }
            let_through = false;
            if (j > i) {
                size_t part_bytes = 0, part_stop = j - i;
                before_push();
                const size_t got = stage_.push_batch(msgs + i, j - i, &part_bytes, released_at ? &part_stop : nullptr);
                accepted += got;
                bytes += part_bytes;
                for (size_t k = i; k < i + got; ++k) rw_note_pushed(msgs[k].data, msgs[k].length);   // all of them, but for a refusal (then the count is repaired at the next wait)
                if (part_stop < j - i) {   // the rest is kept by the caller
                    *released_at = i + part_stop;
                    aborted_kept_.fetch_add(1, std::memory_order_relaxed);   // the one refusal the buffer counted
                    break;
                }
            }
            if (j == count) break;
            if (!render_gate_wait(msgs[j].data, msgs[j].length)) {   // Stop, Pause or a seek: the rest is refused
                rw_released_.fetch_add(count - j, std::memory_order_relaxed);
                if (released_at) *released_at = j;   // ... and kept by the caller
                break;
            }
            let_through = true;
            i = j;
        }
        bytes_in_.fetch_add(bytes, std::memory_order_relaxed);
        return accepted;
    }
    before_push();
    const size_t accepted = stage_.push_batch(msgs, count, &bytes, released_at);
    if (released_at && *released_at < count) aborted_kept_.fetch_add(1, std::memory_order_relaxed);   // cut at a Stop/Pause refusal, kept
    // not acting now (switched off, before its first figure, during Stop's hold): the note starts still count, as
    // rw_applied_ counts them always (counted only while switched on, a song played before the switch was turned on
    // left the handed-over count far above this one, and the gate never held a note start).
    // not those kept by the caller (they are counted when handed over again).
    const size_t tried = released_at ? *released_at : count;
    for (size_t k = 0; k < tried; ++k) rw_note_pushed(msgs[k].data, msgs[k].length);
    bytes_in_.fetch_add(bytes, std::memory_order_relaxed);
    return accepted;
}

} // namespace android
} // namespace midibn
