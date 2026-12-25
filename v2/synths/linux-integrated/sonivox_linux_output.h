// "Built-in synth (Sonivox)": Android's Sonivox EAS synthesizer (Apache 2.0, v2/android/third_party/sonivox) as a MIDI output of the
// public Linux player (project decision of 2026-11-01). The synthesis, the timed event queue (events stamped on arrival and
// applied a fixed delay later at their exact place), the limiter, the overload governor ("Keep up under heavy load") and the DLS
// handling are the phone player's own code (v2/platform/android/synth, compiled unchanged); this file adds the ALSA PCM audio output
// and the settings. It mirrors v2/synths/win-integrated/sonivox_win_output.* with POSIX paths and no Windows gm.dls.
//
// Product (a): the GPLv3 player. Separable on purpose: nothing here refers to BASS, and the player never links it.
#pragma once
#include "synth_midi_output.h"
#include "alsa_pcm_sink.h"
#include "midibn/auto_sound_buffer.h"
#include "sonivox_synth.h"
#include "live_join_tracker.h"
#include "midibn/synth_event_stage.h"
#include "sfz_note.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace midibn {
namespace synths {

class SonivoxLinuxOutput : public SynthMidiOutput {
public:
    enum BankMode { kBuiltIn = 0, kDlsFile = 1 };
    static const int kMaxRecentBanks = 8;

    SonivoxLinuxOutput();
    ~SonivoxLinuxOutput() override;

    const char* backend_name() const override { return "Built-in synth (Sonivox)"; }
    platform::OutputStatus open(uint32_t device_id) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_.load(); }
    std::string path_description() const override { return "Built-in synth (Sonivox), played through the computer's ALSA sound output."; }

    std::string display_name() const override { return "Built-in synth (Sonivox)"; }
    SynthTextStats statistics() const override;
    void save_settings(IniFile& ini) const override;
    void load_settings(const IniFile& ini) override;

    // ---- settings (any thread; the synth page calls these) ----
    android::SynthSettings& settings() { return settings_; }
    // The most voices the settings allow (what this build of Sonivox was compiled for).
    static int max_voices() { return android::SonivoxSynth::max_voices(); }
    int ahead_ms() const { return ahead_ms_.load(); }
    // "Automatic" beside Sound buffer: raises the setting when the sound keeps running dry (midibn/auto_sound_buffer.h); never lowers it.
    bool auto_buffer() const { return auto_buffer_.load(); }
    void set_auto_buffer(bool on) { auto_buffer_ = on; changed(); }
    // Before open(). Called on the helper thread after a raise, instead of the change callback: the window saves on its own thread.
    void set_buffer_raised_callback(std::function<void()> cb) { on_buffer_raised_ = std::move(cb); }
    // Sound kept ready in the device. Restarts the audio output (the synth and its notes keep running) when open.
    bool set_ahead_ms(int ms, std::string& error);
    // Fixed delay of every note, in milliseconds; 0 = one buffer (the default). Restarts the audio output when open.
    int delay_ms() const { return delay_ms_.load(); }
    bool set_delay_ms(int ms, std::string& error);
    // "Keep up under heavy load" (the overload governor), on by default. Restarts the audio output when open.
    bool keep_up() const { return keep_up_.load(); }
    bool set_keep_up(bool on, std::string& error);
    bool set_speed(int mono, int rate16k, std::string& error);   // -1 automatic, 0 off, 1 on (restarts the synth when the build changes)

    BankMode bank_mode() const { return bank_mode_; }
    std::string bank_name() const;                           // "Built-in sounds", or the file name
    bool select_builtin();
    bool select_dls_file(const std::string& path, std::string& error);   // read into memory; the file itself is never copied or changed
    std::vector<std::string> recent_banks() const;           // most recent first
    // project decision: SGM loading "causes the MIDIBottleneck Player UI to hang"; as SonivoxWinOutput since
    // /3): the page's choice of a bank file loads on a thread of its own; `done` is called on that thread when it ends (the
    // page posts it to the GTK main loop), with bank_load_result() ready. False: a load is already running (nothing started). When
    // no thread can be started, the load runs here and `done` is called before this returns.
    bool begin_bank_load(const std::string& path, std::function<void()> done);
    bool bank_loading() const { return bank_loading_.load(); }   // a begin_bank_load or begin_speed_change is running
    enum JobKind { kBankJob, kSpeedJob };
    struct BankLoadResult { bool ok = false; std::string path; std::string error; JobKind job = kBankJob; };
    BankLoadResult bank_load_result() const;                 // the last job's outcome (kSpeedJob: `ok` = the synth restarted)
    // "Mono" and "16,000 Hz" restart the synth when another Sonivox build plays, and the restart loads the chosen bank again (open()).
    // The settings change here at once (with the change callback), then the restart runs on begin_bank_load's thread: `done` as there.
    enum RestartStart { kRestartNotNeeded, kRestartStarted, kRestartBusy };
    RestartStart begin_speed_change(int mono, int rate16k, std::function<void()> done);
    void wait_for_job();                                     // the main thread, at program exit: a running load or restart ends first
    void bank_load_changed() { changed(); }                  // the change callback after a load that worked (on the main thread)
    // The player opens Sonivox on a thread of its own while a bank file is chosen (the bank loads in open()) or a job runs (open()
    // waits for it), so the window never waits for either (PlayerController's open job).
    bool open_may_block() const override;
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
        bool limiter_on = false;             // the page shows LIMIT and the limited blocks (as on Windows)
        double limit_peak_db = -120;         // limiter on: the highest height before the limiter since the last clear (above 0 dB = limited)
        double peak_db = -120;               // highest level since the last clear (an estimate above 0 dB when it clipped)
        uint64_t dropped = 0;                // messages and bytes that could not be queued, counted as messages here
        // (post-merge review P3-2): the parts of `dropped`, as on Windows; they add up to it.
        uint64_t dropped_evbuf = 0;          // refused by the event buffers (Released by Stop left out)
        uint64_t dropped_queue = 0;          // the synthesizer queue's rule, and its memory full
        uint64_t dropped_no_output = 0;      // no sound output
        uint64_t dropped_stopped = 0;        // sent while the synth was not running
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
    // The CLIP box. Tap: if blocks clipped, lower the volume just enough and start the level counters again; returns the sentence to show
    // (empty when nothing had clipped: the counters just start again).
    std::string clip_tap();
    // Right-click (on Android: touch and hold). If something clipped it does what a tap does. Otherwise it raises the volume so the highest level reached
    // comes to just under full scale (never lower, never above 200 %).
    std::string clip_normalize();
    void set_volume(int percent);   // sets the volume and clears every meter statistic
    void clear_levels();
    void restart_statistics() override;   //
    void reset_peak();   // the player's "Reset statistics" clears the Peak only; the clipped and limited counts stay

    // Shown while the sound output is lost (as FmLinuxOutput's sentence).
    static constexpr const char* kReopenSentence = "It is tried again on the current playback device about once a second; the sound comes back by itself.";

    // The synth itself (tests render it offline) and the sound output (tests give it a simulated sound card).
    android::SonivoxSynth& synth() { return synth_; }
    AlsaPcmSink& sink() { return sink_; }
    // The volume that brings `peak` (0..32768) to just under full scale from `percent` (pure; tested).
    static int normalized_volume(int percent, uint32_t peak);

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
    output::SynthEventStage& event_stage() { return stage_; }
    // Stop, Pause and a seek release a sender waiting in the event buffer (also with "no limit").
    void release_blocked_sender() override { stage_.release_waiting_sender(); }
    void resume_blocked_sender() override { stage_.resume_waiting(); }
    // Tests: the synth and the event buffer run as when open, without a sound card; render_offline() plays the part of the
    // audio callback (the event buffer's audio-thread step, then the synth).
    bool open_offline(std::string& error);
    void render_offline(int16_t* pcm, uint32_t frames);

protected:
    bool deliver(const uint8_t* bytes, size_t length) override;
    bool group_ready() override;                                                              //
    bool group_handover_ready() override;                                                     //
    size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count) override;
    void discard_queued() override { stage_.discard_pending(); }
    bool deliver_panic() override { return stage_.push_panic(); }

private:
    void start_stage();
    bool hand_to_synth(const output::BufferedEvent& ev);   // the event buffer's consumer -> the synth's timed queue
    void panic_into_synth();
    bool start_sink(std::string& error, std::string& detail);
    // a restart of the sink failed (sink_lock_ and lock_ held): the output is closed, so senders get "not open" at once instead of waiting for a sink that is not running.
    void shut_down_after_sink_failure();
    // stops the sink and restarts it (takes sink_lock_; open_ is checked again after locking). False: closed, or still lost and tried again.
    bool restart_sink_locked(std::string& error, bool apply_options);
    std::string bank_notice() const;   // DlsBank::notice() and the sound files an .sfz lacks
    midibn::sfznote::LeftOut sfz_left_out_;   // of the .sfz loaded last
    bool load_bank_file(const std::string& path, std::string& error, android::DlsBank::LoadMode mode);
    void remember_bank(const std::string& path);
    void apply_run_options();

    android::SynthSettings settings_;
    android::SonivoxSynth synth_;
    android::SysExPieces send_pieces_, take_pieces_;   // System Exclusive pieces after a dropped one (sender, take)
    android::LiveJoinTracker live_join_;    // live MIDI In messages that joined the event buffer (Live notes skip the song's queue off)
    AlsaPcmSink sink_;
    std::atomic<bool> open_{false};
    std::atomic<int> ahead_ms_{40};
    std::atomic<bool> auto_buffer_{false};
    std::atomic<uint64_t> jumps_{0};             // jumps and "Reset statistics": sound gaps right after them do not count
    std::atomic<uint64_t> sink_starts_{0};       // the sound output opened, for any reason: the earlier gaps are forgotten
    AutoSoundBuffer buffer_rule_;                // the reopen thread's
    void auto_buffer_tick();
    std::function<void()> on_buffer_raised_;
    std::atomic<int> delay_ms_{0};
    std::atomic<bool> keep_up_{true};
    BankMode bank_mode_ = kBuiltIn;
    bool bank_failed_ = false;      // the chosen bank did not load at the last start; the choice stays saved, the built-in sounds are in use until the next start
    std::string bank_path_;
    std::vector<std::string> recent_;
    mutable std::mutex lock_;       // bank fields
    // restarts and the stop of the sink. Lock order: open_lock_, load_lock_, sink_lock_, lock_.
    std::mutex sink_lock_;
    void reopen_loop();             // every 250 ms while open: the playback device gone? about once a second, open the sound output again
    void reopen_helper_start();     // the end of open()
    void reopen_helper_stop();      // the start of close()
    std::thread reopen_thread_;
    std::mutex reopen_mutex_;
    std::condition_variable reopen_cv_;
    bool reopen_stop_ = true;
    std::string sink_note_;
    // (as SonivoxWinOutput): one bank load at a time (a page choice, open()). Held for the whole load, never while lock_
    // is held, so live() and bank_name(), which take only lock_, never wait for a load. Lock order: open_lock_, load_lock_, lock_.
    std::mutex load_lock_;
    bool choose_bank(const std::string& path, std::string& error);   // the load and the choice, without changed()
    uint32_t bank_choice_ = 0;      // lock_: counts select_builtin() calls, so a load that ends after one does not put its bank back
    std::thread loader_;            // the job thread (the main thread starts and joins it; the destructor joins it)
    std::atomic<bool> bank_loading_{false};
    BankLoadResult load_result_;    // lock_
    void run_job(std::function<BankLoadResult()> work, std::function<void()> done);   // bank_loading_ already set by the caller
    bool synth_needs_restart() const;   // open, and the settings now choose another Sonivox build than the one playing
    bool restart_synth(std::string& error);   // close() and open() without senders inside (restart_without_senders)
    // open() and close() one at a time: a Play pressed while a restart runs on the job thread opens Sonivox on the player's open
    // thread (open_may_block); without this both opens would start the synth, and a close() during an open would be undone by it.
    std::mutex open_lock_;
    // Counts set_ahead_ms / set_delay_ms / set_keep_up calls. One made while an open runs on another thread finds the synth closed and
    // only stores its value; open() applies such a change when it ends (it compares this count with its start).
    std::atomic<uint32_t> run_option_changes_{0};
    // Render time and audio time of the render calls (render thread adds, live() reads).
    std::atomic<uint64_t> busy_us_{0}, audio_us_{0};
    std::atomic<uint32_t> worst_permille_{0};     // worst render time / buffer time, in thousandths
    std::atomic<uint64_t> underrun_base_{0};      // the sound device's dry count at the last restart of the statistics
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
