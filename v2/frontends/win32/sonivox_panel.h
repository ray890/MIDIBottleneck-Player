// the Sonivox window's reusable panel, shared by the player's "Built-in synth (Sonivox)" window (synth_page.cpp) and the
// MIDIBottleneck Synth app's window (v2/synths/win-synth/src/main.cpp). The panel owns the whole resizable window: the pinned header
// (meter, volume, Limiter), the scrolling groups laid out in 1, 2 or 3 columns (bank, VOICES, SOUND, QUEUE, EVENT BUFFER, ADVANCED),
// the status line, the figures (table or boxes, details), and the pinned footer. The program that shows it is the "host": it says where
// settings are saved, adds its own groups and footer buttons, and may give its own figures (the synth app's BASSMIDI mode).
//
// Design: internal design notes section 2; the host's how-to: internal design notes.
#pragma once
#include "synth_page.h"   // SynthForm (the panel's controls are made with it), synth_word / synth_choice
#include "midibn/app/synth_status_line.h"   // app::SynthStatusReading

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace synths { class SonivoxWinOutput; }
namespace win32 {

// ---- figures -------------------------------------------------------------------------------------------------------------------

// How one figure is drawn (the player's FigKind): Normal; Wide (the whole text on one line, no number column: the sound output line);
// Below1 / Below2 (the part after the number goes on the next one or two lines under the figure).
enum class PanelFigKind { Normal, Wide, Below1, Below2 };

// One figure's place in the panel, fixed while the window is open. `id` is the source's own number (0 .. count()-1, each once).
// `detail`: shown only with "Show details" (a grey line inside its group). `span`: boxes wide (of 3) in the boxes layout.
struct PanelFigureDef { int id = 0; bool detail = false; PanelFigKind kind = PanelFigKind::Normal; int span = 1; std::wstring tip; };   // tip: the figure's tooltip (L"" for none)

// A heading and its figures, in display order. `title` is shown as given (upper case, for example L"VOICES"); a group whose figures are
// all details shows only with "Show details". Groups flow into the settings' columns after the settings groups, never split.
struct PanelFigureGroupDef { std::wstring title; std::vector<PanelFigureDef> figs; };

// The figure-row type: one figure's words at one refresh. The panel shows `name`, then `number` right-aligned in the number column, then
// `unit` (for example name L"Voices sounding", number L"12", unit L"of 64"). A Wide figure puts all of its text in `name`.
// `tone`: 0 normal, 1 warning (yellow), 2 a problem (red). `present` false: the figure is hidden (the BASSMIDI stage lacks it: never
// shown as zero, design section 2 "The figures").
struct PanelFigureRow { std::wstring name, number, unit; int tone = 0; bool present = true; };

// Where the figures come from. The panel calls groups() and count() once when it builds, read() on every refresh (the screen's rate while
// playing; keep it cheap), status() for the coloured status line above the figures, and reset() for "Reset counters".
class PanelFigureSource {
public:
    virtual ~PanelFigureSource() {}
    virtual const std::vector<PanelFigureGroupDef>& groups() const = 0;
    virtual int count() const = 0;                                  // ids run 0 .. count()-1
    // Fills rows[0 .. count()-1] (the vector is already that size). `half`: -1 every figure; 0 or 1 only that half may be refreshed
    // (the half-statistics step; a source may ignore it and fill all).
    virtual void read(std::vector<PanelFigureRow>& rows, int half) = 0;
    // The status line's reading (busy / too slow / sound gaps / output stopped); the panel shows it only while host.sending() is true.
    virtual app::SynthStatusReading status() = 0;
    virtual void reset() {}                                         // "Reset counters" (the meter's counts are reset by the panel)
};

// The player's own figures for the Sonivox engine (the panel's default source). `programs`: the figure the player calls "Player waited"
// reads "Programs waited" (the synth app).
std::unique_ptr<PanelFigureSource> make_sonivox_figure_source(synths::SonivoxWinOutput& out, bool programs = false);

// ---- extra groups and footer buttons -------------------------------------------------------------------------------------------

// A host's own settings group. `build` makes the group's controls with `f` (f.label, f.button, f.check, f.combo, f.scrub, f.tip; they go
// into the scrolling part) at x from 0, 380 design units wide, starting at `y` = 0, and returns the group's height (design units).
// Controls given to `stretch` become as wide as the column (lists: `drop` = the drop-down height, design units). The panel places the
// group in a column like its own; `visible` (when set) is asked at every layout: false hides the whole group (the synth app's mode
// switch, design "The mode switch"); call SonivoxPanel::relayout() after it changes.
struct PanelGroup {
    std::wstring heading;                                           // bold heading at the group's top (L"" for none, as the bank group)
    std::function<int(SynthForm& f, int y, const std::function<void(HWND, int drop)>& stretch)> build;
    std::function<bool()> visible;
};

struct PanelFooterButton {
    std::wstring text;
    int width = 110;                                                // design units
    std::function<void()> click;
    std::wstring tip;                                               // tooltip (L"" for none)
};

// ---- the host -----------------------------------------------------------------------------------------------------------------

class SonivoxPanelHost {
public:
    virtual ~SonivoxPanelHost() {}
    virtual synths::SonivoxWinOutput& output() = 0;                 // the engine whose settings the Sonivox groups change
    virtual void save() = 0;                                        // writes the settings (after every change)
    virtual const std::wstring& settings_file() const = 0;          // the ini file the panel reads and writes its own keys in
    // The prefix of the panel's own keys in that file (window_x/_y/_w/_h, figures_boxes, advanced_open). The player: "sonivox.".
    virtual std::string key_prefix() const { return "sonivox."; }
    virtual std::wstring title() const = 0;                         // the window's title
    // The panel's last-message line (bottom) changed; a host may log or mirror it. The panel shows it itself.
    virtual void status_message(const std::wstring& text) { (void)text; }
    // The status line above the figures shows only while this is true (the player: the song plays; the synth app: a program sends).
    virtual bool sending() const = 0;

    // Pinned top, above the meter (the synth app's "Sound engine:" switch). Make controls with `f` (they are the form's own, not the
    // scrolling part's) at y from 0, 380 wide, and return the height (design units); 0 (the default) adds nothing.
    virtual int build_header_top(SynthForm& f) { (void)f; return 0; }
    // asked at every layout: the pinned top's height now (pixels), its text sized for a row `width` pixels wide; -1 (the
    // default): the height build_header_top gave. The host calls relayout() when its text needs another height.
    virtual int fit_header_top(SynthForm& f, int width) { (void)f; (void)width; return -1; }
    // Groups placed before the bank group, and after EVENT BUFFER (before ADVANCED), in the order given.
    virtual std::vector<PanelGroup> groups_before() { return {}; }
    virtual std::vector<PanelGroup> groups_after() { return {}; }
    // Extra footer buttons, after "Reset all settings..." and before the help / about buttons the host adds here too.
    virtual std::vector<PanelFooterButton> footer_buttons() { return {}; }
    // false: the Sonivox groups (bank, VOICES, SOUND, QUEUE, EVENT BUFFER, ADVANCED) and the meter's Sonivox readings are hidden (the
    // synth app's BASSMIDI mode shows its own groups through groups_before/after instead). Asked at every layout.
    virtual bool sonivox_groups_visible() const { return true; }
    // true: ADVANCED also holds "Voice cutting" (a choice of four). The player says true; the MIDIBottleneck
    // Synth's window keeps its own rows ("player first"), so the default is false.
    virtual bool show_steal_rule() const { return false; }
    // false while output() is not the MIDI output in use (the player: another output is chosen in its output
    // list); the window greys its settings and says "Not in use". Asked at every refresh; true (the default): always in use.
    virtual bool in_use() const { return true; }
    // The sentence shown while in_use() is false (under 200 characters).
    virtual std::wstring not_in_use_text() const { return L"Not in use: the MIDI output is not the built-in synth (Sonivox). Choose \"Built-in synth (Sonivox)\" as the MIDI output to use these settings."; }
    // The figures. nullptr (the default): the player's Sonivox figures. The source must live as long as the window.
    virtual PanelFigureSource* figures() { return nullptr; }
    // "Stop all sound" in the footer: true = the host did it (the synth app's BASSMIDI mode); false (the default) = the Sonivox output does it.
    virtual bool stop_all_sound() { return false; }
    // "Reset all settings..." in the footer. own_reset() false (the default): the Sonivox output resets, with the box
    // text and note of the panel. true (the synth app's BASSMIDI mode): the box text and the note under the button are the host's, and
    // reset_own_settings() puts the host's own settings back to their starting values (false and `err` filled when its sound could not restart).
    virtual bool own_reset() const { return false; }
    virtual std::wstring reset_box_text() const { return L""; }
    virtual std::wstring reset_note() const { return L""; }
    virtual bool reset_own_settings(std::string& err) { (void)err; return true; }
    // The window was closed by its X (the panel destroys itself after this returns). The player forgets the page; the synth app quits.
    virtual void closed() {}
    // the page window is about to be destroyed (its X, or the rebuild after "Reset all settings..."). A host that
    // re-makes its own controls from the old ones takes them out of the page here; the default (the player) does nothing.
    virtual void page_closing() {}
    // false hides the footer's "Close" button (the synth app has none); the default (the player) shows it.
    virtual bool show_close_button() const { return true; }

    // ---- added by an earlier change (for the synth app's BASSMIDI mode; the defaults keep the Sonivox output, as in the player) ----
    // The pinned header's meter, volume slider (0 .. 200 %) and Limiter. own_header() false (the default): they read and change
    // output() as before and the five below are not called. true: the panel reads meter() at every refresh and the slider and box
    // call these instead (the meter's CLIP/LIMIT light counts `clips`: limited blocks with the limiter on, clipped buffers with it off).
    struct MeterReading { double level_db = -96.0, peak_db = -96.0; uint64_t clips = 0; bool moving = false; };   // moving: the host's figures are changing (messages arriving, voices sounding), so the page follows the display pacer
    virtual bool own_header() const { return false; }
    virtual MeterReading meter() { return MeterReading(); }
    virtual int volume_percent() const { return 100; }
    virtual void set_volume_percent(int percent) { (void)percent; }
    virtual bool limiter_on() const { return false; }
    virtual void set_limiter_on(bool on) { (void)on; }
    // Rows added at the end of the Sonivox EVENT BUFFER group (the synth app's "When full" choice "Drop newest events, answer not
    // ready"). Same rules as PanelGroup::build: controls made with `f` at x from 0, 380 wide, from `y` (design units, the group's
    // own coordinates); return the height added (0, the default: nothing).
    virtual int build_event_buffer_extra(SynthForm& f, int y, const std::function<void(HWND, int drop)>& stretch)
    { (void)f; (void)y; (void)stretch; return 0; }

    // ---- added by an earlier change-B2b (the synth app: "Advanced..." and the installed copy's "Uninstall..." / "Repair..." inside
    // ADVANCED, closed by default; project decision "MIDIBottleneck Synth: install buttons"). The default (none) keeps the player's ADVANCED. ----
    // Rows added to the panel's ADVANCED group under "Keep up under heavy load", shown only while ADVANCED is open. Each row is made
    // like PanelGroup::build (controls with `f` at x from 0, 380 wide, from `y`; return its height) and is shown while `visible` (empty:
    // always) says so, asked at every layout; a hidden row (and "Keep up under heavy load" while sonivox_groups_visible() is false)
    // leaves no gap. ADVANCED is shown while sonivox_groups_visible() is true or one of these rows is visible.
    struct AdvancedRow {
        std::function<int(SynthForm& f, int y, const std::function<void(HWND, int drop)>& stretch)> build;
        std::function<bool()> visible;
    };
    virtual std::vector<AdvancedRow> advanced_rows() { return {}; }

    // ---- added by an earlier change (the private player's integrated BASSMIDI window; the defaults keep everyone else's window) ----
    // false: no Limiter box in the pinned header (that engine has no limiter); false: no "Reset all settings..." in the footer.
    virtual bool show_limiter() const { return true; }
    virtual bool show_reset_button() const { return true; }

    // ---- added by an earlier change: a soundfont dropped on the window ----
    // The file types the window's own "Open soundfont..." lists (soundfont_drop.h: small letters, a space before and after each).
    virtual std::wstring soundfont_types() const { return L" dls sf2 sfz "; }
    // true: the host did what its own button does with this file (nothing while that button is greyed); false (the default): the panel
    // opens it as the Sonivox sound bank.
    virtual bool open_soundfont(const std::wstring& path) { (void)path; return false; }
};

// The panel window. One per host; open() makes the window (hidden when `show` is false: the self-tests).
// P21-386DRAW: one --report line: what one refresh of a synth window costs, per refresh and in its parts (microseconds).
std::string synth_window_refresh_report();

class SonivoxPanel {
public:
    SonivoxPanel(SonivoxPanelHost& host, ui::UiContext* ctx);
    ~SonivoxPanel();
    bool open(HWND owner, bool show = true);
    // --position X,Y of a program: the next open() places the window there (top left, on the screen that holds the point), before it is shown.
    static void set_start_position(int x, int y);
    // false (a launch with --position or --no-settings): the window neither restores nor saves its remembered place, so it opens beside the main window.
    static void set_remember_place(bool on);
    // false (the synth app's --no-save): the window writes nothing into the settings file itself (its place, Compact view, ADVANCED).
    static void set_saving(bool on);
    // tests: every screen counts as having this much room for windows (a low screen without changing the PC's display settings).
    static void set_test_area(int width, int height);
    // at program exit, after the message loop: a bank load or restart the window started and whose end it never handled
    // (the window closed meanwhile) finishes here, and a bank that loaded is saved as the choice (call while the hosts are alive).
    static void finish_jobs();
    void close();
    HWND window() const;
    void refresh(int half = -1);                                    // figures and meter now (the player's live update calls it)
    void relayout();                                                // after a host group's visibility or the figure source changed
    void set_status(const std::wstring& text);                      // the last-message line
    void reset_counters();
    SynthForm& form();
    int columns() const;                                            // -B2b: the settings' columns at the last layout
    struct Impl;
private:
    std::unique_ptr<Impl> impl_;
};

} // namespace win32
} // namespace midibn
