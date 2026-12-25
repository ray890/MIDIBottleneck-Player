#include "synth_page.h"
#include "settings_file_lock.h"
#include "midibn/synth_settings_merge.h"
#include "stay_in_back.h"   //
#include "synth_form_internal.h"   // the form helpers now in synth_form.cpp
#include "sonivox_panel_internal.h"   // the Sonivox window is the shared panel (sonivox_panel.cpp)

#include "controls.h"        // the list of common values of a number box
#include "choice_box.h"      // drop-down lists whose closed box shows no "(default)"
#include "live_pages.h"      // the FM window's figures under the shared drawing rule
#include "display_pacer.h"   // the panel's refresh follows the display while the main live update is not running
#include "settings_file.h"
#include "../../synths/win-integrated/openable_path.h"   //
#include "midibn/app/extreme_values.h"   // the four rules for a value set to something extreme
#include "midibn/app/ui_mappings.h"   // log_scrub_value
#include "midibn/forwarding_output.h"   // the shared pass-through output (same as Linux)
#include "sonivox_win_output.h"
#include "kdmapi_midi_output.h"   // kdmapi_companion_live
// P21-9XFM: the 9x player carries the FM output (public sound sets) since project decision.
// project decision of 11-29: FM is private test builds only; MSVC builds get MIDIBN_FM_OUTPUT from fm.cmake, which a public release build never includes.
#if defined(MIDIBN_FM_OUTPUT)   // P21-9XFM: the 9x player defines it too (build-port-b-i586.sh; project decision), public sound sets only
#define MIDIBN_SYNTH_PAGE_FM 1
#include "fm_win_output.h"
#endif
#include "synth_status_widget.h"   // the status line (decision 12)
#include "winmm_midi_output.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdio>
#include <memory>

#include "vlabels.h"   // last include (it redirects window calls for the FM tab pages' labels the window draws itself)

extern "C" int midibn_fm_lag_trace;   // main_window.cpp (test switch --fm-lag-trace; 0 = off)

namespace midibn {
namespace win32 {
using sfi::DrawnCtl; using sfi::kViewClass; using sfi::kBarMinDb; using sfi::kWarning; using sfi::kBad; using sfi::create_form_window;
using sfi::register_view_class; using sfi::register_drawn_class; using sfi::child_rect; using sfi::blend; using sfi::bar_colour; using sfi::db_text;
using sfi::count_field; using sfi::widen_ascii; using sfi::narrow_ascii; using sfi::kNoMemorySentence; using sfi::register_form_class;
namespace {

using synths::IniFile;
using synths::SonivoxWinOutput;
#ifdef MIDIBN_SYNTH_PAGE_FM
using synths::FmWinOutput;
#endif
using synths::SynthMidiOutput;

const uint32_t kSonivoxId = 0xFFFF0A01u;
const char kSonivoxName[] = "Built-in synth (Sonivox)";
#ifdef MIDIBN_SYNTH_PAGE_FM
const uint32_t kFmId = 0xFFFF0A03u;   // (trial)
#endif

const int IdSynthButton = 0x7A01;
const UINT_PTR kTimerId = 0x7A55;
const UINT_PTR kSubclassId = 0x7A56;

std::wstring widen(const std::string& s) { return synth_widen(s); }

// ------------------------------------------------------------------------------------------------ state

struct State {
    SonivoxWinOutput sonivox;
#ifdef MIDIBN_SYNTH_PAGE_FM
    FmWinOutput fm;
#endif
    std::vector<SynthUi::Entry> entries;   // entries[0] is Sonivox
    std::wstring ini_path;
    synths::SynthSettingsKeeper<IniFile> kept;   // what a second open Player saved stays
    bool flushed = true;   // false: the last save was made during a drag
    UINT saved_message = 0;   //
    int selected = -1;                     // index into entries of the output list's current choice, -1 for any other output
    // row 3: the timer's answer for the list line it last looked at; valid while the line number, the list's refill count and
    // the number of entries are the same (the text of a line only changes by a refill, which calls output_list_changed()).
    unsigned list_generation = 0;
    bool answer_valid = false;
    unsigned answer_generation = 0;
    int answer_line = -1;
    size_t answer_entry_count = 0;
    int answer = -1;
    ui::UiContext* ctx = nullptr;
    HWND main = nullptr, combo = nullptr, button = nullptr, tip = nullptr;
    int last_h = 0;
    int button_w = 0;
    std::function<bool()> playing;          // the song is playing (set by the main window)
    SynthUi::Entry* find_id(uint32_t id)
    {
        for (auto& e : entries) if (e.id == id) return &e;
        return nullptr;
    }
};

State& st()
{
    static State s;
    return s;
}



// The controller owns one "WinMM" output object. This one passes everything to the real WinMM output, except when one of the synth
// entries is the selected device: then that synth is opened and gets everything.
// (review fable-wait F1): every other call (sends, Stop's release of a waiting sender, ...) is passed on by the shared
// ForwardingOutput, which the Linux window's twin uses too, so the two can no longer drift apart.
class DispatchOutput : public platform::ForwardingOutput {
public:
    explicit DispatchOutput(std::shared_ptr<platform::MidiOutput> inner) : inner_(std::move(inner)) {}
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return inner_ ? inner_->enumerate() : std::vector<platform::OutputDeviceInfo>(); }
    // a soundfont or a driver may load for seconds in open(), so the player opens on a thread of its own and the window does not
    // stand still. Asked before open(), when the entry is not known here: yes when any of them may take long.
    bool open_may_block() const override
    {
        for (auto& e : st().entries) if (e.synth->open_may_block()) return true;
        return inner_ && inner_->open_may_block();
    }
    // the chosen entry alone. Asked for all of them, FM and Sonivox with its own sounds opened beside the window too (our own
    // synth without a soundfont and every Windows device say yes), and on a 386 the drawing window took half the processor from the open:
    // the first note came about 1 s later.
    bool open_may_block_for(uint32_t id) const override
    {
        if (SynthUi::Entry* e = st().find_id(id)) return e->synth->open_may_block();
        return inner_ && inner_->open_may_block_for(id);
    }
    platform::OutputStatus open(uint32_t id) override
    {
        SynthUi::Entry* e = st().find_id(id);
        bool usb = false;
        // from the Windows MIDI output to the Windows MIDI output nothing is closed here: its own open() keeps the same device
        // open for the next Play (closing it each time is where OmniMIDI could stop the player for good) and closes another one.
        if (current_ || e || usb) close();
        if (e) { current_ = e->synth; }
        else {
            current_ = nullptr;
            if (!inner_) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "No Windows MIDI output is available.");
        }
        return cur()->open(id);
    }
    void set_source_file(const std::string& p) override
    {
        if (inner_) inner_->set_source_file(p);
        for (auto& e : st().entries) e.synth->set_source_file(p);
    }
    // (Stop, Pause and a seek release a sender held by the selected output: now in ForwardingOutput.)

protected:
    platform::MidiOutput* target() const override { return cur(); }

private:
    platform::MidiOutput* cur() const { platform::MidiOutput* c = current_; return c ? c : inner_.get(); }
    std::shared_ptr<platform::MidiOutput> inner_;
    std::atomic<platform::MidiOutput*> current_{ nullptr };   // (open() may run on the player's open thread)
};

} // namespace

namespace {

// the player as the Sonivox panel's host (the panel was this file's page; same keys, title and behaviour).
class PlayerHost : public SonivoxPanelHost {
public:
    SonivoxWinOutput& output() override { return st().sonivox; }
    void save() override { SynthUi::get().save(); }
    const std::wstring& settings_file() const override { return st().ini_path; }
    std::wstring title() const override { return L"Built-in synth (Sonivox)"; }
    bool show_steal_rule() const override { return true; }   // the player's ADVANCED has "Voice cutting"
    bool sending() const override { return SynthUi::song_playing(); }
    // in use while the output list's choice is the built-in Sonivox entry (followed by the 200 ms timer below)
    bool in_use() const override
    {
        const State& s = st();
        if (!s.combo) return true;   // (no main window: the self-tests' own pages)
        return s.selected >= 0 && s.selected < static_cast<int>(s.entries.size()) && s.entries[static_cast<size_t>(s.selected)].id == kSonivoxId;
    }
};
PlayerHost g_player_host;
std::unique_ptr<SonivoxPanel> g_panel;   // made in SynthUi::create

LRESULT CALLBACK main_subclass(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR);

} // namespace


#ifdef MIDIBN_SYNTH_PAGE_FM
#include "fm_settings_page.inc"   // design A (a property sheet with four tabs)
#endif   // MIDIBN_SYNTH_PAGE_FM
// the private BASSMIDI window shares the Sonivox panel, which needs the player's Sonivox output (its Sonivox groups stay hidden).
SonivoxWinOutput& player_sonivox_output() { return st().sonivox; }

// ------------------------------------------------------------------------------------------------ SynthUi

uint64_t SynthUi::fm_messages_waiting() const
{
#ifdef MIDIBN_SYNTH_PAGE_FM
    for (const auto& e : st().entries)
        if (e.id == kFmId && e.synth && e.synth->is_open()) return st().fm.behind_now();
#endif
    return 0;
}

std::string SynthUi::other_synths_report() const
{
    std::string r;
    for (const auto& e : st().entries) {
        if (e.id == kSonivoxId || !e.synth || !e.synth->is_open()) continue;
        r += "synth=" + e.name + "\n";
        for (const auto& line : e.synth->statistics().lines) r += "synth_stat: " + line + "\n";
#ifdef MIDIBN_SYNTH_PAGE_FM
        if (e.id == kFmId) r += std::string("synth_stat: Automatic voice limit: ") + (st().fm.setting(0x0401) ? "on" : "off") + "\n";   // test output; FM's own lines come from fm_win_output.cpp
        // FM dropouts measured per sound-thread priority on the 9x machines): the same key as Sonivox's synth= line
        if (e.id == kFmId) r += "synth_dropouts: sound_dropouts=" + std::to_string(st().fm.sound_dropouts()) + "\n";
        if (e.id == kFmId && midibn_fm_lag_trace) {   // (test switch only)
            const auto t = st().fm.lag_tally();
            r += "fm_lag_tally: skipped_note_on=" + std::to_string(t.on) + " skipped_note_off=" + std::to_string(t.off) + " skipped_other=" + std::to_string(t.other)
                + " note_off_skipped_while_sounding=" + std::to_string(t.off_held) + " keys_sounding_now=" + std::to_string(t.held_now) + " when_full=" + std::to_string(st().fm.when_full()) + "\n";
        }
#endif
    }
    return r;
}

bool SynthUi::fm_trace_read(FmTraceRead& r) const
{
#ifdef MIDIBN_SYNTH_PAGE_FM
    synths::FmWinOutput& fm = st().fm;
    if (!fm.is_open()) return false;
    r.in = fm.messages_in(); r.dropped = fm.messages_dropped(); r.late = fm.late_skipped(); r.gaps = fm.sound_dropouts();
    r.waiting = static_cast<int64_t>(fm.behind_now());
    return true;
#else
    (void)r;
    return false;
#endif
}

void SynthUi::fm_lag_tally_on() const
{
#ifdef MIDIBN_SYNTH_PAGE_FM
    st().fm.set_lag_tally(true);
#endif
}


// ---- tool windows beside the player (the MIDI In window): keyboard messages through IsDialogMessage, nothing else
namespace {
std::vector<HWND> g_tool_windows;
HHOOK g_tool_hook = nullptr;

LRESULT CALLBACK tool_hook(int code, WPARAM w, LPARAM l)
{
    if (code >= 0 && w == PM_REMOVE) {
        MSG* m = reinterpret_cast<MSG*>(l);
        if (synth_page_hook_takes_message(m->message)) {
            for (HWND tool : g_tool_windows)
                if (m->hwnd == tool || IsChild(tool, m->hwnd)) {
                    if (IsDialogMessageW(tool, m)) m->message = WM_NULL;
                    break;
                }
        }
    }
    return CallNextHookEx(g_tool_hook, code, w, l);
}
} // namespace

HWND tool_form_create(HWND owner, ui::UiContext* ctx, const wchar_t* title, int width, int height, SynthForm* form, bool hidden)
{
    form->ctx = ctx;
    form->hwnd = create_form_window(owner, ctx, title, width, height, form, false, false, hidden);
    return form->hwnd;
}

void tool_form_keyboard(HWND window, bool on)
{
    std::vector<HWND>::iterator at = std::find(g_tool_windows.begin(), g_tool_windows.end(), window);
    if (on && at == g_tool_windows.end()) g_tool_windows.push_back(window);
    if (!on && at != g_tool_windows.end()) g_tool_windows.erase(at);
    if (!g_tool_windows.empty() && !g_tool_hook) g_tool_hook = SetWindowsHookExW(WH_GETMESSAGE, tool_hook, nullptr, GetCurrentThreadId());
    if (g_tool_windows.empty() && g_tool_hook) { UnhookWindowsHookEx(g_tool_hook); g_tool_hook = nullptr; }
}

bool SynthUi::is_builtin_output(const std::string& name)
{
    for (auto& e : st().entries) if (e.name == name) return true;
    return false;
}

SynthUi& SynthUi::get()
{
    static SynthUi ui;
    return ui;
}

const std::wstring& SynthUi::settings_path() const { return st().ini_path; }

void SynthUi::add_entry(const Entry& entry) { st().entries.push_back(entry); }

void SynthUi::save()
{
    State& s = st();
    if (s.ini_path.empty()) return;
    bool saved = false;
    {
        const synths::SettingsFileLock lock(s.ini_path);
        IniFile disk;
        disk.load(s.ini_path);
        IniFile now = disk;
        for (auto& e : s.entries) e.synth->save_settings(now);
        const IniFile out = s.kept.merged(disk, now);
        const bool flush = IniFile::flush_now();
        const bool same = !disk.items().empty() && out.items() == disk.items();
        if (same && (s.flushed || !flush)) saved = true;   // nothing new: not written
        else if (out.save(s.ini_path, flush)) { saved = true; s.flushed = flush; }
        if (saved) s.kept.written(now);
    }
    if (s.saved_message != 0 && s.main) PostMessageW(s.main, s.saved_message, saved ? 1 : 0, 0);   // posted: a save can come from inside the player's own work
}

// a synth's own thread may change a setting (the automatic sound buffer). Reading every synth's settings and writing the file
// belong to the window's thread, so the request is posted there.
void SynthUi::save_from_any_thread()
{
    State& s = st();
    if (s.saved_message != 0 && s.main && GetWindowThreadProcessId(s.main, nullptr) != GetCurrentThreadId()) PostMessageW(s.main, s.saved_message, 2, 0);
    else save();
}

void SynthUi::set_saved_message(UINT message) { st().saved_message = message; }

void SynthUi::show_sonivox_page() { if (st().ctx && g_panel) g_panel->open(st().main); }

void SynthUi::show_fm_page_on_tab(int tab)
{
#ifdef MIDIBN_SYNTH_PAGE_FM
    if (!st().ctx || tab < 0 || tab >= fmpage::kTabs) return;
    fmpage::g_last_tab = tab;
    show_fm_page(st().main, st().ctx);
#else
    (void)tab;   // this build has no FM page (fm_settings_page.inc is not included)
#endif
}

void SynthUi::live_refresh(int half)
{
    if (g_panel) g_panel->refresh(half);
}

HWND SynthUi::page_window() { return g_panel ? g_panel->window() : nullptr; }

// the four synth figures for the main window's Statistics group; not shown unless the built-in Sonivox is the output
// (the other built-in synths keep their own windows: they report text lines, not these figures).
app::SynthBrief SynthUi::brief()
{
    if (!st().combo) return app::SynthBrief();
    if (g_player_host.in_use()) return app::make_synth_brief_from_live(st().sonivox.live());
#ifdef MIDIBN_SYNTH_PAGE_FM
    {   // (project decision of 12-17): the built-in FM synth's four figures
        const State& s = st();
        if (s.selected >= 0 && s.selected < static_cast<int>(s.entries.size()) && s.entries[static_cast<size_t>(s.selected)].id == kFmId) {
            const synths::FmCore::BriefReading r = st().fm.brief_reading(GetTickCount(), 0);   // at the screen's rate
            return app::make_fm_brief(r.running, r.busy_pct, r.voices, r.limit, r.queued, r.late);
        }
    }
#endif
    // MIDIBottleneck Synth through its KDMAPI bridge (loaded by this player while that output is open): render time, voices and
    // what the sending programs lost. BASSMIDI reports text lines only, so it shows no rows.
    KdmApiCompanionLive c;
    if (kdmapi_companion_live(c)) return app::make_companion_brief(c.app_running, c.render_percent, c.voices, c.lost_in_programs);
    return app::SynthBrief();
}

namespace sfi { void view_scroll_to(SynthForm& f, int pos); }
void SynthUi::scroll_page_for_test(int pixels) { if (g_panel) sfi::view_scroll_to(g_panel->form(), pixels); }   //

// (self-test): the Sonivox window, opened from the main window, lands on the main window's monitor even when the synth
// settings file remembers another place (the self-test starts with --no-settings, which ignores that place).
bool synth_page_selftest_window_place(HWND main, std::string& why)
{
    if (!main || !g_panel) { why = "(no panel)"; return false; }
    SynthUi::get().show_sonivox_page();
    HWND w = SynthUi::page_window();
    if (!w) { why = "(the Sonivox window did not open)"; return false; }
    RECT r;
    GetWindowRect(w, &r);
    const POINT mid = { (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
    const bool ok = MonitorFromPoint(mid, MONITOR_DEFAULTTONULL) == MonitorFromWindow(main, MONITOR_DEFAULTTONEAREST);
    g_panel->close();
    if (!ok) why = "(the Sonivox window opened on another monitor)";
    return ok;
}

void SynthUi::set_playing_query(std::function<bool()> q) { st().playing = std::move(q); }
bool SynthUi::song_playing() { return st().playing && st().playing(); }
std::string SynthUi::status_line_text() { return sonivox_panel_status_line_text(); }
void SynthUi::set_status_test(int mode) { sonivox_panel_set_status_test(mode); }
void SynthUi::set_open_timing(const std::wstring& file) { sfi::g_open_timing_file = file; }
void SynthUi::set_open_no_animation() { sfi::g_open_no_animation = true; }
void SynthUi::finish_synth_jobs() { SonivoxPanel::finish_jobs(); }   //
void SynthUi::set_separate_labels() { sfi::g_window_labels = false; }
void SynthUi::set_screen_reader_test(int mode) { sfi::g_reader_test = mode; }   //
void SynthUi::set_no_oleacc_test() { sfi::g_no_msaa_test = true; }             //
void SynthUi::force_sonivox_in_use() { sonivox_panel_force_in_use(); }

void SynthUi::reset_counters()
{
    for (auto& e : st().entries) e.synth->reset_counters();
    if (g_panel) g_panel->reset_counters();
}

namespace {
std::wstring& test_settings_file() { static std::wstring path; return path; }
std::vector<std::pair<std::string, std::string>>& test_settings() { static std::vector<std::pair<std::string, std::string>> v; return v; }
// (Trial 18, Pentium: "--synth-set fm.s0400=32" played at 16 voices, SETCHECK "SETTING NOT APPLIED"): a value given on the
// command line is a request made now, not a value saved by the Trial 18 player, so FM's one-time move of the old Trial 18
// defaults (fm.defaults98 missing: 32 notes -> the processor's start value, 80 ms -> 200 ms, 150 ms -> 200 ms) must not rewrite it.
// When any FM key is given and the file has no marker yet, the marker is set: the given values are kept as they are.
void apply_test_settings(IniFile& ini, const std::vector<std::pair<std::string, std::string>>& kv)
{
    bool fm = false;
    for (const auto& p : kv) {
        ini.set(p.first, p.second);
        if (p.first.compare(0, 3, "fm.") == 0) fm = true;
    }
    if (fm && ini.get("fm.defaults98").empty()) ini.set_int("fm.defaults98", 2);
}
}

// (self-test): "--synth-set fm.s0400=32" on a fresh settings file plays at 32 notes; a file saved by the Trial 18 player
// (32 notes, no marker) still moves to the processor's start value once, as an earlier change intends.
bool synth_page_selftest_explicit_fm_voices(std::string& why)
{
#ifdef MIDIBN_SYNTH_PAGE_FM
    IniFile fresh;
    apply_test_settings(fresh, { { "fm.voices", "32" }, { "fm.auto_voice_limit", "0" } });
    FmWinOutput a;
    a.load_settings(fresh);
    if (a.setting(0x0400) != 32) { why = "(--synth-set fm.voices=32 gave " + std::to_string(a.setting(0x0400)) + ")"; return false; }
#ifdef MIDIBN_WIN98_BUILD   // P21-9XFM: the one-time move of the Trial 18 defaults exists in the 9x build only
    IniFile old;
    old.set("fm.voices", "32");   // as the Trial 18 player saved it
    FmWinOutput b;
    b.load_settings(old);
    if (b.setting(0x0400) != synths::fm_start_voices()) { why = "(an old saved 32 was not moved to the start value)"; return false; }
    IniFile mixed;   // a marker already in the file stays as it is
    mixed.set("fm.defaults98", "2");
    apply_test_settings(mixed, { { "fm.voices", "24" } });
    FmWinOutput c;
    c.load_settings(mixed);
    if (c.setting(0x0400) != 24 || mixed.get("fm.defaults98") != "2") { why = "(a file with the marker changed)"; return false; }
#endif
#else
    why = "(no FM in this program)";
#endif
    return true;
}
void SynthUi::set_settings_file_for_tests(const std::wstring& path) { test_settings_file() = path; }
void SynthUi::add_setting_for_tests(const std::string& key, const std::string& value) { test_settings().emplace_back(key, value); }

void SynthUi::install(app::PlayerEnvironment& env, bool remember)
{
    State& s = st();
    wchar_t over[MAX_PATH * 2] = {};
    if (!test_settings_file().empty()) s.ini_path = test_settings_file();
    else if (GetEnvironmentVariableW(L"MIDIBN_SYNTHS_INI", over, MAX_PATH * 2) > 0) s.ini_path = over;
    else if (remember) s.ini_path = synths::openable_path(default_synth_settings_path());   // also in a folder with a very long name
    else s.ini_path.clear();   // --no-settings and automated launches: the user's synth.ini is neither read nor written (as in the GTK player)

    Entry sonivox;
    sonivox.id = kSonivoxId;
    sonivox.name = kSonivoxName;
    sonivox.synth = &s.sonivox;
    sonivox.show_page = [](HWND owner, ui::UiContext*) { if (g_panel) g_panel->open(owner); };
    s.entries.push_back(sonivox);
#ifdef MIDIBN_SYNTH_PAGE_FM
    Entry fmEntry;   // "Built-in synth (FM)"; its settings window:
    fmEntry.id = kFmId;
    fmEntry.name = "Built-in synth (FM)";
    fmEntry.synth = &s.fm;
    s.fm.follow_when_full(&s.sonivox.settings().queue_rule);   // FM follows the player's event-buffer "When full" choice (a hand-written fm.when_full overrides)
    fmEntry.show_page = [](HWND owner, ui::UiContext* ctx) { show_fm_page(owner, ctx); };
    s.entries.push_back(fmEntry);
#endif
    IniFile ini;
    if (!s.ini_path.empty()) ini.load(s.ini_path);
    s.kept.read(ini);
#ifdef MIDIBN_WIN98_BUILD
    // Windows 98 (Sonivox S2): a slower PC gets 64 voices and an 80 ms buffer, written only when the file has no value yet.
    if (ini.get_int("sonivox.voices", -1, -1, 65535) == -1) ini.set_int("sonivox.voices", 64);
    // (11-28, "Yes, plus 200 ms buffer"): the 98 defaults are a 200 ms sound buffer and steady clock mapping (burst_mapping=1).
    // Only a missing key gets the new value; a value the user saved (even the old 80, or 0) stays. Other platforms are unchanged.
    if (ini.get_int("sonivox.buffer_ms", -1, -1, 500) == -1) ini.set_int("sonivox.buffer_ms", 200);
    if (ini.get_int("sonivox.burst_mapping", -1, -1, 2) == -1) ini.set_int("sonivox.burst_mapping", 1);
    // Trial 6 (11-23, "notes play in 100ms intervals"): on 98 the sound thread renders in bursts (several buffers per wake-up,
    // about every 100 ms on the user's PCem). With no Fixed delay an event is placed one block after its arrival, so all events
    // of a gap land in the first block of the next burst. A 150 ms fixed delay places each one at its own time inside the burst.
    // Trial 11 ("the Fixed delay dropdown does not have an option for 150 ms"): 200 ms, a value the list offers
    // (0, 10, 20, 30, 50, 80, 120, 200; with 150 the list showed 120 while 150 was used). Trials 9 and 10 measured 200 ms.
    if (ini.get_int("sonivox.delay_ms", -1, -1, 500) == -1) ini.set_int("sonivox.delay_ms", 200);
#endif
    apply_test_settings(ini, test_settings());   // --synth-set (tests); none in normal use (FM values given there are kept)
    for (auto& e : s.entries) {
        e.synth->load_settings(ini);
        e.synth->set_change_callback([] { SynthUi::get().save_from_any_thread(); });
    }
    for (auto& e : s.entries) e.synth->save_settings(ini);
    s.kept.loaded(ini);

    auto listOriginal = env.list_devices;
    env.list_devices = [listOriginal] {
        std::vector<platform::OutputDeviceInfo> d = listOriginal ? listOriginal() : std::vector<platform::OutputDeviceInfo>();
        for (auto& e : st().entries) {
            platform::OutputDeviceInfo info;
            info.device_id = e.id;
            info.name = e.name;
            info.technology = 7;   // MOD_SWSYNTH
            d.push_back(info);
        }
        return d;
    };
    auto createOriginal = env.create_winmm;
    env.create_winmm = [createOriginal] {
        std::shared_ptr<platform::MidiOutput> inner = createOriginal ? createOriginal() : nullptr;
        return std::shared_ptr<platform::MidiOutput>(new DispatchOutput(inner));
    };
    auto probeOriginal = env.probe_direct;
    env.probe_direct = [probeOriginal](uint32_t id) {
        if (st().find_id(id)) {
            app::DirectProbeResult r;
            r.reason = "it is a synthesizer built into this program, not a Windows MIDI driver";
            return r;
        }
        return probeOriginal ? probeOriginal(id) : app::DirectProbeResult();
    };
}

namespace {

int selected_from_combo(HWND combo)
{
    // While the list is dropped down, the highlighted line follows the mouse; only the committed choice counts (changing the layout then
    // closed the list the moment the pointer touched a synth entry).
    if (SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return st().selected;
    const int i = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (i < 0) return -1;
    State& s = st();
    if (s.answer_valid && s.answer_line == i && s.answer_generation == s.list_generation && s.answer_entry_count == s.entries.size()) return s.answer;
    int result = -1;
    wchar_t buf[128] = {};
    if (SendMessageW(combo, CB_GETLBTEXTLEN, i, 0) <= 120) {
        SendMessageW(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(buf));
        const std::wstring t = buf;
        for (size_t k = 0; k < s.entries.size(); ++k) if (t == widen(s.entries[k].name)) { result = static_cast<int>(k); break; }
    }
    s.answer_valid = true;
    s.answer_line = i;
    s.answer_generation = s.list_generation;
    s.answer_entry_count = s.entries.size();
    s.answer = result;
    return result;
}

void request_relayout(HWND main)
{
    if (IsIconic(main)) return;
    RECT rc;
    GetClientRect(main, &rc);
    PostMessageW(main, WM_SIZE, SIZE_RESTORED, MAKELPARAM(rc.right, rc.bottom));
}

LRESULT CALLBACK main_subclass(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR)
{
    State& s = st();
    switch (m) {
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED && LOWORD(w) == IdSynthButton) {
            if (s.selected >= 0 && s.selected < static_cast<int>(s.entries.size()) && s.entries[static_cast<size_t>(s.selected)].show_page)
                s.entries[static_cast<size_t>(s.selected)].show_page(h, s.ctx);
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == kTimerId) {
            const int now = selected_from_combo(s.combo);
            if (now != s.selected) { s.selected = now; request_relayout(h); if (g_panel) g_panel->refresh(); }   // the window greys at once
            return 0;
        }
        break;
    case WM_NCDESTROY:
        KillTimer(h, kTimerId);
        if (g_panel) g_panel->close();
        RemoveWindowSubclass(h, main_subclass, id);
        break;
    }
    return DefSubclassProc(h, m, w, l);
}

} // namespace

// row 3 (self-test): the timer's remembered answer is replaced after a refill even when the line number and the number of entries
// are the same and only the name at that line differs; without the refill counter the old answer would stay.
bool synth_page_selftest_answer_memo(std::string& why)
{
    State& s = st();
    const auto saved = s.entries;
    s.entries.clear();
    SynthUi::Entry a, b;
    a.name = "Memo test A";
    b.name = "Memo test B";
    s.entries.push_back(a);
    s.entries.push_back(b);
    s.answer_valid = false;
    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND combo = parent ? CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 100, 100, parent, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
    bool ok = combo != nullptr;
    if (!ok) why = "(the test controls were not created)";
    if (ok) {
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Memo test A"));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        const int first = selected_from_combo(combo);
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);   // a refill: same count, same line, another name
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Memo test B"));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        SynthUi::get().output_list_changed();
        const int second = selected_from_combo(combo);
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);   // a refill with a name that is no entry
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Some other output"));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        SynthUi::get().output_list_changed();
        const int third = selected_from_combo(combo);
        if (first != 0 || second != 1 || third != -1) {
            ok = false;
            why = "(answers " + std::to_string(first) + ", " + std::to_string(second) + ", " + std::to_string(third) + " instead of 0, 1, -1)";
        }
    }
    if (combo) DestroyWindow(combo);
    if (parent) DestroyWindow(parent);
    s.entries = saved;
    s.answer_valid = false;   // the next real look starts again
    ++s.list_generation;
    return ok;
}

void SynthUi::create(HWND main_window, HWND output_combo, ui::UiContext* ctx)
{
    State& s = st();
    s.main = main_window;
    s.combo = output_combo;
    s.ctx = ctx;
    synth_form_set_test_owner(ctx, main_window);   // synth_form_selftest_fit places its test form on this screen
    g_panel.reset(new SonivoxPanel(g_player_host, ctx));   // the Sonivox window
    sonivox_panel_set_test_env([] { State& t = st(); return PanelTestEnv{ t.main, t.ctx, t.ini_path, t.sonivox }; });
    HINSTANCE inst = GetModuleHandleW(nullptr);
    s.button = CreateWindowExW(0, L"BUTTON", L"Synth...", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON | WS_CLIPSIBLINGS, 0, 0, 10, 10, main_window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdSynthButton)), inst, nullptr);
    // A new child window goes below its siblings; the group frames (WS_CLIPSIBLINGS, filled with the face colour) then covered the button,
    // which is why such a button was clickable but invisible. It goes to the top.
    SetWindowPos(s.button, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    s.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, main_window, nullptr, inst, nullptr);
    ui::set_hover_tip_delays(s.tip);
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = main_window;
    ti.uId = reinterpret_cast<UINT_PTR>(s.button);
    ti.lpszText = const_cast<wchar_t*>(L"Settings, level meter and statistics of the built-in synth");
    SendMessageW(s.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    apply_fonts();
    SetWindowSubclass(main_window, main_subclass, kSubclassId, 0);
    SetTimer(main_window, kTimerId, 200, nullptr);
}

void SynthUi::output_list_changed()
{
    ++st().list_generation;
}

void SynthUi::apply_fonts()
{
    State& s = st();
    if (!s.ctx || !s.button) return;
    SendMessageW(s.button, WM_SETFONT, reinterpret_cast<WPARAM>(s.ctx->ui_font()), TRUE);
    s.button_w = s.ctx->text_width(L"Synth...") + s.ctx->px(20);
}

int SynthUi::button_width() const
{
    State& s = st();
    if (!s.ctx || s.selected < 0) return 0;
    return s.button_w + s.ctx->px(8);
}

SynthUi::ButtonPlace SynthUi::button_place(int x, int y, int h) const
{
    State& s = st();
    ButtonPlace b;
    b.hwnd = s.button;
    b.visible = s.button != nullptr && s.selected >= 0;
    b.x = x + (s.ctx ? s.ctx->px(4) : 4);
    b.y = y;
    b.w = s.button_w > 0 ? s.button_w : 60;
    b.h = h;
    return b;
}

// P21-386HANG5: see synth_page.h. Each line opens, appends and closes the file (no handle kept), so a program that faults keeps
// what was written; t23u's 486 faulted after the FM engine tests and left no result file at all.
static std::wstring g_selftest_progress_path;
void selftest_progress_file(const std::wstring& path)
{
    g_selftest_progress_path = path;
    if (path.empty()) return;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}
void selftest_progress(const std::string& line)
{
    if (g_selftest_progress_path.empty()) return;
    HANDLE f = CreateFileW(g_selftest_progress_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, nullptr, FILE_END);
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(f);
}

// P21-386FRZ: see synth_page.h. Opened, appended and closed per line, like selftest_progress.
static std::wstring g_selftest_marks_path;
void selftest_marks_file(const std::wstring& path) { g_selftest_marks_path = path; }
void selftest_mark(const std::string& line)
{
    if (g_selftest_marks_path.empty()) return;
    HANDLE f = CreateFileW(g_selftest_marks_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, nullptr, FILE_END);
    const std::string text = line + "\r\n";
    DWORD written = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(f);
}
void selftest_check_mark(bool ok, const std::string& what)
{
    static unsigned count = 0;
    static DWORD next = 0;
    ++count;
    if (g_selftest_marks_path.empty()) return;
    const DWORD now = GetTickCount();
    if (ok && count > 1 && static_cast<LONG>(now - next) < 0) return;
    next = now + 20000;
    std::string w = what.substr(0, 60);
    for (char& c : w) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) c = '-';
    selftest_mark("selftest check " + std::to_string(count) + (ok ? " PASS " : " FAIL ") + w);
}

#ifdef MIDIBN_FM_OUTPUT
// P21-386FRZ (project decision of 12-13): the FM engine tests' progress, time limit and watchdog.
// Cause (internal design notes): on the Windows 95 386 VM flood and perf take about 5 guest minutes each (t23v: 311 s,
// 289 s) with the picture still, which the VM watch read as frozen: it pressed Enter into the player, and 9xsse2vm (12-13) was ended
// during perf. The tests now show that they move, and a test that really stops is reported and ended inside the VM.
struct EngineTestTick {
    DWORD owner = 0;               // the window thread: only it changes the title or writes lines
    DWORD t0 = 0, limit_ms = 0;    // the test's start (GetTickCount) and its limit
    DWORD next_line_ms = 0;        // next progress line and mark (every 30 s)
    DWORD shown_s = 0;             // seconds last put into the title
    volatile LONG last = 0;        // GetTickCount of the last pump, on any thread (the watchdog reads it)
    volatile LONG over = 0;        // 1: the test passed its limit and was stopped
    const char* volatile name = "";
    HWND main = nullptr;
};
static std::string engine_mark_name(const char* name)   // marks hold letters, digits, spaces and '-' only (386auto's mark pattern)
{
    std::string n(name);
    for (char& c : n) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) c = '-';
    return n;
}
static bool engine_test_tick(void* p)
{
    EngineTestTick& t = *static_cast<EngineTestTick*>(p);
    const DWORD now = GetTickCount();
    InterlockedExchange(&t.last, static_cast<LONG>(now));
    if (now - t.t0 > t.limit_ms) { InterlockedExchange(&t.over, 1); return false; }
    if (GetCurrentThreadId() != t.owner) return true;   // the flood's pump thread: no window or file work there
    const DWORD s = (now - t.t0) / 1000;
    if (s >= t.shown_s + 5) {   // the title shows the seconds so far: the picture changes while the test runs (drawn at once)
        t.shown_s = s;
        const std::string label = std::string("MIDIBottleneck Player - self-test: FM engine ") + t.name + " (" + std::to_string(s) + " s)";
        SetWindowTextW(t.main, std::wstring(label.begin(), label.end()).c_str());
    }
    if (static_cast<LONG>(now - t.next_line_ms) >= 0) {
        t.next_line_ms = now + 30000;
        selftest_progress(std::string("(running) FM engine test: ") + t.name + " " + std::to_string(s) + " s (limit " + std::to_string(t.limit_ms / 1000) + " s)");
        selftest_mark("selftest FM engine " + engine_mark_name(t.name) + " running " + std::to_string(s) + " s limit " + std::to_string(t.limit_ms / 1000) + " s");
    }
    return true;
}
struct EngineWatchdog { EngineTestTick* tick; HANDLE stop; };
// Sleeps; only when no pump at all came for the limit plus a minute (the test thread is blocked: a deadlock, a wait that never
// ends) it writes the test as stuck to the result file and the marks, and ends the program, so the VM batch carries on.
static DWORD WINAPI engine_watchdog(LPVOID p)
{
    const EngineWatchdog& w = *static_cast<EngineWatchdog*>(p);
    while (WaitForSingleObject(w.stop, 5000) == WAIT_TIMEOUT) {
        const DWORD idle = GetTickCount() - static_cast<DWORD>(w.tick->last);
        if (idle <= w.tick->limit_ms + 60000) continue;
        const std::string name = w.tick->name;
        selftest_progress("FAIL: FM engine test: " + name + ": stuck, no progress for " + std::to_string(idle / 1000) + " s (limit " +
                          std::to_string(w.tick->limit_ms / 1000) + " s); the self-test's watchdog ended the program (P21-386FRZ)");
        selftest_mark("selftest FM engine " + engine_mark_name(name.c_str()) + " stuck " + std::to_string(idle / 1000) + " s ended by the watchdog");
        TerminateProcess(GetCurrentProcess(), 3);
    }
    return 0;
}
#include "fm_settings_selftest.inc"   //
#endif

} // namespace win32
} // namespace midibn
