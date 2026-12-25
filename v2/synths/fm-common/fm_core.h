// the platform-neutral part of "Built-in synth (FM)" (the FM-1 firmware's synthesizer, v2/third_party/fm-engine), moved
// out of synths/win-integrated/fm_win_output.{h,cpp} unchanged so Windows, Linux and Android share one copy of the subtle parts: the
// message list with its marks, exact timing, late skipping, the voice limit with its -3 refusal, the live rate change with the channels'
// state replayed, the settings rows, and the self-tests. Each platform adds a thin shell (Windows: FmWinOutput) with the sound output,
// the clock, sink-loss handling and the settings file: the pure virtual hooks below. None of the hooks touches the rendered samples.
// project decision of 12-05 Plan: fmport-plan-1205.md, S1.
#pragma once
#include "fm_channel_shadow.h"
#include "midibn/synth_event_buffer.h"            // output::WhenFull
#include "../desktop-common/src/late_skip.h"   // the synth apps' late-note rule (Drop choices)
#include "fm_door.h"                            //
#include "fm_bank_file.h"                       //
#include "midibn/auto_voice_cap.h"             // the automatic voice limit's shared rule

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace synths {

// P21-9XFM: the platform's start values. Desktop, Linux, Android: no slow-processor warning, 64 notes, the build's own rate
// (MIDIBN_FM_DEFAULT_RATE_HZ). The Windows 9x build (fm_core.cpp, w98_cpu_family): 4 notes and 11,025 Hz on a 486 or 386 with a
// warning in the FM window, 16 notes and 22,050 Hz on a Pentium or later (project decision; project decision of 12-01).
const char* fm_slow_cpu_name();   // "486" or "386" (the FM synth may stutter), nullptr elsewhere
int fm_start_voices();
int fm_start_rate();

// one adjustable setting. kind 0 = tick box, 1 = number (lo..hi), 2 = list (opts: value, text).
// id = the engine's settings.h id, or one of the player's own (kFm*).
struct FmRow {
    uint16_t id;
    const char* label;
    int kind, lo, hi, def;
    std::vector<std::pair<int, const char*>> opts;
    int group;                   // index into fm_group_names()
};
enum : uint16_t { kFmVolume = 0xF001, kFmDelayMs = 0xF002, kFmBufferMs = 0xF003, kFmPartBank = 0xF004, kFmRateHz = 0xF005,
       kFmExactTiming = 0xF006 };   // "Exact note timing" (provisional name, the user names it), on by default
const std::vector<FmRow>& fm_rows();
const std::vector<const char*>& fm_group_names();

// the sound sets in the order a Sound tab lists them: every "General MIDI sounds" choice (mode 1, row 0x0C04), then every
// "Sounds when General MIDI is off" choice (mode 0, row kFmPartBank), each as fm_rows() lists it. A page builds its Sound tab from this
// list, so either layout (Mode radio pair + two lists, or one combined list) is a page-level change only.
struct FmSoundChoice { int gm_mode; uint16_t row; int value; const char* label; };
const std::vector<FmSoundChoice>& fm_sound_choices();
// (project decision of 12-23): row 0x0C04's value "from a file". Not in fm_sound_choices(): a page adds its own lines for it (the
// remembered file, "From a file...") and gives the file with FmCore::load_bank_file.
const int kFmSetFromFile = 8;
// row kFmPartBank's value "from a file", for a file of DX7 voices: General MIDI is off, each program number plays that voice of the
// file. load_bank_file sets the row that fits the file; a page takes the line in force from FmCore::file_choice().
const int kFmPartFromFile = 10;
struct FmBankState {
    std::string path, name;            // the remembered file (UTF-8) and its name without the folder; empty = none was ever chosen
    std::string format;                // "Doom OP2 bank"
    std::vector<std::string> notes;    // whole sentences: what the file lacks
    std::string error;                 // whole sentences: why the remembered file does not play although it is the choice
    bool loaded = false;
    bool dx7 = false;                  // DX7 voices (not General MIDI, no drum channel); judged by the name's ending .syx until the file has been read
};
int fm_old_part_bank(int v);   // the General MIDI set (row 0x0C04) an old saved kFmPartBank value now means; -1 = the factory voices

// the rows' settings-file keys and value checks, shared by every platform's save_settings / load_settings.
namespace fm_detail {
std::string key_of(uint16_t id);
bool own_row(uint16_t id);
int valid_value(const FmRow& r, int v);
}

// (offline_render): one message at a frame position (frames at the engine's rate from the start).
struct FmTimedMessage { uint64_t frame; std::vector<uint8_t> bytes; };

class FmCore {
public:
    FmCore();
    virtual ~FmCore() = default;
    FmCore(const FmCore&) = delete;
    FmCore& operator=(const FmCore&) = delete;
    bool sound_output_lost() const { return sink_down_.load(); }   // no sound output after a failed rate change

    // the voice limit (project decision; raised to 65,535 by
    // the same maximum as Sonivox, project decision). Settings file key fm.voices, 1..65,535 (kept within the build's pool, fmsynth_voice_max()). Any thread: while open, the change is handed to the sound thread in the
    // window's settings list (ahead of any backlog of messages) and applied at the next block's start. The window's row 0x0400 is this.
    // DD-648 (project decision): the limit starts at 256 on Windows and Linux, 128 on Android (both were 64); Windows 95/98: fm_start_voices().
#ifdef __ANDROID__
    static constexpr int kDefaultVoices = 128;
#else
    static constexpr int kDefaultVoices = 256;
#endif
    static constexpr int kMaxVoices = 65535;   // (project decision of 11-30: FM voice maximum raised to 65,535); clamp_voices keeps the build's pool
    void set_voice_limit(int n);
    int voice_limit() const { return voices_.load(); }

    // the window's rows (any thread). put_setting stores, saves (change callback) and, while open, hands the change to the
    // sound thread in the settings list, ahead of any backlog (applied at the next block's start: the PC profile's one-thread rule).
    int setting(uint16_t id) const;
    void put_setting(uint16_t id, int value);
    void reset_settings();   // every row back to its default
    void send_gm_reset();    // "General MIDI Reset": GM System On through the normal list, as a song would send it
    // The engine-load meter: busy_pct = the sound thread's time making sound / the sound's own length, the highest callback since the
    // previous reading (100 % = the PC only just keeps up); voices from fmsynth_stats.
    // fresh: at least one callback was timed since the previous reading (false: busy_pct is 0 only because none came).
    struct LoadReading { bool running = false; int busy_pct = 0; unsigned voices = 0, voices_peak = 0, voice_limit = 0, voice_in_force = 0; bool fresh = false; };
    LoadReading load_reading();
    // (project decision of 12-23): the level
    // meter. Measured only between meter_watch(true) and meter_watch(false) (the page is open); the sound is the same either way.
    // Levels: kMeterFull = 0 dB. Up to 0 dB what is heard, the Volume included; above it how far the sound was over the loudest it can
    // be, just before it is turned down (limiter on) or cut flat (off). Both come before the Volume, so a lower Volume does not end them (FM
    // gain does); above 100 % it can cut once more. level = the highest since the previous reading, then falling 24 dB a second;
    // peak = the highest, over = the engine blocks above 0 dB (limiter on: the blocks it turned down), both since the meter was started, the engine was opened or meter_reset().
    // One caller of meter_reading (a UI thread; now_ms is any millisecond clock); the others from any thread.
    static constexpr uint32_t kMeterFull = 1u << 24;
    // The one place that says whether the limiter really acts on what is heard, so whether the pages say LIMIT ("Limited blocks") or
    // CLIP ("Clipped blocks"). put the limiter into the sound the engine package hands out (before, the box changed nothing).
    static constexpr bool kLimiterInPath = true;
    bool limiter_acts() const { return kLimiterInPath && setting(0x0804) != 0; }
    struct MeterReading { bool running = false, limiter = false; uint32_t level = 0, peak = 0; uint64_t over = 0; };   // limiter = limiter_acts()
    void meter_watch(bool on);
    MeterReading meter_reading(uint32_t now_ms);
    void meter_reset();
    static double meter_db(uint32_t level);   // 0 = full scale, never below -120
    // (project decision of 12-17): the figures for the players' Statistics group (app::make_fm_brief), the same ones as the
    // Android player's SYNTH STATISTICS for FM (SynthBrief.fmValues) and the FM window: busy_pct = the highest load of each half second
    // (its own peak, so the FM window's meter keeps its readings), voices / limit = sounding / the limit in force (the automatic voice
    // limit's "allowed now" while it is on, as the Performance tab), queued = behind_now(), late = late_skipped(). One caller (a UI
    // thread); now_ms is any millisecond clock.
    struct BriefReading { bool running = false; int busy_pct = 0; unsigned voices = 0, limit = 0; uint64_t queued = 0, late = 0; };
    // hold_ms: how long the shown load is held (the highest of that time); 0 = the load of the callbacks since the previous
    // reading, kept while none came (the Windows player, read once per screen refresh).
    BriefReading brief_reading(uint32_t now_ms, uint32_t hold_ms = 500);
    // the "Automatic voice limit" box (row 0x0401, key fm.auto_voice_limit) runs the rule every synth shares
    // (midibn::AutoVoiceCap) over each sound callback; the engine's own governor stays off. cap = the rule's limit (the user's limit
    // while off); allowed = the pool's limit in force now; lowered = times it fell; faded = voices sounding above the new limit when it
    // fell (they end at the next note's start, oldest first, or by themselves); steps = callbacks the rule saw. Any thread.
    struct AutoVoiceReading { bool enabled = false; unsigned cap = 0, allowed = 0; uint64_t lowered = 0, faded = 0, steps = 0; };
    AutoVoiceReading auto_voice_reading() const;
    std::string test_auto_voices();   // self-test: off takes no step; a forced overload lowers the limit in force; calm raises it
    // (project decision): the engine's sample rate, the window's row kFmRateHz
    // (settings key fm.rate_hz; the choices are the row's list). A change while open restarts the engine at the new rate (change_rate
    // in the .cpp): the messages waiting stay, in order; the channels' state is replayed; only the notes sounding stop.
    unsigned sample_rate() const { return rate_.load(); }
    static unsigned default_rate();   // the start value (fm_win_output.cpp: kFmDefaultRateHz)
    std::string rate_note() const;    // "" or why the last change went back to the previous rate

    // (self-test only): the engine without a sound card. test_open starts the engine and lists every setting as open()
    // does but starts no sound thread; the calling thread then is the engine's only thread: test_pump renders frames (the list is
    // handed to the engine at the block start, as the sound thread does), test_get reads the engine, test_close shuts it down.
    bool test_open();
    void test_pump(uint32_t frames);
    // P21-386HANG3 (self-test cost): frames rendered by test_pump and messages given to fm_deliver while the engine is the test's
    uint64_t test_frames_done() const { return test_frames_; }
    uint64_t test_delivers_done() const { return test_delivers_; }
    // P21-386FRZ (self-test): `tick` is called at every test_pump, on whichever thread pumps (the flood's Wait part has a second one);
    // once it returns false no more sound is made in this test (test_pump returns at once), so the test's bounded loops end quickly
    // and its own checks fail. nullptr: none. The player's self-test uses it for its progress marks and per-test time limit.
    void set_test_tick(bool (*tick)(void*), void* ctx) { test_tick_ = tick; test_tick_ctx_ = ctx; test_stopped_.store(false); }
    bool test_stopped() const { return test_stopped_.load(); }
    // P21-386FRZ2 (the lead, 7:15 PM 12-13: the heavy tests must be "properly scaled down" for the 386): a self-test run on a slow processor
    // sets this for the tests whose checks read messages, order and timing but never the made sound (test_pump throws the samples away):
    // render() then advances the sound clock and the counters exactly as before but does not make the FM sound (the samples are zero).
    // Only while a self-test clock is in force (test_wall_ or test_queued_). The caller says so in the result ("scaled for this processor").
    void set_test_silent(bool on) { test_silent_.store(on); }
    int test_get(uint16_t id, int part = -1) const;
    std::map<uint16_t, int> carry_old_sounds();   // returns every row's stored value: after a settings file was read into vals_: a choice the sound list no longer has becomes the same set above the divider
    // Not on the sound thread; while a song plays too (the next notes have the new sounds).
    // load: the user chose this file. true = it plays now, General MIDI is on and the settings are saved; false = `error` says why in a
    // sentence and nothing changed. restore: a program's saved path, in any order with the row's value; the file is read when it is the
    // choice in force. If it is gone or damaged, the choice and the path stay, the default set plays and bank_file().error says so.
    bool load_bank_file(const std::string& path, std::string& error);
    void restore_bank_file(const std::string& path);
    FmBankState bank_file() const;
    int file_choice() const;           // 0 = another set plays, 1 = the file as a General MIDI set (row 0x0C04), 2 = as DX7 voices (row kFmPartBank)
    void set_bank_file(std::shared_ptr<const FmBankFile> bank);   // any thread, while a song plays too: the set the choices "from a file" play; empty = none
    int test_altbank(int which) const { return which == 0 ? orig_gm_ : orig_parts_; }
    uint32_t test_gain_q16() const { return gain_q16_.load(); }
    void test_close();
    std::string test_carry(unsigned lighter = 1);   // the carried-over list (see the .cpp); "" = passed
    std::string test_rate();    // a rate change in the middle of a backlog (see the .cpp); "" = passed
    std::string test_mode_keep();   // a setting given its own value changes nothing; a mode change keeps the song's programs
    std::string test_op_limit();    // the Operator limit row (0x0809): off by default, stored, given to the engine, kept after a restart
    uint64_t behind_now() const;   // messages handed over and not yet given to the engine (statistics "Behind now")
    static double budget_frames(double queued, double render_cost, double min);   // a callback's time for messages (see the .cpp)
    // what happens when the engine cannot keep up (project decision "Performance first in the Drop modes" / "Wait means nothing is
    // lost"). The event buffers' "When full" numbers (output::WhenFull; settings key fm.when_full, default Drop oldest events as the event
    // buffers'): the Drop choices skip messages that waited longer than the late-note allowance (fm.late_ms, 0 = automatic: two sound
    // callbacks, at least 20 ms, the synth apps' rule) and count them as dropped; Wait slows the sender instead (nothing is lost).
    // without a hand-written fm.when_full key FM follows the player's event-buffer "When full" choice (follow_when_full: the
    // Sonivox page's rule, set by the Event buffers box); a key in settings overrides. Unset or damaged = Drop oldest events.
    int when_full() const { return wf_now(); }
    void follow_when_full(const std::atomic<int>* p) { follow_ = p; }
    bool when_full_overridden() const { return wf_override_; }
    int wf_now() const { if (follow_ && !wf_override_) { const int v = follow_->load(std::memory_order_relaxed); return v >= 0 && v <= 4 ? v : 2; } return when_full_.load(std::memory_order_relaxed); }
    void set_when_full(int w) { when_full_.store(w >= 0 && w <= 4 ? w : 2); }
    int late_ms() const { return late_ms_.load(); }
    // the door's size in lists of 256 KB (0 = off; starts at kDoorChunks = 64 MB). For tests and small-memory machines.
    void set_door_lists(size_t n) { std::lock_guard<std::mutex> g(lock_); door_chunks_ = n; }
    size_t door_lists() const { return door_chunks_; }
    void set_late_ms(int ms) { late_ms_.store(ms < 0 ? 0 : ms > 1000 ? 1000 : ms); }
    uint64_t late_skipped() const { return late_skipped_.load(); }       // of messages_dropped(): too late to play (Drop choices)
    uint64_t stop_discarded() const { return stop_discarded_.load(); }   // still waiting when Stop or a reset threw the backlog away
    // "Reset statistics" / "Reset counters": every count kept here starts again from 0 (each system's output calls this and
    // clears its own). The engine's totals only ever grow until it starts again, so what they were at the reset is taken off. Not
    // cleared: what is true now (voices sounding, messages waiting, limits, a refused voice limit). Any thread.
    void reset_core_counts();
    // The engine's counts since then (or since the engine started); most = the most voices at once. False = not open. Any thread but the sound thread.
    struct EngineCounts { uint32_t received = 0, refused = 0, played = 0, late = 0, voices = 0, most = 0; };
    bool engine_counts(EngineCounts& c) const;
    // (test switch --fm-lag-trace only; off: one test of a flag per message given or skipped): the messages skipped as too
    // late by kind, the note-offs skipped while their key was still sounding (the note then keeps sounding until its voice is taken
    // or a later note-off of the same key), and the keys still sounding when asked (exact in the events choices, the default; in the
    // notes choices releases are played, not skipped, so they are not counted here).
    struct LagTally { uint64_t on = 0, off = 0, other = 0, off_held = 0, held_now = 0; };
    void set_lag_tally(bool on) { tally_on_ = on; }
    LagTally lag_tally() const;
    // (self-test): a flood faster than the engine: memory bounded, Drop counts, Wait loses nothing. P21-386HANG: `lighter` > 1
    // divides the flood's length (Drop rounds and Wait messages) by it, for a slow PC's in-app self-test (see the .cpp); 1 = the full flood.
    std::string test_flood(unsigned lighter = 1);
    std::string test_perf(unsigned lighter = 1);    // (self-test): timing with a sound buffer longer than the fixed delay; a delay moved quickly loses no note-off
    // the engine alone (test_open: no sound output, the self-test's virtual clock, nothing depends on the PC's speed):
    // `frames` frames rendered in calls of at most `chunk` frames (cutting engine blocks, as a sound card's callbacks do), each message
    // given when the sound reaches its frame. Settings are whatever put_setting set before. Not while open; empty = the engine did not start.
    std::vector<int16_t> offline_render(const std::vector<FmTimedMessage>& events, uint64_t frames, uint32_t chunk = 441);

protected:
    // ---- the platform's hooks
    virtual double now_frames() const = 0;                  // the clock, in units of 1/kClockHz s (Windows: QueryPerformanceCounter)
    virtual bool load_ticks(int64_t& t) const = 0;          // the engine-load meter's clock; false = not read
    virtual int64_t load_ticks_per_s() const = 0;           // its ticks per second; 0 = the meter is not timed
    // P21-386PERF: now_frames() as whole clock ticks, when the platform's clock is one (now_frames() = clock_ticks() * kClockHz /
    // clock_ticks_per_s()). render() then times each engine block in whole numbers and converts once per callback: a PC without a maths
    // chip (the 386) emulates every floating-point step in Windows, so two now_frames() per 32-frame block cost it several per cent.
    // 0 ticks per second (the default) = not offered: the blocks are timed with now_frames() as before.
    virtual int64_t clock_ticks_per_s() const { return 0; }
    virtual int64_t clock_ticks() const { return 0; }
    virtual uint32_t thread_tag() const = 0;                // the calling thread's id, never 0 (self-tests: renders from a foreign thread)
    virtual void sleep_ms(unsigned ms) = 0;                 // self-tests: the calling thread waits
    virtual bool start_sink(std::string& error, std::string& detail) = 0;   // the sound output at rate_ / ahead_ms_, calling render()
    virtual void stop_sink() = 0;                           // the sound thread ended (no render call after this returns)
    virtual double sink_queued_frames() = 0;                // sound thread: frames still queued in the device (render's time budget)
    virtual void note_sink_lost(bool lost) = 0;             // reopen_tick: the sound output is (not) down
    virtual const char* reopen_sentence() const = 0;        // how the sound output comes back (the rate note)
    virtual void add_dropped(uint64_t n) = 0;               // the output's "dropped" counter
    virtual uint64_t dropped_count() const = 0;
    virtual void reset_output_counters() = 0;               // fm_open: the output's "in" and "dropped" back to 0
    // the file's bytes, at most kFmBankFileMax + 1 of them; false = it could not be opened or read
    virtual bool read_bank_bytes(const std::string& path, std::vector<uint8_t>& bytes) const;
    virtual void settings_changed() = 0;                    // a setting changed (the shell saves)
    virtual void refused_on_release() = 0;                  // a message refused because the output was closed or released
    virtual void reset_input() = 0;                         // the engine shut down: the shell's SysEx assembler starts afresh
    virtual void close_output() = 0;                        // change_rate: the engine could not start again; the whole output closes

    // ---- the shell's calls
    int fm_open(std::string& error, std::string& detail);   // 0 = open, 1 = the engine refused (error), 2 = the sound output refused (error, detail)
    bool fm_close();                                       // false = was not open
    bool fm_deliver(const uint8_t* bytes, size_t length);  // a whole message (false: not one, or closed)
    void fm_discard_queued();                              // Stop / reset: the backlog is thrown away, then all notes off
    void reopen_tick();                                    // the platform's reopen helper, every few hundred ms
    void push_entry(const uint8_t* bytes, size_t length, bool panic, double due = 0);   // any thread
    // (project decision of 12-09; 12-07: "the user expects the MIDI player to send everything
    // as fast as possible"): the player's send group in one step: one due-time reading and one lock for the whole group instead of one
    // per message; each message is then listed exactly as push_entry lists it (the same marks, the same order, no limit on the list).
    // fm_group_ready(count): true = `count` more messages may be listed in one step now. False while closed, and in "Wait so nothing
    // is missed" whenever one of them could have to wait (more than wait_backlog_ messages would wait before it): those go one by one
    // through fm_deliver, which waits and is released by Stop or Pause exactly as before. Live input is the shell's to keep out.
    bool fm_group_ready(size_t count) const;
    size_t fm_deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count);   // returns how many were listed
    double due_for_send();   // the due time of a message sent now (0 = none: the next callback's first block); fm_deliver's rule
    // push_entry's work with lock_ held by `g` (let go only while a spare buffer is prepared); `fresh` and `extra` live outside the lock.
    void push_entry_locked(std::unique_lock<std::mutex>& g, std::vector<uint8_t>& fresh, std::vector<uint8_t>& extra, const uint8_t* bytes, size_t length, bool panic, double due);
    void push_voice_limit(int n);                                       // any thread
    void push_set(uint16_t id, int part, int32_t value);                // any thread: an engine setting (fmsynth_set)
    void push_altbank(int which, int on);                              // any thread: fm_altbank_select (private bank builds)
    void apply_one(uint16_t id, int value);                             // any thread: one row's engine calls, listed
    void apply_all();                                                   // any thread: every row, in the engine's order
    // sound thread. P21-386PERF: the two times by reference (read only; nothing in here changes vclock_): two doubles copied onto the
    // stack were four emulated floating-point steps per 32-frame block on a PC without a maths chip.
    void apply_pending(const double& now, const double& deadline);
    void take_locked();                                                 // sound thread, lock_ held
    void start_settings();                                              // no sound thread running: every row in the engine before its first block
    void apply_sets(bool replay_on_mode = true);                        // sound thread (after a mode change, replay_shadow)
    void replay_shadow();                                               // sound thread: the channels' state as the song left them
    bool time_up(double deadline) const;                                // sound thread
    void reset_lists();                                                 // sound thread not running
    void free_lists();                                                  // sound thread not running
    void render(int16_t* out, uint32_t frames);                         // sound thread
    double now_frames_cheap();                                          // the same clock, re-read at most every 4096 cycles
    static bool cheap_clock_usable();                                   // the cycle counter is invariant (CPUID); else the plain clock
    static bool cheap_clock_decide(bool has_cpuid, unsigned max_ext_leaf, unsigned edx_80000007);   // the decision alone
    static bool cheap_clock_probe();                                    // asks this processor (not cached; cheap_clock_usable caches it)
    static inline bool test_cheap_off_ = false;                         // self-test only: the plain clock, as without an invariant counter
    void change_rate(unsigned r);                                       // window thread, while open: the engine restarted at rate r
    bool restart_engine(unsigned r);                                    // no sound thread running: a fresh engine at r, state put back
    // the clock's unit is the same at every sample rate (1/44,100 s, which at 44,100 Hz is the sound's frame, as before), so
    // due times and the virtual clock need no change when the rate changes
    static constexpr double kClockHz = 44100.0;
    // (review R6): open, close, a rate change, a buffer change and the reopen helper start and stop the sound output and
    // the engine under this lock, so two of them never run at once whatever thread calls them (recursive: change_rate may close).
    std::recursive_mutex sink_lock_;
    // (review R5): a rate change whose new and old rates both failed at the sound output leaves the engine running at
    // the old rate with no sound output; the messages wait (none is dropped) and the reopen helper starts it again about once a
    // second, as the other synths do after a lost playback device (the main window shows "Sound output stopped, trying again").
    std::atomic<bool> sink_down_{false};
    unsigned reopen_ticks_ = 0;                 // reopen helper's thread only
    bool change_rate_locked(unsigned r);        // under sink_lock_; true = the engine could not start again: the caller closes
    unsigned test_refuse_rate_[2] = { 0, 0 };   // self-test only: restart_engine refuses these rates (0 = none)
    int test_refuse_voices_above_ = 0;           // self-test only: apply_voice_limit reports "no memory" (-3) above this limit (0 = never)
    // the sender's hot fields (written for every message) are kept off the memory lines the sound thread writes for every
    // message (taken_msgs_, cb_count_, ...): two cores writing the same 64-byte line slow each other down (lagmem-1201.md B).
    char pad_lock_[64] = {};
    std::mutex lock_;
    // Handed over, not yet given to the engine. A message: [length low, length high, bytes]; a mark: [0, 0, kind, ...] (all
    // notes off, voice limit, setting, DMXOPL selector, and "due": a double in frames of now_frames(), written before a message
    // only while a fixed delay is set; messages without a delay carry no due time, 5 bytes for a note instead of 13).
    std::vector<uint8_t> pending_;
    // pending_ never grows past kChunkBytes, so it is never copied under the lock the sound thread needs: a full list moves
    // here whole (in order, with its message count) and the writer goes on in a spare buffer; the sound thread takes them in turn.
    static constexpr size_t kChunkBytes = 256u * 1024u;
    std::deque<std::pair<std::vector<uint8_t>, uint64_t>> full_;   // under lock_
    std::vector<std::vector<uint8_t>> spare_;                       // under lock_: emptied buffers, at most kSpares
    static constexpr size_t kSpares = 2;
    double last_stamp_ = -1;                    // under lock_: the arrival time last written (kStampMark)
    double last_due_ = 0;                       // under lock_: the latest due time written (a later message never gets an earlier one)
    // the due time of the last due mark in pending_ with nothing but messages after it (-1 = none). A message due at exactly
    // that time needs no mark of its own: it is given right after the one before it, as its own mark would have let it (same time, same
    // late check); with the cheap clock several messages in a row share one time, so a flood writes and reads far fewer 11-byte marks.
    double last_mark_due_ = -1;
    double cur_due_ = -1;                       // sound thread: the due time cur_stamp_ came from (-1: a stamp mark), see render
    uint64_t pending_msgs_ = 0;                 // under lock_: messages in pending_
    // (F2): messages handed over so far, minus those a discard dropped before the sound thread took them. Written only under
    // lock_ (load + store, no locked add) and only by the sender and discard_queued(); the sound thread only reads it.
    std::atomic<int64_t> handed_{0};
    // "Live notes skip the song's queue" on (app::live_skips_queue): played keys (MIDI In) wait here instead of in the song's
    // list and are given first at the next engine block: no fixed delay, no song backlog, no time limit, never skipped as late, never
    // held by Wait. [length low, length high, bytes] per message, under lock_; live_taken_ is the sound thread's copy.
    std::vector<uint8_t> live_, live_taken_;
    // off, played keys join the song's list (same delay, same full-queue rule, in order with the song). Switched back on, a
    // key skips only once every joined key has been given or dropped (done_ has reached this count of handed_), so a release never
    // overtakes its own press. Under lock_.
    int64_t join_mark_ = 0;
    char pad_send_[64] = {};
    std::atomic<double> stamp_clock_{0};        // the sound thread's wall clock at its last callback start: the arrival time written
    double cur_stamp_ = 0;                      // sound thread: the arrival (or due) time of the messages being walked
    double late_cut_ = 0;                       // sound thread: messages that arrived before this are too late (0 = no skipping)
    // P21-386PERF: late_cut_ > 0 && cur_stamp_ < late_cut_, worked out when either changes (a mark, a callback start) instead of for
    // every message: on a PC without a maths chip each floating-point comparison is emulated by Windows.
    bool stamp_late_ = false;
    void stamp_changed() { stamp_late_ = late_cut_ > 0 && cur_stamp_ < late_cut_; }
    // how far the sound made runs ahead of the wall clock. lead_: at the end of the last callback (the sender's automatic
    // delay: a message due that much after it arrives lands inside a later callback's sound, at its own time); cb_lead_ (sound thread):
    // at this callback's start (a due time minus it is the matching arrival time, for the late-note check)
    std::atomic<double> lead_{0};
    double cb_lead_ = 0;
    // a Sound buffer or Sample rate change closes and opens the sound output itself. What was sent meanwhile is not late
    // because the synth was too slow, so the Drop choices keep it (a skipped note-off left its note sounding, a skipped program change
    // left the wrong instrument): the late cut-off stays where it was until those messages are given, at most one second. Not when
    // the synth was behind already.
    std::atomic<bool> resumed_{false};          // set before start_sink by those two changes
    bool hold_ = false;                         // sound thread
    double hold_cut_ = 0, hold_from_ = 0;       // sound thread: the cut-off held, the wall clock at the first callback afterwards
    bool restart_sink(std::string& error, std::string& detail) { resumed_ = true; const bool ok = start_sink(error, detail); if (!ok) resumed_ = false; return ok; }
    double test_wall_ = -1, test_now_ = -1;     // self-test only (test_perf): the wall clock of the next callback and of the sender
    std::vector<double>* test_times_ = nullptr; // self-test only (test_perf): the sound clock at which each message was given
    const std::atomic<int>* follow_ = nullptr;  // the player's choice (see when_full())
    bool wf_override_ = false;
    std::atomic<int> when_full_{2};             // output::WhenFull number
    std::atomic<int> late_ms_{0};
    std::atomic<uint64_t> late_skipped_{0}, stop_discarded_{0};
    bool tally_on_ = false;                     // (test only): set before playing
    std::atomic<uint64_t> tally_on_n_{0}, tally_off_n_{0}, tally_other_n_{0}, tally_off_held_{0};   // sound thread and sender (door)
    std::atomic<uint8_t> tally_keys_[16][128] = {};   // 1 = a note-on given and no note-off given since
    void tally_given(const uint8_t* m, size_t len);
    void tally_skipped(const uint8_t* m, size_t len);
    std::atomic<bool> behind_{false};           // the last sound callback left messages for the next one
    std::atomic<bool> sender_waits_{false};
    std::mutex wait_lock_;
    std::condition_variable wait_cv_;
    static const int64_t kLostBacklog = 1000000;   // Wait without a sound output: this many messages are kept, then the sender waits (Drop: notes are dropped)
    int64_t wait_backlog_ = 65536;              // Wait: the sender waits only above this many messages AND while the engine is behind
    bool test_wait_ = false;                    // self-test only: Wait mode may wait with no sound thread (another thread pumps)
    std::atomic<bool> test_stuck_{false};       // self-test only: one message waited over 3 s in Wait (the 386 VM hung there, 12-12)
    dsynth::LateSkipper late_;                  // sound thread
    // (prototype; see fm_door.h for the user's words and the rule). Once door_chunks_ full lists wait (64 MB) and the oldest
    // are already too late by the sound thread's own cut-off, the sender takes the oldest one out (the sound thread takes nothing for
    // that moment: door_hole_), applies the late rule to it outside the lock and puts what the rule keeps back at the front (the
    // "digest", a list like any other, read by the sound thread's own skipper). Below that size nothing changes. Never in Wait,
    // never while joined live keys are still listed. kDoorChunks is this prototype's judgement (the densest real passage measured on
    // 12-10 held about 35 MB, so it stays on the unchanged path); 0 = off.
    static constexpr size_t kDoorChunks = 256;
    size_t door_chunks_ = kDoorChunks;          // under lock_: the door's size in lists of kChunkBytes (0 = off)
    std::atomic<double> door_cut_wall_{0}, door_cut_due_{0};   // sound thread: the late cut-off of its last callback for arrival stamps / for due times (0 = none)
    double door_prev_wall_ = 0, door_prev_due_ = 0;   // sound thread: the cut-offs of the callback before (the door uses the lower of the last two: the cut-off can move back)
    bool door_hole_ = false;                    // under lock_: the list at full_[door_at_ + 1] is with a sender
    int door_at_ = -1;                          // under lock_: where in full_ the open digest is (-1 = none)
    size_t door_body_ = 0;                      // under lock_: the digest's bytes before its kept-state messages
    uint64_t door_body_msgs_ = 0;               // under lock_
    uint32_t door_epoch_ = 0;                   // under lock_: raised when the lists are thrown away
    std::atomic<uint64_t> door_dropped_{0};     // counted as dropped and as skipped late too
    std::atomic<uint64_t> door_ns_{0}, door_seen_{0};   // measurement: the senders' time in the door and the messages it read
    int64_t door_debt_ = 0;                     // under lock_
    FmDoorDigest door_;                         // the sender that holds door_hole_
    void door_locked(std::unique_lock<std::mutex>& g);
    bool door_once(std::unique_lock<std::mutex>& g);   // true = one list was read
    bool skip_late_here(size_t& i, size_t n, double deadline);   // sound thread: see the .cpp
    void give(const uint8_t* m, size_t len);                    // sound thread: one message to the engine
    size_t listed_bytes_locked() const;                         // lock_ held: bytes in pending_ and full_
    // The sound thread's copy and how far it has been given to the engine. what one sound callback could not give
    // to the engine within its time (see render) stays here, in order, ahead of what came in meanwhile; nothing is dropped.
    std::vector<uint8_t> taken_;
    size_t taken_pos_ = 0;
    // the window's settings (marks only), their own list so they apply at once (under lock_), and the sound thread's copy
    std::vector<uint8_t> sets_, sets_taken_;
    uint64_t taken_msgs_ = 0;                   // sound thread: messages in taken_ not yet given
    // (F2): before, one shared counter (waiting_) was raised by the sender and lowered by the sound thread for every message,
    // so its memory line moved between the two cores millions of times a second. Now the sound thread counts the messages it has taken
    // (taken_total_, its own) and publishes how many of them are done (given, skipped as too late, or discarded) once per list walk.
    // "Behind now" = handed_ - done_: exact at callback boundaries; during a walk it may read high, never low.
    uint64_t taken_total_ = 0;                  // sound thread: messages taken from the lists so far
    std::atomic<int64_t> done_{0};              // written by the sound thread only, once per walk
    // (F1): N3 takes what came in meanwhile at most once more per engine block, and only once this many messages wait; fewer
    // wait for the next block start (one block, 128 frames, about 3 ms, as before an earlier change).
    static constexpr int64_t kRetakeMin = 1024;
    // messages handed over, not yet given or discarded ("Behind now"; was the per-message counter waiting_)
    int64_t waiting_now() const { const int64_t d = done_.load(std::memory_order_acquire); return handed_.load(std::memory_order_acquire) - d; }
    std::atomic<bool> shrink_{false};           // R3: the next writer makes pending_ small again (the backlog has cleared)
    static constexpr size_t kKeepBytes = 1u << 20;   // a list larger than this is made small again after a flood
    uint32_t cb_count_ = 0;                     // sound thread: entries given in this callback
    bool cb_left_ = false;                      // sound thread: this callback left messages for the next one
    double cost_per_frame_ = 0;                 // sound thread: time (frames) to make one frame of sound, from the callbacks before
    uint32_t test_past_after_ = 0;              // self-test only: the clock reads "past the limit" after this many entries (0 = real clock)
    bool test_engine_ = false;                  // opened by test_open() (no sound thread; a Sound buffer change starts none)
    uint32_t test_tid_ = 0;                     // self-test only: the test's thread; a render from any other counts in foreign_renders_
    std::atomic<uint32_t> foreign_renders_{0};
    int64_t test_queued_ = -1;                  // self-test only: the device's queued frames (-1 = ask the sink)
    std::vector<uint32_t>* test_log_ = nullptr; // self-test only: the messages given, in order (status << 16 | data1 << 8 | data2)
    std::vector<uint32_t>* test_replay_ = nullptr; // self-test only: the channel state given to a restarted engine (packed as test_log_)
    uint32_t test_entry_cap_ = 0;            // self-test only: entries per block start (0 = no cap)
    uint64_t test_given_ = 0;                   // sound thread (self-test reads it): messages given to the engine
    uint64_t test_frames_ = 0, test_delivers_ = 0;   // self-test only (P21-386HANG3): counts for the cost tool
    bool (*test_tick_)(void*) = nullptr;        // self-test only (P21-386FRZ): see set_test_tick
    void* test_tick_ctx_ = nullptr;
    std::atomic<bool> test_stopped_{false};
    std::atomic<bool> test_silent_{false};      // self-test only (P21-386FRZ2): see set_test_silent
    uint32_t discard_seen_ = 0;                 // sound thread: the discard_gen_ already applied to taken_
    uint32_t discard_gen_ = 0;                  // under lock_: discard_queued() count (the sound thread drops taken_'s messages)
    std::atomic<uint64_t> carried_{0};          // sound callbacks that left messages for the next one (behind; once per callback)
    bool cut_ = false;               // sound thread: the previous render call stopped inside an engine block
    std::atomic<int> volume_percent_{100};
    std::atomic<uint32_t> gain_q16_{65536};
    std::atomic<bool> open_{false};
    std::atomic<bool> released_{false};
    std::atomic<int> ahead_ms_{60};
    std::atomic<int> delay_ms_{0};
    std::atomic<int> exact_timing_{1};          // 1 = each message due at least the sound's lead ahead (deliver); 0 = as before an earlier change
    std::atomic<int> voices_{kDefaultVoices};
    std::atomic<unsigned> rate_{0};             // the sample rate in force (the constructor sets the default)
    FmChannelShadow shadow_;                    // sound thread (or no sound thread running): the channels' state
    mutable std::mutex note_lock_;
    std::string rate_note_;                     // under note_lock_
    int keep_voices_ = kDefaultVoices;          // sound thread: the limit in force (put back after any engine settings reset)
    std::atomic<uint64_t> voices_restored_{0};  // how often a reset had to be undone
    // the wide pool reserves memory for the limit; a refused reservation (fmsynth_set_voice_limit -3) keeps the old limit
    int last_good_voices_ = 0;                           // the limit the engine last accepted (0 = none): the fallback of a refused restart
    std::atomic<int> voices_in_force_{kDefaultVoices};   // keep_voices_, readable from any thread
    std::atomic<int> voices_refused_at_{0};              // the last limit refused for lack of memory (0 = none)
    std::atomic<uint64_t> voices_refused_{0};            // how often
    void apply_voice_limit(int n, bool starting = false);                       // sound thread (or before it starts): the limit, or the old one on -3
    std::atomic<uint64_t> frames_{0};
    mutable std::mutex vals_lock_;
    FmBankState bank_state_;                                            // vals_lock_
    std::shared_ptr<FmBankFile> open_bank(const std::string& path, FmBankState& st) const;   // null: st.error
    std::map<uint16_t, int> vals_;              // the rows' values (row 0x0400 is voices_)
    double vclock_ = 0;                         // sound thread: its own clock (frames), never behind the wall clock (fixed delay)
    int orig_gm_ = 0, orig_parts_ = 0;          // sound thread: the extra-bank selector's two flags
    std::shared_ptr<const FmBankFile> file_next_;   // under lock_: given, not taken yet (or the replaced one, waiting to be freed)
    std::shared_ptr<const FmBankFile> file_now_;    // the sound thread's: the engine reads it
    bool file_new_ = false;                         // under lock_
    bool dx7_on_ = false;                           // sound thread: the engine has the file's DX7 voices
    bool gm_on_ = true;                         // sound thread: General MIDI mode as last given to the engine
    void meter_block(uint32_t gain);                                 // sound thread: one rendered block
    std::atomic<bool> meter_on_{false};
    std::atomic<uint32_t> meter_level_{0}, meter_peak_{0};           // highest since the last reading / since the reset
    std::atomic<uint64_t> meter_over_{0};
    uint32_t meter_shown_ = 0, meter_ms_ = 0;                        // meter_reading's caller only
    std::atomic<uint32_t> busy_permille_max_{0};
    std::atomic<uint32_t> busy_permille_brief_{0};   // the same peak for brief_reading (load_reading empties the other)
    std::atomic<uint64_t> load_count_{0};            // callbacks timed (LoadReading::fresh, brief_reading's hold 0)
    uint64_t load_seen_ = 0, brief_seen_ = 0;        // the count at load_reading's / brief_reading's previous reading (their callers only)
    int brief_gather_ = 0, brief_shown_ = 0;         // brief_reading's caller only
    uint32_t brief_tick_ = 0; bool brief_started_ = false;
    // the automatic voice limit (see auto_voice_reading)
    std::atomic<bool> auto_on_{false};          // row 0x0401 (any thread writes; the sound thread reads it once per callback)
    std::atomic<bool> auto_restart_{false};     // Stop, an engine (re)start: start again from the user's limit
    bool auto_was_on_ = false;                  // sound thread
    midibn::AutoVoiceCap auto_cap_;             // sound thread
    std::atomic<int> auto_cap_pub_{0}, auto_allowed_pub_{0};
    std::atomic<uint64_t> auto_lowered_{0}, auto_faded_{0}, auto_steps_{0};
    mutable std::mutex count_lock_;             // count_base_, and the engine's end and start in a rate change (a leaf lock, never the sound thread)
    EngineCounts count_base_;                   // the engine's totals at the last reset (voices and most unused)
    std::atomic<uint32_t> voices_most_{0};      // the most voices since the last reset: raised by the sound thread, set to 0 by a reset
    // true once this start of the engine has made a block. Until then the engine still gives the previous run's totals (fmsynth.h);
    // Android resets the figures at every open, so those totals were taken off and "Given to engine" said 4,294,967,294.
    std::atomic<bool> engine_counted_{false};
    int test_load_permille_ = -1;               // self-test only: the load the rule sees (-1 = the measured one)
    static const uint32_t kSimplerPercent = 87;                 // of a block's time, FM1's own mark for builds without its on-time guard; 94 ended many more voices (real time, 12-25)
    static uint32_t engine_clock(void* self);                   //
    void auto_voices_begin();                                   // sound thread, a callback's start
    void auto_voices_step(int64_t busy_ns, int64_t block_ns);  // sound thread, a callback's end
    int voices_cap_now() const { return auto_was_on_ && auto_cap_.cap() < keep_voices_ ? auto_cap_.cap() : keep_voices_; }
};

} // namespace synths
} // namespace midibn
