// "Built-in synth (FM)" on Windows: the shell over FmCore (v2/synths/fm-common/fm_core.{h,cpp}). See the header.
#include "fm_win_output.h"
#include "fmsynth.h"
#include "openable_path.h"           //
#include "midibn/app/live_input.h"   // SharedOutputHub (self-test)
#include "midibn/app/ui_words.h"    // Sonivox's "Sound gaps" word for FM's dropout count

#include <windows.h>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

namespace midibn {
namespace synths {

using fm_detail::key_of;
using fm_detail::own_row;
using fm_detail::valid_value;

FmWinOutput::FmWinOutput() {}
FmWinOutput::~FmWinOutput() { close(); }

static const LARGE_INTEGER& qpc_freq()
{
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; if (!QueryPerformanceFrequency(&f)) f.QuadPart = 0; return f; }();
    return freq;
}

// P21-386PERF: the same counter and frequency as now_frames() (now_frames() = clock_ticks() * kClockHz / clock_ticks_per_s())
int64_t FmWinOutput::clock_ticks_per_s() const { return static_cast<int64_t>(qpc_freq().QuadPart); }
int64_t FmWinOutput::clock_ticks() const
{
    LARGE_INTEGER c;
    if (!QueryPerformanceCounter(&c)) return 0;
    return static_cast<int64_t>(c.QuadPart);
}

double FmWinOutput::now_frames() const
{
    const LARGE_INTEGER& freq = qpc_freq();
    if (freq.QuadPart > 0) {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        return static_cast<double>(c.QuadPart) * kClockHz / static_cast<double>(freq.QuadPart);
    }
    return static_cast<double>(GetTickCount()) * kClockHz / 1000.0;
}
bool FmWinOutput::load_ticks(int64_t& t) const
{
    LARGE_INTEGER c;
    if (!QueryPerformanceCounter(&c)) return false;
    t = static_cast<int64_t>(c.QuadPart);
    return true;
}
int64_t FmWinOutput::load_ticks_per_s() const
{
    LARGE_INTEGER f;
    return QueryPerformanceFrequency(&f) ? static_cast<int64_t>(f.QuadPart) : 0;
}
uint32_t FmWinOutput::thread_tag() const { return static_cast<uint32_t>(GetCurrentThreadId()); }
void FmWinOutput::sleep_ms(unsigned ms) { Sleep(ms); }

// ------------------------------------------------------------------------------------------------ the output
bool FmWinOutput::start_sink(std::string& error, std::string& detail)
{
    underrun_base_ = 0;   // the new sound stream counts its dropouts from 0 (AudioSink::start zeroes its count), as Sonivox's
    sink_starts_.fetch_add(1);
    return sink_.start(static_cast<int>(rate_.load()), false, ahead_ms_.load(), [this](void* out, uint32_t frames) {
        if (!auto_buffer_.load(std::memory_order_relaxed)) { render(static_cast<int16_t*>(out), frames); return; }   // box off: no clock is read (the 386)
        const int64_t t0 = clock_ticks(), per_s = clock_ticks_per_s();
        render(static_cast<int16_t*>(out), frames);
        if (per_s > 0) busy_us_.fetch_add(static_cast<uint64_t>((clock_ticks() - t0) * 1000000 / per_s), std::memory_order_relaxed);
        audio_us_.fetch_add(static_cast<uint64_t>(frames) * 1000000u / rate_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }, error, detail);
}

// the reopen thread, four times a second. Off: one flag is read, nothing else. The gaps are the device's own count (the
// "Sound gaps" figure) and nothing else: late notes, "Blocks carried over" and the load are other views of the same moment, so they
// are not added. The lock is only tried: a setting that restarts the sound goes first, the rule answers again at the next reading.
void FmWinOutput::auto_buffer_tick()
{
    if (!auto_buffer_.load()) { buffer_rule_.reset(); return; }
    AutoSoundBuffer::Reading r;
    {
        std::unique_lock<std::recursive_mutex> guard(sink_lock_, std::try_to_lock);
        if (!guard.owns_lock() || !open_.load() || sink_down_.load()) return;
        const AudioSink::Info info = sink_.info();
        r.now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        r.gaps = sink_.underruns();
        r.busy_us = busy_us_.load();
        r.audio_us = audio_us_.load();
        r.jumps = jumps_.load();
        r.devices = sink_starts_.load() + sink_.reopened();
#ifdef MIDIBN_HAVE_WASAPI_SINK
        r.devices += sink_.device_switches();
#endif
        r.setting_ms = ahead_ms_.load();
        r.ahead_ms = info.rate > 0 ? static_cast<int>(static_cast<int64_t>(info.ahead_frames) * 1000 / info.rate) : 0;
        fmsynth_stats_t st;
        r.sounding = fmsynth_stats(&st) == 0 && st.voices > 0;
    }
    auto_buffer_step(r);
}

void FmWinOutput::auto_buffer_step(const AutoSoundBuffer::Reading& r)
{
    if (!auto_buffer_.load()) { buffer_rule_.reset(); return; }
    const int ms = buffer_rule_.step(r);
    if (ms <= r.setting_ms) return;
    {
        std::unique_lock<std::recursive_mutex> guard(sink_lock_, std::try_to_lock);
        if (!guard.owns_lock() || !open_.load() || sink_down_.load()) return;
        {
            std::lock_guard<std::mutex> g(vals_lock_);
            if (vals_[kFmBufferMs] != r.setting_ms) return;   // the user has just chosen another value: that one stays
            vals_[kFmBufferMs] = ms;
            ahead_ms_ = ms;
        }
        if (!test_engine_) {   // as put_setting: the sound output restarts, the engine keeps its state
            std::string e, d;
            stop_sink();
            if (!restart_sink(e, d)) sink_down_ = true;   // the next ticks open it again
        }
    }
    changed();
}

platform::OutputStatus FmWinOutput::open(uint32_t)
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
    // a sound output that ended by itself (the playback device was removed) is treated like a failed rate change, as the Linux
    // output does: sink_down_ is set, so the main window says so, Wait no longer holds the sender, and reopen_tick tries again about once a second.
    reopener_.start([this] {
        {
            std::lock_guard<std::recursive_mutex> sg(sink_lock_);
            if (open_.load() && !sink_down_.load() && sink_.ended_unexpectedly()) {
                reopen_ticks_ = sink_.reopen_due() ? 3 : 0;   // the first try in this tick, unless it was opened within the last second
                stop_sink();
                sink_down_ = true;
            }
        }
        reopen_tick();
        auto_buffer_tick();
    });
    return platform::OutputStatus::success();
}

platform::OutputStatus FmWinOutput::close()
{
    // the reopen helper first (it takes sink_lock_, so never with that lock held; it never calls close), then the rest
    // under sink_lock_ (R6)
    reopener_.stop();
    (void)fm_close();
    return platform::OutputStatus::success();
}

bool FmWinOutput::deliver_panic() { jumps_.fetch_add(1); push_entry(nullptr, 0, true); return true; }

SynthTextStats FmWinOutput::statistics() const
{
    SynthTextStats s;
    // (project decision of 12-17Built-in synth (FM: the FM synthesizer engine (PC profile), " with
    // "Sample rate: ""): one "Name: value" figure after another, the figures of one subject on one line. The --report "synth_stat:" lines
    // are these lines (v2/tools/vm/tsong-analyze.js reads "Sample rate:" and "Voice limit:"); keep it in step with fm_linux_output.cpp.
    s.lines.push_back("Sample rate: " + format_count(rate_.load()) + " Hz");
    if (sink_down_.load()) s.lines.push_back("The sound output stopped. " + std::string(kReopenSentence));
    const std::string note = rate_note();
    if (!note.empty()) s.lines.push_back(note);
    // (lead, 2:13 PM 12-17, from fm4-50: "Memory reserved: 0 voices", "Restored after engine resets", "Blocks that left
    // messages for the next", "Waiting now: 0 messages" and "Voice limit: 64 of 65,535" were still the verbose kind): short "Label: value"
    // figures; what each one counts is in the line's tooltip (fm_stat_tip in fm_settings_page.inc). Maximum = fmsynth_voice_max (the
    // highest limit the engine takes); Voices reserved = fmsynth_voice_pool (voice slots with memory set aside now); Engine resets =
    // voices_restored_ (each time the engine's settings reset and the voice limit was put back); Queued = behind_now (not yet given to the
    // engine); Blocks carried over = carried_ (sound callbacks that ended with messages still queued).
    s.lines.push_back("Voice limit: " + format_count(static_cast<uint64_t>(voices_in_force_.load())) + "    Maximum: " + format_count(fmsynth_voice_max()) +
                      "    Voices reserved: " + format_count(fmsynth_voice_pool()) + "    Engine resets: " + format_count(voices_restored_.load()));
    if (voices_refused_at_.load() != 0)   // fmsynth_set_voice_limit -3
        s.lines.push_back("Refused voice limit: " + format_count(static_cast<uint64_t>(voices_refused_at_.load())) + " (not enough memory)    Times: " +
                          format_count(voices_refused_.load()));
    // of the dropped, those too late to play (Drop choices); the backlog Stop or a reset threw away, counted apart
    std::string in_line = "Received: " + format_count(messages_in()) + "    Dropped: " + format_count(messages_dropped());
    if (late_skipped_.load() != 0) in_line += " (" + format_count(late_skipped_.load()) + " too late)";
    if (stop_discarded_.load() != 0) in_line += "    Skipped at Stop: " + format_count(stop_discarded_.load());
    s.lines.push_back(in_line);
    // "Queued" (was "Waiting now") = not yet given to the engine
    s.lines.push_back("Queued: " + format_count(behind_now()) + "    Blocks carried over: " + format_count(carried_.load()));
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
    // "an audio dropout counter+statistic to FM to match Sonivox"): Sonivox's word ("Sound gaps", ui_words.def)
    s.lines.push_back(std::string(app::ui_word(app::UiWord::SoundGaps)) + ": " + format_count(sound_dropouts()));
    return s;
}


// (self-test; the user's report of 12-01: unticking the box seemed to change nothing): played keys go through the player's real live
// path (SharedOutputHub's live view, as MIDI In sends them) with a 300 ms Fixed delay. On: a key sounds at the next engine block, ahead
// of a song note sent before it that still waits for its delay. Off: the key waits in the song's list with the same delay, in order
// behind that note. Switched on while a joined key still waits: its release joins too and never overtakes it; then keys skip again.
std::string FmWinOutput::test_live()
{
    const bool keep_skip = app::live_skips_queue();
    const int keep_delay = delay_ms_.load();
    if (!test_open()) return "live test: the engine did not start";
    std::string bad;
    std::vector<uint32_t> log;
    test_queued_ = 0;
    test_tid_ = GetCurrentThreadId();
    put_setting(kFmDelayMs, 300);
    std::shared_ptr<app::SharedOutputHub> hub = std::make_shared<app::SharedOutputHub>(std::shared_ptr<platform::MidiOutput>(this, [](platform::MidiOutput*) {}));
    std::shared_ptr<platform::MidiOutput> live = hub->live_view();
    const uint32_t cb = 4 * fmsynth_block_frames(nullptr);
    auto L = [](uint32_t s, uint32_t d1, uint32_t d2) { return s << 16 | d1 << 8 | d2; };   // as test_log_ writes it
    auto song = [&](uint8_t s, uint8_t d1, uint8_t d2) { test_now_ = vclock_; const uint8_t m[3] = { s, d1, d2 }; deliver(m, 3); };
    auto key = [&](uint8_t s, uint8_t d1, uint8_t d2) { test_now_ = vclock_; (void)live->send_short(static_cast<uint32_t>(s) | static_cast<uint32_t>(d1) << 8 | static_cast<uint32_t>(d2) << 16); };
    auto drain = [&](size_t want) { for (int k = 0; k < 2000 && log.size() < want; ++k) test_pump(cb); };
    test_log_ = &log;
    do {
        test_pump(cb);
        // (A) on: the key at the next block, the song's note 300 ms later
        app::set_live_skips_queue(true);
        log.clear();
        song(0x90, 60, 100);
        key(0x92, 64, 100);
        test_pump(cb);
        if (log != std::vector<uint32_t>{ L(0x92, 64, 100) }) { bad = "live (on): the played key did not sound at once, ahead of the delayed song note (" + std::to_string(log.size()) + " given)"; break; }
        drain(2);
        if (log.size() != 2 || log[1] != L(0x90, 60, 100)) { bad = "live (on): the song note was lost"; break; }
        // (B) off: the key waits behind the song's note, with the same delay
        app::set_live_skips_queue(false);
        log.clear();
        song(0x90, 61, 100);
        key(0x92, 65, 100);
        test_pump(cb);
        if (!log.empty()) { bad = "live (off): the played key skipped the song's queue (sounded before the Fixed delay)"; break; }
        drain(2);
        if (log != std::vector<uint32_t>{ L(0x90, 61, 100), L(0x92, 65, 100) }) { bad = "live (off): the played key was not given after the song note, in order"; break; }
        // (C) switched on while a joined press waits: its release joins too, in order; then keys skip again
        log.clear();
        key(0x92, 66, 100);
        app::set_live_skips_queue(true);
        key(0x82, 66, 0);
        drain(2);
        if (log != std::vector<uint32_t>{ L(0x92, 66, 100), L(0x82, 66, 0) }) { bad = "live (switched on while waiting): a release overtook its press"; break; }
        test_pump(cb);
        log.clear();
        song(0x90, 62, 100);
        key(0x92, 67, 100);
        test_pump(cb);
        if (log != std::vector<uint32_t>{ L(0x92, 67, 100) }) { bad = "live (switched on): keys did not skip again once the joined ones had gone"; break; }
        drain(2);
    } while (false);
    test_log_ = nullptr;
    test_now_ = -1;
    test_queued_ = -1;
    test_tid_ = 0;
    app::set_live_skips_queue(keep_skip);
    put_setting(kFmDelayMs, keep_delay);
    test_close();
    return bad;
}

bool FmWinOutput::read_bank_bytes(const std::string& path, std::vector<uint8_t>& bytes) const
{
    std::wstring w(path.size() + 1, L'\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), static_cast<int>(path.size()), &w[0], static_cast<int>(w.size()));
    w.resize(n > 0 ? static_cast<size_t>(n) : 0);
    if (w.empty()) return false;
    const HANDLE h = CreateFileW(openable_path(w).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bytes.clear();
    BOOL ok = TRUE;
    DWORD got = 1;
    while (ok && got != 0 && bytes.size() <= kFmBankFileMax) {
        const size_t at = bytes.size(), left = kFmBankFileMax + 1 - at, want = left < 65536 ? left : 65536;
        bytes.resize(at + want);
        got = 0;
        ok = ReadFile(h, &bytes[at], static_cast<DWORD>(want), &got, nullptr);
        bytes.resize(at + got);
    }
    CloseHandle(h);
    return ok != FALSE;
}

void FmWinOutput::save_settings(IniFile& ini) const
{
    const std::string bank = bank_file().path;   //
    if (!bank.empty()) ini.set("fm.bankfile", bank);
    const std::vector<FmRow>& rows = fm_rows();
    for (size_t i = 0; i < rows.size(); i++) ini.set_int(key_of(rows[i].id), setting(rows[i].id));
    if (wf_override_) ini.set_int("fm.when_full", when_full_.load());   // only a hand-written override is kept; otherwise FM follows the player's choice
    ini.set_int("fm.late_ms", late_ms_.load());
    ini.set_int("fm.auto_buffer", auto_buffer_.load() ? 1 : 0);
#ifdef MIDIBN_WIN98_BUILD
    ini.set_int("fm.defaults98", 2);   // the new 9x defaults were given once (see load_settings)
#endif
    ini.set_int("fm.reverb_off_default", 1);   // the reverb value below was saved with reverb off as the default
}
void FmWinOutput::load_settings(const IniFile& ini)
{
    const std::vector<FmRow>& rows = fm_rows();
    // every row is saved at every change, so a "Reverb on" saved before reverb became off by default is the old default
    // written automatically: it is read as the new default (off) once; files saved since keep their choice.
    const bool old_reverb_default = ini.get("fm.reverb_off_default").empty();
#ifdef MIDIBN_WIN98_BUILD
    const bool move_old_defaults = ini.get_int("fm.defaults98", 0, 0, 1000) < 2;
#endif
    for (size_t i = 0; i < rows.size(); i++) {
        const FmRow& r = rows[i];
        int v = (r.id == 0x0550 && old_reverb_default) ? r.def : valid_value(r, ini.get_int(key_of(r.id), r.def, r.lo, r.hi));
#ifdef MIDIBN_WIN98_BUILD
        // once, values still at the old Trial 18 defaults (80 ms buffer, 150 ms delay, 32 notes, all saved by that trial)
        // move to the new ones; a value the user chose stays. (The marker fm.defaults98 is written by save_settings.)
        if (move_old_defaults) {
            if (r.id == kFmBufferMs && v == 80) v = r.def;
            else if (r.id == kFmDelayMs && v == 150) v = r.def;
            else if (r.id == 0x0400 && v == 32) v = fm_start_voices();
        }
#endif
        { std::lock_guard<std::mutex> g(vals_lock_); vals_[r.id] = v; }
    }
    std::map<uint16_t, int> now = carry_old_sounds();   // before anything reaches the engine
    restore_bank_file(ini.get("fm.bankfile"));   //
    for (size_t i = 0; i < rows.size(); i++) if (own_row(rows[i].id) || open_.load()) apply_one(rows[i].id, now[rows[i].id]);
    wf_override_ = !ini.get("fm.when_full").empty();   // a hand-written key overrides; without it FM follows the player's "When full" choice
    set_when_full(ini.get_int("fm.when_full", static_cast<int>(output::WhenFull::DropOldest), 0, 4));
    set_late_ms(ini.get_int("fm.late_ms", 0, 0, 1000));
    auto_buffer_ = ini.get_int("fm.auto_buffer", 0, 0, 1) != 0;
}

} // namespace synths
} // namespace midibn
