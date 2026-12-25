// The window part of the built-in synth(s) of the Windows player: the output-list entry "Built-in synth (Sonivox)" (integrated Sonivox,
// in every Windows player since the user's decision of 2026-10-31), the small "Synth..." button beside the output list that opens the
// synth page (settings, level meter and statistics), and the small modal form helper the private BASSMIDI dialog uses.
// main_window.cpp refers to SynthUi only.
//
// The private synths build (CMake option MIDIBN_PRIVATE_SYNTHS) adds a second entry, "Integrated BASSMIDI", through
// SynthUi::add_entry() from private_synths_ui.cpp; the public build has no BASS code.
#pragma once
#include "midibn/app/player_controller.h"
#include "synth_midi_output.h"
#include "ui_common.h"
#include "controls.h"
#include "midibn/synth_event_stage.h"
#include "midibn/app/ui_words.h"
#include "midibn/app/synth_brief.h"

#include <windows.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

class SynthUi {
public:
    static SynthUi& get();
    // whether an output list entry is one of the synths built into this program (Sonivox, FM, BASSMIDI)
    static bool is_builtin_output(const std::string& name);
    // after the message loop ends: a Sonivox bank load or restart still running finishes and a loaded bank is saved
    static void finish_synth_jobs();

    // Before the controller is made: adds the synth entries to the output list (they look like more WinMM devices to the controller),
    // routes opening them to the synths, and reads the saved synth settings.
    void install(app::PlayerEnvironment& env, bool remember = true);   // remember false: no synth.ini (no settings file for the player either)
    // Tests (Windows 98 trial 13, RUN-7 Sonivox timing): --synth-settings FILE uses FILE as the synth settings file (before the
    // MIDIBN_SYNTHS_INI variable); --synth-set key=value sets one synth setting before the settings are read. Call before install().
    static void set_settings_file_for_tests(const std::wstring& path);
    static void add_setting_for_tests(const std::string& key, const std::string& value);
    // After the controls exist: the "Synth..." button (hidden until a synth entry is selected).
    void create(HWND main_window, HWND output_combo, ui::UiContext* ctx);
    void apply_fonts();                                   // the Application scale changed
    // row 3: the output list's lines were replaced (call after every refill); the timer then compares the chosen line's text again.
    void output_list_changed();

    // Layout hooks (main_window.cpp layout()).
    int button_width() const;                             // room the button needs beside the output list; 0 when no synth is selected
    // Where the button goes (x = left edge of its room, y and h = the output list's). The caller moves it with the rest of its layout batch:
    // moving it on its own, before the list shrinks, left it painted over by the window's background (the button was invisible).
    struct ButtonPlace { HWND hwnd = nullptr; int x = 0, y = 0, w = 0, h = 0; bool visible = false; };
    ButtonPlace button_place(int x, int y, int h) const;

    // ---- for the private build (BASSMIDI) ----
    struct Entry {
        uint32_t id = 0;
        std::string name;
        synths::SynthMidiOutput* synth = nullptr;
        std::function<void(HWND owner, ui::UiContext* ctx)> show_page;   // opens that synth's own settings
    };
    void add_entry(const Entry& entry);
    void set_saved_message(UINT message);                  // posted to the main window after every save (wParam 1 written, 0 not; 2: please save now)
    void save_from_any_thread();                           // save(), on the main window's thread
    void save();                                           // writes the synth settings file (all entries)
    const std::wstring& settings_path() const;
    uint64_t fm_messages_waiting() const;                 // P21-9XLOOK: messages the FM synth has taken in but not played yet (0 when it is not open)
    std::string other_synths_report() const;               // --report lines of every open built-in synth except Sonivox (FM, BASSMIDI)
    // (test switch --fm-lag-trace): the FM synth's counters for the lag trace (false: no FM output open), and its drop tally on
    struct FmTraceRead { uint64_t in = 0, dropped = 0, late = 0, gaps = 0; int64_t waiting = 0; };
    bool fm_trace_read(FmTraceRead& r) const;
    void fm_lag_tally_on() const;
    void reset_counters();                                 // the player's "Reset statistics" clears every synth's counters too
    void show_sonivox_page();                              // opens (or brings to the front) the Sonivox page
    void show_fm_page_on_tab(int tab);                     // test pictures (--window-shot fm<N>): opens the FM page on tab N
    // called from the main window's live update (and after an action), so the open Sonivox page refreshes at the screen's
    // rate and follows the adaptive refresh. `half`: -1 every figure; 0 or 1 half of them (the half-statistics step). Does nothing when closed.
    void live_refresh(int half = -1);
    // the four synth figures of the Statistics group (shown = false unless the built-in Sonivox is the chosen output).
    app::SynthBrief brief();
    // the open Sonivox page's window (nullptr when closed); the adaptive refresh counts its paints as update cost.
    static HWND page_window();
    // test pictures (--sonivox-shot-scroll N): scrolls the open Sonivox page down by N pixels (a large N: to the end).
    static void scroll_page_for_test(int pixels);
    // the synth windows' status line shows only while the song plays; the main window says how to ask.
    void set_playing_query(std::function<bool()> q);
    static bool song_playing();
    // For the self-test: the open Sonivox page's status line words ("" while it shows none).
    static std::string status_line_text();
    // Test option --status-line-test (pictures of each state): adds a cause to the Sonivox page's real figures on every refresh.
    // 0 none, 1 busy (event buffer full), 2 too slow (render over 100 %, slow blocks and late messages going up), 3 sound gaps
    // (going up), 4 sound output stopped.
    static void set_status_test(int mode);
    // test options: --open-timing FILE (each step of a synth window's opening and every WM_PAINT after it, in ms, to
    // FILE) and --open-no-animation (no Windows open animation on the synth windows).
    static void set_open_timing(const std::wstring& file);
    static void set_open_no_animation();
    static void set_separate_labels();   // test: --no-window-labels (the Sonivox page's labels as separate controls, as before)
    // tests: --test-screen-reader on (a screen reader counts as running) | late (one "starts" once a window has drawn its
    // labels); --test-no-oleacc (decide as on a Windows 95 without the screen-reader library). Neither changes any Windows setting.
    static void set_screen_reader_test(int mode);
    static void set_no_oleacc_test();
    static void force_sonivox_in_use();   // test: --sonivox-in-use (the Sonivox page as when it is the MIDI output, for pictures)

private:
    SynthUi() {}
};

// A small form (a plain top-level window with a few controls) used by the private BASSMIDI dialog.
struct SynthForm {
    HWND hwnd = nullptr;
    ui::UiContext* ctx = nullptr;
    int next_id = 100;
    // at 50 % with the pixel font, a one-line label, button or tick grows to its measured text and
    // the later controls of the same row move right by as much (the canonical coordinates stay as designed). Other scales: no change.
    struct Widened { HWND c; int y, h, right, extra, group; };   // canonical y, height, right edge; extra in pixels; shift_group when made
    std::vector<Widened> widened;
    int shift_for(int x, int y, int h) const;            // pixels to move a control at canonical (x, y, h) right
    // widenings whose canonical right edge is at or left of this x are not counted (a form building a second column of
    // boxes sets it to the column's x, so the column's rows do not move by the first column's rows; the form moves the column later)
    int shift_floor = 0;
    // 50 %): only widenings made under the same group are counted. A form with tabs sets it to the tab it is
    // building (all tabs share one host and one set of canonical rows: a widened "General MIDI Reset" on the Sound tab moved the Effects
    // tab's Delay "Damping" value, and something on another tab moved the Advanced tab's "Operator limit" box). One page: always 0.
    int shift_group = 0;
    int text_need(HWND c) const;                         // pixels a text control needs below 100 % (0 otherwise)
    bool letters_grow() const;                          // true below 100 %: one-line controls are as wide as their text
    int button_height(int h) const;                      // pixels for a push button designed h high
    std::map<int, std::function<void(int code)>> on_command;
    std::map<int, std::function<void()>> on_scroll;
    std::map<int, std::function<void(int64_t)>> on_field;          // a scrub-or-type field changed its value (by id)
    std::set<HWND> scrubs;                                         // the scrub-or-type fields (their colours)
    std::function<void()> on_timer;
    std::function<void(WPARAM token)> on_pace;                    // the display pacer's message (handed to LivePages::on_pace)
    // files dropped on the window or a control in it. `on_soundfont` gets the one to open (soundfont_drop.h chooses it, by
    // `soundfont_types`, asked at each drop); a MIDI file goes to the player's main window. A form without it takes no files.
    std::function<void(const std::wstring& path)> on_soundfont;
    std::function<std::wstring()> soundfont_types;
    std::function<void()> on_close;                               // set for a form that stays open beside the player (not modal)
    std::map<HWND, COLORREF> colors;                              // text colours of labels (warnings)
    std::map<int, std::function<void(DRAWITEMSTRUCT*)>> on_draw;  // owner-drawn items by control id
    std::function<void(NMHDR*)> on_notify;                        // WM_NOTIFY of the form's controls (list views)
    std::function<void(HDC)> on_paint;                            // draws on the form itself (the status line's rings)
    // the window's posted requests WM_APP + 1 (close the page) and WM_APP + 2 (build it again after "Reset all settings").
    std::function<void()> on_close_page;
    std::function<void(HWND window)> on_rebuild_page;

    // the part of the form that scrolls when the form is taller than its screen (synth_form_fit_screen).
    HWND view = nullptr;                                          // holds every control above the pinned bottom rows
    int fit_width = 0, fit_height = 0, fit_footer = 0;            // the last fit's sizes (design units)
    int footer_shift = 0;                                         // pixels the pinned bottom rows were moved up
    int scroll_pos = 0, scroll_range = 0, view_height = 0;        // pixels; scroll_range 0: everything fits (no scroll bar)
    int wheel_rest = 0;                                           // part of a wheel turn not scrolled yet
    HMONITOR fit_monitor = nullptr;
    HWND vlabel_host = nullptr;                                   // a form that holds drawn labels itself (the FM window; painted by its tab control)
    bool vlabel_make = false;                                     // while true, plain text labels made on vlabel_host are drawn (the tab pages' builder)
    bool vlabels = false;                                       // plain text labels made inside `view` are drawn by the view (vlabels.h), not controls
    HWND divider = nullptr;                                       // the thin line between the part that scrolls and the pinned rows

    // a resizable form that places its controls itself (the Sonivox page). `parent`, when set, is where make() creates the
    // controls (the scrolling part); `on_layout` runs on every size change and screen change instead of synth_form_fit_screen;
    // `min_w` / `min_h` are the smallest window size (pixels, frame included); `on_moved` runs when a move or resize ends.
    HWND parent = nullptr;
    std::function<void()> on_layout;
    std::function<void()> on_moved;
    std::function<void()> on_screen;                            // the screen's size or its taskbar changed; without it `on_layout` runs
    int min_w = 0, min_h = 0;
    // tooltips (tip()); one tooltip window per form, the normal hover delay, shown for 30 s.
    struct Tip { std::wstring text; UINT_PTR rect_id = 0; };
    HWND tips = nullptr;
    std::map<HWND, Tip> tip_texts;
    UINT_PTR next_tip_id = 0x7F000000;

    // (project decision of 12-17): a form
    // laid out on a fixed design grid (the FM page) sets this at 50 %, where the pixel font is taller than half the design font, to
    // the scale at which its rows fit the measured text (fm_layout_scale); 0 = the Application scale. Fonts stay the context's.
    int layout_scale = 0;
    int px(int v) const { return layout_scale > 0 ? MulDiv(v, ctx->dpi() * layout_scale, 96 * 100) : ctx->px(v); }
    HWND host() const { return parent ? parent : hwnd; }
    // gives `control` (and its `label`, when given) the tooltip `text`; calling it again changes the text. Works while the
    // control is greyed too (a greyed control passes the mouse to its parent, where a second tool covers its place).
    void tip(HWND control, const std::wstring& text, HWND label = nullptr);
    HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int* id_out = nullptr, DWORD ex = 0);
    HWND label(const wchar_t* text, int x, int y, int w, int h = 18, DWORD style = 0) { return make(L"STATIC", text, style, x, y, w, h); }
    HWND button(const wchar_t* text, int x, int y, int w, std::function<void()> fn, int h = 26);
    HWND check(const wchar_t* text, int x, int y, int w, bool on, std::function<void(bool)> fn);
    HWND combo(const std::vector<std::wstring>& items, int selected, int x, int y, int w, std::function<void(int)> fn);
    HWND slider(int lo, int hi, int value, int x, int y, int w, std::function<void(int)> fn);
    // a scrub-or-type field (drag to scrub, click to type, double-click / F4 for the list of common values). `to_text` / `from_text`
    // (optional) give it plain digits or milliseconds. `fn` runs when the value changes by scrubbing, typing or a pick (not by scrub_field_set_value).
    HWND scrub(int64_t value, int64_t lo, int64_t hi, int x, int y, int w, int h, bool log_scrub, std::function<void(int64_t)> fn,
               std::function<ui::CommonList()> common = nullptr, std::function<std::wstring(int64_t)> to_text = nullptr,
               std::function<bool(const std::wstring&, int64_t&)> from_text = nullptr);
    // the Sound buffer as a scrub-or-type box in milliseconds with the list of common values (those below
    // `advanced_below` marked "(advanced)"). `apply` restarts the sound, so it runs once when a drag ends, or on a typed,
    // picked or arrow-key value: never at each step of a drag. `current` reads the setting in force (the box follows it, see
    // `follows`); `apply` returns false when the sound output did not restart, so the same value can be chosen again.
    // `names` (optional): values that are always listed and carry a name beside the number ("80 ms, Larger").
    HWND ms_box(std::function<int()> current, int lo, int hi, int def, int advanced_below, int x, int y, int w, std::function<bool(int)> apply,
                std::vector<std::pair<int, const char*>> names = {});
    std::vector<std::function<void()>> follows;                    // run at every page refresh: controls that follow their setting
};

// the event buffer settings of an integrated synth (size, when full, which thread, OmniMIDI's timing), the same
// words on every synth page. Adds the controls at `y` (design units, 524 wide from x = 14) and moves `y` below them. `get` reads
// the synth's settings, `set` applies and saves them (at once, also while playing).
// `keep_block_row` adds the tick box "Keep each audio block on time" (the built-in synthesizer's pages only).
// `compact` (the Sonivox page): 380 design units wide from x = 0, the explanations and short notes as tooltips instead of
// text, the lists as wide as their longest entry. The private BASSMIDI window keeps the wide layout.
// (project decision of 12-13): `late_drop_row` (the built-in synthesizer's pages, whose synth uses late_drop_ms; BASSMIDI does
// not): while a Drop choice is chosen the "Lateness limit" shows in the Wait limit's place instead of a greyed Wait limit.
void add_event_buffer_controls(SynthForm& f, int& y, std::function<output::EventBufferSettings()> get,
    std::function<void(const output::EventBufferSettings&)> set, bool keep_block_row = false, bool compact = false, bool late_drop_row = false);
// moves the tooltips' second tools (see SynthForm::tip) to their controls' places after a layout or a scroll.
void synth_form_update_tips(SynthForm& f);
// The height add_event_buffer_controls takes (design units), for sizing a form.
int event_buffer_controls_height(ui::UiContext* ctx, bool keep_block_row = false);

// a small window that stays open beside the player (not modal) built from a SynthForm, such as the MIDI In window. The form
// must outlive its window. `tool_form_keyboard(hwnd, true)` lets Tab, Space, Enter and Esc work in it as in a dialog (keyboard messages
// only; see synth_page_hook_takes_message); turn it off before the window is destroyed.
// (project decision): `hidden` makes the window without showing it, so its controls are not drawn one by one while they are made
// (and those of the other tabs drawn and then hidden); the caller shows it with back::show once it is built.
HWND tool_form_create(HWND owner, ui::UiContext* ctx, const wchar_t* title, int width, int height, SynthForm* form, bool hidden = false);
void tool_form_keyboard(HWND window, bool on);

// gives the form the inside size `width` x `height` (design units), but never taller than the work area of the screen it
// is on (the screen without the taskbar). Every control whose top lies above `footer_top` goes into a part that scrolls; the controls
// from `footer_top` down (the bottom buttons) stay pinned at the bottom, always visible. When everything fits there is no scroll bar
// and the form looks as before; when it does not, a vertical scroll bar appears (the form grows by its width) and the mouse wheel and
// moving with Tab scroll the content. A thin etched line marks the top of the pinned rows. The window is moved up as far as needed to stay inside the work area. Call it again with new
// sizes (Details shown or hidden); the form calls it again by itself when it is moved to another screen or the work area changes.
void synth_form_fit_screen(SynthForm& f, int width, int height, int footer_top);
// For the message loops of the synth windows: a wheel turn aimed at a closed list or a slider inside a scrolling form scrolls the form
// instead of changing that setting (returns true: the message is taken and handed on by posting).
bool synth_form_take_wheel(const MSG& m);
// After the dialog manager handled a key (Tab, arrows): the control that now has the keyboard focus is scrolled into view.
void synth_form_after_key(const SynthForm& f, const MSG& m);
// For the self-test: a hidden form taller than its screen gets a scroll bar with its bottom buttons inside the window, scrolls with the
// wheel and with the keyboard focus; a short form gets no scroll bar and keeps its size. False with the reason.
bool synth_form_selftest_fit(std::string& why);
// an ownerless and an owned form open on the main window's monitor (hard rule 8: never the primary one by default).
bool synth_form_selftest_placement(HWND main, std::string& why);
bool synth_page_selftest_window_place(HWND main, std::string& why);   // the Sonivox window opens on the main window's monitor
bool synth_page_selftest_explicit_fm_voices(std::string& why);   // --synth-set fm.s0400=32 is applied (not moved to the start value)
bool synth_page_selftest_answer_memo(std::string& why);   // row 3: a refill with the same count and another name at the same line changes the timer's answer

std::wstring synth_open_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter);
// which messages the open synth page lets the dialog manager see (keyboard messages only; a mouse or title-bar message must
// never be dispatched from inside the message hook). For the self-test.
bool synth_page_hook_takes_message(unsigned message);
// Dropped equals the sum of its parts; the meter counts limited blocks with the limiter on. False with the reason.
bool synth_page_selftest_figures(std::string& why);
bool synth_page_selftest_common_values(std::string& why);   //
bool synth_page_selftest_no_memory(std::string& why);       // the "not enough free memory" sentence stays until the size changes
bool synth_page_selftest_status_line(std::string& why);     // the status line reads the page's own figures
// opens the Sonivox page (hidden) and sizes it 560, 1000, 1240 and 424 design units wide: 1, 2, 3 and 1 columns of settings,
// no setting control overlaps another or leaves its column, the pinned rows stay inside the window. False with the reason.
bool synth_page_selftest_layout(std::string& why);
bool synth_page_selftest_message_rows(std::string& why);   // a long message at the bottom is shown whole, a short one gives the rows back
bool synth_page_selftest_fields(std::string& why);
bool synth_page_selftest_advanced(std::string& why);   // ADVANCED is closed at first, opens and closes the box, the state is saved and restored
// P21-386HANG5 (self-test): the result file that selftest_progress appends to (empty: none; the file is emptied here), and one line
// appended to it at once, so a crash still leaves every line written before it (the finished self-test rewrites the file whole).
void selftest_progress_file(const std::wstring& path);
void selftest_progress(const std::string& line);
// P21-386FRZ (self-test): a second file for short progress marks (--selftest-marks; in the VM batches A:\AUTO.TXT, which the host's
// 386auto.ps1 reads while the VM runs), appended to like selftest_progress but never emptied. Empty path: none.
void selftest_marks_file(const std::wstring& path);
void selftest_mark(const std::string& line);
// P21-386FRZ: after each self-test check: a mark 'selftest check N PASS|FAIL <words>' at most every 20 s (every FAIL at once), so the
// floppy is not written for each of the 660 checks.
void selftest_check_mark(bool ok, const std::string& what);
#ifdef MIDIBN_FM_OUTPUT
bool synth_page_selftest_fm(std::string& why);   // the FM window's controls reach the engine, are saved and reloaded, stay inside the window
#endif
std::wstring synth_widen(const std::string& utf8);
// a name from the shared word table (ui_words.def), widened; `suffix` is appended (for example L":").
inline std::wstring synth_word(app::UiWord id, const wchar_t* suffix = L"") { return synth_widen(app::ui_word(id)) + suffix; }
// A choice of the table, with the table's " (default)" after the table's default entry. `desktop_default` (when not -2) names the desktop's own
// default index where it differs from the table's (the table's default is the Android one); -1 marks none.
inline std::wstring synth_choice(app::UiWord id, size_t index, int desktop_default = -2) {
    const std::vector<std::string> c = app::ui_choices(id);
    const std::string t = index < c.size() ? c[index] : std::string();
    const int d = desktop_default == -2 ? app::ui_default_index(id) : desktop_default;
    return synth_widen(t + (d >= 0 && static_cast<size_t>(d) == index ? app::ui_word(app::UiWord::DefaultMark) : ""));
}

// while the player closes (its outputs close on another thread), the tool windows built on SynthForm (the synth
// pages, MIDI In, the FM window) skip their timers and display refreshes, so nothing reads the player or a synth that is closing.
void set_synth_forms_frozen(bool frozen);

} // namespace win32
namespace synths { class SonivoxWinOutput; }
namespace win32 {
// The player's Sonivox output (synth_page.cpp): the shared panel's host must name one; main_window.cpp's --report reads it.
// Declared here, not in the private private_synths_ui.h, so a public release tree (which leaves that header out) builds.
synths::SonivoxWinOutput& player_sonivox_output();
} // namespace win32
} // namespace midibn
