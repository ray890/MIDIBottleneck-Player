// "Built-in synth (FM)" on Linux: the shell over FmCore (v2/synths/fm-common/fm_core.{h,cpp}). See the header.
#include "fm_linux_output.h"
#include "fmsynth.h"

#include <time.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace midibn {
namespace synths {

using fm_detail::key_of;
using fm_detail::own_row;
using fm_detail::valid_value;

FmLinuxOutput::FmLinuxOutput() {}
FmLinuxOutput::~FmLinuxOutput() { close(); }

static double monotonic_seconds()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}
double FmLinuxOutput::now_frames() const { return monotonic_seconds() * kClockHz; }
bool FmLinuxOutput::load_ticks(int64_t& t) const
{
    timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return false;
    t = static_cast<int64_t>(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
    return true;
}
uint32_t FmLinuxOutput::thread_tag() const
{
    const uint32_t h = static_cast<uint32_t>(std::hash<std::thread::id>()(std::this_thread::get_id()));
    return h != 0 ? h : 1u;
}
void FmLinuxOutput::sleep_ms(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ------------------------------------------------------------------------------------------------ the output
bool FmLinuxOutput::start_sink(std::string& error, std::string& detail)
{
    queued_estimate_.store(0);
    underrun_base_ = 0;   // a new sound stream counts its gaps from 0, as fm_win_output.cpp
    sink_starts_.fetch_add(1);
    const bool ok = sink_.start(static_cast<int>(rate_.load()), false, ahead_ms_.load(), [this](void* out, uint32_t frames) {
        if (!auto_buffer_.load(std::memory_order_relaxed)) { render(static_cast<int16_t*>(out), frames); return; }   // box off: no clock is read
        const double t0 = monotonic_seconds();
        render(static_cast<int16_t*>(out), frames);
        busy_us_.fetch_add(static_cast<uint64_t>((monotonic_seconds() - t0) * 1e6), std::memory_order_relaxed);
        audio_us_.fetch_add(static_cast<uint64_t>(frames) * 1000000u / rate_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }, error, detail);
    if (ok) {
        const AlsaPcmSink::Info i = sink_.info();
        const uint32_t period = static_cast<uint32_t>(static_cast<uint64_t>(i.period_us) * static_cast<uint64_t>(i.rate) / 1000000ull);
        queued_estimate_.store(i.ahead_frames > period ? i.ahead_frames - period : 0);
    }
    return ok;
}

// the reopen thread, four times a second (FmWinOutput::auto_buffer_tick; the box off: one flag is read, nothing else).
// The lock is only tried: a setting that restarts the sound goes first, and the rule gives its answer again at the next reading.
void FmLinuxOutput::auto_buffer_tick()
{
    if (!auto_buffer_.load()) { buffer_rule_.reset(); return; }
    {
        std::unique_lock<std::recursive_mutex> guard(sink_lock_, std::try_to_lock);
        if (!guard.owns_lock() || !open_.load() || sink_down_.load()) return;
        const AlsaPcmSink::Info info = sink_.info();
        AutoSoundBuffer::Reading r;
        r.now_ms = static_cast<int64_t>(monotonic_seconds() * 1000);
        r.gaps = sink_.underruns();   // the device's own count, not less the "Reset statistics" base
        r.busy_us = busy_us_.load();
        r.audio_us = audio_us_.load();
        r.jumps = jumps_.load();
        r.devices = sink_starts_.load();
        r.setting_ms = ahead_ms_.load();
        r.ahead_ms = info.rate > 0 ? static_cast<int>(static_cast<int64_t>(info.ahead_frames) * 1000 / info.rate) : 0;
        fmsynth_stats_t st;
        r.sounding = fmsynth_stats(&st) == 0 && st.voices > 0;
        const int ms = buffer_rule_.step(r);
        if (ms <= r.setting_ms) return;
        {
            std::lock_guard<std::mutex> g(vals_lock_);
            if (vals_[kFmBufferMs] != r.setting_ms) return;   // the user has just chosen another value: that one stays
            vals_[kFmBufferMs] = ms;
            ahead_ms_ = ms;
        }
        std::string e, d;   // as put_setting: the sound output restarts, the engine keeps its state
        stop_sink();
        if (!restart_sink(e, d)) sink_down_ = true;   // the next ticks open it again
    }
    if (on_buffer_raised_) on_buffer_raised_();
    else changed();
}

platform::OutputStatus FmLinuxOutput::open(uint32_t)
{
    std::lock_guard<std::recursive_mutex> sg(sink_lock_);
    if (open_.load()) return platform::OutputStatus::success();
    std::string error, detail;
    const int r = fm_open(error, detail);
    if (r == 1) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, error);
    if (r == 2) {
        platform::OutputStatus st = platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, error);
        st.inner = "Details: " + detail;
        return st;
    }
    reopen_helper_start();
    return platform::OutputStatus::success();
}

platform::OutputStatus FmLinuxOutput::close()
{
    // the reopen helper first (it takes sink_lock_, so never with that lock held; it never calls close), then the rest under sink_lock_
    reopen_helper_stop();
    (void)fm_close();
    return platform::OutputStatus::success();
}

bool FmLinuxOutput::deliver_panic() { jumps_.fetch_add(1); push_entry(nullptr, 0, true); return true; }

// A sound output that ended by itself (the playback device was removed) is treated like a failed rate change: sink_down_, the messages wait
// (none is dropped), and FmCore::reopen_tick starts the sound output again about once a second.
void FmLinuxOutput::reopen_loop()
{
    std::unique_lock<std::mutex> lock(reopen_mutex_);
    while (!reopen_stop_) {
        reopen_cv_.wait_for(lock, std::chrono::milliseconds(250), [this] { return reopen_stop_; });
        if (reopen_stop_) break;
        lock.unlock();
        {
            std::lock_guard<std::recursive_mutex> sg(sink_lock_);
            if (open_.load() && !sink_down_.load() && sink_.ended_unexpectedly()) {
                sink_.stop();
                sink_down_ = true;
                reopen_ticks_ = 0;
            }
        }
        reopen_tick();
        auto_buffer_tick();
        lock.lock();
    }
}
void FmLinuxOutput::reopen_helper_start()
{
    reopen_helper_stop();
    { std::lock_guard<std::mutex> g(reopen_mutex_); reopen_stop_ = false; }
    reopen_thread_ = std::thread([this] { reopen_loop(); });
}
void FmLinuxOutput::reopen_helper_stop()
{
    { std::lock_guard<std::mutex> g(reopen_mutex_); reopen_stop_ = true; }
    reopen_cv_.notify_all();
    if (reopen_thread_.joinable()) reopen_thread_.join();
    lost_reported_ = false;
}

SynthTextStats FmLinuxOutput::statistics() const
{
    SynthTextStats s;
    // (project decision of 12-17Built-in synth (FM: the FM synthesizer engine (PC profile), " with
    // "Sample rate: ""): the Windows player's lines (fm_win_output.cpp statistics(), whose comment says what each figure counts), word
    // for word; keep the two in step.
    s.lines.push_back("Sample rate: " + format_count(rate_.load()) + " Hz");
    if (sink_down_.load()) s.lines.push_back("The sound output stopped. " + std::string(kReopenSentence));
    const std::string note = rate_note();
    if (!note.empty()) s.lines.push_back(note);
    s.lines.push_back("Voice limit: " + format_count(static_cast<uint64_t>(voices_in_force_.load())) + "    Maximum: " + format_count(fmsynth_voice_max()) +
                      "    Voices reserved: " + format_count(fmsynth_voice_pool()) + "    Engine resets: " + format_count(voices_restored_.load()));
    if (voices_refused_at_.load() != 0)
        s.lines.push_back("Refused voice limit: " + format_count(static_cast<uint64_t>(voices_refused_at_.load())) + " (not enough memory)    Times: " +
                          format_count(voices_refused_.load()));
    std::string in_line = "Received: " + format_count(messages_in()) + "    Dropped: " + format_count(messages_dropped());
    if (late_skipped_.load() != 0) in_line += " (" + format_count(late_skipped_.load()) + " too late)";
    if (stop_discarded_.load() != 0) in_line += "    Skipped at Stop: " + format_count(stop_discarded_.load());
    s.lines.push_back(in_line);
    s.lines.push_back("Queued: " + format_count(behind_now()) + "    Blocks carried over: " + format_count(carried_.load()));
    if (open_.load() && !sink_down_.load()) {   // Linux only: the ALSA device in use (its dry count is "Sound gaps" below)
        const AlsaPcmSink::Info info = sink_.info();
        if (!info.device.empty())
            s.lines.push_back("Sound output: " + info.device + "    Rate: " + format_count(static_cast<uint64_t>(info.rate)) + " Hz    Kept ready: " +
                              format_count(info.ahead_frames) + " frames");
    }
    EngineCounts st;   // since the last reset of the statistics
    if (engine_counts(st)) {
        s.lines.push_back("Given to engine: " + format_count(st.received) + "    Refused: " + format_count(st.refused) + "    Played: " + format_count(st.played) +
                          "    Late: " + format_count(st.late));
        s.lines.push_back("Voices playing: " + format_count(st.voices) + "    Most: " + format_count(st.most));
    }
    const AutoVoiceReading al = auto_voice_reading();   // item 6 (project decision of 12-11): the automatic voice limit, shown as off when disabled (the player's own rule)
    if (open_.load()) {
        if (al.enabled) s.lines.push_back("Automatic voice limit: on    Cap: " + format_count(al.cap) + "    Allowed now: " + format_count(al.allowed) + "    Faded out: " + format_count(al.faded));
        else s.lines.push_back("Automatic voice limit: off");
    }
    // "an audio dropout counter+statistic to FM to match Sonivox"): the ALSA device's count of times it ran dry
    // (was inside the "Sound output: ..., the device ran dry N times" sentence), from the last reset of the statistics, as on Windows.
    s.lines.push_back("Sound gaps: " + format_count(sound_dropouts()));
    return s;
}

void FmLinuxOutput::save_settings(IniFile& ini) const
{
    const std::string bank = bank_file().path;   // as on Windows
    if (!bank.empty()) ini.set("fm.bankfile", bank);
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) ini.set_int(key_of(rows[i].id), setting(rows[i].id));
    if (wf_override_) ini.set_int("fm.when_full", when_full_.load());   // only a hand-written override is kept; otherwise FM follows the player's choice
    ini.set_int("fm.late_ms", late_ms_.load());
    ini.set_int("fm.auto_buffer", auto_buffer_.load() ? 1 : 0);
    ini.set_int("fm.reverb_off_default", 1);   // the reverb value below was saved with reverb off as the default
}
void FmLinuxOutput::load_settings(const IniFile& ini)
{
    const std::vector<FmRow>& rows = fm_rows();
    // every row is saved at every change, so a "Reverb on" saved before reverb became off by default is the old default
    // written automatically: it is read as the new default (off) once; files saved since keep their choice.
    const bool old_reverb_default = ini.get("fm.reverb_off_default").empty();
    for (size_t i = 0; i < rows.size(); i++) {
        const FmRow& r = rows[i];
        // valid_value: a choice this build does not list gives the default. a second check of the lists stood here; it also threw
        // away the old sound choices before carry_old_sounds saw them, and the choice "from a file".)
        const int v = (r.id == 0x0550 && old_reverb_default) ? r.def : valid_value(r, ini.get_int(key_of(r.id), r.def, r.lo, r.hi));
        { std::lock_guard<std::mutex> g(vals_lock_); vals_[r.id] = v; }
    }
    std::map<uint16_t, int> now = carry_old_sounds();   // before anything reaches the engine
    restore_bank_file(ini.get("fm.bankfile"));   //
    for (size_t i = 0; i < rows.size(); i++) if (own_row(rows[i].id) || open_.load()) apply_one(rows[i].id, now[rows[i].id]);
    wf_override_ = !ini.get("fm.when_full").empty();
    set_when_full(ini.get_int("fm.when_full", static_cast<int>(output::WhenFull::DropOldest), 0, 4));
    set_late_ms(ini.get_int("fm.late_ms", 0, 0, 1000));
    auto_buffer_ = ini.get_int("fm.auto_buffer", 0, 0, 1) != 0;
}

} // namespace synths
} // namespace midibn
