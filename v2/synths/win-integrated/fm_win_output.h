// "Built-in synth (FM)": the FM-1 firmware's synthesizer (v2/third_party/fm-engine, licences in its README) as a Windows MIDI output.
// Same pattern as "Built-in synth (Sonivox)": SynthMidiOutput on top, the engine renders on the audio thread of an AudioSink
// (WASAPI, or waveOut in the XP builds and the Windows 98 port). In every Windows build (public since the user's 11-30).
// The engine keeps its state in static memory: one per process. FM1 drop 2, PC profile; every engine call is made on the
// sound thread (messages and settings are listed under a lock and handed to the engine at each block start); nothing waits, no
// message limit; open() is a fresh start (fmsynth_init), close() shuts the engine down (fmsynth_shutdown).
// the settings of the "Synth..." window (fm_settings_page.inc, design A, from the Windows 98 port), saved in the synth
// settings file and applied at once (through their own list, ahead of any backlog of messages).
// the platform-neutral part (the rows, the message list, the engine calls, the self-tests) is FmCore in
// v2/synths/fm-common/fm_core.{h,cpp}; this class is the Windows shell: the sound output (AudioSink), the clocks, the reopen helper
// and the settings file.
#pragma once
#include "synth_midi_output.h"
#include "win_audio_sink.h"
#include "sink_reopener.h"
#include "fm_core.h"
#include "midibn/app/live_input.h"
#include "midibn/auto_sound_buffer.h"

namespace midibn {
namespace synths {

class FmWinOutput : public SynthMidiOutput, public FmCore {
public:
    FmWinOutput();
    ~FmWinOutput() override;

    const char* backend_name() const override { return "Built-in synth (FM)"; }
    platform::OutputStatus open(uint32_t device_id) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return open_.load(); }
    std::string path_description() const override { return "Built-in synth (FM), played through Windows' sound output."; }

    std::string display_name() const override { return "Built-in synth (FM)"; }
    SynthTextStats statistics() const override;
    void save_settings(IniFile& ini) const override;
    void load_settings(const IniFile& ini) override;

    void release_blocked_sender() override { released_.store(true); }
    void resume_blocked_sender() override { released_.store(false); }
    void new_song_started() override { meter_reset(); }   // the output stays open from song to song, so the level meter is told
    void restart_statistics() override { jumps_.fetch_add(1); reset_counters(); }   // a seek starts the counts again
    AudioSink& sink_for_tests() { return sink_; }   // the tests put in a fake device
    void reset_counters() override { SynthMidiOutput::reset_counters(); reset_core_counts(); underrun_base_ = sink_.underruns(); meter_reset(); }   // the level meter's highest level and count too, as on Sonivox
    // (project decision of 12-17): the sound
    // device's own count of wake-ups at which it had run dry (AudioSink::underruns, as Sonivox's "Sound gaps"), minus the count at the last
    // reset of the statistics; a new sound stream (open, rate or buffer change) counts from 0, as Sonivox's does.
    uint64_t sound_dropouts() const { const uint64_t u = sink_.underruns(), b = underrun_base_.load(); return u > b ? u - b : 0; }
    // (project decision of 12-23): the "Automatic" box beside the Sound buffer, off by default (settings key
    // fm.auto_buffer): the shared rule and its numbers are in midibn/auto_sound_buffer.h.
    bool auto_buffer() const { return auto_buffer_.load(); }
    void set_auto_buffer(bool on) { if (auto_buffer_.exchange(on) != on) changed(); }
    void reset_settings() { set_auto_buffer(false); FmCore::reset_settings(); }
    void auto_buffer_step(const AutoSoundBuffer::Reading& r);   // the reopen thread; the self-test gives made-up readings
    std::string test_live();    // (self-test): "Live notes skip the song's queue" on and off, and switched on while joined keys wait

protected:
    bool deliver(const uint8_t* bytes, size_t length) override { return fm_deliver(bytes, length); }
    void discard_queued() override { fm_discard_queued(); }
    bool deliver_panic() override;   // counts as a jump (auto_buffer_tick)
    // (project decision of 12-09): the player's send group goes into the list in one step
    // (FmCore::fm_deliver_group: one due-time reading, one lock). Live input keeps its own path (fm_deliver: the live list and the
    // join mark), as with Sonivox; in Wait a group is collected only while none of its messages could have to wait (fm_group_ready).
    bool group_ready() override { return !app::live_send_active() && fm_group_ready(output::ShortMessageGroup::kMax); }
    bool group_handover_ready() override { return fm_group_ready(group_.count); }
    size_t deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count) override { return fm_deliver_group(msgs, count); }

    // FmCore's hooks
    double now_frames() const override;
    bool load_ticks(int64_t& t) const override;
    int64_t load_ticks_per_s() const override;
    int64_t clock_ticks_per_s() const override;   // P21-386PERF: now_frames()'s performance counter in whole ticks
    int64_t clock_ticks() const override;
    uint32_t thread_tag() const override;
    void sleep_ms(unsigned ms) override;
    bool start_sink(std::string& error, std::string& detail) override;
    void stop_sink() override { sink_.stop(); }
    double sink_queued_frames() override { return static_cast<double>(sink_.queued_frames_now()); }
    void note_sink_lost(bool lost) override { reopener_.note_lost(lost); }
    const char* reopen_sentence() const override { return kReopenSentence; }
    void add_dropped(uint64_t n) override { dropped_.fetch_add(n, std::memory_order_relaxed); }
    uint64_t dropped_count() const override { return dropped_.load(); }
    void reset_output_counters() override { in_ = 0; dropped_ = 0; }
    void settings_changed() override { changed(); }
    bool read_bank_bytes(const std::string& path, std::vector<uint8_t>& bytes) const override;   // names with any letters, long paths
    void refused_on_release() override { note_refused_on_release(); }
    void reset_input() override { assembler_.reset(); }
    void close_output() override { close(); }

private:
    friend struct FmOfflineProbe;   // tests/fm_port_wav_probe.cpp (the render-identity check)
    AudioSink sink_;
    SinkReopener reopener_;
    void auto_buffer_tick();
    std::atomic<bool> auto_buffer_{false};
    AutoSoundBuffer buffer_rule_;                            // reopen thread
    std::atomic<uint64_t> busy_us_{0}, audio_us_{0};         // counted by the sound thread only while the box is on
    std::atomic<uint64_t> jumps_{0}, sink_starts_{0};        // jumps, stops and "Reset statistics"; sound outputs started
    std::atomic<uint64_t> underrun_base_{0};   // sound dropouts counted before the last reset of the statistics
};

} // namespace synths
} // namespace midibn
