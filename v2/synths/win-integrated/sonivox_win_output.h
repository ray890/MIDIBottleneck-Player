// "Built-in synth (Sonivox)": Android's Sonivox EAS synthesizer (Apache 2.0, v2/android/third_party/sonivox) as a Windows MIDI
// output of every Windows player (project decision of 2026-10-31; before that it was only in the private synths build). The synthesis, the
// timed event queue (events stamped on arrival and applied a fixed delay later at their exact place), the limiter, the overload governor
// ("Keep up under heavy load") and the DLS handling are the phone player's own code (v2/platform/android/synth, compiled unchanged);
// this file adds the Windows audio output (WASAPI shared, or waveOut in the XP builds) and the settings.
//
// Separable on purpose: nothing here refers to BASS.
#pragma once
#include "midibn/auto_sound_buffer.h"
#include "synth_midi_output.h"
#include "win_audio_sink.h"
#include "sink_reopener.h"
#include "sonivox_synth.h"
#include "live_join_tracker.h"
#include "midibn/synth_event_stage.h"
#include "sfz_note.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace midibn {
namespace synths {

class SonivoxWinOutput : public SynthMidiOutput {
public:
    enum BankMode { kBuiltIn = 0, kDlsFile = 1, kWindowsGm = 2 };
    static const int kMaxRecentBanks = 8;

    SonivoxWinOutput();
    ~SonivoxWinOutput() override;

    const char* backend_name() const override { return "Built-in synth (Sonivox)"; }
    platform::OutputStatus open(uint32_t device_id) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_.load(); }
    std::string path_description() const override { return "Built-in synth (Sonivox), played through Windows' sound output."; }

    std::string display_name() const override { return "Built-in synth (Sonivox)"; }
    SynthTextStats statistics() const override;
    void save_settings(IniFile& ini) const override;
    void load_settings(const IniFile& ini) override;

    // ---- settings (any thread; the synth page calls these) ----
    android::SynthSettings& settings() { return settings_; }
    // The most voices the settings allow (what this build of Sonivox was compiled for).
    static int max_voices() { return android::SonivoxSynth::max_voices(); }
    // The starting value of "Voice limit" (DD-648); Windows 95/98 keeps the 64 it has always started with.
#ifdef MIDIBN_WIN98_BUILD
    static const int kDefaultVoices = 64;
#else
    static const int kDefaultVoices = android::SynthSettings::kDefaultVoicesPc;
#endif
    int ahead_ms() const { return ahead_ms_.load(); }
    // "Automatic" beside Sound buffer: raises the setting when the sound keeps running dry (midibn/auto_sound_buffer.h); never lowers it.
    bool auto_buffer() const { return auto_buffer_.load(); }
    void set_auto_buffer(bool on) { auto_buffer_ = on; changed(); }
    void set_buffer_raised_callback(std::function<void()> cb) { on_buffer_raised_ = std::move(cb); }   // before open(); called on the helper thread
    // Sound kept ready in the device. Restarts the audio output (the synth and its notes keep running) when open.
    bool set_ahead_ms(int ms, std::string& error);
    // Fixed delay of every note, in milliseconds; 0 = one buffer (the default). Restarts the audio output when open.
    int delay_ms() const { return delay_ms_.load(); }
    bool set_delay_ms(int ms, std::string& error);
    // "Keep up under heavy load" (the overload governor), on by default. Restarts the audio output when open.
    bool keep_up() const { return keep_up_.load(); }
    bool set_keep_up(bool on, std::string& error);
    bool set_speed(int mono, int rate16k, std::string& error);   // -1 automatic, 0 off, 1 on (restarts the synth when the build changes)
    // The synth event buffer: size, Drop / Wait when full, which thread empties it, OmniMIDI's timing.
    // Takes effect at once, also while playing.
    output::EventBufferSettings event_buffer() const { return stage_.settings(); }
    // the synth's own queue follows the event buffer's "when full" rule (Wait holds, the Drop modes drop by their rule).
    void set_event_buffer(const output::EventBufferSettings& s) { stage_.apply(s); follow_queue_rule(); changed(); }
    // the synthesizer's own queue behind the event buffer, in messages (synth.ini sonivox.synth_queue_messages; default
    // 380,000, its real size before). A changed size is applied only while that queue is empty: at once when it is, otherwise at a
    // later statistics refresh (live()); until then the earlier size stays in force and live() shows both.
    static const int kDefaultQueueMessages = 380000;
    int queue_messages() const { return settings_.queue_messages.load(); }
    size_t queue_size_in_force() const { return synth_.queue_limit(); }
    void set_queue_messages(int messages);

    // (SYN-E): every tuning setting back to its starting value (volume, voices, reverb, limiter, buffer, fixed delay, keep up,
    // event buffer, synthesizer queue), applied now (the audio output restarts when open). The sound bank choice and the recent banks
    // are kept. False with `error` set when the audio output could not be restarted.
    bool reset_settings(std::string& error);

    BankMode bank_mode() const { return bank_mode_; }
    std::string bank_name() const;                           // "Built-in sounds", or the file name / "Windows' own gm.dls"
    bool select_builtin();
    bool select_dls_file(const std::wstring& path, std::string& error);   // read into memory; the file itself is never copied or changed
    bool select_windows_gm(std::string& error);              // <System32>\drivers\gm.dls, read in place
    // project decision: SGM loading "causes the MIDIBottleneck Player UI to hang"): the window's choice of a bank file
    // (kDlsFile with `path`) or of gm.dls (kWindowsGm) loads on a thread of its own; `done` is called on that thread when it ends
    // (the caller posts it to its window), with bank_load_result() ready. False: a load is already running (nothing started).
    // When no thread can be started (Windows refused one), the load runs here and `done` is called before this returns.
    bool begin_bank_load(BankMode mode, const std::wstring& path, std::function<void()> done);
    bool bank_loading() const { return bank_loading_.load(); }   // a begin_bank_load, begin_speed_change or begin_reset is running
    // which call the result is for (kSpeedJob and kResetJob: `ok` = the synth restarted, `error` when it did not)
    enum JobKind { kBankJob, kSpeedJob, kResetJob };
    struct BankLoadResult { bool ok = false; BankMode mode = kBuiltIn; std::wstring path; std::string error; JobKind job = kBankJob; };
    BankLoadResult bank_load_result() const;                 // the last begin_bank_load's (or begin_speed_change's, begin_reset's) outcome
    // project decision: SGM loading "causes the MIDIBottleneck Player UI to hang"): "Mono", "16,000 Hz" and "Reset all
    // settings" restart the synth when another Sonivox build plays, and the restart loads the chosen bank again (open()). These change
    // the settings here at once (with the change callback, so they are saved), then restart on begin_bank_load's thread: `done` as there.
    // kRestartNotNeeded: everything is done here (begin_reset: `error` set when the audio output could not restart).
    // kRestartBusy: a load or restart is still running; nothing was changed.
    enum RestartStart { kRestartNotNeeded, kRestartStarted, kRestartBusy };
    RestartStart begin_speed_change(int mono, int rate16k, std::function<void()> done);
    RestartStart begin_reset(std::string& error, std::function<void()> done);
    void wait_for_job();                                     // the window's thread, at program exit: a running load or restart ends first
    void bank_load_changed() { changed(); }                  // the change callback after a load that worked (on the window's thread)
    // the player opens Sonivox on a thread of its own while a bank file is chosen (the bank loads in open(); SGM about
    // 0.7-0.9 s) or a window load is running (open() waits for it), so the window never waits for either (PlayerController OpenJob).
    bool open_may_block() const override;
    static std::wstring windows_gm_path();
    static bool windows_gm_available();                      // the file exists (it is only read in place, never copied or shipped)
    std::vector<std::wstring> recent_banks() const;          // most recent first
    void stop_all_sound();

    // ---- what the synth page shows (any thread) ----
    struct Live {
        bool open = false;
        android::SynthStats s;
        double render_now_percent = 0;       // render time as a share of the sound made since the previous reading
        double render_worst_percent = 0;     // the worst single buffer since the synth opened or "clear" was pressed
        double load_percent = 0;             // render time / audio time since the synth opened
        double queue_fill_percent = 0;       // messages waiting in the synth's queue, share of its size in force
        uint32_t queue_size = 0;             // the synth's own queue: the size in force (messages); also while closed
        uint32_t queue_wanted = 0;           // the size set; differs from queue_size while it is not applied yet
        double level_db = -120;              // loudest sample of the last few buffers (an estimate above 0 dB when it clipped)
        double peak_db = -120;               // highest level since the last clear (an estimate above 0 dB when it clipped)
        uint64_t dropped = 0;                // every message lost: the sum of the four parts below
        uint64_t dropped_evbuf = 0;          // the event buffer refused it or discarded it to make room (newest, oldest, wait limit, other)
        uint64_t released_by_stop = 0;       // senders Stop or Pause released from a wait (not lost, so not in "dropped")
        uint64_t dropped_queue = 0;          // the synth's own queue dropped it (full, oldest, too late)
        uint64_t dropped_no_output = 0;      // the sound output was lost
        uint64_t dropped_stopped = 0;        // it arrived while no audio was running
        bool limiter_on = false;             // the limiter setting (also while closed): the meter shows LIMIT
        double limit_peak_db = -120;         // limiter on: the highest height before the limiter since the last clear (above 0 dB = limited)
        uint64_t underruns = 0;
        bool ended = false;                  // the playback device went away
        std::string device;
        int rate = 0;
        int ahead_frames = 0;
        std::string note;                    // a plain sentence worth showing (bank fell back, ...)
        std::string bank;
        int volume_percent = 100;
        output::SynthEventBufferStats event_buffer;   // the event buffer in front of the synth
    };
    Live live() const;
    static void count_dropped(Live& l);   // fills Dropped and its parts from the counters in `l` (live() uses it; for the self-test)
    // The CLIP box. Tap: if blocks clipped, lower the volume just enough and start the level counters again; returns the sentence to show.
    std::string clip_tap();
    // Right-click (on Android: touch and hold): when nothing clipped, raise or lower the volume so the highest level reached comes to just under full scale.
    std::string clip_normalize();
    void set_volume(int percent);   // sets the volume and clears every meter statistic
    void clear_levels();
    void reset_counters() override;   //
    void restart_statistics() override;   // a new playback, a seek and Reset statistics start every figure again, the peak too
    void clear_all_counters();        // also the event buffer's counts and the sound dropouts (the synth app's button)

    // The synth itself (tests render it offline).
    android::SonivoxSynth& synth() { return synth_; }
    output::SynthEventStage& event_stage() { return stage_; }
    AudioSink& sink_for_tests() { return sink_; }   // the tests put in a fake device
    // Stop, Pause and a seek release a sender waiting in the event buffer (also with "no limit").
    void release_blocked_sender() override { stage_.release_waiting_sender(); }
    void resume_blocked_sender() override { stage_.resume_waiting(); }
    // Tests: the synth and the event buffer run as when open, but no sound device is used; render_offline() plays the
    // part of the audio callback (the event buffer's audio-thread step, then the synth).
    bool open_offline(std::string& error);
    void render_offline(int16_t* pcm, uint32_t frames);

protected:
    bool deliver(const uint8_t* bytes, size_t length) override;
    bool group_ready() override;                                                              //
    bool group_handover_ready() override;                                                     //
    size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count) override;
public:
    // The synth app's door: the message keeps the time the program sent it (stampUs on the stage's clock, QueryPerformanceCounter microseconds).
    // with `kept` it never waits: in Wait mode with no room it returns false with *kept true (nothing taken or
    // counted; the caller keeps the message).
    bool deliver_at(const uint8_t* bytes, size_t length, uint64_t stampUs, bool* kept = nullptr);
    // deliver_at(…, &kept) for a run of short messages (status byte first, never System Exclusive), each with its own stamp:
    // the same decisions in the same order, one hand-over. Returns how many were handled (taken or refused and counted); `taken[i]`
    // says which were taken. The rest (from the returned index) were kept: Wait had no room (nothing taken or counted).
    size_t deliver_run_at(const output::SynthEventBuffer::BatchMessage* msgs, const uint32_t* stampsUs, size_t count, uint8_t* taken);
    // (review P2-3): the synth app's own note releases (never waits). True: taken, or covered by the release of every note
    // owed for when the lost sound output returns (Drop modes; nothing counted). False: no room right now (kept by the caller, not counted).
    bool deliver_release_at(const uint8_t* bytes, size_t length, uint64_t stampUs);
protected:
    void discard_queued() override { stage_.discard_pending(); }
    bool deliver_panic() override { jumps_.fetch_add(1); return stage_.push_panic(); }

private:
    void start_stage();
    bool hand_to_synth(const output::BufferedEvent& ev);   // the event buffer's consumer -> the synth's timed queue
    void panic_into_synth();
    bool start_sink(std::string& error, std::string& detail);
    std::string bank_notice() const;   // DlsBank::notice() and the sound files an .sfz lacks
    midibn::sfznote::LeftOut sfz_left_out_;   // of the .sfz loaded last
    bool load_bank_file(const std::wstring& path, const std::string& shown_name, std::string& error, android::DlsBank::LoadMode mode);
    void remember_bank(const std::wstring& path);
    void apply_run_options();

    android::SynthSettings settings_;
    android::SonivoxSynth synth_;
    android::SysExPieces send_pieces_, take_pieces_;   // System Exclusive pieces after a dropped one (sender, take)
    android::LiveJoinTracker live_join_;    // live MIDI In messages that joined the event buffer (Live notes skip the song's queue off)
    AudioSink sink_;
    std::atomic<uint64_t> underrun_base_{0};   // sound dropouts counted before the last clear
    std::atomic<bool> open_{false};
    std::atomic<int> ahead_ms_{40};
    std::atomic<bool> auto_buffer_{false};
    std::atomic<uint64_t> jumps_{0};             // jumps, stops and "Reset statistics": sound gaps right after them do not count
    AutoSoundBuffer buffer_rule_;                // the reopen thread's
    void auto_buffer_tick();
    std::function<void()> on_buffer_raised_;
    std::atomic<int> delay_ms_{0};
    std::atomic<bool> keep_up_{true};
    std::atomic<int> burst_mapping_{0};   // hidden ini key sonivox.burst_mapping (A/B test; 0 = as before)
    BankMode bank_mode_ = kBuiltIn;
    bool bank_failed_ = false;      // the chosen bank did not load at the last start; the choice stays saved, the built-in sounds are in use until the next start
    std::wstring bank_path_;
    std::vector<std::wstring> recent_;
    mutable std::mutex lock_;       // bank fields and sink restarts
    std::string sink_note_;
    // one bank load at a time (a window choice, open()). Held for the whole load, never while lock_ is held (lock order:
    // load_lock_, then lock_), so live() and bank_name(), which take only lock_, never wait for a load.
    std::mutex load_lock_;
    bool choose_bank(BankMode mode, const std::wstring& path, std::string& error);   // the load and the choice, without changed()
    uint32_t bank_choice_ = 0;      // lock_: counts select_builtin() calls, so a load that ends after one does not put its bank back
    std::thread loader_;            // begin_bank_load's thread (window thread starts and joins it; the destructor joins it)
    std::atomic<bool> bank_loading_{false};
    BankLoadResult load_result_;    // lock_
    // the job thread (bank_loading_ already set by the caller); `work` runs there, its result goes to load_result_
    void run_job(std::function<BankLoadResult()> work, std::function<void()> done);
    bool synth_needs_restart() const;   // open, and the settings now choose another Sonivox build than the one playing
    bool restart_synth(std::string& error);   // close() and open() without senders inside (restart_without_senders)
    void reset_values();                // reset_settings' settings part (no restart)
    bool restart_sink_now(std::string& error);   // reset_settings' audio output restart (the synth keeps running)
    // open() and close() one at a time. A Play pressed while a restart runs on the job thread opens Sonivox on the player's
    // thread (open_may_block); without this both opens would start the synth, and a close() during an open would be undone by it.
    // Lock order: open_lock_, then load_lock_, then lock_, then sink_lock_.
    std::mutex open_lock_;
    platform::OutputStatus open_locked();    // open() and close() with open_lock_ already held
    platform::OutputStatus close_locked();
    // another output chosen in the player while a Mono / 16,000 Hz / Reset restart runs on the job thread:
    // close() only marks the close (close_wanted_) and returns at once instead of waiting for the restart's bank load on the
    // window thread; the job closes the synth when its restart ends. An open() meanwhile cancels the mark. Both under close_mutex_.
    std::mutex close_mutex_;
    bool job_restart_ = false;       // close_mutex_: a begin_speed_change / begin_reset restart is queued or running
    bool close_wanted_ = false;      // close_mutex_
    bool restart_in_job(std::string& error);   // restart_synth for the job thread: open_lock_ held across close and open
    void mark_job_restart();                   // job_restart_ = true, before run_job
    // counts set_ahead_ms / set_delay_ms / set_keep_up calls. One made while an open runs on another thread finds the synth
    // closed and only stores its value; open() applies such a change when it ends (it compares this count with its start).
    std::atomic<uint32_t> run_option_changes_{0};
    // the sound output is opened again by a helper thread after the playback device went away (see sink_reopener.h).
    // sink_lock_ keeps that thread and the setters' restarts of the sink apart (lock order: lock_, then sink_lock_); the window's
    // reads take only lock_, so they never wait for a reopen.
    void reopen_tick();
    bool output_lost() const { return open_.load(std::memory_order_relaxed) && sink_.ended_unexpectedly(); }
    bool drop_while_lost(const uint8_t* bytes, size_t length);
    std::mutex sink_lock_;
    std::atomic<bool> silence_owed_{false};   // a message was lost while there was no sound output: every note is released when it returns
    SinkReopener reopener_;
    // Render time and audio time of the render calls (render thread adds, live() reads).
    std::atomic<uint64_t> busy_us_{0}, audio_us_{0};
    std::atomic<uint32_t> worst_permille_{0};     // worst render time / buffer time, in thousandths
    std::atomic<uint32_t> peak_max_{0};           // highest sample magnitude since the last clear (0..32768)
    mutable uint64_t last_busy_ = 0, last_audio_ = 0;
    mutable double render_now_ = 0;
    // Bytes (with headers) handed to the synth since the current block started: they sit in the synth's pass-through buffer until
    // render() moves them into its timed queue, so Wait mode counts them as taken room (never more than the queue can hold).
    std::atomic<size_t> unsettled_bytes_{0};
    std::atomic<size_t> unsettled_msgs_{0};   // the same in messages (the synth's pass-through buffer holds 65,536)
    static const size_t kSynthRingBytes = 4u << 20;      // the synth's timed queue as made: about 380,000 short messages (then sized by queue_messages)
    // The synth's own queue follows this output's "when full" rule; and "Keep each audio block on time" (saved with
    // the event buffer settings) reaches the synth here too, so every path that applies event buffer settings (the page, the start,
    // Reset all settings) hands it on. The synth reads it at every audio block.
    void follow_queue_rule()
    {
        settings_.set_queue_rule(static_cast<int>(stage_.settings().when_full));
        settings_.set_late_drop_ms(static_cast<int>(stage_.settings().late_drop_ms));   // the page's Lateness limit (0 = off)
        settings_.set_keep_block_on_time(stage_.settings().keep_block_on_time);
        settings_.set_wait_block_limit(stage_.settings().wait_block_limit);   //
    }
    static const size_t kPassThroughMessages = 60000;
    // Declared last: destroyed first (its consumer hands messages to synth_).
    output::SynthEventStage stage_;
};

} // namespace synths
} // namespace midibn
