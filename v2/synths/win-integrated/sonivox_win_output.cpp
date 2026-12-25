#include "sonivox_win_output.h"
#include "buffered_file_reader.h"   // the bank file is read through a window
#include "openable_path.h"
#include "utf8_name.h"
#include "sfz_to_sf2.h"   // an .sfz instrument becomes an SF2 image, then goes the SF2 way
#include "midibn/app/ui_words.h"   // statistic names come from the shared word table
#include "midibn/app/live_input.h"   // live_send_active(), live_skips_queue()

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifdef MIDIBN_WIN98_BUILD
#include "w98_sonivox_timing.h"   // trial 8: the timing log the user sends back (sonivox-timing.txt)
#include <vector>
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);   // w98_crash_log.cpp
#endif

#define UW(id) ::midibn::app::ui_word(::midibn::app::UiWord::id)
namespace midibn {
namespace synths {
namespace {

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string& s)
{
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string file_name_of(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return narrow(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

uint64_t now_us()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

double to_db(double full_scale_fraction)
{
    return full_scale_fraction <= 0.000001 ? -120.0 : 20.0 * std::log10(full_scale_fraction);
}

const char kWindowsGmName[] = "Windows' own gm.dls";

} // namespace

SonivoxWinOutput::SonivoxWinOutput() : synth_(kSynthRingBytes)
{
    settings_.set_voice_limit(kDefaultVoices);   // a PC has the time; the phone's default is lower
    synth_.use_settings(&settings_);
    // gave the shared Sonivox synth its own event buffer (for Android). Here the event buffer with the user's
    // settings is this output's stage_ (the same settings as the private BASSMIDI build), so the synth's own one is made a plain
    // pass-through: the largest size, never waits, emptied by the render thread at the start of each block (no extra thread).
    settings_.set_evbuf_size(android::SynthSettings::kEvBufMax);
    settings_.set_evbuf_wait(false);
    settings_.set_evbuf_same_thread(true);
    settings_.set_evbuf_omni_timing(false);
    // the synth's own queue: 380,000 messages until synth.ini says otherwise (applied by init(), the setter or live());
    // its "when full" rule and the Lateness limit of the Drop choices follow this output's event buffer settings.
    settings_.set_queue_messages(kDefaultQueueMessages);
    follow_queue_rule();
    // (review P1-1): a live release thrown away by "Drop the oldest, keep releases" is owed and played in order, as a
    // song's release is (this output has no other repair for it; the phone's synth silences the live notes instead).
    stage_.buffer().set_owe_live_releases(true);
    // the synth stamps each message with its clock when it arrives in its timed queue. The event buffer's
    // consumer hands the moment the message was accepted to that clock (on its own thread only), so a message keeps its
    // place even when it waited in the event buffer or is taken by the audio thread at the start of a block.
    synth_.set_time_source([] {
        const uint64_t stamp = output::consumer_stamp_us();
        return stamp ? stamp : output::steady_now_us();
    });
}

SonivoxWinOutput::~SonivoxWinOutput()
{
    if (loader_.joinable()) loader_.join();   // a window's bank load still running ends first (under a second for SGM)
    close();
}

// a new synth queue size (messages). Applied now when that queue is empty, otherwise at a later statistics refresh.
void SonivoxWinOutput::set_queue_messages(int messages)
{
    settings_.set_queue_messages(messages);
    synth_.apply_queue_size();
    changed();
}

std::wstring SonivoxWinOutput::windows_gm_path()
{
    wchar_t dir[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    std::wstring base = n ? std::wstring(dir, n) : std::wstring(L"C:\\Windows\\System32");
#ifdef MIDIBN_WIN98_BUILD
    // Trial 11 ("Sonivox is unable to find gm.dls at the location specified, yet ... the file does exist"): on Windows
    // 98 GetSystemDirectory is C:\WINDOWS\SYSTEM, but DirectX puts gm.dls in C:\WINDOWS\SYSTEM32\DRIVERS (a different folder
    // that 98 also has) and records the path in the registry (DirectMusic "GMFilePath"). Trial 7's guess (S4) looked only in
    // SYSTEM\drivers and SYSTEM. Now: the registry path first, then <Windows>\SYSTEM32\DRIVERS, then the two old places.
    // Every place and its answer is written to midibn9x-gmdls.txt (the user sends it back if the button still stays grey).
    {
        std::vector<std::wstring> places;
        std::string report = "Where the player looked for Windows' gm.dls (first existing file is used):\r\n";
        HMODULE adv = LoadLibraryA("advapi32.dll");   // looked up at run time: no new import in the program
        typedef LONG(WINAPI * OpenFn)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
        typedef LONG(WINAPI * QueryFn)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
        typedef LONG(WINAPI * CloseFn)(HKEY);
        OpenFn open = adv ? reinterpret_cast<OpenFn>(GetProcAddress(adv, "RegOpenKeyExA")) : nullptr;
        QueryFn query = adv ? reinterpret_cast<QueryFn>(GetProcAddress(adv, "RegQueryValueExA")) : nullptr;
        CloseFn close = adv ? reinterpret_cast<CloseFn>(GetProcAddress(adv, "RegCloseKey")) : nullptr;
        HKEY key = nullptr;
        if (open && query && close && open(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectMusic", 0, KEY_READ, &key) == ERROR_SUCCESS) {
            char value[MAX_PATH * 2] = {};
            DWORD type = 0, size = sizeof value - 1;
            if (query(key, "GMFilePath", nullptr, &type, reinterpret_cast<LPBYTE>(value), &size) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
                char expanded[MAX_PATH * 2] = {};
                const DWORD n2 = ExpandEnvironmentStringsA(value, expanded, sizeof expanded);
                const char* use = (n2 > 0 && n2 <= sizeof expanded) ? expanded : value;
                report += std::string("  registry DirectMusic GMFilePath = \"") + value + "\"\r\n";
                places.push_back(w98::to_wide(use));
            } else {
                report += "  registry DirectMusic GMFilePath: no value\r\n";
            }
            close(key);
        } else {
            report += "  registry key HKEY_LOCAL_MACHINE\\Software\\Microsoft\\DirectMusic: not found\r\n";
        }
        if (adv) FreeLibrary(adv);
        char win[MAX_PATH] = {};   // the A call: Windows 98 has no working GetWindowsDirectoryW
        const UINT wn = GetWindowsDirectoryA(win, MAX_PATH);
        if (wn && wn < MAX_PATH) places.push_back(w98::to_wide(win) + L"\\SYSTEM32\\DRIVERS\\gm.dls");
        places.push_back(base + L"\\drivers\\gm.dls");
        places.push_back(base + L"\\gm.dls");
        std::wstring found;
        for (const std::wstring& place : places) {
            const DWORD a = GetFileAttributesW(place.c_str());
            const DWORD error = a == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
            const bool ok = a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
            char line[64];
            std::snprintf(line, sizeof line, "\" -> %s (Windows error %lu)\r\n", ok ? "found" : "not found", static_cast<unsigned long>(error));
            report += "  \"" + w98::to_ansi(place.c_str()) + line;
            if (ok && found.empty()) found = place;
        }
        report += found.empty() ? "Result: not found; the button stays greyed out.\r\n" : "Result: " + w98::to_ansi(found.c_str()) + "\r\n";
        static std::string last_report;
        if (report != last_report) { last_report = report; w98_log_file("gmdls.txt", report.c_str(), true); }
        return found.empty() ? places.front() : found;
    }
#else
    return base + L"\\drivers\\gm.dls";
#endif
}

bool SonivoxWinOutput::windows_gm_available()
{
    const DWORD a = GetFileAttributesW(windows_gm_path().c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// The player's messages go into the event buffer (size, Drop or Wait when full); its consumer hands them to the synth.
// after a refused piece of a long System Exclusive message the rest of it is dropped too and counted (never bare data bytes).
bool SonivoxWinOutput::deliver(const uint8_t* bytes, size_t length)
{
    // (Step 2.4): live MIDI In with "Live notes skip the song's queue" on goes to the synth's own live queue (the phone's rule: read
    // first at every audio block, never waits for the fixed delay or the song's backlog, releases always kept). Off, or while joined live
    // messages are still waiting: it joins the event buffer like a song message, tagged live, and keeps its place.
    // (review P1-2): "still waiting" is counted exactly, never guessed by the clock: in this event buffer (live_join_), then
    // inside the synth until it is written (joined_live_idle). The first is read first: a message handed over is counted by the synth
    // before it leaves live_join_'s count.
    if (drop_while_lost(bytes, length)) return false;   //
    const bool live = app::live_send_active();
    if (live && app::live_skips_queue() && live_join_.settled(stage_.buffer().gone_live_records()) && synth_.joined_live_idle())
        return synth_.push_live(bytes, length);
    if (send_pieces_.skip(bytes, length)) { stage_.count_dropped(); return false; }
    if (live) live_join_.pushed();
    const output::PushResult r = stage_.push(bytes, length, live ? 1u : 0u);
    if (output::accepted(r)) return true;
    if (output_lost()) silence_owed_.store(true, std::memory_order_relaxed);   // e.g. the Wait limit ran out in the gap
    if (live) live_join_.refused();
    if (r == output::PushResult::Aborted) note_refused_on_release();   // Stop/Pause released the wait
    send_pieces_.dropped(bytes, length);
    return false;
}

// a song message may wait in the player's send group unless it is live input (its own rules above), the
// sound output is lost (dropped and counted one by one above) or the event buffer is in Wait mode (a message Stop or Pause
// released goes back to the player, one by one).
bool SonivoxWinOutput::group_ready()
{
    return !app::live_send_active() && group_handover_ready();
}

// a group collected earlier may go in one step (live input is never collected, so it is not asked here).
bool SonivoxWinOutput::group_handover_ready()
{
    return !output_lost() && stage_.buffer().when_full() != output::WhenFull::Wait;
}

// The collected short messages in one hand-over (one clock reading, one lock, at most one wake-up); each is decided as deliver()
// decides it. A short message starts a new message, so it ends any skipping of a broken System Exclusive message, as in deliver().
size_t SonivoxWinOutput::deliver_group(const output::SynthEventBuffer::BatchMessage* msgs, size_t count)
{
    for (size_t i = 0; i < count; ++i) send_pieces_.skip(msgs[i].data, msgs[i].length);
    const size_t accepted = stage_.push_batch(msgs, count, nullptr, nullptr, false);
    if (accepted < count && output_lost()) silence_owed_.store(true, std::memory_order_relaxed);
    return accepted;
}

// the synth app keeps the moment the program sent the message (QueryPerformanceCounter microseconds, the stage's own
// clock), so the "Timing: even / bursts" setting works and a message keeps its place; the same pieces rule as deliver().
bool SonivoxWinOutput::deliver_at(const uint8_t* bytes, size_t length, uint64_t stampUs, bool* kept)
{
    if (kept != nullptr) *kept = false;
    if (drop_while_lost(bytes, length)) return false;   //
    if (send_pieces_.skip(bytes, length)) { stage_.count_dropped(); return false; }
    if (kept != nullptr) {
        // never waits (the synth app's pump); in Wait mode with no room the caller keeps the message.
        if (output::accepted(stage_.buffer().push_without_waiting(static_cast<uint32_t>(stampUs), bytes, length, *kept))) return true;
        if (*kept) return false;
    }
    else if (output::accepted(stage_.buffer().push(static_cast<uint32_t>(stampUs), bytes, length))) return true;
    if (output_lost()) silence_owed_.store(true, std::memory_order_relaxed);   //
    send_pieces_.dropped(bytes, length);
    return false;
}

// (U4): a short message starts a new message, so skip() only ends any skipping of a broken System Exclusive message and
// never drops it, and dropped() does nothing for it: calling skip() for the whole run first is the same as deliver_at's order. While
// the sound output is lost each message goes through deliver_at one by one (its own rules there).
size_t SonivoxWinOutput::deliver_run_at(const output::SynthEventBuffer::BatchMessage* msgs, const uint32_t* stampsUs, size_t count, uint8_t* taken)
{
    if (output_lost()) {
        for (size_t i = 0; i < count; ++i) {
            bool kept = false;
            taken[i] = deliver_at(msgs[i].data, msgs[i].length, stampsUs[i], &kept) ? 1 : 0;
            if (kept) return i;
        }
        return count;
    }
    for (size_t i = 0; i < count; ++i) send_pieces_.skip(msgs[i].data, msgs[i].length);
    size_t keptAt = count;
    const size_t accepted = stage_.buffer().push_run_without_waiting(msgs, stampsUs, count, taken, &keptAt);
    if (accepted < keptAt && output_lost()) silence_owed_.store(true, std::memory_order_relaxed);   // (as deliver_at)
    return keptAt;
}

// (backlog P1-2, Android's rule): while the sound output is lost (the playback device was removed or changed
// and the helper thread has not opened it again yet), nothing takes messages out of the queues. The Drop modes then drop every new
// message at once and count it as "no sound output" (not as a full buffer), the rest of a System Exclusive message too; when the
// sound returns, every note is released once (all notes off and sustain up on every channel, after everything sent before), so a
// note-off lost in the gap leaves no note hanging. Wait is unchanged: the event buffer holds the messages, the player waits up to
// its Wait limit as always, and everything held plays when the sound returns (nothing is lost). A message refused by the Wait
// limit during the gap also releases every note when the sound returns.
bool SonivoxWinOutput::drop_while_lost(const uint8_t* bytes, size_t length)
{
    if (!output_lost()) return false;
    if (stage_.buffer().when_full() == output::WhenFull::Wait) return false;   // held by the event buffer as always
    synth_.count_no_output_drops(1);
    if (!send_pieces_.skip(bytes, length)) send_pieces_.dropped(bytes, length);
    silence_owed_.store(true, std::memory_order_relaxed);
    return true;
}

// the helper thread's tick (every 250 ms, never the window's thread): about once a second while the sound output is
// lost, it is opened again on the playback device Windows uses now; the synth and its notes keep running meanwhile.
void SonivoxWinOutput::reopen_tick()
{
    if (!sink_.ended_unexpectedly()) {
        reopener_.note_lost(false);
        if (silence_owed_.exchange(false)) stage_.request_panic();   // the sound came back another way (a setting restarted it)
        auto_buffer_tick();
        return;
    }
    reopener_.note_lost(true);
    std::lock_guard<std::mutex> guard(sink_lock_);
    if (!open_.load() || !sink_.reopen_due()) return;
    // (review P3-2): the release of every note is asked for before the reopen, so the first block of the new output
    // applies it (the notes frozen at the loss no longer sound again for the first buffer, and the first new notes are not cut).
    // It covers everything dropped until the sound is back: a dropped message can only end a note that began before the loss.
    if (silence_owed_.exchange(false)) stage_.request_panic();
    std::string error, detail;
    if (!sink_.reopen(error, detail)) return;   // still no device that works: tried again in about a second
    reopener_.note_lost(false);
    silence_owed_.store(false);   // dropped during the reopen itself: covered by the release asked for above
}

// the reopen thread, four times a second while the sound plays. The locks are only tried: a setting that restarts the sound at
// this moment goes first, and the rule gives its answer again at the next reading. Saved after the locks are free, as the setters do.
void SonivoxWinOutput::auto_buffer_tick()
{
    if (!auto_buffer_.load()) { buffer_rule_.reset(); return; }
    int now = ahead_ms_.load();
    const AudioSink::Info info = sink_.info();
    AutoSoundBuffer::Reading r;
    r.now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    r.gaps = sink_.underruns();
    r.busy_us = busy_us_.load();
    r.audio_us = audio_us_.load();
    r.jumps = jumps_.load();
    r.devices = sink_.reopened();
#ifdef MIDIBN_HAVE_WASAPI_SINK
    r.devices += sink_.device_switches();
#endif
    r.setting_ms = now;
    r.ahead_ms = info.rate > 0 ? static_cast<int>(static_cast<int64_t>(info.ahead_frames) * 1000 / info.rate) : 0;
    r.sounding = synth_.stats().voices > 0;
    const int ms = buffer_rule_.step(r);
    if (ms <= now) return;
    {
        std::unique_lock<std::mutex> lock(lock_, std::try_to_lock);
        if (!lock.owns_lock()) return;
        std::unique_lock<std::mutex> guard(sink_lock_, std::try_to_lock);
        if (!guard.owns_lock() || !open_.load() || !ahead_ms_.compare_exchange_strong(now, ms)) return;
        std::string error, detail;
        sink_.stop();
        start_sink(error, detail);   // when it fails, the next ticks open it again, as after a lost device
    }
    changed();
    if (on_buffer_raised_) on_buffer_raised_();
}

// (review P2-3): the synth app's own note releases (a program stopped its playback or ended). While the sound output is lost
// in a Drop mode, every message is dropped at once and counted as "no sound output"; these releases used to be tried again at every pump
// round and counted again each time (about 1,000 a second), and the program's later messages waited behind them. The release of every
// note owed for the sound's return covers them, so they count as taken: true, nothing counted. Otherwise as deliver_at, never waiting:
// false = no room right now (the caller keeps the release and tries again; nothing is counted).
bool SonivoxWinOutput::deliver_release_at(const uint8_t* bytes, size_t length, uint64_t stampUs)
{
    if (output_lost() && stage_.buffer().when_full() != output::WhenFull::Wait) {
        silence_owed_.store(true, std::memory_order_relaxed);
        return true;
    }
    if (!stage_.buffer().room_for(length)) return false;
    bool kept = false;
    return deliver_at(bytes, length, stampUs, &kept);
}

bool SonivoxWinOutput::hand_to_synth(const output::BufferedEvent& ev)
{
    // The event buffer is in front of the synthesizer queue, which has its own size. When the synth's byte ring has no room for a message
    // right now, the message stays in the event buffer in every "when full" mode. When the queue holds its set size in messages, the
    // event buffer's "when full" rule decides (Wait holds the message; the Drop modes drop it and count it): see below.
    // What waits in the synth's pass-through buffer (handed over since the last block started) counts as taken.
    // a later piece of a System Exclusive message that lost a piece here is dropped too.
    if (take_pieces_.skip(ev.bytes, ev.length)) { synth_.count_queue_drop(android::SynthStats::kDropFull, ev.bytes, ev.length); return true; }
    const size_t need = android::TimedEventQueue::kHeaderBytes + ev.length;
    if (synth_.is_ready()) {
        // the synth's queue holds at most its set size in messages (those handed over since the block started count too).
        // At that size the event buffer's "when full" rule decides: Wait holds the message here (nothing is lost); the Drop modes
        // drop it and count it ("all notes off" and "all sound off" go on into the spare memory, and releases too in "Drop but keep note-offs", in
        // order, so no note hangs; held only when that memory is really full); "Drop the oldest" hands it over and the audio thread drops the oldest beyond the size.
        // only the overdue backlog (time come, not yet taken by Sonivox) counts; messages waiting out the fixed delay do not.
        // in the Drop modes the rule also applies while the audio thread runs but is behind (backlog_full), not only during a
        // real stall, so the newest are dropped here on the sender's side (as on Android); Wait is unchanged.
        // "behind" is the audio thread's own verdict, checked only where the rule drops on this side (as on Android).
        // (review P2-1): Wait with "Keep each audio block on time" holds here likewise while behind (as on Android).
        const bool behind = synth_.sender_side_full() || synth_.wait_backlog_full();
        const size_t count = synth_.overdue_beyond_size();
        if (behind || count > synth_.queue_limit()) {
            switch (android::SonivoxSynth::full_queue_verdict(synth_.queue_rule(), ev.bytes, ev.length)) {
            case android::SonivoxSynth::QueueVerdict::Hold: return false;
            case android::SonivoxSynth::QueueVerdict::Drop:
                synth_.count_queue_drop(android::SynthStats::kDropFull, ev.bytes, ev.length);
                take_pieces_.dropped(ev.bytes, ev.length);
                return true;
            case android::SonivoxSynth::QueueVerdict::Push: break;   // if the byte ring has room (below)
            }
        }
        if (need + unsettled_bytes_.load(std::memory_order_relaxed) > synth_.ring_capacity() - std::min(synth_.ring_capacity(), synth_.pending_bytes()) ||
            unsettled_msgs_.load(std::memory_order_relaxed) >= kPassThroughMessages)
            return false;
    }
    output::consumer_stamp_us() = stage_.event_time_us(ev);   // Even: when it was accepted; Bursts: when it is taken
    // (review P1-2): a joined live message stays tagged live inside the synth (counted until written), as on the phone.
    const bool ok = ev.source != 0 ? synth_.push_joined_live(ev.bytes, ev.length) : synth_.push(ev.bytes, ev.length);
    output::consumer_stamp_us() = 0;
    if (ok) { unsettled_bytes_.fetch_add(need, std::memory_order_relaxed); unsettled_msgs_.fetch_add(1, std::memory_order_relaxed); }
    return ok;
}

// the panic used to go to the synth as 48 separate messages (all sound off, all notes off, sustain up per channel).
// In "Drop" mode the per-block rule of the synth's queue drops the newest overdue messages beyond its size (after a stall of the
// sound), and only "all notes off" / "all sound off" are exempt: a lone "sustain up" could be dropped, so the pedal stayed down and
// the next note on that channel rang on. Now the same in-band marker as on Android: one record per channel (all notes off, then
// sustain up) that is never dropped, owed and sent first if the queue's memory is full, so the order is kept and no note can hang.
// (Sonivox treats "all sound off" as "all notes off", so leaving it out changes nothing that can be heard.)
void SonivoxWinOutput::panic_into_synth()
{
    synth_.release_every_note();
}

// (review P3-2, P3-5): the count of joined live messages starts afresh with the event buffer (start() empties it); the
// reset marker no longer sets it to 0 (the live messages a reset skips are counted by the buffer: see deliver and LiveJoinTracker).
void SonivoxWinOutput::start_stage()
{
    live_join_.reset();
    stage_.start([this](const output::BufferedEvent& ev) { const bool done = hand_to_synth(ev); if (done && ev.source != 0) live_join_.handed(); return done; },
        [this] { synth_.discard_pending(); }, [this] { panic_into_synth(); });
}

bool SonivoxWinOutput::open_offline(std::string& error)
{
    if (open_.load()) return true;
    apply_run_options();
    if (!synth_.init(error)) return false;
    start_stage();
    in_ = 0;
    dropped_ = 0;
    open_ = true;
    return true;
}

void SonivoxWinOutput::render_offline(int16_t* pcm, uint32_t frames)
{
    unsettled_bytes_.store(0, std::memory_order_relaxed);   // render() moves everything handed over so far into the timed queue
    unsettled_msgs_.store(0, std::memory_order_relaxed);
    stage_.on_audio_block();
    synth_.render(pcm, frames);
}

void SonivoxWinOutput::apply_run_options()
{
    const int d = delay_ms_.load();
    // at the rate of the build the next start uses (this runs before init)
    const int rate = android::SonivoxSynth::library_for(settings_.mono_on(), settings_.rate16k_on())->sample_rate;
    synth_.set_event_delay_frames(d <= 0 ? 0 : d * rate / 1000);
    synth_.set_overload_governor(keep_up_.load());
    synth_.set_burst_mapping(burst_mapping_.load());   // (applied when the synth starts)
}

platform::OutputStatus SonivoxWinOutput::open(uint32_t)
{
    {   // the player wants the synth open again: a close it asked for during a restart is dropped
        std::lock_guard<std::mutex> g(close_mutex_);
        close_wanted_ = false;
    }
    std::lock_guard<std::mutex> opening(open_lock_);   // one open or close at a time (see the header)
    return open_locked();
}

platform::OutputStatus SonivoxWinOutput::open_locked()
{
    if (open_.load()) return platform::OutputStatus::success();
    const uint32_t options = run_option_changes_.load();
    std::string error;
    // "Mono", "16,000 Hz" or "Reset all settings" chosen while this open runs on another thread (the player's,
    // open_may_block) finds the synth not open yet, so it only stores the choice (synth_needs_restart). The build that plays is
    // checked against the choice under lock_ at the moment the synth becomes open; when it differs, the open starts again with it.
    for (;;) {
    apply_run_options();
    if (!synth_.init(error))
        return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The built-in synth (Sonivox) could not be started. " + error);
    // The chosen sound bank, if any (a failure falls back to the built-in sounds and is reported on the synth page).
    // the load holds load_lock_ (after a window load still running) and not lock_, so the window's live()
    // and bank_name() never wait for it; lock_ only to read the choice and to write the outcome.
    {
        std::string bankError;
        std::lock_guard<std::mutex> load(load_lock_);
        BankMode mode;
        std::wstring path;
        uint32_t choice;
        {
            std::lock_guard<std::mutex> lock(lock_);
            sink_note_.clear();
            bank_failed_ = false;
            mode = bank_mode_;
            path = bank_mode_ == kWindowsGm ? windows_gm_path() : bank_path_;
            choice = bank_choice_;
        }
        if (mode != kBuiltIn) {
            // the bank of the last start is still held (close() keeps it), so a large one was loaded in part at every further
            // start. Let go first when it does not fit beside it; a failure means the built-in sounds, as before.
            const bool loaded = settings_.dls.load_making_room(
                [&](android::DlsBank::LoadMode m, std::string& e) { return load_bank_file(path, mode == kWindowsGm ? kWindowsGmName : file_name_of(path), e, m); }, nullptr, bankError);
            std::lock_guard<std::mutex> lock(lock_);
            if (choice != bank_choice_) {
                settings_.dls.clear();   // "Built-in sounds" was chosen during the load: that choice stands
            } else if (!loaded) {
                sink_note_ = "The chosen sound bank could not be loaded, so the built-in sounds are used for now. The choice stays saved; the bank is tried again the next time the synth starts. " + bankError;
                bank_failed_ = true;   // keep the saved choice (bank_mode_, bank_path_); the next start tries the bank again
                settings_.dls.clear();
            } else {
                sink_note_ = bank_notice();   // says which instruments a too-large soundfont left out (empty when whole)
            }
        }
    }
    // Windows 98 trial 10: a thread Windows refuses to start (std::system_error) is reported as "could not be started" instead of
    // leaving the synth half open (trial 9 on 86Box: the exception left Play stalled with Sonivox selected).
    try {
        start_stage();
    } catch (const std::exception& e) {
        stage_.stop();
        synth_.shutdown();
        return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation,
            std::string("The built-in synth (Sonivox) could not be started: Windows refused to start one of its threads (") + e.what() + ").");
    }
    std::string detail;
    if (!start_sink(error, detail)) {
        stage_.stop();
        synth_.shutdown();
        platform::OutputStatus st = platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, error);
        st.inner = "Details: " + detail;
        return st;
    }
    {
        std::lock_guard<std::mutex> lock(lock_);   // synth_needs_restart() reads open_ and the choice under lock_ too
        if (synth_.library() == android::SonivoxSynth::library_for(settings_.mono_on(), settings_.rate16k_on())) {
            in_ = 0;
            dropped_ = 0;
            busy_us_ = 0;
            audio_us_ = 0;
            last_busy_ = last_audio_ = 0;
            render_now_ = 0;
            worst_permille_ = 0;
            peak_max_ = 0;
            silence_owed_ = false;
            open_ = true;
            break;
        }
    }
    // another build was chosen during this open: stop what was started (as close() does) and start again
    stage_.stop();
    sink_.stop();
#ifdef MIDIBN_WIN98_BUILD
    w98timing::close_session();
#endif
    synth_.shutdown();
    }
    reopener_.start([this] { reopen_tick(); });   // opens the sound output again if the playback device goes away
    // a sound buffer, fixed delay or "Keep up" change made while this open ran on another thread (the job thread or the
    // player's) found the synth closed and was only stored: applied now, the way the setter applies it to an open synth.
    if (run_option_changes_.load() != options) {
        std::lock_guard<std::mutex> lock(lock_);
        std::lock_guard<std::mutex> sink_guard(sink_lock_);
        std::string again, againDetail;
        sink_.stop();
        apply_run_options();
        if (!start_sink(again, againDetail)) sink_note_ = again + " Details: " + againDetail;
    }
    return platform::OutputStatus::success();
}

bool SonivoxWinOutput::start_sink(std::string& error, std::string& detail)
{
    underrun_base_ = 0;   // a new sound stream counts its dropouts from 0
#ifdef MIDIBN_WIN98_BUILD
    {   // the header names the When-full rule and the event buffer size, so each file says which rule it measured
        char extra[240];
        const int sc = settings_.smooth_catchup_pct.load(), sm = settings_.smooth_max_ms.load();   //
        if (sc > 0)
            std::snprintf(extra, sizeof(extra), "When full: %s, event buffer size %u, evenly-later catch-up on, %d %% per second, at most %d ms",
                          output::when_full_name(stage_.settings().when_full), static_cast<unsigned>(stage_.settings().size), sc, sm);
        else
            std::snprintf(extra, sizeof(extra), "When full: %s, event buffer size %u, evenly-later catch-up off",
                          output::when_full_name(stage_.settings().when_full), static_cast<unsigned>(stage_.settings().size));
        {   // the header also says whether the mono build is in use (the sample rate in the header shows 16,000 Hz)
            const size_t used = std::strlen(extra);
            std::snprintf(extra + used, sizeof(extra) - used, ", %s", settings_.mono_on() ? "mono on" : "mono off");
        }
        w98timing::open_session(delay_ms_.load(), ahead_ms_.load(), burst_mapping_.load(), stage_.settings().keep_block_on_time ? 1 : 0,
                                "Sonivox", "sonivox-timing.txt", synth_.sample_rate(), extra);
    }
#endif
    return sink_.start(synth_.sample_rate(), false, ahead_ms_.load(), [this](void* out, uint32_t frames) {
        const uint64_t t0 = now_us();
        int16_t* pcm = static_cast<int16_t*>(out);
        unsettled_bytes_.store(0, std::memory_order_relaxed);   // render() moves everything handed over so far into the timed queue
        unsettled_msgs_.store(0, std::memory_order_relaxed);
        stage_.on_audio_block();   // "once per audio block": take what waits in the event buffer, then render
        synth_.render(pcm, frames);
        const uint64_t spent = now_us() - t0;
#ifdef MIDIBN_WIN98_BUILD
        {
            const android::SonivoxSynth::W98NoteTiming nt = synth_.take_w98_note_timing();
            w98timing::on_callback(t0, spent, frames, nt.notes, nt.late, nt.err_min_us, nt.err_max_us, nt.err_sum_us,
                                   synth_.w98_offset_us(), synth_.w98_delay_us(), synth_.w98_held_back_blocks(),
                                   sink_.underruns());   // the device's own dropout count (DROPOUTS line)
        }
#endif
        const uint64_t audio = static_cast<uint64_t>(frames) * 1000000ull / synth_.sample_rate();
        busy_us_.fetch_add(spent, std::memory_order_relaxed);
        audio_us_.fetch_add(audio, std::memory_order_relaxed);
        if (audio) {
            const uint32_t pm = static_cast<uint32_t>(std::min<uint64_t>(spent * 1000ull / audio, 1000000u));
            if (pm > worst_permille_.load(std::memory_order_relaxed)) worst_permille_.store(pm, std::memory_order_relaxed);
        }
        // Highest level since the last clear (the synth's own meter falls back within a few buffers).
        uint32_t peak = 0;
        const size_t n = static_cast<size_t>(frames) * 2;
        for (size_t i = 0; i < n; ++i) {
            const int v = pcm[i];
            const uint32_t m = static_cast<uint32_t>(v < 0 ? -v : v);
            if (m > peak) peak = m;
        }
        if (peak > peak_max_.load(std::memory_order_relaxed)) peak_max_.store(peak, std::memory_order_relaxed);
    }, error, detail);
}

platform::OutputStatus SonivoxWinOutput::close()
{
    {   // during a job restart the job closes the synth when the restart ends (see the header)
        std::lock_guard<std::mutex> g(close_mutex_);
        if (job_restart_) { close_wanted_ = true; return platform::OutputStatus::success(); }
    }
    std::lock_guard<std::mutex> opening(open_lock_);   // after an open still running (see the header)
    return close_locked();
}

platform::OutputStatus SonivoxWinOutput::close_locked()
{
    if (!open_.exchange(false)) return platform::OutputStatus::success();
    stage_.stop();   // releases a waiting player at once, stops the event thread
    reopener_.stop();   // after the player is released, so a reopen in progress never holds up a Stop
    {   // a setting that restarts the sound ends first; one that still waits then sees that the synth is closed
        std::lock_guard<std::mutex> sink_guard(sink_lock_);
        sink_.stop();
    }
#ifdef MIDIBN_WIN98_BUILD
    {   // the catch-up's figures for the WOBBLE line (the sound thread has stopped)
        const midibn::smooth::SmoothLag sl = synth_.smooth_lag();
        w98timing::smooth_lag_report(sl.pct, static_cast<int>(sl.max_us / 1000), sl.raised, sl.lag_peak_us);
    }
    w98timing::close_session();
#endif
    synth_.shutdown();
    assembler_.reset();
    return platform::OutputStatus::success();
}

bool SonivoxWinOutput::set_ahead_ms(int ms, std::string& error)
{
    if (ms < 20) ms = 20;
    if (ms > 500) ms = 500;
    ahead_ms_ = ms;
    ++run_option_changes_;   // before open_ is read (see open())
    changed();
    if (!open_.load()) return true;
    std::lock_guard<std::mutex> lock(lock_);
    std::lock_guard<std::mutex> sink_guard(sink_lock_);   // never beside a reopen
    if (!open_.load()) return true;   // closed while this waited: the sound must not start again on a closed synth
    std::string detail;
    sink_.stop();
    if (!start_sink(error, detail)) {
        error += " Details: " + detail;
        return false;
    }
    return true;
}

bool SonivoxWinOutput::set_delay_ms(int ms, std::string& error)
{
    delay_ms_ = std::max(0, std::min(ms, 500));
    ++run_option_changes_;   //
    changed();
    if (!open_.load()) return true;
    std::lock_guard<std::mutex> lock(lock_);
    std::lock_guard<std::mutex> sink_guard(sink_lock_);   // never beside a reopen
    if (!open_.load()) return true;   // closed while this waited: the sound must not start again on a closed synth
    std::string detail;
    sink_.stop();
    apply_run_options();
    if (!start_sink(error, detail)) {
        error += " Details: " + detail;
        return false;
    }
    return true;
}

// "Mono (faster)" and "16,000 Hz (faster, duller)" choose another Sonivox build, so a change restarts the synth
// (its notes stop) and the sound output at the new rate; the chosen sound bank is loaded again by open(). -1 = automatic.
bool SonivoxWinOutput::set_speed(int mono, int rate16k, std::string& error)
{
    settings_.set_mono(mono);
    settings_.set_rate16k(rate16k);
    changed();
    if (!synth_needs_restart()) return true;
    return restart_synth(error);
}

bool SonivoxWinOutput::synth_needs_restart() const
{
    // under lock_, as open() sets open_ after checking the build against the choice: a choice stored before that check
    // is taken by the open; one after it finds the synth open and restarts it
    std::lock_guard<std::mutex> lock(lock_);
    return open_.load() && synth_.library() != android::SonivoxSynth::library_for(settings_.mono_on(), settings_.rate16k_on());
}

bool SonivoxWinOutput::restart_synth(std::string& error)
{
    platform::OutputStatus st;   // never while the sending thread is inside the output (restart_without_senders)
    restart_without_senders([&] {   // the inner close and open (never the player's close() marking of a job restart)
        std::lock_guard<std::mutex> opening(open_lock_);
        close_locked();
        st = open_locked();
        return st.ok();
    });
    if (!st.ok()) { error = st.message; return false; }
    return true;
}

// the job thread's restart. open_lock_ is held across the close and the open, so a player's close() can
// never land between them (the open would start the synth again after the player closed it); a close() asked meanwhile only
// marked close_wanted_, and is done here when the restart ends.
bool SonivoxWinOutput::restart_in_job(std::string& error)
{
    platform::OutputStatus st;
    restart_without_senders([&] {
        std::lock_guard<std::mutex> opening(open_lock_);
        close_locked();
        st = open_locked();
        bool close_now;
        {
            std::lock_guard<std::mutex> g(close_mutex_);
            close_now = close_wanted_;
            close_wanted_ = false;
            job_restart_ = false;
        }
        if (close_now) close_locked();
        return st.ok();
    });
    if (!st.ok()) { error = st.message; return false; }
    return true;
}

void SonivoxWinOutput::mark_job_restart()
{
    std::lock_guard<std::mutex> g(close_mutex_);
    job_restart_ = true;
}

// set_speed's restart (with its bank load) on the job thread; the boxes' values are stored and saved at once.
SonivoxWinOutput::RestartStart SonivoxWinOutput::begin_speed_change(int mono, int rate16k, std::function<void()> done)
{
    if (bank_loading_.exchange(true)) return kRestartBusy;
    settings_.set_mono(mono);
    settings_.set_rate16k(rate16k);
    changed();
    if (!synth_needs_restart()) { bank_loading_ = false; return kRestartNotNeeded; }
    mark_job_restart();
    run_job([this] { BankLoadResult r; r.job = kSpeedJob; r.ok = restart_in_job(r.error); return r; }, done);
    return kRestartStarted;
}

SonivoxWinOutput::RestartStart SonivoxWinOutput::begin_reset(std::string& error, std::function<void()> done)
{
    if (bank_loading_.exchange(true)) return kRestartBusy;
    reset_values();
    if (synth_needs_restart()) {
        mark_job_restart();
        run_job([this] { BankLoadResult r; r.job = kResetJob; r.ok = restart_in_job(r.error); return r; }, done);
        return kRestartStarted;
    }
    bank_loading_ = false;
    if (open_.load()) restart_sink_now(error);   // no bank load here: the audio output alone restarts (milliseconds)
    return kRestartNotNeeded;
}

void SonivoxWinOutput::wait_for_job()
{
    if (loader_.joinable()) loader_.join();
}

bool SonivoxWinOutput::set_keep_up(bool on, std::string& error)
{
    keep_up_ = on;
    ++run_option_changes_;   //
    changed();
    if (!open_.load()) return true;
    std::lock_guard<std::mutex> lock(lock_);
    std::lock_guard<std::mutex> sink_guard(sink_lock_);   // never beside a reopen
    if (!open_.load()) return true;   // closed while this waited: the sound must not start again on a closed synth
    std::string detail;
    sink_.stop();
    apply_run_options();
    if (!start_sink(error, detail)) {
        error += " Details: " + detail;
        return false;
    }
    return true;
}

bool SonivoxWinOutput::load_bank_file(const std::wstring& path, const std::string& shown_name, std::string& error, android::DlsBank::LoadMode mode)
{
    sfz_left_out_.clear();
    HANDLE f = CreateFileW(openable_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD why = GetLastError();
        if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) error = "The file was not found: " + shown_name;   // our own synth's words
        else if (why == ERROR_SHARING_VIOLATION) error = "Another program is using the file: " + shown_name;
        else if (why == ERROR_ACCESS_DENIED) error = "Windows does not allow this file to be read: " + shown_name;
        else error = "The file could not be opened: " + shown_name + ". Details: Windows error " + std::to_string(why) + ".";
        return false;
    }
    struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closer = {f};   // open until the bank is loaded
    LARGE_INTEGER size = {};
    SetLastError(NO_ERROR);
    size.LowPart = GetFileSize(f, reinterpret_cast<LPDWORD>(&size.HighPart));
    if (size.LowPart == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) size.QuadPart = 0;
    if (size.QuadPart <= 0) { error = "The file is empty or could not be read."; return false; }
    // SF2 and DLS files are no longer read whole. They are read by position: the converter reads the
    // headers and presets, Sonivox reads the samples straight into its own memory. SetFilePointer + ReadFile (every Windows).
    // through a window of the file (buffered_file_reader.h: Sonivox reads the samples about 32 bytes at a
    // time; SGM-V2.01 took 12-13 s in 7.7 million file reads). The same bytes, so the same bank.
    const auto buffered = std::make_shared<BufferedFileReader>(f, static_cast<uint64_t>(size.QuadPart));
    const sf2::ReadAtFn read_at = [buffered](uint64_t offset, void* buffer, size_t count) -> bool {
        return buffered->read(offset, buffer, count);
    };
    const auto load_sf2 = [&](const sf2::ReadAtFn& src, uint64_t length) -> bool {
        // a soundfont too large for the free memory loads the instruments that fit (DlsBank::load_sf2)
        if (settings_.dls.load_sf2(src, length, shown_name, error, 0, mode)) return true;
        if (error.rfind(android::DlsBank::kNoMemory, 0) != 0)
            error = "Sonivox could not use this SF2 soundfont after converting it. Details: " + error;   //
        return false;
    };
    if (sfz::is_sfz_name(narrow(path))) {   // chosen by the name (.sfz); its samples are read from beside it, in place
        if (static_cast<uint64_t>(size.QuadPart) > android::DlsBank::kMaxFileBytes) { error = "The file is too large for the synthesizer."; return false; }
        std::vector<uint8_t> data(static_cast<size_t>(size.QuadPart));
        if (!read_at(0, data.data(), data.size())) { error = "The file could not be read completely."; return false; }
        const sfz::ReadFileFn read = [this](const std::string& p, std::vector<uint8_t>& out, std::string& e) -> bool {
            const int n = MultiByteToWideChar(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), nullptr, 0);
            std::wstring wp(n > 0 ? n : 0, L'\0');
            if (n > 0) MultiByteToWideChar(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), &wp[0], n);
            HANDLE h = CreateFileW(openable_path(wp).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) { const DWORD why = GetLastError(); sfz_left_out_.missing(p, why == ERROR_ACCESS_DENIED || why == ERROR_SHARING_VIOLATION); e = "it was not found or could not be opened"; return false; }
            LARGE_INTEGER sz = {};
            // GetFileSize (every Windows has it) instead of GetFileSizeEx, which Windows 95/98 lack: the 9x player stopped at start with
            // "linked to missing export KERNEL32.DLL:GetFileSizeEx" since an earlier change (ee6c2f8e). Same sizes, same limit.
            DWORD sz_high = 0; SetLastError(NO_ERROR);   // so a real size whose low part is 0xFFFFFFFF is not read as a failure
            const DWORD sz_low = GetFileSize(h, &sz_high);
            const bool sz_ok = !(sz_low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR);
            if (sz_ok) sz.QuadPart = (static_cast<LONGLONG>(sz_high) << 32) | sz_low;
            if (!sz_ok || sz.QuadPart < 0 || static_cast<uint64_t>(sz.QuadPart) > android::DlsBank::kMaxFileBytes) {
                CloseHandle(h); sfz_left_out_.missing(p, true); e = "it is too large"; return false;
            }
            try { out.resize(static_cast<size_t>(sz.QuadPart)); } catch (...) { CloseHandle(h); throw; }   // no memory: the loader says so
            size_t got_all = 0;
            while (got_all < out.size()) {
                DWORD got = 0;
                if (!ReadFile(h, out.data() + got_all, static_cast<DWORD>(std::min<size_t>(out.size() - got_all, 1u << 24)), &got, nullptr) || got == 0) break;
                got_all += got;
            }
            CloseHandle(h);
            if (got_all != out.size()) { sfz_left_out_.missing(p, true); e = "it could not be read completely"; return false; }
            if (out.size() >= 4 && std::memcmp(out.data(), "OggS", 4) == 0) sfz_left_out_.ogg();   // asked for once per file
            return true;
        };
        std::vector<uint8_t> image;
        const sfz::UnusableFn unusable = [this](const std::string& p) { sfz_left_out_.missing(p, true); };   // it opens and holds no sound
        if (!sfz::convert_to_sf2(std::string(data.begin(), data.end()), narrow(path), read, image, error, nullptr, unusable)) return false;
        std::vector<uint8_t>().swap(data);
        if (!sf2::is_sf2(image.data(), image.size())) { error = "This file is neither a DLS sound bank (.dls) nor an SF2 soundfont (.sf2)."; return false; }
        return load_sf2(sf2::memory_source(image.data(), image.size()), image.size());   // now an SF2 image, held in memory
    }
    uint8_t head[12] = {};
    const bool have_head = size.QuadPart >= 12 && read_at(0, head, sizeof(head));
    if (have_head && sf2::is_sf2(head, sizeof(head)))   // an SF2 soundfont is turned into a DLS image first
        return load_sf2(read_at, static_cast<uint64_t>(size.QuadPart));
    // the file choice offers .dls and .sf2, so a file that is neither says so (the shared DLS loader's own text
    // names DLS only).
    if (!have_head || std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "DLS ", 4) != 0) {
        error = "This file is neither a DLS sound bank (.dls) nor an SF2 soundfont (.sf2).";
        return false;
    }
    return settings_.dls.load_image(sf2::whole_file_image(static_cast<uint64_t>(size.QuadPart)), read_at, shown_name, error, mode);
}

// an .sfz without some of its sound files loads the rest and says so, in the words of our own synth.
std::string SonivoxWinOutput::bank_notice() const
{
    const std::string s = settings_.dls.notice(), left = sfz_left_out_.words(utf8_name);   // OGG sounds too, which the converter leaves out
    return s + (s.empty() || left.empty() ? "" : " ") + left;
}

std::string SonivoxWinOutput::bank_name() const
{
    std::lock_guard<std::mutex> lock(lock_);
    if (bank_mode_ == kBuiltIn) return "Built-in sounds";
    if (bank_failed_) return "Built-in sounds (the chosen bank could not be loaded)";
    if (bank_mode_ == kWindowsGm) return kWindowsGmName;
    return file_name_of(bank_path_);
}

bool SonivoxWinOutput::select_builtin()
{
    {
        std::lock_guard<std::mutex> lock(lock_);
        ++bank_choice_;   // a load still running in open() drops its bank when it ends
        settings_.dls.clear();
        bank_mode_ = kBuiltIn;
        bank_path_.clear();
        sink_note_.clear();
        bank_failed_ = false;
    }
    changed();
    return true;
}

void SonivoxWinOutput::remember_bank(const std::wstring& path)   // lock_ held
{
    recent_.erase(std::remove(recent_.begin(), recent_.end(), path), recent_.end());
    recent_.insert(recent_.begin(), path);
    if (recent_.size() > static_cast<size_t>(kMaxRecentBanks)) recent_.resize(kMaxRecentBanks);
}

std::vector<std::wstring> SonivoxWinOutput::recent_banks() const
{
    std::lock_guard<std::mutex> lock(lock_);
    return recent_;
}

// the load holds load_lock_, not lock_ (live() and bank_name() take lock_ at every refresh of the window, so
// the window waited for the whole load); lock_ only for the few fields that make the choice.
bool SonivoxWinOutput::choose_bank(BankMode mode, const std::wstring& path, std::string& error)
{
    std::lock_guard<std::mutex> load(load_lock_);
    BankMode old_mode;
    std::wstring old_path;
    uint32_t choice;
    {
        std::lock_guard<std::mutex> lock(lock_);
        choice = bank_choice_;
        old_mode = bank_mode_;
        old_path = bank_path_;
    }
    // the old bank is let go only when the new one does not fit whole beside it, and comes back from its own file
    // when the new one still fails (DlsBank::load_making_room).
    android::DlsBank::RoomResult room;
    const bool loaded = settings_.dls.load_making_room(
        [&](android::DlsBank::LoadMode m, std::string& e) {
            return mode == kWindowsGm ? load_bank_file(windows_gm_path(), kWindowsGmName, e, m) : load_bank_file(path, file_name_of(path), e, m);
        },
        [&](std::string& e) {
            return old_mode == kWindowsGm ? load_bank_file(windows_gm_path(), kWindowsGmName, e, android::DlsBank::kWhatFits)
                                          : load_bank_file(old_path, file_name_of(old_path), e, android::DlsBank::kWhatFits);
        },
        error, &room);
    if (!loaded) {
        std::lock_guard<std::mutex> lock(lock_);
        if (choice != bank_choice_) { settings_.dls.clear(); return false; }   // "Built-in sounds" chosen meanwhile: nothing comes back over it
        const std::string added = android::DlsBank::room_text(room);
        if (!added.empty()) error += " " + added;
        if (room == android::DlsBank::kOldBack) {
            sink_note_ = bank_notice();
        } else if (room == android::DlsBank::kOldLost) {   // as a bank that fails at the start: the choice stays saved, the next start tries it again
            bank_failed_ = true;
            sink_note_ = "The chosen sound bank could not be loaded, so the built-in sounds are used for now. The choice stays saved; the bank is tried again the next time the synth starts.";
        }
        return false;
    }
    std::lock_guard<std::mutex> lock(lock_);
    if (choice != bank_choice_) {   // "Built-in sounds" was chosen during the load (the window greys that button meanwhile)
        settings_.dls.clear();
        error = "Built-in sounds were chosen while the bank was loading, so they stay in use.";
        return false;
    }
    bank_mode_ = mode;
    if (mode == kDlsFile) {
        bank_path_ = path;
        remember_bank(path);
        sink_note_ = bank_notice();   //
    } else {
        bank_path_.clear();
        sink_note_.clear();
    }
    bank_failed_ = false;
    return true;
}

bool SonivoxWinOutput::select_dls_file(const std::wstring& path, std::string& error)
{
    if (!choose_bank(kDlsFile, path, error)) return false;
    changed();
    return true;
}

bool SonivoxWinOutput::select_windows_gm(std::string& error)
{
    if (!choose_bank(kWindowsGm, std::wstring(), error)) return false;
    changed();
    return true;
}

bool SonivoxWinOutput::begin_bank_load(BankMode mode, const std::wstring& path, std::function<void()> done)
{
    if (mode == kBuiltIn || bank_loading_.exchange(true)) return false;
    run_job([this, mode, path] {
        BankLoadResult r;
        r.mode = mode;
        r.path = path;
        r.ok = choose_bank(mode, path, r.error);
        return r;
    }, done);
    return true;
}

void SonivoxWinOutput::run_job(std::function<BankLoadResult()> work, std::function<void()> done)
{
    if (loader_.joinable()) loader_.join();   // the last job's thread, finished (bank_loading_ was false)
    auto body = [this, work, done] {
        const BankLoadResult r = work();
        {
            std::lock_guard<std::mutex> lock(lock_);
            load_result_ = r;
        }
        bank_loading_ = false;   // before done(): the window's handler may start the next load
        if (done) done();
    };
    try {
        loader_ = std::thread(body);
    } catch (const std::system_error&) {
        body();   // Windows refused a thread (seen on Windows 98, open()'s note): load here as before
    }
}

SonivoxWinOutput::BankLoadResult SonivoxWinOutput::bank_load_result() const
{
    std::lock_guard<std::mutex> lock(lock_);
    return load_result_;
}

bool SonivoxWinOutput::open_may_block() const
{
    if (bank_loading_.load()) return true;
    std::lock_guard<std::mutex> lock(lock_);
    return bank_mode_ != kBuiltIn;
}

void SonivoxWinOutput::stop_all_sound()
{
    stage_.request_panic();   // never a second writer of the event buffer (see SynthEventStage)
}

void SonivoxWinOutput::save_settings(IniFile& ini) const
{
    ini.set_int("sonivox.volume", settings_.volume_percent.load());
    ini.set_int("sonivox.voices", settings_.voice_limit.load());
    ini.set_int("sonivox.samekey", settings_.same_key_limit.load());   // "Voices per key": 0 no limit, the default (DD-648)
    ini.set_int("sonivox.reverb", settings_.reverb_on.load() ? 1 : 0);
    ini.set_int("sonivox.reverb_preset", settings_.reverb_preset.load());
    ini.set_int("sonivox.reverb_amount", settings_.reverb_amount.load());
    ini.set_int("sonivox.limiter", settings_.limiter_on.load() ? 1 : 0);
    ini.set_int("sonivox.buffer_ms", ahead_ms_.load());
    ini.set_int("sonivox.auto_buffer", auto_buffer_.load() ? 1 : 0);
    ini.set_int("sonivox.delay_ms", delay_ms_.load());
    ini.set_int("sonivox.keep_up", keep_up_.load() ? 1 : 0);
    ini.set_int("sonivox.auto_voices", settings_.auto_voices.load() ? 1 : 0);   // "Automatic voice limit" (default 0)
#ifdef MIDIBN_WIN98_BUILD
    ini.set_int("sonivox.burst_mapping", burst_mapping_.load());   // always written on 98 (default 1; a saved 0 stays 0)
#else
    if (burst_mapping_.load() != 0) ini.set_int("sonivox.burst_mapping", burst_mapping_.load());   // kept only when set
    else ini.erase_prefix("sonivox.burst_mapping");
#endif
    ini.set_int("sonivox.stopfade", settings_.stop_cut.load() ? 0 : 1);   // "Stop and jump": 0 Cut at once, 1 Let notes fade out
    ini.set_int("sonivox.fastrelease", settings_.fast_release.load() ? 1 : 0);   // "Faster release fade": 0 off (default), 1 on
    // "Catch up evenly when behind" (provisional name): % per second, 0 = off (default), the box sets 25; the largest lag in ms
    ini.set_int("sonivox.smooth_catchup", settings_.smooth_catchup_pct.load());
    ini.set_int("sonivox.smooth_max_ms", settings_.smooth_max_ms.load());
    if (settings_.smooth_on_pct_from_file.load()) ini.set_int("sonivox.smooth_catchup_on_pct", settings_.smooth_on_pct.load());   // a hand-written key is kept only if it was there
    // "Mono (faster)" and "16,000 Hz (faster, duller)" (provisional names): -1 automatic (the processor class
    // decides, SynthSettings::speed_cpu_class), 0 off, 1 on (the user ticked or cleared the box)
    ini.set_int("sonivox.mono", settings_.mono.load());
    ini.set_int("sonivox.rate16k", settings_.rate16k.load());
    ini.set_int("sonivox.burst_cheap_steal", settings_.cheap_steal_when_behind.load() ? 1 : 0);   // "Cheaper voice cutting when behind": 1 on (default), 0 off
    ini.set_int("sonivox.steal_rule", settings_.steal_rule.load());   // "Voice cutting": 0 Least audible (default), 1 Sonivox original, 2 Oldest note, 3 Quietest
    output::save_event_buffer_settings(ini, "sonivox.", stage_.settings());
    ini.set_int("sonivox.synth_queue_messages", settings_.queue_messages.load());
    std::lock_guard<std::mutex> lock(lock_);
    ini.set_int("sonivox.bank_mode", static_cast<int>(bank_mode_));
    ini.set("sonivox.bank_path", narrow(bank_path_));
    ini.erase_prefix("sonivox.recent.");
    for (size_t i = 0; i < recent_.size(); ++i) ini.set("sonivox.recent." + std::to_string(i), narrow(recent_[i]));
}

void SonivoxWinOutput::load_settings(const IniFile& ini)
{
    settings_.set_volume_percent(ini.get_int("sonivox.volume", 100, 0, 200));
    settings_.set_voice_limit(ini.get_int("sonivox.voices", kDefaultVoices, 1, std::max(1, max_voices())));
    settings_.set_same_key_limit(ini.get_int("sonivox.samekey", android::SynthSettings::kDefaultSameKey, 0, 65535));   //
    settings_.set_reverb_on(ini.get_int("sonivox.reverb", 0, 0, 1) != 0);
    settings_.set_reverb_preset(ini.get_int("sonivox.reverb_preset", 1, 0, 3));
    settings_.set_reverb_amount(ini.get_int("sonivox.reverb_amount", 85, 0, 100));
    settings_.set_limiter_on(ini.get_int("sonivox.limiter", 1, 0, 1) != 0);
#ifdef MIDIBN_WIN98_BUILD
    ahead_ms_ = ini.get_int("sonivox.buffer_ms", 200, 20, 500);   // 98 default
#else
    ahead_ms_ = ini.get_int("sonivox.buffer_ms", 40, 20, 500);
#endif
    auto_buffer_ = ini.get_int("sonivox.auto_buffer", 0, 0, 1) != 0;
    delay_ms_ = ini.get_int("sonivox.delay_ms", 0, 0, 500);
    keep_up_ = ini.get_int("sonivox.keep_up", 1, 0, 1) != 0;
    settings_.set_auto_voices(ini.get_int("sonivox.auto_voices", 0, 0, 1) != 0);   // read by the audio thread at every call
    // hidden test setting (no window shows it): how the clock-to-sound mapping treats several sound buffers made in one
    // wake-up of the sound thread (SonivoxSynth::set_burst_mapping). 0 = as before (default), 1 = steady, 2 = first of a wake-up only.
#ifdef MIDIBN_WIN98_BUILD
    burst_mapping_ = ini.get_int("sonivox.burst_mapping", 1, 0, 2);   // 98 default steady
#else
    burst_mapping_ = ini.get_int("sonivox.burst_mapping", 0, 0, 2);
#endif
    settings_.set_stop_cut(ini.get_int("sonivox.stopfade", 0, 0, 1) == 0);   // read by the audio thread at every block
    settings_.set_fast_release(ini.get_int("sonivox.fastrelease", 0, 0, 1) != 0);   // read by the audio thread at every block
    // the "evenly later" catch-up (the "Catch up evenly when behind" box), % per second of sound (0 = off, the
    // default) and its largest lag in ms; the same keys the Trial 20 tests set. Read by the audio thread at every block.
    settings_.set_smooth_catchup(ini.get_int("sonivox.smooth_catchup", android::SynthSettings::kSmoothCatchupDefault, 0, 100),
                                 ini.get_int("sonivox.smooth_max_ms", android::SynthSettings::kSmoothMaxMsDefault, 0, android::SynthSettings::kSmoothMaxMsLimit));
    {   // the hand-written percentage the box applies (default 25, 1..100; a missing or invalid line keeps 25). A box that is already on follows it.
        const int on_pct = ini.get_int("sonivox.smooth_catchup_on_pct", -1, 0, 100);   // -1 = missing or not a number; below 1 or above 100 is held at 1 / 100
        const bool valid = on_pct >= 0;
        settings_.set_smooth_on_pct(valid ? on_pct : android::SynthSettings::kSmoothCatchupOn, valid);
        if (valid && settings_.smooth_catchup_pct.load() > 0) settings_.set_smooth_catchup_on(true);
    }
    settings_.set_cheap_steal_when_behind(ini.get_int("sonivox.burst_cheap_steal", 1, 0, 1) != 0);   // no key = on; read at every block
    settings_.set_steal_rule(ini.get_int("sonivox.steal_rule", 0, 0, android::SynthSettings::kStealRuleCount - 1));   // no key = 0 (Least audible)
    // no key = automatic (-1). Read when the synth starts; set_speed restarts it when the box changes.
    settings_.set_mono(ini.get_int("sonivox.mono", -1, -1, 1));
    settings_.set_rate16k(ini.get_int("sonivox.rate16k", -1, -1, 1));
    stage_.apply(output::load_event_buffer_settings(ini, "sonivox."));
    follow_queue_rule();
    settings_.set_queue_messages(ini.get_int("sonivox.synth_queue_messages", kDefaultQueueMessages, android::SynthSettings::kQueueMin,
                                             android::SynthSettings::kQueueMax));
    synth_.apply_queue_size();   // now if that queue is empty, otherwise at a later statistics refresh
    std::lock_guard<std::mutex> lock(lock_);
    const int mode = ini.get_int("sonivox.bank_mode", 0, 0, 2);
    bank_mode_ = static_cast<BankMode>(mode);
    bank_path_ = widen(ini.get("sonivox.bank_path"));
    if (bank_mode_ == kDlsFile && bank_path_.empty()) bank_mode_ = kBuiltIn;
    recent_.clear();
    for (int i = 0; i < kMaxRecentBanks; ++i) {
        const std::string p = ini.get("sonivox.recent." + std::to_string(i));
        if (!p.empty()) recent_.push_back(widen(p));
    }
}

bool SonivoxWinOutput::reset_settings(std::string& error)
{
    reset_values();
    if (!open_.load()) return true;
    // back to automatic "Mono" and "16,000 Hz"; when that is another Sonivox build, the synth restarts (open()
    // starts the sound output with the restored buffer, delay and "Keep up" too)
    if (synth_needs_restart()) return restart_synth(error);
    return restart_sink_now(error);
}

void SonivoxWinOutput::reset_values()
{
    // An empty settings file stands for the starting values, so the values come from load_settings's own defaults (one place). The bank
    // keys are copied over so the sound bank choice and the recent banks stay as they are.
    IniFile start;
    {
        IniFile now;
        save_settings(now);
        start.set("sonivox.bank_mode", now.get("sonivox.bank_mode"));
        start.set("sonivox.bank_path", now.get("sonivox.bank_path"));
        for (int i = 0; i < kMaxRecentBanks; ++i) {
            const std::string key = "sonivox.recent." + std::to_string(i);
            const std::string v = now.get(key);
            if (!v.empty()) start.set(key, v);
        }
    }
    load_settings(start);
    ++run_option_changes_;   // the buffer, delay and "Keep up" may have changed (see open())
    changed();
}

bool SonivoxWinOutput::restart_sink_now(std::string& error)
{
    // The buffer size, the fixed delay and "Keep up" are read when the audio output starts, so it restarts (the synth and its notes keep running).
    std::lock_guard<std::mutex> lock(lock_);
    std::lock_guard<std::mutex> sink_guard(sink_lock_);   // never beside a reopen
    if (!open_.load()) return true;   // closed while this waited: the sound must not start again on a closed synth
    std::string detail;
    sink_.stop();
    apply_run_options();
    if (!start_sink(error, detail)) {
        error += " Details: " + detail;
        return false;
    }
    return true;
}

SonivoxWinOutput::Live SonivoxWinOutput::live() const
{
    Live l;
    l.bank = bank_name();
    l.volume_percent = settings_.volume_percent.load();
    l.limiter_on = settings_.limiter_on.load();
    l.open = open_.load();
    {
        std::lock_guard<std::mutex> lock(lock_);
        l.note = sink_note_;
    }
    // the statistics refresh applies a changed synth queue size once that queue is empty (never the sending path).
    const_cast<android::SonivoxSynth&>(synth_).apply_queue_size();
    l.queue_size = static_cast<uint32_t>(synth_.queue_limit());
    l.queue_wanted = static_cast<uint32_t>(std::max(0, settings_.queue_messages.load()));
    if (!l.open) return l;
    l.event_buffer = stage_.stats();
    l.s = const_cast<android::SonivoxSynth&>(synth_).stats();
    const uint64_t busy = busy_us_.load(), audio = audio_us_.load();
    // (project decision; live figures at the
    // screen's rate, "fixed slow timers ... go"): the sound made since the previous reading (each screen refresh), as the Android
    // player's Render time (SynthStatsReset); kept while no new sound was made. Was: only after 0.4 s of sound.
    if (audio > last_audio_) {
        render_now_ = 100.0 * static_cast<double>(busy - last_busy_) / static_cast<double>(audio - last_audio_);
        last_busy_ = busy;
        last_audio_ = audio;
    }
    l.render_now_percent = render_now_;
    l.render_worst_percent = worst_permille_.load() / 10.0;
    l.load_percent = audio ? 100.0 * static_cast<double>(busy) / static_cast<double>(audio) : 0.0;
    l.queue_fill_percent = l.s.queue_limit ? 100.0 * static_cast<double>(std::min(l.s.queue_pending, l.s.queue_limit)) / static_cast<double>(l.s.queue_limit) : 0.0;   // never above 100 % (releases may wait beyond the size)
    l.level_db = to_db(l.s.peak / 32768.0);
    // Clipped audio is cut at full scale; the synth estimates how high the cut-off peak was.
    const double clip_estimate = l.s.clip_level_milli / 1000.0;
    l.peak_db = to_db(std::max(peak_max_.load() / 32768.0, clip_estimate));
    if (l.s.clipped_buffers > 0 && clip_estimate > 1.0 && l.level_db > -1.0) l.level_db = std::max(l.level_db, to_db(clip_estimate) - 0.0);
    // one Dropped total that is never 0 while anything was lost. The event buffer's refusals (newest, wait limit, other)
    // are the deliver() failures counted in dropped_ as well, so the buffer's own counts are used and dropped_ is not added again; its
    // "oldest" drops were missing from the total before. (The synth's pass-through buffer refuses only if 65,536 messages pile up.)
    count_dropped(l);
    if (l.limiter_on && l.s.limit_level_milli > 0) l.limit_peak_db = to_db(l.s.limit_level_milli / 1000.0);
    { const uint64_t u = sink_.underruns(), b = underrun_base_.load(); l.underruns = u > b ? u - b : 0; }   // minus the count at the last "Clear the counters"
    const AudioSink::Info info = sink_.info();
    l.device = info.device;
    l.rate = info.rate;
    l.ahead_frames = static_cast<int>(info.ahead_frames);
    l.ended = sink_.ended_unexpectedly();
    return l;
}

void SonivoxWinOutput::count_dropped(Live& l)
{
    // a sender Stop or Pause released from its wait is not a lost message (the player sends it again in Wait mode, and the
    // Stop discards the rest on purpose): it has its own count, "Released by Stop", and is left out of Not played.
    l.released_by_stop = l.event_buffer.aborted + l.s.evbuf.aborted;
    // the synth's own inner buffer is only a pass-through here: a message it refuses (it was full, for example while
    // Wait with "Keep each audio block on time" holds the synth's line) stays first in this event buffer and is handed over again, a
    // hold and not a loss, so of its refusals only the invalid messages count (before, a played message could count as Not played).
    l.dropped_evbuf = l.event_buffer.refused() - l.event_buffer.aborted + l.s.evbuf.invalid;
    l.dropped_queue = l.s.queue_dropped() + l.s.overflow_writes;
    l.dropped_no_output = l.s.no_output_drops;
    l.dropped_stopped = l.s.not_running_writes;
    l.dropped = l.dropped_evbuf + l.dropped_queue + l.dropped_no_output + l.dropped_stopped;
}

std::string SonivoxWinOutput::clip_tap()
{
    const android::SynthStats s = synth_.stats();
    // with the limiter on the button is LIMIT (as on Android): the output never clips, so the height that counts is the
    // highest height before the limiter of the blocks it limited.
    const bool limiter = settings_.limiter_on.load();
    const uint32_t level = std::max(s.clip_level_milli, limiter ? s.limit_level_milli : 0u);
    if (limiter ? (s.clipped_buffers == 0 && s.limited_blocks == 0) || level <= 1000 : s.clipped_buffers == 0) {
        clear_levels();
        return limiter ? "Nothing was limited. The level counters start again." : "Nothing has clipped. The level counters start again.";
    }
    const int before = settings_.volume_percent.load();
    const int after = android::SonivoxSynth::volume_after_clip(before, level);
    if (after != before) settings_.set_volume_percent(after);
    clear_levels();
    changed();
    char b[160];
    std::snprintf(b, sizeof(b), limiter ? "The limiter had to turn the sound down, so the volume went from %d %% to %d %%. Play the loud part again to check."
                                        : "The sound clipped, so the volume went from %d %% to %d %%. Play the loud part again to check.", before, after);
    return b;
}

std::string SonivoxWinOutput::clip_normalize()
{
    const android::SynthStats s = synth_.stats();
    // after clipping (limiter on: after limiting) a right-click does what a click does, as a hold does on Android and
    // Linux (DECIDED 11-02: "CLIP hold as on Android/Linux"; "tap and hold apply to the limiter").
    const bool limiter = settings_.limiter_on.load();
    if (s.clipped_buffers > 0 || (limiter && s.limited_blocks > 0)) return clip_tap();
    const uint32_t peak = peak_max_.load();
    if (peak < 1000) return limiter ? "There is not enough sound yet to set the volume. Play the loudest part, then right-click LIMIT."
                                    : "There is not enough sound yet to set the volume. Play the loudest part, then right-click CLIP.";
    const int before = settings_.volume_percent.load();
    const double wanted = static_cast<double>(before) * 0.97 * 32768.0 / static_cast<double>(peak);
    const int after = std::max(1, static_cast<int>(std::min(wanted, 200.0)));
    clear_levels();
    if (after != before) { settings_.set_volume_percent(after); changed(); }
    char b[160];
    // the volume ends at 200 %; when that is not enough, or nothing changed, the sentence says so
    if (wanted > 200.0 && after == before) std::snprintf(b, sizeof(b), "The volume stays at %d %%, the highest there is. The loudest part is still below full scale.", after);
    else if (wanted > 200.0) std::snprintf(b, sizeof(b), "The volume went from %d %% to %d %%, the highest there is. The loudest part is still below full scale.", before, after);
    else if (after == before) std::snprintf(b, sizeof(b), "The volume stays at %d %%: the loudest part already comes to just under full scale.", after);
    else std::snprintf(b, sizeof(b), "The volume went from %d %% to %d %%, so the loudest part now comes to just under full scale.", before, after);
    return b;
}

// "Reset statistics" of the player. The synth's counters and maxima, the messages received and dropped here, the level peak
// and the worst render time start again. the event buffer's counters too (DECIDED 11-02 "Reset statistics clears the
// synth counters"; Dropped is built from them, so it reads 0 again together with Received). Safe while playing (reset_statistics_live).
// "late messages isn't resetting on seek"): a seek runs restart_statistics(), and so does Play after Stop;
// the sound device's dropouts ("Sound gaps") start again with them (asks for the gap counts to reset with the other figures).
void SonivoxWinOutput::restart_statistics()
{
    jumps_.fetch_add(1);
    synths::SynthMidiOutput::reset_counters();
    synth_.reset_statistics();
    synth_.restart_worst_render();   // the present lateness too
    peak_max_ = 0;                   // and the highest level: a figure as the others are
    stage_.reset_statistics_live();
    underrun_base_ = sink_.underruns();
    worst_permille_ = 0;   // with "Slowest block" (the synth's own count), which starts again above
}

void SonivoxWinOutput::reset_counters()
{
    restart_statistics();
}

// the synth app's "Clear the counters": every figure its window shows starts again, while playing (the player's own
// "Reset statistics" is reset_counters() and leaves the event buffer's counts and the sound device's dropouts running).
void SonivoxWinOutput::clear_all_counters()
{
    reset_counters();   // (the event buffer's counts included)
    underrun_base_ = sink_.underruns();
}

// the volume changed (the slider or any other way): every meter statistic starts again, real values above 0 dB included.
void SonivoxWinOutput::set_volume(int percent)
{
    settings_.set_volume_percent(percent);
    clear_levels();
    changed();
}

void SonivoxWinOutput::clear_levels()
{
    synth_.reset_meter();   // clipped and limited buffers, the level hold and the highest clip level too
    peak_max_ = 0;
    worst_permille_ = 0;
}

SynthTextStats SonivoxWinOutput::statistics() const
{
    SynthTextStats out;
    char b[400];
    const Live l = live();
    if (!l.open) {
        out.lines.push_back("The built-in synth (Sonivox) is not running (it starts when playback starts, or the first MIDI arrives).");
        return out;
    }
    const android::SynthStats& s = l.s;
    // the parts of Dropped as the page shows them, so they add up to it (the event buffer's "oldest" drops included).
    std::string parts = format_count(l.dropped_evbuf) + " at the event buffer, " + format_count(l.dropped_queue) + " at the synthesizer queue";
    if (l.dropped_no_output > 0) parts += ", " + format_count(l.dropped_no_output) + " with no sound output";
    parts += ", " + format_count(l.dropped_stopped) + " while stopped";
    std::snprintf(b, sizeof(b), "Received: %s messages    Handed to the synth: %s bytes    %s: %s (%s)",
        format_count(in_.load()).c_str(), format_count(s.bytes_rendered).c_str(), UW(NotPlayed), format_count(l.dropped).c_str(), parts.c_str());
    out.lines.push_back(b);
    for (const std::string& line : stage_.describe_lines()) out.lines.push_back(line);
    // the synthesizer's own queue in messages, and what its rule dropped (full = the newest, oldest = "Drop the oldest").
    {
        std::string size = "Synthesizer queue: at most " + format_count(l.queue_size) + " messages waiting past their time";
        if (l.queue_wanted != 0 && l.queue_wanted != l.queue_size) size += " (not applied yet: " + format_count(l.queue_wanted) + ")";
        using S = android::SynthStats;
        std::snprintf(b, sizeof(b), "%s    Waiting past their time: %s (most %s)    Not played there: %s when full, %s oldest (of them %s note-ons, %s releases)",
            size.c_str(), format_count(s.queue_pending).c_str(), format_count(s.queue_peak).c_str(),
            format_count(s.queue_drops[S::kDropFull][S::kAll]).c_str(), format_count(s.queue_drops[S::kDropOldest][S::kAll]).c_str(),
            format_count(s.queue_drops[S::kDropFull][S::kNoteOns] + s.queue_drops[S::kDropOldest][S::kNoteOns]).c_str(),
            format_count(s.queue_drops[S::kDropFull][S::kNoteOffs] + s.queue_drops[S::kDropOldest][S::kNoteOffs]).c_str());
        out.lines.push_back(b);
    }
    std::snprintf(b, sizeof(b), "Played: %s blocks of audio    %s: %s (worst %s)    Fixed delay: %s    %s: %u of %d    %s: %u    %s: %s    Not started: %s",
        format_count(s.blocks_rendered).c_str(), UW(LateMessages), format_count(s.late_events).c_str(), format_ms(static_cast<double>(s.late_max_us) / 1000.0).c_str(),
        format_ms(static_cast<double>(s.event_delay_us) / 1000.0).c_str(), UW(Voices), s.voices, static_cast<int>(s.voice_limit), UW(MostAtOnce), s.peak_voices,
        UW(NotesStolen), format_count(s.notes_stolen).c_str(), format_count(s.notes_dropped).c_str());
    out.lines.push_back(b);
    std::snprintf(b, sizeof(b), "%s: %.0f %% of the block (worst %.0f %%)    %s: %.0f %%    %s: %s    %s: %s    %s: %s    Device: ",
        UW(RenderTime), l.render_now_percent, l.render_worst_percent, UW(RenderTimeAverage), l.load_percent, UW(SlowestBlock), format_ms(static_cast<double>(s.max_render_us) / 1000.0).c_str(),
        UW(SlowBlocks), format_count(s.slow_buffers).c_str(), UW(SoundGaps), format_count(l.underruns).c_str());
    out.lines.push_back(b + (l.device.empty() ? std::string("default") : l.device) + ", " + std::to_string(l.rate) + " Hz");   // names of any length
    std::snprintf(b, sizeof(b), "Level: %.1f dB    Peak: %.1f dB    %s: %s    Limiter: %s%s    Sounds: ", l.level_db, l.peak_db,
        UW(ClippedBlocks), format_count(s.clipped_buffers).c_str(), s.limiter_on ? "on" : "off",
        s.limiter_on ? (", " + format_count(s.limited_blocks) + " blocks limited").c_str() : "");
    out.lines.push_back(b + l.bank);
    if (!l.note.empty()) out.lines.push_back(l.note);
    if (l.ended) out.lines.push_back(std::string("The sound output stopped (the playback device was removed or changed), so nothing can be heard. ") + kReopenSentence);
    return out;
}

} // namespace synths
} // namespace midibn
