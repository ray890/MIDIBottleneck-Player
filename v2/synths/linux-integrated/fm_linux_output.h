// "Built-in synth (FM)" on Linux: the FM synthesizer (v2/third_party/fm-engine, licences in its README) as a player output, played through
// ALSA's sound output.. project decision of 12-05 and (11:14 PM): "The Android and Linux version should omit the private sound banks to remove complexity, I already have
// a private version on Windows where I can test it in". So this build has the public sound sets only (fm_engine_portable.cmake).
// The output name "Built-in synth (FM)" is project decision (the project decisions).
//
// The neutral part (the rows, the message list, exact timing, late skipping, the voice limit, the live rate change, the self-tests) is
// FmCore in v2/synths/fm-common; this class is the Linux shell, as FmWinOutput is the Windows one: AlsaPcmSink as the sound output
// at the chosen rate, CLOCK_MONOTONIC as the clock, a helper thread that opens the sound output again after the device was lost, and
// the settings file (IniFile, the same keys as Windows).
#pragma once
#include "synth_midi_output.h"
#include "alsa_pcm_sink.h"
#include "fm_core.h"
#include "midibn/app/live_input.h"
#include "midibn/auto_sound_buffer.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace midibn {
namespace synths {

class FmLinuxOutput : public SynthMidiOutput, public FmCore {
public:
    FmLinuxOutput();
    ~FmLinuxOutput() override;

    static const char* output_name() { return "Built-in synth (FM)"; }
    const char* backend_name() const override { return output_name(); }
    platform::OutputStatus open(uint32_t device_id) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_.load(); }
    std::string path_description() const override { return "Built-in synth (FM), played through the computer's sound output (ALSA)."; }

    std::string display_name() const override { return output_name(); }
    SynthTextStats statistics() const override;
    void save_settings(IniFile& ini) const override;
    void load_settings(const IniFile& ini) override;

    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }

    // the "Automatic" box beside the Sound buffer, as on Windows and as Sonivox's (midibn/auto_sound_buffer.h). Off at
    // first; saved as fm.auto_buffer. It raises the setting when the sound keeps running dry and never lowers it.
    bool auto_buffer() const { return auto_buffer_.load(); }
    void set_auto_buffer(bool on) { if (auto_buffer_.exchange(on) != on) changed(); }
    void reset_settings() { set_auto_buffer(false); FmCore::reset_settings(); }
    // Before open(). Called on the helper thread after a raise instead of the change callback, so that the window can save on its own thread.
    void set_buffer_raised_callback(std::function<void()> cb) { on_buffer_raised_ = std::move(cb); }

    // Tests: the sound output is this device instead of ALSA's (a simulated sound card).
    void set_device_factory(AlsaPcmSink::DeviceFactory f) { sink_.set_device_factory(std::move(f)); }
    uint64_t sink_frames_written() const { return sink_.frames_written(); }
    uint64_t sink_underruns() const { return sink_.underruns(); }
    uint64_t sound_dropouts() const { const uint64_t u = sink_.underruns(), b = underrun_base_.load(); return u > b ? u - b : 0; }   // "Sound gaps", as fm_win_output.h
    // "Sound gaps" counts from the last reset of the statistics, as fm_win_output.h does
    // not an override (the Linux SynthMidiOutput has no reset_counters; LINUX-CHECK's build failed on it). The player's
    // Reset statistics and a jump in the song reach it through restart_statistics, and so does the FM window's Reset counters.
    // the level meter's highest level and count start again too, as on Windows; a new song clears only the meter.
    void new_song_started() override { meter_reset(); }
    void restart_statistics() override { jumps_.fetch_add(1); SynthMidiOutput::restart_statistics(); reset_counters(); }   //
    void reset_counters() { reset_core_counts(); underrun_base_ = sink_.underruns(); meter_reset(); }

protected:
    std::atomic<uint64_t> underrun_base_{0};   // the device's dry count at the last reset of the statistics
    bool deliver(const uint8_t* bytes, size_t length) override { return fm_deliver(bytes, length); }
    void discard_queued() override { fm_discard_queued(); }
    bool deliver_panic() override;
    // (as FmWinOutput; project decision of 12-09): the player's send group
    // goes into the list in one step (FmCore::fm_deliver_group: one due-time reading, one lock). Live input keeps its own path
    // (fm_deliver: the live list and the join mark), as with Sonivox; in Wait a group is collected only while none of its messages
    // could have to wait (fm_group_ready).
    bool group_ready() override { return !app::live_send_active() && fm_group_ready(output::ShortMessageGroup::kMax); }
    bool group_handover_ready() override { return fm_group_ready(group_.count); }
    size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count) override { return fm_deliver_group(msgs, count); }

    // FmCore's hooks
    double now_frames() const override;
    bool load_ticks(int64_t& t) const override;
    int64_t load_ticks_per_s() const override { return 1000000000; }
    uint32_t thread_tag() const override;
    void sleep_ms(unsigned ms) override;
    bool start_sink(std::string& error, std::string& detail) override;
    void stop_sink() override { sink_.stop(); }
    double sink_queued_frames() override { return static_cast<double>(queued_estimate_.load(std::memory_order_relaxed)); }
    void note_sink_lost(bool lost) override { lost_reported_.store(lost); }
    const char* reopen_sentence() const override { return kReopenSentence; }
    void add_dropped(uint64_t n) override { dropped_.fetch_add(n, std::memory_order_relaxed); }
    uint64_t dropped_count() const override { return dropped_.load(); }
    void reset_output_counters() override { in_ = 0; dropped_ = 0; }
    void settings_changed() override { changed(); }
    void refused_on_release() override { note_refused_on_release(); }
    void reset_input() override { assembler_.reset(); }
    void close_output() override { close(); }

private:
    friend struct FmLinuxTestAccess;   // tests/fm_linux_tests.cpp
    friend struct FmOfflineProbe;      // midibn-fm-group-tests (the Windows group test, built here through tests/group-shim)
    static constexpr const char* kReopenSentence = "It is tried again on the current playback device about once a second; the sound comes back by itself.";
    void reopen_loop();           // the helper thread: every 250 ms, sound output lost? start it again
    void reopen_helper_start();
    void reopen_helper_stop();
    AlsaPcmSink sink_;
    void auto_buffer_tick();                            // the helper thread
    std::atomic<bool> auto_buffer_{false};
    AutoSoundBuffer buffer_rule_;                       // the helper thread's
    std::atomic<uint64_t> busy_us_{0}, audio_us_{0};    // counted by the sound thread only while the box is on
    std::atomic<uint64_t> jumps_{0}, sink_starts_{0};   // jumps, stops and "Reset statistics"; sound outputs started
    std::function<void()> on_buffer_raised_;
    // AlsaPcmSink does not tell how much sound the device still holds; render's time budget uses what the sink keeps ready (its "ahead"
    // less one period), which is what it holds when it asks for more.
    std::atomic<uint32_t> queued_estimate_{0};
    std::atomic<bool> lost_reported_{false};
    std::thread reopen_thread_;
    std::mutex reopen_mutex_;
    std::condition_variable reopen_cv_;
    bool reopen_stop_ = true;
};

} // namespace synths
} // namespace midibn
