// the Sonivox window's panel (sonivox_panel.h), moved from synth_page.cpp. The player's "Built-in synth (Sonivox)"
// window and the MIDIBottleneck Synth app's window are this panel with their own host (SonivoxPanelHost). One panel window per program.
#include "sonivox_panel.h"
#include "stay_in_back.h"   //
#include "sonivox_panel_internal.h"
#include "synth_form_internal.h"   // the form helpers (synth_form.cpp)

#include "soundfont_drop.h"
#include "controls.h"        // the list of common values of a number box
#include "choice_box.h"      // drop-down lists whose closed box shows no "(default)"
#include "wide_list.h"
#include "combo_hover_test.h"   // the self-test's pointer over an open list
#include "live_pages.h"   // the panel's refresh follows the display while the main live update is not running (under the shared drawing rule)
#include "settings_file.h"
#include "midibn/app/extreme_values.h"   // the four rules for a value set to something extreme
#include "midibn/app/ui_mappings.h"   // log_scrub_value
#include "sonivox_win_output.h"
#include "settings_file_lock.h"
#include "synth_status_widget.h"   // the status line (decision 12)

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>

#include "vlabels.h"   // last include (it redirects window calls for labels the view draws itself)

#ifdef MIDIBN_WIN98_BUILD
extern "C" void w98_log_file(const char* suffix, const char* text, bool truncate);   // w98_crash_log.cpp (trial 13 opening times)
#endif

namespace midibn {
namespace win32 {
namespace { std::wstring g_after_rebuild; }   // UISYN3: the message a rebuilt page shows (a reset whose sound output could not restart)
namespace { int g_rebuild_w = 0, g_rebuild_h = 0; }   // the old window's size for a rebuild's new window (open_page)
using sfi::DrawnCtl; using sfi::kViewClass; using sfi::kBarMinDb; using sfi::kWarning; using sfi::kBad; using sfi::create_form_window;
using sfi::register_view_class; using sfi::register_drawn_class; using sfi::child_rect; using sfi::blend; using sfi::bar_colour; using sfi::db_text;
using sfi::count_field; using sfi::widen_ascii; using sfi::narrow_ascii; using sfi::kNoMemorySentence; using sfi::register_form_class;
namespace {
bool g_remember_place = true;   // (SonivoxPanel::set_remember_place)
bool g_panel_saves = true;      // (SonivoxPanel::set_saving)
RECT g_test_area = {};          // a made-up size of every screen's work area (SonivoxPanel::set_test_area); empty: the real one
bool screen_info(HMONITOR m, MONITORINFO& mi)
{
    if (!GetMonitorInfoW(m, &mi)) return false;
    if (!IsRectEmpty(&g_test_area)) {
        mi.rcWork.right = mi.rcWork.left + (g_test_area.right - g_test_area.left);
        mi.rcWork.bottom = mi.rcWork.top + (g_test_area.bottom - g_test_area.top);
    }
    return true;
}

using synths::IniFile;
using synths::SonivoxWinOutput;

std::wstring widen(const std::string& s) { return synth_widen(s); }

// The host of the open panel (set by SonivoxPanel's constructor) and the self-tests' view of the player.
SonivoxPanelHost* g_host = nullptr;
SonivoxPanelHost& host() { return *g_host; }
std::string key(const char* k) { return host().key_prefix() + k; }
struct HostView { SonivoxWinOutput& sonivox; const std::wstring& ini_path; };
HostView host_view() { return HostView{ host().output(), host().settings_file() }; }
std::function<PanelTestEnv()> g_test_env;
PanelTestEnv panel_test_env() { return g_test_env(); }

} // namespace

// ------------------------------------------------------------------------------------------------ the Sonivox page

namespace {

const int kVoiceValues[] = { 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65535 };   // up to 65,535
const int kVoiceExtreme = static_cast<int>(app::kExtremePcVoicesAbove);     // above this the value is shown in the warning colour (16,384; the rule is in extreme_values.h)

// the colour of one hovered or selected row of the voice list (the highlight is blue, so an extreme row is drawn in the
// highlight text, white: the orange on blue is hard to read, and the words "(extreme)" already say it) and of a row that is not.
COLORREF voice_row_text(int voices, bool highlighted)
{
    if (highlighted) return GetSysColor(COLOR_HIGHLIGHTTEXT);
    return app::is_extreme(app::ExtremeBox::PcVoiceLimit, voices) ? kWarning : GetSysColor(COLOR_WINDOWTEXT);
}

const int kDelayValues[] = { 0, 10, 20, 30, 50, 80, 120, 200 };

class SonivoxFigures;   // (below)

struct Page {
    SynthForm f;
    HWND vol_slider = nullptr;
    HWND bank = nullptr, status = nullptr, gm_button = nullptr, gm_note = nullptr, recent = nullptr, vol_value = nullptr;
    HWND focus_back = nullptr;   // the greyed control that had the keyboard
    HWND builtin_button = nullptr, open_button = nullptr;   // greyed with gm_button and recent while a bank loads
    HWND reset_button = nullptr;   // "Reset all settings...", greyed with the bank controls and the two speed boxes meanwhile
    HWND voice_combo = nullptr, key_field = nullptr, voice_note = nullptr, amount_label = nullptr, amount = nullptr, buffer = nullptr;   // buffer:
    HWND level_label = nullptr, peak_label = nullptr, clipped_label = nullptr, bar = nullptr, clip = nullptr;
    // the pinned header (form children), the groups of the scrolling part (view children) and the pinned footer.
    HWND vol_label = nullptr, limiter = nullptr, hdr_divider = nullptr;
    struct LItem { HWND h; RECT r; bool stretch; int h_px; bool was_visible = true; };   // r: pixels, relative to the group's corner; stretch: as wide as the column (h_px: its height)
    struct LGroup { std::vector<LItem> items; int h = 0, h2 = 0; std::function<bool()> visible; bool shown = true; };   // visible: empty = always   // design units; h2: the height with Details shown (statistics)
    std::vector<LGroup> groups;                    // bank, VOICES, SOUND, QUEUE, EVENT BUFFER, ADVANCED, then the statistics (last)
    std::map<HWND, int> stretching;                // while building: controls that stretch (value: a list's drop-down height, design units)
    struct FootItem { HWND h; int w; bool is_label; };
    std::vector<FootItem> foot;
    int voice_group = 1, voice_row_h = 28, voice_extra_h = 0;   // design units
    bool voice_extreme = false, ready = false, in_layout = false;
    bool screen_changed = false;                   // while the window was maximised or minimised: made to fit when it is restored
    bool header_scrolls = false;                   // on a low screen the header is at the top of the scrolling part (scroll_header)
    int columns = 1;                               // columns in use (the layout self-test reads it)
    std::vector<int> group_col;                    // the column of each settings group at the last layout; col_x0 / col_pitch / col_w: where the columns are (pixels)
    int col_x0 = 0, col_pitch = 0, col_w = 0;
    // the statistics as labelled groups, one label per figure (only figures that change are redrawn); the Details
    // column opens to the right of the figures and the window grows by its width only while it is shown.
    // each figure is three labels (name, number, unit) and, in the boxes layout, a frame; the figures are in groups that
    // flow into the settings' columns. `boxes`: layout B (Android-style boxes), remembered in the settings file; default A (a table).
    struct Fig { HWND name = nullptr, num = nullptr, unit = nullptr, frame = nullptr; int kind = 0; bool detail = false; int span = 1; int name_px = 0; int lines = 0, note_w = 0; bool present = true; };
    struct FGroup { std::wstring title; HWND head = nullptr, line = nullptr; std::vector<int> ids; int name_px = 0; };
    std::vector<HWND> cells;                       // by StatCell: the figure's name label (the status line's rings run from it to its unit)
    std::vector<Fig> figs;                         // by StatCell
    std::vector<FGroup> fgroups;
    int num_px = 0;                                // the table's number column (pixels)
    bool boxes = false;
    int applied_boxes = -1;                        // the layout the labels' fonts and alignment were last set for
    HWND details_button = nullptr, boxes_check = nullptr, reset_note = nullptr;
    std::wstring status_text;   // the message at the bottom and the rows it has (0: not placed yet)
    int status_rows = -1;   // -1: not laid out yet
    std::wstring note_shown;    // the synth's note last put in that line; note_again: it is due again (reopened, in use again, a new bank)
    bool note_again = false;
    HWND adv_button = nullptr, adv_check = nullptr;   // the ADVANCED fold control (a flat button) and the box it holds
    HWND fast_release = nullptr;   // the "Faster release fade" box of the PERFORMANCE group
    HWND auto_buffer = nullptr;    // "Automatic" beside the Sound buffer
    HWND auto_voices = nullptr;    // the VOICES group's "Automatic voice limit" box
    HWND even_catchup = nullptr;   // the SOUND group's "Catch up evenly when behind" box (provisional name)
    HWND speed_mono = nullptr;     // the SOUND group's "Mono (faster)" box (provisional name)
    HWND speed_16k = nullptr;      // the SOUND group's "16,000 Hz (faster, duller)" box (provisional name)
    HWND cheap_steal = nullptr;    // ADVANCED's "Cheaper voice cutting when behind" box
    HWND wait_block = nullptr;     // ADVANCED's "Per-block time limit in Wait" box
    HWND steal_combo = nullptr;    // ADVANCED's "Voice cutting" choice (where SonivoxPanelHost::show_steal_rule says: the player and the Synth), and its Reset
    HWND steal_reset = nullptr;
    bool unused_on = false;        // greyed as "Not in use" (apply_in_use), and the controls it greyed
    std::vector<HWND> unused_greyed;
    bool advanced_open = false;                       // remembered as sonivox.advanced_open (not a setting: Reset all leaves it)
    size_t adv_group = 0;
    // -B2b: ADVANCED's rows (0: "Keep up under heavy load", then the host's advanced_rows()): top and height (design units,
    // the group's own coordinates) and the shown-now rule (empty: always); adv_row_of: the row of each of their controls
    struct AdvRow { int top = 0, h = 0; std::function<bool()> visible; };
    std::vector<AdvRow> adv_rows;
    std::map<HWND, size_t> adv_row_of;
    bool details_open = false;
    bool details_built = false;                    // the Details figures' labels exist (build_detail_figures)
    int fig_row_h = 0;                             // the figure labels' height (design units), for build_detail_figures
    // the panel is refreshed by the main window's live update (the screen's rate, every adaptive step); while that is not
    // running but the synth is (MIDI In while stopped) it follows the display pacer itself; when nothing runs a 500 ms timer only looks.
    DWORD last_main_refresh = 0;
    // the pacer is followed only while something moves (MIDI arrives, notes sound, the meter is above its floor) and
    // for one second after; otherwise the 500 ms timer refreshes (an open synth after Stop costs next to nothing).
    bool host_moving = false;                      // the host's own meter said the figures are changing (own_header hosts)
    DWORD last_active = 0;                         // GetTickCount of the last refresh that saw movement (0: none yet)
    uint64_t last_in = 0;                          // messages received at the last look
    bool limiter_shown = false;
    int clip_drawn = -1;                           // the CLIP/LIMIT box's last drawn state
    int bar_drawn = -1, mark_drawn = -1;           // the meter's last drawn fill and peak mark (pixels)
    HWND evbuf_size = nullptr, evbuf_hint = nullptr, evbuf_full = nullptr;
    HWND queue_size = nullptr, queue_line = nullptr, queue_apply = nullptr;   // the synth queue size box and the size in force
    DrawnCtl bar_ctl, clip_ctl;
    SonivoxWinOutput::Live live;
    int voice_sel = 0;
    std::vector<std::wstring> recent_paths;
    HHOOK hook = nullptr;
    // the CLIP light as on Linux and Android: bright on the refresh in which the count of clipped buffers grew, a lighter red
    // for one second after, and the red outline while the count is above 0. A tap (or "Reset counters") clears it.
    DWORD bright_until = 0;
    uint64_t last_clipped = 0;
    SynthStatusBand band;                          // the status line above the statistics
    // the host's pinned top (above the meter; its controls at their build places), the figure source and its rows
    std::vector<LItem> top_items;
    int top_h = 0;                                 // design units
    std::unique_ptr<PanelFigureSource> own_src;    // the panel's own Sonivox figures (when the host gives none: the player)
    PanelFigureSource* src = nullptr;
    SonivoxFigures* sv_src = nullptr;              // src when it is the panel's own (the status line's rings point at its figures)
    std::vector<PanelFigureRow> rows;
    bool own_shown = false;                        // host().own_header() at the last refresh
};

std::unique_ptr<Page> g_page;
int g_status_test = 0;   // test option --status-line-test (SynthUi::set_status_test)
HHOOK g_hook = nullptr;
HWND g_page_window = nullptr;

// only keyboard messages go to the dialog manager. IsDialogMessage does not only translate keys: for every other
// message that belongs to the window it dispatches the message itself, from inside this hook. A click on the title bar or the X
// button (WM_NCLBUTTONDOWN) then ran Windows' own move / button-tracking loop inside the hook, where the mouse messages that
// would end the loop were swallowed (the hook turned them into WM_NULL after dispatching them): the window kept the mouse
// captured and looked hung until a key (Esc) ended the loop. Mouse, timer, paint and non-client messages are left alone.
bool is_dialog_keyboard_message(UINT message)
{
    return message >= WM_KEYFIRST && message <= WM_KEYLAST;   // WM_KEYDOWN .. WM_SYSDEADCHAR
}

// Enter and Esc. The page is a plain window, not a dialog box, so for any control that does not ask for the key (a typed
// box, a list, a tick box) IsDialogMessage turned Enter into IDOK and Esc into IDCANCEL: the window closed, and in the Synth app, where
// this window is the program, the program ended. Returns true when the key is dealt with here. Nothing here is translated into a
// character, so no control gets one it refuses (that would sound Windows' default sound).
bool take_enter_escape(const MSG& m)
{
    if (m.message != WM_KEYDOWN || (m.wParam != VK_RETURN && m.wParam != VK_ESCAPE && m.wParam != VK_CANCEL)) return false;
    const LRESULT wants = SendMessageW(m.hwnd, WM_GETDLGCODE, m.wParam, reinterpret_cast<LPARAM>(&m));
    wchar_t cls[16] = {};
    GetClassNameW(m.hwnd, cls, 16);
    // the control's own key (a scrub-or-type field; an open drop-down list)
    if ((wants & DLGC_WANTMESSAGE) || (lstrcmpiW(cls, L"ComboBox") == 0 && SendMessageW(m.hwnd, CB_GETDROPPEDSTATE, 0, 0))) {
        SendMessageW(m.hwnd, m.message, m.wParam, m.lParam);
        return true;
    }
    if (m.wParam == VK_RETURN) {
        // a push button is pressed: the dialog manager, without a dialog box's default button, would send IDOK for it too. Posted, so that
        // what the button opens does not run inside this hook
        if (wants & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON)) {
            PostMessageW(m.hwnd, BM_CLICK, 0, 0);
            return true;
        }
        // a typed box: its number counts as soon as it stands there (EN_CHANGE), so Enter only has to leave the window open
        if (lstrcmpiW(cls, L"Edit") == 0 && !(GetWindowLongPtrW(m.hwnd, GWL_STYLE) & ES_READONLY)) return true;
    }
    return g_host && !g_host->show_close_button();   // the Synth app's main window is never closed by Enter or Esc; a dialog still is
}

// an open menu (a box's list of common values) takes its own keys
bool in_menu()
{
    GUITHREADINFO g = { sizeof(g) };
    return GetGUIThreadInfo(GetCurrentThreadId(), &g) && (g.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) != 0;
}

LRESULT CALLBACK page_hook(int code, WPARAM w, LPARAM l)
{
    if (code >= 0 && w == PM_REMOVE && g_page_window) {
        MSG* m = reinterpret_cast<MSG*>(l);
        if (m->message == WM_MOUSEWHEEL && IsChild(g_page_window, m->hwnd)) {
            if (synth_form_take_wheel(*m)) m->message = WM_NULL;   // handed on (posted) to the scrolling part
        } else if (is_dialog_keyboard_message(m->message) && (m->hwnd == g_page_window || IsChild(g_page_window, m->hwnd)) && !in_menu()) {
            if (take_enter_escape(*m)) {
                m->message = WM_NULL;
            } else if (IsDialogMessageW(g_page_window, m)) {
                if (g_page) synth_form_after_key(g_page->f, *m);   // Tab to a control scrolls it into view (posted)
                m->message = WM_NULL;
            }
        }
    }
    return CallNextHookEx(g_hook, code, w, l);
}

int status_rows_needed(Page& p, int w);   // (below)
void layout_page(Page& p);               // (below)
int text_px(HFONT font, const std::wstring& s);   // (below)
void set_status(Page& p, const std::wstring& t)
{
    SetWindowTextW(p.status, t.c_str());
    if (g_host) g_host->status_message(t);
    // a long message (which instruments of a big soundfont were left out, why a bank could not be loaded) gets the rows it
    // needs; it was cut off in its third row. Measured only when the words changed.
    if (t == p.status_text) return;
    p.status_text = t;
    RECT r = {};
    GetWindowRect(p.status, &r);
    if (p.status_rows >= 0 && !p.in_layout && status_rows_needed(p, r.right - r.left) != p.status_rows) layout_page(p);
}

// P21-386DRAW: the same comparison without clearing the 2,400-byte buffer first (on the 386 that alone was tens of microseconds per
// label, and a refresh compares well over a hundred labels): the text read is compared by its length and characters.
bool set_text_if_changed(HWND h, const std::wstring& t)
{
    wchar_t cur[1200];
    cur[0] = 0;
    const int n = GetWindowTextW(h, cur, 1199);
    if (n >= 0 && n < 1199 && static_cast<size_t>(n) == t.size() && wmemcmp(cur, t.data(), t.size()) == 0) return false;
    SetWindowTextW(h, t.c_str());
    return true;
}

// P21-386DRAW: what one refresh of a synth window (the Sonivox page, the FM window) costs, in its parts: performance-counter ticks,
// summed (--report, and the FM self-test's live-pages message). head: the engine's figures and the meter; read: the figure source's
// texts; figures: setting the figure labels; tail: the status line and the setting boxes.
struct PanelRefreshMeter { int64_t n = 0, head = 0, read = 0, figures = 0, tail = 0, worst = 0; };
PanelRefreshMeter g_panel_meter;
int64_t panel_qpc() { LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart; }

// the statistics, one label per figure, in Android's groups and words (VOICES, LOAD, QUEUE, NOT PLAYED, then the sound
// output; the rarely needed figures in Details). Each row: a group title (or none) and up to four figures with their widths (design units).
enum StatCell {
    V_SOUNDING, V_MOST, V_STOLEN, L_RENDER, L_LONGEST, L_LATEBUF, L_LATEAUDIO, L_LATEMIDI, L_LATENESS, L_SHED, L_ERRORS,
    Q_DROPPED, Q_SYNTHQ, Q_EVBUF, Q_WAITED, N_START, N_BANK, N_VAR, N_SOUND, S_OUT, S_BUF, S_DELAY, kMainCells,
    D_NEWEST = kMainCells, D_OLDEST, D_WAITLIMIT, D_OTHER, D_NOOUT, D_STOPPED, D_QFULL, D_QOLDEST, D_QLATE, D_RELSTOP,
    D_KEPT, D_RECEIVED, D_GIVEN, D_DISCARDED, D_AVG, D_PARSE, D_MIX, D_CLIPSAMP, D_HIGHCLIP, D_LIMITED, D_QNOW, D_QMOST, D_RATE, kCells
};
// (review F1): the group titles and the figure names come from the shared word table (Android's names). The longer
// names need other widths (measured in Segoe UI 9 pt, the widest likely value): "Slow blocks 1,234 of 1,234,567" 158, "Late messages
// 12,345 (worst 123.4 ms)" 202, "Slowest block 1,234 %" 116, "Sound gaps 12,345" 99, "Notes stolen 123,456" 109, "No sound output
// 12,345" 128. So Sound gaps moved up beside Slowest block, and Late messages has the rest of its row; the page keeps its height.
enum StatTitle { T_NONE, T_VOICES, T_LOAD, T_QUEUE, T_NOT_PLAYED, T_SOUND_OUT, T_MORE, T_EVENT_BUFFER, T_NOT_PLAYED_PARTS };
// the figures in groups, in the settings' order (design 11-20). FK_WIDE: the whole text in one line (the sound output);
// FK_BELOW1 / FK_BELOW2: the part after the number goes on the next line(s) under the figure. `span`: how many boxes wide an FK_NORMAL
// figure is in the boxes layout: 2 where the widest text does not fit one box; the other kinds take one. Detail figures show with "Show details", as grey lines inside their group (the group MORE only then).
enum FigKind { FK_NORMAL, FK_WIDE, FK_BELOW1, FK_BELOW2 };
struct FigDef { int id; bool detail; FigKind kind; int span; };
struct FigGroupDef { StatTitle title; std::vector<FigDef> figs; };
const std::vector<FigGroupDef>& fig_groups()
{
    static const std::vector<FigGroupDef> g = {
        { T_VOICES, { { V_SOUNDING, false, FK_NORMAL, 1 }, { V_MOST, false, FK_NORMAL, 1 }, { V_STOLEN, false, FK_NORMAL, 1 } } },
        { T_SOUND_OUT, { { S_OUT, false, FK_WIDE, 3 }, { S_BUF, false, FK_NORMAL, 1 }, { S_DELAY, false, FK_NORMAL, 1 },
                         { D_RATE, true, FK_NORMAL, 1 }, { D_CLIPSAMP, true, FK_NORMAL, 1 }, { D_HIGHCLIP, true, FK_NORMAL, 1 }, { D_LIMITED, true, FK_NORMAL, 1 } } },
        { T_QUEUE, { { Q_SYNTHQ, false, FK_NORMAL, 1 }, { D_QNOW, true, FK_NORMAL, 1 }, { D_QMOST, true, FK_NORMAL, 1 } } },
        { T_LOAD, { { L_RENDER, false, FK_NORMAL, 1 }, { L_LONGEST, false, FK_NORMAL, 1 }, { L_LATEBUF, false, FK_NORMAL, 1 }, { L_LATEAUDIO, false, FK_NORMAL, 1 },
                    { L_LATEMIDI, false, FK_NORMAL, 2 }, { L_LATENESS, false, FK_NORMAL, 1 }, { L_SHED, false, FK_NORMAL, 1 }, { L_ERRORS, false, FK_NORMAL, 1 },
                    { D_AVG, true, FK_NORMAL, 1 }, { D_PARSE, true, FK_NORMAL, 1 }, { D_MIX, true, FK_NORMAL, 1 } } },
        { T_EVENT_BUFFER, { { Q_EVBUF, false, FK_NORMAL, 2 }, { Q_WAITED, false, FK_BELOW1, 3 }, { D_KEPT, true, FK_NORMAL, 1 }, { D_RELSTOP, true, FK_NORMAL, 1 } } },
        { T_NOT_PLAYED, { { Q_DROPPED, false, FK_BELOW2, 3 }, { N_START, false, FK_NORMAL, 1 }, { N_BANK, false, FK_NORMAL, 1 }, { N_VAR, false, FK_NORMAL, 1 }, { N_SOUND, false, FK_NORMAL, 1 } } },
        // (handoff answer 3): the parts that add up to Not played have their own heading, as on Android; shown with Show details only.
        { T_NOT_PLAYED_PARTS, {
                          { D_NEWEST, true, FK_NORMAL, 1 }, { D_OLDEST, true, FK_NORMAL, 1 }, { D_WAITLIMIT, true, FK_NORMAL, 1 }, { D_OTHER, true, FK_NORMAL, 1 },
                          { D_QFULL, true, FK_NORMAL, 1 }, { D_QOLDEST, true, FK_NORMAL, 1 }, { D_QLATE, true, FK_NORMAL, 1 },
                          { D_NOOUT, true, FK_NORMAL, 1 }, { D_STOPPED, true, FK_NORMAL, 1 } } },
        { T_MORE, { { D_RECEIVED, true, FK_NORMAL, 1 }, { D_GIVEN, true, FK_NORMAL, 1 }, { D_DISCARDED, true, FK_NORMAL, 1 } } },
    };
    return g;
}
// A group title's text (the table's group names; SOUND OUT and MORE are this page's own).
std::wstring stat_title(StatTitle t)
{
    switch (t) {
    case T_VOICES: return synth_word(app::UiWord::GroupVoices);
    case T_LOAD: return synth_word(app::UiWord::GroupLoad);
    case T_QUEUE: return synth_word(app::UiWord::GroupQueue);
    case T_NOT_PLAYED: return synth_word(app::UiWord::GroupNotPlayed);
    case T_NOT_PLAYED_PARTS: return synth_word(app::UiWord::GroupNotPlayedQueueParts);
    case T_SOUND_OUT: return L"SOUND OUT";
    case T_MORE: return L"MORE";
    case T_EVENT_BUFFER: return L"EVENT BUFFER";
    default: return std::wstring();
    }
}
// A part of Not played inside the NOT PLAYED heading: the table's name without its "Not played, " (the heading says it),
// first letter capital ("Not played, no sound output" -> "No sound output").
std::wstring not_played_part(app::UiWord id)
{
    std::wstring w = synth_word(id);
    const std::wstring head = synth_word(app::UiWord::NotPlayed, L", ");
    if (w.compare(0, head.size(), head) == 0) w.erase(0, head.size());
    if (!w.empty()) w[0] = static_cast<wchar_t>(towupper(w[0]));
    return w;
}

std::wstring bytes_text(uint64_t b)
{
    wchar_t t[64];
    if (b >= 1048576) swprintf_s(t, L"%.1f MB", b / 1048576.0);
    else if (b >= 1024) swprintf_s(t, L"%.1f KB", b / 1024.0);
    else swprintf_s(t, L"%llu bytes", static_cast<unsigned long long>(b));
    return t;
}

struct StatText { std::wstring text; int tone = 0; };   // tone: 0 normal, 1 warning (yellow), 2 a problem (red)

// Every figure's text and colour. `asked_ms` and `delay_ms` are the Sound buffer and Fixed delay settings.
void stat_texts(const SonivoxWinOutput::Live& l, uint64_t received, int asked_ms, int delay_ms, StatText* t)
{
    auto n = [](uint64_t v) { return widen(synths::format_count(v)); };
    auto ms = [](double v) { return widen(synths::format_ms(v)); };
    auto set = [&](int id, const std::wstring& s, bool bad = false) { t[id].text = s; t[id].tone = bad ? 2 : 0; };
    const android::SynthStats& s = l.s;
    const output::SynthEventBufferStats& e = l.event_buffer;
    const bool on = l.open;
    const std::wstring dash = L"-";
    auto v = [&](uint64_t x) { return on ? n(x) : dash; };
    wchar_t b[160];
    // with "Automatic voice limit" on, "of" stays the user's own limit and the lowered limit in force is shown beside it
    set(V_SOUNDING, synth_word(app::UiWord::Sounding, L" ") + (!on ? dash : !s.auto_voices_on || s.voice_limit >= s.user_voice_limit ?
        n(s.voices) + L" of " + n(s.voice_limit) : n(s.voices) + L" of " + n(s.user_voice_limit) + L" (limit now " + n(s.voice_limit) + L")"));
    set(V_MOST, synth_word(app::UiWord::MostAtOnce, L" ") + v(s.peak_voices));
    set(V_STOLEN, synth_word(app::UiWord::NotesStolen, L" ") + v(s.notes_stolen));
    if (on) swprintf_s(b, L" %.0f %% of the buffer", l.render_now_percent); else swprintf_s(b, L" -");
    set(L_RENDER, synth_word(app::UiWord::RenderTime) + b);
    t[L_RENDER].tone = !on ? 0 : l.render_worst_percent >= 100.0 ? 2 : (l.render_now_percent >= 60.0 ? 1 : 0);
    if (on) swprintf_s(b, L" %.0f %%", l.render_worst_percent); else swprintf_s(b, L" -");
    set(L_LONGEST, synth_word(app::UiWord::SlowestBlock) + b, on && l.render_worst_percent >= 100.0);
    set(L_LATEBUF, synth_word(app::UiWord::SlowBlocks, L" ") + (on ? n(s.slow_buffers) + L" of " + n(s.render_calls) : dash), on && s.slow_buffers > 0);
    set(L_LATEAUDIO, synth_word(app::UiWord::SoundGaps, L" ") + v(l.underruns), on && l.underruns > 0);
    set(L_LATEMIDI, synth_word(app::UiWord::LateMessages, L" ") + (!on ? dash : !s.timed_events ? std::wstring(L"not timed") :
        s.late_events > 0 ? n(s.late_events) + L" (worst " + ms(s.late_max_us / 1000.0) + L")" : std::wstring(L"0")), on && s.timed_events && s.late_events > 0);
    // how late the sound is now; an output that stopped plays nothing, so it has none
    set(L_LATENESS, synth_word(app::UiWord::Lateness, L" ") + (!on || l.ended ? dash : !s.timed_events ? std::wstring(L"not timed") :
        s.late_now_us > 0 ? ms(s.late_now_us / 1000.0) : std::wstring(L"0 ms")), on && !l.ended && s.timed_events && s.late_now_us > 0);
    set(L_SHED, synth_word(app::UiWord::CutShort, L" ") + v(s.voices_shed), on && s.voices_shed > 0);   // (red above 0, as on Android)
    set(L_ERRORS, L"Errors " + v(s.render_errors), on && s.render_errors > 0);
    std::wstring parts = L"event buffer " + n(l.dropped_evbuf) + L", synth queue " + n(l.dropped_queue);
    if (l.dropped_no_output > 0) parts += L", no sound output " + n(l.dropped_no_output);
    if (l.dropped_stopped > 0) parts += L", while stopped " + n(l.dropped_stopped);
    set(Q_DROPPED, synth_word(app::UiWord::NotPlayed, L" ") + (on ? n(l.dropped) + L"   (" + parts + L")" : dash), on && l.dropped > 0);
    if (on) swprintf_s(b, L"Synth queue %.0f %% full", l.queue_fill_percent); else swprintf_s(b, L"Synth queue -");
    set(Q_SYNTHQ, b);
    set(Q_EVBUF, synth_word(app::UiWord::EventBuffer, L" ") + (on ? n(e.fill) + L" of " + n(e.size) + L" (most " + n(e.peak_fill) + L")" : dash));
    set(Q_WAITED, on && e.waited == 0 ? L"Player never waited" : L"Player waited " + (!on ? dash :
        n(e.waited) + (e.waited == 1 ? L" time, total " : L" times, total ") + ms(e.wait_total_us / 1000.0) + L", longest " + ms(e.wait_max_us / 1000.0)));
    set(N_START, L"Not started " + v(s.notes_dropped), on && s.notes_dropped > 0);   // (red above 0, as on Android)
    set(N_BANK, L"Not in bank " + v(s.dls_missing));
    set(N_VAR, L"No variation " + v(s.bank_fallbacks));
    set(N_SOUND, L"No sound " + v(s.no_instrument), on && s.no_instrument > 0);
    // (the rate first: a long device name is cut short with "...", never the rate)
    set(S_OUT, on ? n(static_cast<uint64_t>(l.rate)) + L" Hz, " + (l.device.empty() ? std::wstring(L"default device") : widen(l.device)) : std::wstring(L"Not running"));   // P3-8: not a lone "-")
    // the sound buffer Windows really granted (the size asked is in the Sound buffer box above)
    set(S_BUF, L"Buffer in use " + (on && l.rate > 0 ? ms(1000.0 * l.ahead_frames / l.rate) : dash));
    (void)asked_ms;
    set(S_DELAY, synth_word(app::UiWord::FixedDelay, L" ") + (on ? ms(s.event_delay_us / 1000.0) : delay_ms == 0 ? std::wstring(L"one buffer") : std::to_wstring(delay_ms) + L" ms"));   // UISYN4: the list's word for 0
    // Details: the parts of Not played add up to it.
    set(D_NEWEST, L"Event buffer: newest " + v(e.dropped), on && e.dropped > 0);
    set(D_OLDEST, L"Event buffer: oldest " + v(e.dropped_oldest), on && e.dropped_oldest > 0);
    set(D_WAITLIMIT, L"Event buffer: waited too long " + v(e.timed_out), on && e.timed_out > 0);
    const uint64_t other = e.invalid + s.evbuf.invalid;   // what Stop released is not lost; the inner pass-through's refusals are holds)
    set(D_OTHER, L"Empty or too long " + v(other), on && other > 0);
    set(D_NOOUT, not_played_part(app::UiWord::NotPlayedNoOutput) + L" " + v(l.dropped_no_output), on && l.dropped_no_output > 0);
    set(D_STOPPED, not_played_part(app::UiWord::NotPlayedWhileStopped) + L" " + v(l.dropped_stopped), on && l.dropped_stopped > 0);
    const uint64_t qfull = s.queue_drops[android::SynthStats::kDropFull][android::SynthStats::kAll] + s.overflow_writes;
    const uint64_t qold = s.queue_drops[android::SynthStats::kDropOldest][android::SynthStats::kAll];
    const uint64_t qlate = s.queue_drops[android::SynthStats::kDropLate][android::SynthStats::kAll];
    set(D_QFULL, L"Synth queue: full " + v(qfull), on && qfull > 0);
    set(D_QOLDEST, L"Synth queue: oldest " + v(qold), on && qold > 0);
    set(D_QLATE, L"Synth queue: too late " + v(qlate), on && qlate > 0);
    set(D_KEPT, L"Note-offs kept " + v(e.kept_releases));
    set(D_RELSTOP, L"Released by Stop " + v(l.released_by_stop));   // waiting senders Stop or Pause let go; not lost, so not in Not played)
    set(D_RECEIVED, L"Received " + n(received) + (received == 1 ? L" message" : L" messages"));
    set(D_GIVEN, L"Given to Sonivox " + (on ? bytes_text(s.bytes_rendered) : dash));
    set(D_DISCARDED, L"Discarded on Stop or jump " + (on ? bytes_text(s.discarded_bytes) : dash));
    if (on) swprintf_s(b, L" %.0f %%", l.load_percent); else swprintf_s(b, L" -");
    set(D_AVG, synth_word(app::UiWord::RenderTimeAverage) + b);
    const double blocks = static_cast<double>(std::max<uint64_t>(1, s.blocks_rendered));
    set(D_PARSE, L"Parsing MIDI " + (on && s.blocks_rendered ? ms(s.drain_us / blocks / 1000.0) : dash));
    set(D_MIX, L"Mixing voices " + (on && s.blocks_rendered ? ms(s.eas_us / blocks / 1000.0) : dash));
    set(D_CLIPSAMP, L"Clipped samples " + v(s.clipped_samples), on && s.clipped_samples > 0);
    if (on && s.clip_level_milli > 1000) swprintf_s(b, L"Highest clip +%.1f dB", 20.0 * std::log10(s.clip_level_milli / 1000.0));
    else swprintf_s(b, on ? L"Highest clip none" : L"Highest clip -");
    set(D_HIGHCLIP, b, on && s.clip_level_milli > 1000);
    set(D_LIMITED, synth_word(app::UiWord::LimitedBlocks, L" ") + v(s.limited_blocks));
    set(D_QNOW, L"Waiting past their time " + v(s.queue_pending));
    set(D_QMOST, L"Most waiting " + v(s.queue_peak));
    set(D_RATE, L"Sample rate " + (on ? n(static_cast<uint64_t>(l.rate)) + L" Hz" : dash));
}

// a figure's name, exactly as stat_texts starts its text (the sound output has none: its text is one line).
std::wstring stat_name(int id)
{
    using app::UiWord;
    switch (id) {
    case V_SOUNDING: return synth_word(UiWord::Sounding);
    case V_MOST: return synth_word(UiWord::MostAtOnce);
    case V_STOLEN: return synth_word(UiWord::NotesStolen);
    case L_RENDER: return synth_word(UiWord::RenderTime);
    case L_LONGEST: return synth_word(UiWord::SlowestBlock);
    case L_LATEBUF: return synth_word(UiWord::SlowBlocks);
    case L_LATEAUDIO: return synth_word(UiWord::SoundGaps);
    case L_LATEMIDI: return synth_word(UiWord::LateMessages);
    case L_LATENESS: return synth_word(UiWord::Lateness);
    case L_SHED: return synth_word(UiWord::CutShort);
    case L_ERRORS: return L"Errors";
    case Q_DROPPED: return synth_word(UiWord::NotPlayed);
    case Q_SYNTHQ: return L"Synth queue";
    case Q_EVBUF: return synth_word(UiWord::EventBuffer);
    case Q_WAITED: return L"Player waited";
    case N_START: return L"Not started";
    case N_BANK: return L"Not in bank";
    case N_VAR: return L"No variation";
    case N_SOUND: return L"No sound";
    case S_BUF: return L"Buffer in use";
    case S_DELAY: return synth_word(UiWord::FixedDelay);
    case D_NEWEST: return L"Event buffer: newest";
    case D_OLDEST: return L"Event buffer: oldest";
    case D_WAITLIMIT: return L"Event buffer: waited too long";
    case D_OTHER: return L"Empty or too long";
    case D_NOOUT: return not_played_part(UiWord::NotPlayedNoOutput);
    case D_STOPPED: return not_played_part(UiWord::NotPlayedWhileStopped);
    case D_QFULL: return L"Synth queue: full";
    case D_QOLDEST: return L"Synth queue: oldest";
    case D_QLATE: return L"Synth queue: too late";
    case D_KEPT: return L"Note-offs kept";
    case D_RELSTOP: return L"Released by Stop";
    case D_RECEIVED: return L"Received";
    case D_GIVEN: return L"Given to Sonivox";
    case D_DISCARDED: return L"Discarded on Stop or jump";
    case D_AVG: return synth_word(UiWord::RenderTimeAverage);
    case D_PARSE: return L"Parsing MIDI";
    case D_MIX: return L"Mixing voices";
    case D_CLIPSAMP: return L"Clipped samples";
    case D_HIGHCLIP: return L"Highest clip";
    case D_LIMITED: return synth_word(UiWord::LimitedBlocks);
    case D_QNOW: return L"Waiting past their time";
    case D_QMOST: return L"Most waiting";
    case D_RATE: return L"Sample rate";
    default: return std::wstring();
    }
}

// a figure's text split into the three parts the table and the boxes show: the name, the number (a leading number, or a
// word such as "never waited" or "not needed" whole) and what follows the number (the unit: "of 64", "% of the buffer", "(worst 3.1 ms)").
// The parts joined with single spaces are the text (same words, same values).
void split_figure(int id, const std::wstring& text, std::wstring& name, std::wstring& num, std::wstring& unit)
{
    num.clear();
    unit.clear();
    if (id == S_OUT) { name = text; return; }
    name = stat_name(id);
    if (id == Q_WAITED && text == L"Player never waited") name = L"Player";   // "Player" / "never waited", so name and value read as one sentence
    std::wstring rest = text.compare(0, name.size(), name) == 0 ? text.substr(name.size()) : text;
    size_t a = rest.find_first_not_of(L' ');
    rest = a == std::wstring::npos ? std::wstring() : rest.substr(a);
    const size_t sp = rest.find(L' ');
    const bool numeric = !rest.empty() && (iswdigit(rest[0]) || rest[0] == L'+' || rest[0] == L'-');
    if (numeric && sp != std::wstring::npos) {
        num = rest.substr(0, sp);
        const size_t u = rest.find_first_not_of(L' ', sp);
        unit = u == std::wstring::npos ? std::wstring() : rest.substr(u);
    } else {
        num = rest;
    }
}

// Typed queue size: digits, with the thousands separators the event buffer box accepts (, . _ and spaces) skipped; -1 when not a number.
long parse_queue_size(const wchar_t* text)
{
    std::wstring digits;
    for (const wchar_t* c = text; *c; ++c) {
        if (*c >= L'0' && *c <= L'9') digits += *c;
        else if (*c == L',' || *c == L' ' || *c == L'_' || *c == L'.') continue;
        else return -1;
    }
    if (digits.empty() || digits.size() > 9) return -1;
    return std::wcstol(digits.c_str(), nullptr, 10);
}

// the synthesizer queue row works as the event buffer row does. Apply is on only while the typed size is valid and differs
// from the saved one; while the typed size is invalid the line under the box gives the allowed range, in the same red as the event buffer row.
void update_queue_apply(Page& p)
{
    if (!p.queue_size || !p.queue_apply) return;
    wchar_t text[40] = {};
    GetWindowTextW(p.queue_size, text, 39);
    const long v = parse_queue_size(text);
    const bool valid = v >= android::SynthSettings::kQueueMin && v <= android::SynthSettings::kQueueMax;
    const bool enable = valid && v != host().output().queue_messages();
    if ((IsWindowEnabled(p.queue_apply) != FALSE) != enable) EnableWindow(p.queue_apply, enable);
    if (!p.queue_line) return;
    std::wstring q;
    COLORREF col = GetSysColor(COLOR_WINDOWTEXT);
    if (!valid) {
        q = L"Type a whole number for the synthesizer queue size, from " + widen(synths::format_count(android::SynthSettings::kQueueMin)) +
            L" to " + widen(synths::format_count(android::SynthSettings::kQueueMax)) + L".";
        col = kBad;
    } else {
        const SonivoxWinOutput::Live& l = p.live;
        q = L"Synthesizer queue: at most " + widen(synths::format_count(l.queue_size)) + L" messages waiting past their time";
        if (l.queue_wanted != 0 && l.queue_wanted != l.queue_size) q += L" (not applied yet: " + widen(synths::format_count(l.queue_wanted)) + L")";
    }
    set_text_if_changed(p.queue_line, q);
    if (p.f.colors[p.queue_line] != col) { p.f.colors[p.queue_line] = col; InvalidateRect(p.queue_line, nullptr, TRUE); }
}

// A label's text colour; repainted only when it changes.
void set_colour(Page& p, HWND h, COLORREF c)
{
    if (!h) return;
    auto it = p.f.colors.find(h);
    if (it != p.f.colors.end() && it->second == c) return;
    p.f.colors[h] = c;
    InvalidateRect(h, nullptr, TRUE);
}

const wchar_t* const kClipHint = L"Click CLIP after a loud part: if the sound was too loud and got distorted (clipped), the volume goes down just enough. "
              L"Right-click: the same; if nothing clipped, the volume is set so that the loudest part is just below the maximum."
              L"\n\nWithout a mouse: press Tab until CLIP has a frame around it. Space then works like a click, Shift+F10 like a right-click.";
const wchar_t* const kLimitHint = L"Click LIMIT after a loud part: if the limiter had to turn the sound down, the volume goes down just enough that it no longer has to. Right-click: the same; if nothing was limited, the volume is set "
              L"so that the loudest part is just below the maximum.\n\nWithout a mouse: press Tab until LIMIT has a frame around it. Space then works like a click, Shift+F10 like a right-click.";

// the shared texts end with "Untouched, it is on only on a 386 ... processor". Only the Windows 95/98 program can meet one.
std::wstring speed_help(app::UiWord word)
{
    std::wstring help = synth_word(word);
#ifndef MIDIBN_WIN98_BUILD
    const size_t old_pcs = help.find(L"Untouched, ");
    if (old_pcs != std::wstring::npos) help = help.substr(0, old_pcs) + L"Off by default.";
#endif
    return help;
}

// The meter's count: clipped buffers, or with the limiter on (as on Android) the limited blocks.
uint64_t meter_count(const SonivoxWinOutput::Live& l) { return l.limiter_on ? l.s.limited_blocks : l.s.clipped_buffers; }

// The CLIP/LIMIT box's state: 1 bright (the count grew in this refresh), 2 the lighter hold for one second after, 4 the outline
// (the count is above 0), 8 the limiter is on.
int clip_state(const Page& p)
{
    const LONG left = static_cast<LONG>(p.bright_until - GetTickCount());   // milliseconds of the hold that are left (negative: over)
    const bool bright = p.live.open && left > 900 && left <= 1000;
    const bool hold = !bright && left > 0 && left <= 1000;
    return (bright ? 1 : 0) | (hold ? 2 : 0) | (p.live.open && meter_count(p.live) > 0 ? 4 : 0) | (p.live.limiter_on ? 8 : 0);
}

// the status line's figures, the same ones the page shows (Render time, Slowest block, Slow blocks, Late messages,
// Sound gaps, the sound output line, the event buffer and Player waited).
app::SynthStatusReading status_reading(const SonivoxWinOutput::Live& l, const output::EventBufferSettings& set)
{
    app::SynthStatusReading r;
    r.known = l.open;
    if (!l.open) return r;
    const android::SynthStats& s = l.s;
    const output::SynthEventBufferStats& e = l.event_buffer;
    r.render_over = !l.ended && l.render_now_percent >= 100.0;   // (a figure held from before the output stopped is not "now": review F4)
    r.render_max_over = l.render_worst_percent >= 100.0;
    r.slow_blocks = static_cast<int64_t>(s.slow_buffers);
    r.late_messages = s.timed_events ? static_cast<int64_t>(s.late_events) : -1;   // ("not timed": no count to outline)
    r.gaps = static_cast<int64_t>(l.underruns);
    r.output_lost = l.ended;
    r.buffer_full = set.when_full == output::WhenFull::Wait && e.size > 0 && e.fill >= e.size;
    r.busy_held_ms = static_cast<int64_t>(e.wait_total_us / 1000);
    if (g_status_test != 0) {   // test option --status-line-test (pictures): a cause added to the real figures
        static int64_t step = 0;
        ++step;
        if (g_status_test == 1) r.buffer_full = true;
        if (g_status_test == 2) { r.render_over = true; r.render_max_over = true; r.slow_blocks += step; r.late_messages = std::max<int64_t>(0, r.late_messages) + step; }
        if (g_status_test == 3) r.gaps += step;
        if (g_status_test == 4) r.output_lost = true;
    }
    return r;
}

// the player's Sonivox figures as a PanelFigureSource (the panel's default; the synth app wraps it in its Sonivox
// mode). The same words, values and colours as before: stat_texts, split_figure and status_reading.
// UISYN3: what each figure of the short list tells, for somebody who does not know how a synthesizer works.
const wchar_t* figure_tip(int id)
{
    switch (id) {
    case V_SOUNDING: return L"The voices sounding now, and the most allowed (Voice limit). A note can need more than one voice.";
    case V_MOST: return L"The most voices that sounded at the same time.";
    case V_STOLEN: return L"Notes that ended early because a new note needed their voice. A higher Voice limit cuts off fewer notes.";
    case L_RENDER: return L"How much of the available time the PC needs to make the sound. Near 100 %, the sound can break up.";
    case L_LONGEST: return L"The piece of sound that took the longest to make, compared with how long it lasts. At 100 % or more it was not ready in time.";
    case L_LATEBUF: return L"How many pieces of sound took longer to make than they last, and how many were made in all.";
    case L_LATEAUDIO: return L"How often the sound output had nothing to play. You hear this as a crackle or a short silence. A larger Sound buffer helps.";
    case L_LATEMIDI: return L"Notes and other messages that were played later than they should have been, and the longest delay.";
    case L_LATENESS: return L"How late messages reach the sound now: the worst of about the last half second, 0 when on time. With a Lateness limit, notes later than the limit are not played, but note endings always are, so this can be above the limit.";
    case L_SHED: return L"Fading notes that \"Keep up under heavy load\" (under ADVANCED) ended early because the PC could not keep up. Never a held note.";
    case L_ERRORS: return L"How often the synthesizer could not make a piece of sound. It should stay at 0.";
    case Q_DROPPED: return L"Messages that were lost before they could be heard, and where.";
    case Q_SYNTHQ: return L"How full the synthesizer's own queue is. Messages wait there when their time has come but the synthesizer cannot keep up.";
    case Q_EVBUF: return L"Messages waiting for the synth now, how many fit, and the most that waited at once.";
    case Q_WAITED: return L"How long the player was held back while the event buffer was full. Only counted with \"Wait so nothing is missed\".";
    case N_START: return L"Notes that could not be started at all.";
    case N_BANK: return L"How often the song chose an instrument that the sound bank does not have. The built-in sound is used instead.";
    case N_VAR: return L"How often the song chose a variation of an instrument that the sound bank does not have. The usual sound of that instrument is used instead.";
    case N_SOUND: return L"How often the song chose an instrument for which there is no sound at all. The piano is used instead.";
    case S_BUF: return L"How much sound is prepared ahead.";
    case S_DELAY: return L"Every note waits this long, so that notes keep their exact spacing.";
    case S_OUT: return L"The sound output in use, and how many samples of sound it plays every second.";
    // behind "Show details" (UISYN4)
    case D_RATE: return L"How many samples of sound the sound output plays every second.";
    case D_CLIPSAMP: return L"Tiny pieces of sound (samples) that were too loud and got distorted.";
    case D_HIGHCLIP: return L"How far the loudest distorted moment was above the highest level that can be played (0 dB).";
    case D_LIMITED: return L"Short pieces of sound that the Limiter turned down.";
    case D_QNOW: return L"Messages whose time has come but which the synthesizer has not played yet.";
    case D_QMOST: return L"The most messages that waited in the synthesizer's queue at the same time.";
    case D_AVG: return L"How much of the available time the PC has needed on average since the synth started.";
    case D_PARSE: return L"The average time needed to read the MIDI messages and start their notes, for one short piece of sound.";
    case D_MIX: return L"The average time needed to mix all sounding notes, for one short piece of sound.";
    case D_KEPT: return L"Note endings that were kept although the event buffer was full, so that no note keeps sounding.";
    case D_RELSTOP: return L"Messages that were still waiting for room in the event buffer when you pressed Stop or Pause. They do not count as lost.";
    case D_NEWEST: return L"New messages that were dropped because the event buffer was full.";
    case D_OLDEST: return L"Waiting messages that were dropped from the full event buffer to make room for new ones.";
    case D_WAITLIMIT: return L"Messages that were dropped because the event buffer stayed full for longer than the wait limit.";
    case D_OTHER: return L"Messages that were refused because they were empty or too long.";
    case D_QFULL: return L"New messages that were dropped because the synthesizer's own queue was full.";
    case D_QOLDEST: return L"Waiting messages that were dropped from the synthesizer's full queue to make room for new ones.";
    case D_QLATE: return L"Messages that were dropped because they were already too late.";
    case D_NOOUT: return L"Messages that arrived while there was no sound output.";
    case D_STOPPED: return L"Messages that arrived while the synth was stopped.";
    case D_RECEIVED: return L"All MIDI messages that reached the synth.";
    case D_GIVEN: return L"How much MIDI data the synthesizer has worked through.";
    case D_DISCARDED: return L"MIDI data that was thrown away unplayed at Stop or at a jump in the song. This is normal.";
    default: return L"";
    }
}

const wchar_t kProgramsWaitedTip[] = L"How long the programs were held back while the event buffer was full.\nOnly counted with \"Wait so nothing is missed\".";   // as synth_tips.h programs_waited

class SonivoxFigures : public PanelFigureSource {
public:
    SonivoxFigures(SonivoxWinOutput& out, bool programs) : out_(out), programs_(programs)
    {
        for (const FigGroupDef& gd : fig_groups()) {
            PanelFigureGroupDef g;
            g.title = stat_title(gd.title);
            for (const FigDef& fd : gd.figs) {
                PanelFigureDef d;
                d.id = fd.id; d.detail = fd.detail; d.kind = static_cast<PanelFigKind>(fd.kind); d.span = fd.span;
                d.tip = programs_ && fd.id == Q_WAITED ? kProgramsWaitedTip : figure_tip(fd.id);
                g.figs.push_back(d);
            }
            groups_.push_back(g);
        }
    }
    const std::vector<PanelFigureGroupDef>& groups() const override { return groups_; }
    int count() const override { return kCells; }
    std::wstring name(int id) const { return programs_ && id == Q_WAITED ? std::wstring(L"Programs waited") : stat_name(id); }
    void read(std::vector<PanelFigureRow>& rows, int half) override
    {
        (void)half;   // (every figure: stat_texts makes them all at once)
        if (!shared) { own_ = out_.live(); fresh_ = true; }
        const SonivoxWinOutput::Live& l = shared ? *shared : own_;
        StatText t[kCells];
        stat_texts(l, out_.messages_in(), out_.ahead_ms(), out_.delay_ms(), t);
        if (rows.size() < static_cast<size_t>(kCells)) rows.resize(static_cast<size_t>(kCells));
        for (int id = 0; id < kCells; ++id) {
            PanelFigureRow& r = rows[static_cast<size_t>(id)];
            split_figure(id, t[id].text, r.name, r.number, r.unit);
            if (programs_ && id == Q_WAITED) r.name = r.number == L"never waited" ? std::wstring(L"Programs") : name(id);
            r.tone = t[id].tone;
            r.present = true;
        }
    }
    app::SynthStatusReading status() override
    {
        if (!shared && !fresh_) own_ = out_.live();   // (status() without read() before it: a reading of its own)
        fresh_ = false;
        return status_reading(shared ? *shared : own_, out_.event_buffer());
    }
    void reset() override { out_.clear_levels(); }
    const SonivoxWinOutput::Live* shared = nullptr;   // the page's reading of this refresh (the player's panel reads the engine once)
private:
    SonivoxWinOutput& out_;
    bool programs_;
    std::vector<PanelFigureGroupDef> groups_;
    SonivoxWinOutput::Live own_;
    bool fresh_ = false;
};

// `half`: -1 every figure; 0 or 1 only the even or odd ones (the adaptive refresh's half-statistics step). The meter is always drawn.
void fit_box_value(Page& p, int id);   // (below)
int unit_lines(Page& p, const std::wstring& s, int w);   // (below)
void layout_page(Page& p);   // (below)
void apply_advanced(Page& p);
void apply_in_use(Page& p);   // (below)
void set_bank_controls(Page& p);   // (below)
void give_focus_back(Page& p);
void refresh_page_parts(Page& p, int half, int64_t* marks);

void refresh_page(Page& p, int half = -1)
{
    int64_t marks[4] = {};   // P21-386DRAW: the ends of head, read and figures; [3] the end
    const int64_t start = panel_qpc();
    refresh_page_parts(p, half, marks);
    give_focus_back(p);
    marks[3] = panel_qpc();
    for (int i = 0; i < 3; ++i) if (marks[i] == 0) marks[i] = i ? marks[i - 1] : start;
    PanelRefreshMeter& m = g_panel_meter;
    ++m.n;
    m.head += marks[0] - start;
    m.read += marks[1] - marks[0];
    m.figures += marks[2] - marks[1];
    m.tail += marks[3] - marks[2];
    m.worst = std::max(m.worst, marks[3] - start);
}

void refresh_page_parts(Page& p, int half, int64_t* marks)
{
    HostView s = host_view();
    p.live = s.sonivox.live();
    const bool own = host().own_header();
    if (own) {   // the host's meter, volume and Limiter (the synth app's BASSMIDI mode)
        const SonivoxPanelHost::MeterReading m = host().meter();
        p.host_moving = m.moving;
        p.live.open = true;
        p.live.level_db = m.level_db;
        p.live.peak_db = m.peak_db;
        p.live.limit_peak_db = m.peak_db;
        p.live.limiter_on = host().limiter_on();
        p.live.s.limited_blocks = static_cast<decltype(p.live.s.limited_blocks)>(m.clips);
        p.live.s.clipped_buffers = static_cast<decltype(p.live.s.clipped_buffers)>(m.clips);
        p.live.volume_percent = host().volume_percent();
    }
    const SonivoxWinOutput::Live& l = p.live;
    if (p.limiter && (own || own != p.own_shown)) {   // (the Limiter box follows the host's, and the engine's again after a mode switch)
        const bool want = l.limiter_on;
        if ((SendMessageW(p.limiter, BM_GETCHECK, 0, 0) == BST_CHECKED) != want) SendMessageW(p.limiter, BM_SETCHECK, want ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    p.own_shown = own;
    const COLORREF normal = GetSysColor(COLOR_WINDOWTEXT);
    set_text_if_changed(p.bank, widen(l.bank));
    if (p.vol_slider && static_cast<int>(SendMessageW(p.vol_slider, TBM_GETPOS, 0, 0)) != l.volume_percent) {   // CLIP changed the volume
        SendMessageW(p.vol_slider, TBM_SETPOS, TRUE, l.volume_percent);
        set_text_if_changed(p.vol_value, std::to_wstring(l.volume_percent) + L" %");
    }
    // with the limiter on, CLIP becomes LIMIT and the meter shows limiting (DECIDED 11-02; as on Android since 017):
    // LEVEL and PEAK give the height before the limiter (above 0 dB = how much it turns down), and the count is "Limited blocks".
    // above 0 dB in Android's warning red, as Android shows the limiter's readings (ClipMeterView: pal.warn).
    if (l.limiter_on != p.limiter_shown) {
        p.limiter_shown = l.limiter_on;
        p.bright_until = 0; p.last_clipped = 0;
        if (p.clip) {
            p.f.tip(p.clip, l.limiter_on ? kLimitHint : kClipHint);   // a tooltip on the CLIP box
            SetWindowTextW(p.clip, l.limiter_on ? L"LIMIT" : L"CLIP");   // the name a screen reader says
        }
    }
    const COLORREF over = kBad;
    const double peak = l.limiter_on ? std::max(l.peak_db, l.limit_peak_db) : l.peak_db;
    set_text_if_changed(p.level_label, L"LEVEL " + (l.open ? db_text(l.level_db) : std::wstring(L"-")));
    set_text_if_changed(p.peak_label, L"PEAK " + (l.open ? db_text(peak) : std::wstring(L"-")));
    const uint64_t count = l.open ? meter_count(l) : 0;
    set_text_if_changed(p.clipped_label, (l.limiter_on ? synth_word(app::UiWord::LimitedBlocks, L" ") : synth_word(app::UiWord::ClippedBlocks, L" ")) + widen(synths::format_count(count)));
    if (l.open && count > p.last_clipped) p.bright_until = GetTickCount() + 1000;
    p.last_clipped = count;
    set_colour(p, p.level_label, l.open && l.level_db > 0.05 ? over : normal);
    set_colour(p, p.peak_label, l.open && peak > 0.05 ? over : normal);
    set_colour(p, p.clipped_label, count > 0 ? over : normal);
    // the bar and the box: redrawn only when what they show changed
    if (p.bar) {
        RECT rc;
        GetClientRect(p.bar, &rc);
        const int w = rc.right - rc.left;
        const double db = l.open ? l.level_db : -120.0;
        const int fill = static_cast<int>(std::max(0.0, std::min(1.0, (std::min(db, 0.0) - kBarMinDb) / (0.0 - kBarMinDb))) * (w - 2));
        const int mark = l.open && peak > kBarMinDb ? static_cast<int>(std::max(0.0, std::min(1.0, (std::min(peak, 0.0) - kBarMinDb) / (0.0 - kBarMinDb))) * (w - 3)) * 2 + (peak > 0.05 ? 1 : 0) : -1;
        if (fill != p.bar_drawn || mark != p.mark_drawn) { p.bar_drawn = fill; p.mark_drawn = mark; InvalidateRect(p.bar, nullptr, FALSE); }
    }
    const int cs = clip_state(p);
    if (cs != p.clip_drawn) { p.clip_drawn = cs; InvalidateRect(p.clip, nullptr, FALSE); }
    update_queue_apply(p);
    // the statistics (from the figure source; the player's is the panel's own Sonivox one: the same words and colours)
    const int nfig = static_cast<int>(p.figs.size());
    marks[0] = panel_qpc();
    p.src->read(p.rows, half);
    const app::SynthStatusReading reading = p.src->status();
    marks[1] = panel_qpc();
    int to_check = 0;
    bool relayout = false;
    for (int id = 0; id < nfig; ++id) {
        const PanelFigureRow& r = p.rows[static_cast<size_t>(id)];
        if (p.figs[id].detail && r.present && r.tone == 2) ++to_check;
        if (r.present != p.figs[id].present) { p.figs[id].present = r.present; relayout = true; }   // (a figure the source lacks is hidden)
    }
    const COLORREF grey = GetSysColor(COLOR_GRAYTEXT);
    for (int id = 0; id < nfig; ++id) {
        if (half >= 0 && (id & 1) != half) continue;
        const Page::Fig& fg = p.figs[id];
        if (!fg.name || !fg.present || (fg.detail && !p.details_open)) continue;
        const PanelFigureRow& r = p.rows[static_cast<size_t>(id)];
        std::wstring name = r.name, num = r.number, unit = r.unit;   // the same words and values, in three labels
        if (fg.kind == FK_WIDE) {   // the whole text is the name; a box: its name above (the row's unit, or "Sound output") and the text as its value
            const std::wstring box = unit.empty() ? std::wstring(L"Sound output") : unit;
            unit.clear();
            if (p.boxes) { num = name; name = box; }
        }
        // a host's figure may get its name only now (the Synth app switched to its other mode): the name column grows with it
        if (set_text_if_changed(fg.name, name) && !p.sv_src && fg.kind != FK_WIDE) {
            const int wide = text_px(p.f.ctx->ui_font(), name) + p.f.px(6);
            for (Page::FGroup& g : p.fgroups)
                if (wide > g.name_px && std::find(g.ids.begin(), g.ids.end(), id) != g.ids.end()) { g.name_px = wide; relayout = true; }
            p.figs[id].name_px = std::max(p.figs[id].name_px, wide);
        }
        const bool changed = fg.num && set_text_if_changed(fg.num, num);
        if (fg.unit) set_text_if_changed(fg.unit, unit);
        if (fg.note_w > 0) {   // (the part under the figure, or a wrapped unit text of the list, needs other lines)
            const bool listed = fg.kind == FK_NORMAL;
            if (!listed || !p.boxes) {
                const int want = unit_lines(p, unit, fg.note_w);
                if ((listed ? std::max(1, want) : want) != fg.lines) relayout = true;
            }
        }
        const COLORREF tone = r.tone == 2 ? kBad : r.tone == 1 ? kWarning : (reading.known && !fg.detail ? normal : grey);
        set_colour(p, fg.name, tone);
        set_colour(p, fg.num, tone);
        set_colour(p, fg.unit, r.tone ? tone : grey);
        if (changed) fit_box_value(p, id);
    }
    marks[2] = panel_qpc();
    if (relayout && !p.in_layout) layout_page(p);
    p.band.update(reading, host().sending());   // (every refresh, also a half one)
    if (p.details_button) {
        std::wstring d = p.details_open ? L"Hide details" : L"Show details";
        if (to_check > 0) d += L" (" + std::to_wstring(to_check) + L" to check)";
        set_text_if_changed(p.details_button, d);
    }
    // Not running: one line says so (today's wording), in the status line under the figures, unless that shows something else.
    static const wchar_t kIdle[] = L"Nothing is playing: the synth starts by itself when a song or a program begins to play.";
    wchar_t shown[160] = {};
    GetWindowTextW(p.status, shown, 159);
    if (l.open) {
        std::wstring note = widen(l.note);
        if (l.ended) note += L" The sound output stopped (the playback device was removed or changed). " + widen(synths::kReopenSentence);   
        // written once when it changes (every refresh wrote it again, over any other message), and taken away when it is over
        if (note != p.note_shown || (p.note_again && !note.empty())) {
            if (!note.empty()) set_status(p, note);
            else if (p.status_text == p.note_shown) set_status(p, L"");
            p.note_shown = note;
        }
        p.note_again = false;
        if (note.empty() && wcscmp(shown, kIdle) == 0) set_status(p, L"");
    } else {
        p.note_again = true;
        if (shown[0] == 0) set_status(p, kIdle);
    }
    // "Per-block time limit in Wait" counts only with When full = Wait while "Keep each audio block on time"
    // is off (that box wins); greyed otherwise, and it follows the saved setting (Reset all settings, the synth app).
    if (p.wait_block) {
        const output::EventBufferSettings eb = host().output().event_buffer();
        const bool want = eb.wait_block_limit;
        if ((SendMessageW(p.wait_block, BM_GETCHECK, 0, 0) == BST_CHECKED) != want) SendMessageW(p.wait_block, BM_SETCHECK, want ? BST_CHECKED : BST_UNCHECKED, 0);
        const bool usable = eb.when_full == output::WhenFull::Wait && !eb.keep_block_on_time;
        // not while "Not in use" keeps everything grey (it was switched on and off again, and drawn, at every refresh)
        if (!p.unused_on && (IsWindowEnabled(p.wait_block) != FALSE) != usable) EnableWindow(p.wait_block, usable ? TRUE : FALSE);
    }
    if (p.cheap_steal) {   // follows the setting (Reset all settings, the synth app)
        const bool want = host().output().settings().cheap_steal_when_behind.load();
        if ((SendMessageW(p.cheap_steal, BM_GETCHECK, 0, 0) == BST_CHECKED) != want) SendMessageW(p.cheap_steal, BM_SETCHECK, want ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (p.steal_combo) {   // follows the setting (Reset all settings)
        ui::combo_show_selection(p.steal_combo, host().output().settings().steal_rule.load());   // not while its list is open
    }
    // "Mono" and "16,000 Hz" follow the setting (Reset all settings back to automatic, the synth app)
    for (const auto& b : { std::make_pair(p.speed_mono, host().output().settings().mono_on()), std::make_pair(p.speed_16k, host().output().settings().rate16k_on()) }) {
        if (b.first && (SendMessageW(b.first, BM_GETCHECK, 0, 0) == BST_CHECKED) != b.second) SendMessageW(b.first, BM_SETCHECK, b.second ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    for (const auto& follow : p.f.follows) follow();   // the Sound buffer box
    apply_in_use(p);
}

// project decision): while the host says the built-in synth is not the MIDI output in use, every settings control of the window (the
// scrolling part, the volume slider and the Limiter) is greyed and the status line says so; choosing it again restores exactly the
// controls this greyed (the others keep their own state). Runs at the end of every refresh, so a control that another refresh enabled
// in the meantime is greyed again. The footer (Close, help) stays usable.
// Self-test only: 1 the page behaves as with the built-in synth chosen as the MIDI output, 0 as with another output chosen, -1 the real
// choice. which output a self-test starts on depends on the PC (one with another synth installed starts on that one), so a
// test that works the page's controls says what it wants; on the real choice it would click greyed controls.
int g_test_in_use = -1;
struct TestInUse {
    int before;
    explicit TestInUse(int v) : before(g_test_in_use) { g_test_in_use = v; }
    ~TestInUse() { g_test_in_use = before; }
};
// Self-test only: a click as the mouse's press and release reach a button. False when a user could not click it: greyed, or its own
// visible flag off. Not BM_CLICK: on a greyed button Windows' plain button (the 9x player) ignores it without a word, and the common
// controls 6 one (the other builds) acts on it, a click no user can make (both read on Windows 10, 12-22).
bool test_click(HWND button)
{
    if (!button || !IsWindowEnabled(button) || !(GetWindowLongW(button, GWL_STYLE) & WS_VISIBLE)) return false;
    RECT r = {};
    GetClientRect(button, &r);
    const LPARAM middle = MAKELPARAM(r.right / 2, r.bottom / 2);
    SendMessageW(button, WM_LBUTTONDOWN, MK_LBUTTON, middle);
    SendMessageW(button, WM_LBUTTONUP, 0, middle);
    return true;
}
void apply_in_use(Page& p)
{
    const std::wstring not_in_use = host().not_in_use_text();
    const wchar_t* const kNotInUse = not_in_use.c_str();
    const bool unused = g_test_in_use >= 0 ? g_test_in_use == 0 : !host().in_use();
    if (!unused) {
        if (!p.unused_on) return;
        p.unused_on = false;
        for (HWND h : p.unused_greyed) if (IsWindow(h)) EnableWindow(h, TRUE);
        p.unused_greyed.clear();
        set_bank_controls(p);   // a load or restart still running keeps its controls greyed
        wchar_t shown[200] = {};
        GetWindowTextW(p.status, shown, 199);
        if (wcscmp(shown, kNotInUse) == 0) { set_status(p, L""); p.note_again = true; }
        refresh_page(p);   // the controls that depend on others (Wait limit, steady step, ...) take their own state again
        return;
    }
    p.unused_on = true;
    std::vector<HWND> all;
    // Windows 98 port: a CALLBACK (stdcall) static function, not a lambda (gcc for i386 cannot convert a lambda to WNDENUMPROC)
    struct Collect { static BOOL CALLBACK add(HWND h, LPARAM l) { reinterpret_cast<std::vector<HWND>*>(l)->push_back(h); return TRUE; } };
    if (p.f.view) EnumChildWindows(p.f.view, &Collect::add, reinterpret_cast<LPARAM>(&all));
    if (p.f.vlabels) for (HWND h : vl::kids(p.f.view)) if (vl::is(h)) all.push_back(h);   // the labels the view draws grey out too
    if (p.vol_slider) all.push_back(p.vol_slider);
    if (p.limiter) all.push_back(p.limiter);
    for (HWND h : all)
        if (IsWindowEnabled(h)) {
            EnableWindow(h, FALSE);
            if (std::find(p.unused_greyed.begin(), p.unused_greyed.end(), h) == p.unused_greyed.end()) p.unused_greyed.push_back(h);
        }
    wchar_t shown[200] = {};
    GetWindowTextW(p.status, shown, 199);
    if (wcscmp(shown, kNotInUse) != 0) set_status(p, kNotInUse);
}

// moves a window back inside the work area of the screen it is on (opening, or Details widening it, could push its
// bottom or right edge off the screen). Larger than the work area: its top-left corner goes to the work area's (the title bar stays
// reachable). Windows 2000 and later (XP included).
void keep_on_screen(HWND w)
{
    RECT wr;
    if (!GetWindowRect(w, &wr)) return;
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!screen_info(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), mi)) return;
    const RECT& a = mi.rcWork;
    int x = wr.left, y = wr.top;
    if (wr.right > a.right) x -= wr.right - a.right;
    if (wr.bottom > a.bottom) y -= wr.bottom - a.bottom;
    x = std::max<int>(x, a.left);
    y = std::max<int>(y, a.top);
    if (x != wr.left || y != wr.top) SetWindowPos(w, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// a window taller than its screen is made as tall as the screen, and one that stands partly outside it moves in, so that its
// buttons can be reached (a low screen at 200 %); the same with its width. A window on no screen at all (a test's) stays where it is.
void fit_on_screen(HWND w)
{
    RECT r;
    if (!w || IsZoomed(w) || IsIconic(w) || !GetWindowRect(w, &r)) return;
    const HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!mon || !screen_info(mon, mi)) return;
    const int room = mi.rcWork.bottom - mi.rcWork.top;
    const int wide = mi.rcWork.right - mi.rcWork.left;
    if (r.bottom - r.top > room || r.right - r.left > wide)   // (narrower than the page allows: WM_GETMINMAXINFO keeps its smallest width)
        SetWindowPos(w, nullptr, 0, 0, std::min<int>(r.right - r.left, wide), std::min<int>(r.bottom - r.top, room), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    keep_on_screen(w);
}

// Shows or hides the Details column; the window grows by its width only while it is shown (its top-left corner stays, unless the
// screen's edge makes it move).
// remembers the window's place and size in the synth settings file (not while minimized).
void save_window_rect(HWND w)
{
    HostView s = host_view();
    if (!g_remember_place || !g_panel_saves || s.ini_path.empty() || !w || IsIconic(w)) return;   //
    RECT r;
    if (!GetWindowRect(w, &r)) return;
    const synths::SettingsFileLock lock(s.ini_path);
    IniFile ini;
    ini.load(s.ini_path);
    ini.set_int(key("window_x"), r.left);
    ini.set_int(key("window_y"), r.top);
    ini.set_int(key("window_w"), r.right - r.left);
    ini.set_int(key("window_h"), r.bottom - r.top);
    ini.save(s.ini_path);
}

// the width of a text in a font (pixels).
int text_px(HFONT font, const std::wstring& s)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE sz = {};
    midibn::ui::text_extent(dc, s.c_str(), static_cast<int>(s.size()), &sz);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return sz.cx;
}

// The lines a text needs in a width (pixels), at most 4; 0 for an empty text.
int unit_lines(Page& p, const std::wstring& s, int w)
{
    if (s.empty() || w <= 0) return 0;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, p.f.ctx->ui_font());
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    RECT r = { 0, 0, w, 0 };
    midibn::ui::draw_text(dc, s.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return std::max(1, std::min(4, static_cast<int>((r.bottom + tm.tmHeight - 1) / std::max<LONG>(1, tm.tmHeight))));
}
// the rows of text the message at the bottom needs at width w: two as always, more for a long message, at most ten and at most
// a third of the window's height (the settings above keep most of the room; a wider window needs fewer rows).
int status_rows_needed(Page& p, int w)
{
    if (p.status_text.empty() || w <= 0) return 0;   // no message, no empty rows (two were kept): the scrolling part gets them
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, p.f.ctx->ui_font());
    RECT r = { 0, 0, w, 0 };
    midibn::ui::draw_text(dc, p.status_text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    RECT c = {};
    GetClientRect(GetParent(p.status), &c);
    const int fh = std::max(1, p.f.ctx->font_height());
    return std::max(1, std::min(std::min(10, static_cast<int>(c.bottom) / 3 / fh), static_cast<int>((r.bottom + fh - 1) / fh)));
}
// Boxes: how many to a line (3 where the longest name shown in any group fits, else 2, else 1) and the one width of every box.
void box_geometry(Page& p, int colW, int& perLine, int& boxW)
{
    const int pad = p.f.px(5), gb = p.f.px(4);
    int need = p.f.px(90);
    for (const Page::FGroup& g : p.fgroups)
        for (int id : g.ids) {
            const Page::Fig& fg = p.figs[id];
            if (fg.detail && !p.details_open) continue;
            if (fg.kind != FK_WIDE) need = std::max(need, fg.name_px);
        }
    need += 2 * pad;
    perLine = (colW - 2 * gb) / 3 >= need ? 3 : (colW - gb) / 2 >= need ? 2 : (colW >= 2 * p.f.px(110) ? 2 : 1);
    boxW = (colW - (perLine - 1) * gb) / perLine;
}

// The table puts the numbers right-aligned in a normal font; the boxes put them left-aligned in bold, the unit right after them.
void apply_figure_mode(Page& p)
{
    const int want = p.boxes ? 1 : 0;
    if (p.applied_boxes == want) return;
    p.applied_boxes = want;
    HFONT font = want ? p.f.ctx->ui_bold_font() : p.f.ctx->ui_font();
    for (const Page::Fig& g : p.figs) {
        if (!g.num) continue;
        SendMessageW(g.num, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        // the 32-bit calls, which vlabels.h redirects to the labels the view draws itself; the ...LongPtrW ones are not redirected
        // in a 64-bit build, so "Player" and "Not played" (whose number keeps the box's width) stayed right-aligned there
        LONG s = GetWindowLongW(g.num, GWL_STYLE);
        s = (s & ~static_cast<LONG>(SS_TYPEMASK)) | (want ? SS_LEFT : SS_RIGHT);
        SetWindowLongW(g.num, GWL_STYLE, s);
        InvalidateRect(g.num, nullptr, TRUE);
    }
}

// Boxes layout: the number takes the room its text needs and the unit follows it on the same line (a figure whose unit goes on
// the lines below keeps its places). Called after a layout and whenever a number's text changes.
void fit_box_value(Page& p, int id)
{
    if (!p.boxes || id < 0 || id >= static_cast<int>(p.figs.size())) return;
    const Page::Fig& g = p.figs[id];
    if (!g.num || !g.unit || !g.frame || g.kind != FK_NORMAL || !(GetWindowLongW(g.frame, GWL_STYLE) & WS_VISIBLE)) return;
    HWND v = p.f.view;
    RECT fr, nr, ur;
    GetWindowRect(g.frame, &fr);
    GetWindowRect(g.num, &nr);
    GetWindowRect(g.unit, &ur);
    MapWindowPoints(nullptr, v, reinterpret_cast<POINT*>(&fr), 2);
    MapWindowPoints(nullptr, v, reinterpret_cast<POINT*>(&nr), 2);
    MapWindowPoints(nullptr, v, reinterpret_cast<POINT*>(&ur), 2);
    wchar_t t[200] = {};
    GetWindowTextW(g.num, t, 199);
    const int pad = p.f.px(5);
    const int w = t[0] ? text_px(p.f.ctx->ui_bold_font(), t) + p.f.px(3) : 0;
    const int ux = nr.left + w + (w ? p.f.px(4) : 0);
    const int uw = std::max(0, static_cast<int>(fr.right) - pad - ux);
    const UINT fl = SWP_NOZORDER | SWP_NOACTIVATE;
    if (nr.right - nr.left != w) SetWindowPos(g.num, nullptr, nr.left, nr.top, w, nr.bottom - nr.top, fl);
    if (ur.left != ux || ur.right - ur.left != uw) SetWindowPos(g.unit, nullptr, ux, ur.top, uw, ur.bottom - ur.top, fl);
}

// one group of figures at (x, y) in a column colW wide (pixels): the heading with its line, then the figures that are
// shown (the Details ones only with "Show details"), as table rows (layout A) or as boxes, three to a line (layout B). Returns the
// group's height (0: nothing of it is shown); with `place` false only measures (the same heights).
int layout_figure_group(Page& p, Page::FGroup& g, int x, int y, int colW, bool place)
{
    SynthForm& f = p.f;
    const int fh = f.ctx->font_height();
    const int rowPx = fh + f.px(3);
    const UINT fl = SWP_NOZORDER | SWP_NOACTIVATE;
    auto put = [&](HWND h, int xx, int yy, int w, int hh) { if (place && h) SetWindowPos(h, nullptr, xx, yy, std::max(0, w), hh, fl); };
    auto show = [&](HWND h, bool on) { if (place && h) ShowWindow(h, on ? SW_SHOWNA : SW_HIDE); };
    std::vector<int> vis;
    for (int id : g.ids) {
        const Page::Fig& fg = p.figs[id];
        if (fg.present && (!fg.detail || p.details_open)) vis.push_back(id);
        else { show(fg.name, false); show(fg.num, false); show(fg.unit, false); show(fg.frame, false); if (place && fg.kind == FK_NORMAL) p.figs[id].note_w = 0; }
    }
    show(g.head, !vis.empty());
    show(g.line, !vis.empty());
    if (vis.empty()) return 0;
    int cy = y;
    put(g.head, x, cy, colW, fh + 2);
    cy += fh + 4;
    put(g.line, x, cy, colW, 2);
    cy += 2 + f.px(4);
    const int pad = f.px(5), gb = f.px(4);
    if (!p.boxes) {
        const int numw = p.num_px, namew = std::max(f.px(40), std::min(g.name_px, colW - numw - f.px(60))), gap = f.px(6), indent = f.px(10);
        for (int id : vis) {
            const Page::Fig& fg = p.figs[id];
            show(fg.frame, false);
            show(fg.name, true);
            if (fg.kind == FK_WIDE) {
                show(fg.num, false); show(fg.unit, false);
                put(fg.name, x, cy + 1, colW, fh + 1);
                cy += rowPx;
                continue;
            }
            show(fg.num, true); show(fg.unit, true);
            put(fg.name, x, cy + 1, namew, fh + 1);
            put(fg.num, x + namew, cy + 1, numw, fh + 1);
            if (fg.kind == FK_NORMAL) {
                // a long unit text ("40 ms set, ...", "of 4,095 ...") wraps in its own column instead of being cut
                wchar_t ut[400] = {};
                if (fg.unit) GetWindowTextW(fg.unit, ut, 399);
                const int uw = colW - namew - numw - gap;
                const int lines = std::max(1, unit_lines(p, ut, uw));
                // the label wraps only when it needs a second line (one line: the same "..." label as before), and the
                // width is kept so a later, longer text (refresh_page) lays the rows out again
                if (place) { p.figs[id].lines = lines; p.figs[id].note_w = uw; }
                if (fg.unit) {
                    const LONG st = GetWindowLongW(fg.unit, GWL_STYLE), want = lines > 1 ? (st & ~static_cast<LONG>(SS_ENDELLIPSIS)) : (st | SS_ENDELLIPSIS);
                    if (want != st) { SetWindowLongW(fg.unit, GWL_STYLE, want); InvalidateRect(fg.unit, nullptr, TRUE); }
                }
                put(fg.unit, x + namew + numw + gap, cy + 1, uw, lines * fh + 1);
                cy += std::max(rowPx, lines * fh + f.px(3));
            } else {
                // the part under the figure takes the lines its text needs (none: no blank rows)
                wchar_t ut[400] = {};
                if (fg.unit) GetWindowTextW(fg.unit, ut, 399);
                const int lines = unit_lines(p, ut, colW - indent);
                if (place) { p.figs[id].lines = lines; p.figs[id].note_w = colW - indent; }
                put(fg.unit, x + indent, cy + rowPx, colW - indent, std::max(1, lines) * fh + 1);
                show(fg.unit, lines > 0);
                cy += rowPx + (lines ? lines * fh + f.px(3) : 0);
            }
        }
        return cy - y;
    }
    // boxes: every box has the same height and width (name above, value and unit under it; the few with a long value are two wide), three to a line where the column allows;
    // a figure with a part under its number (Player waited, Not played) gets its box and that part beside it (or under the line)
    int perLine = 3, boxW = 0;
    box_geometry(p, colW, perLine, boxW);
    const int boxH = 2 * (fh + 1) + f.px(8);
    struct Cell { int id, c, wide; };
    std::vector<std::vector<Cell>> rows;
    int c = 0;
    for (int id : vis) {
        const Page::Fig& fg = p.figs[id];
        const bool note = fg.kind == FK_BELOW1 || fg.kind == FK_BELOW2;
        const int wide = fg.kind == FK_NORMAL ? std::max(1, std::min(fg.span, perLine)) : 1;
        if (rows.empty() || c + wide > perLine || note || (rows.back().size() && p.figs[rows.back().back().id].kind >= FK_BELOW1)) { rows.emplace_back(); c = 0; }
        rows.back().push_back({ id, c, wide });
        c += wide;
    }
    for (const auto& row : rows) {
        int under = 0;   // lines of a note that goes under the box line
        for (const Cell& cell : row) {
            Page::Fig& fg = p.figs[cell.id];
            const int bx = x + cell.c * (boxW + gb), bw = cell.wide * (boxW + gb) - gb;
            const bool note = fg.kind == FK_BELOW1 || fg.kind == FK_BELOW2;
            show(fg.frame, true);
            show(fg.name, true);
            show(fg.num, true);
            put(fg.frame, bx, cy, bw, boxH);
            put(fg.name, bx + pad, cy + f.px(4), bw - 2 * pad, fh + 1);
            put(fg.num, bx + pad, cy + f.px(4) + fh + 1, bw - 2 * pad, fh + 1);
            if (fg.kind == FK_WIDE) { show(fg.unit, false); continue; }
            show(fg.unit, true);
            if (!note) { put(fg.unit, bx + pad, cy + f.px(4) + fh + 1, bw - 2 * pad, fh + 1); if (place) fit_box_value(p, cell.id); continue; }
            wchar_t ut[400] = {};
            if (fg.unit) GetWindowTextW(fg.unit, ut, 399);
            const int sideW = colW - boxW - gb - pad;
            int lines = perLine >= 2 ? unit_lines(p, ut, sideW) : 3;
            if (perLine >= 2 && lines <= 2) {
                if (place) { fg.lines = lines; fg.note_w = sideW; }
                put(fg.unit, bx + boxW + gb + pad, cy + f.px(4) + (lines == 1 ? fh + 1 : 0), sideW, std::max(1, lines) * (fh + 1));
            } else {
                lines = unit_lines(p, ut, colW);
                if (place) { fg.lines = lines; fg.note_w = colW; }
                put(fg.unit, x, cy + boxH + f.px(2), colW, std::max(1, lines) * (fh + 1));
                under = lines ? lines * (fh + 1) + f.px(2) : 0;
            }
        }
        cy += boxH + under + gb;
    }
    return cy - gb - y;
}

// The status line's rings follow the figures (a ring holds a figure's labels in the table, its frame in the boxes).
void point_rings(Page& p)
{
    using app::SynthStatusBox;
    if (!p.sv_src) return;   // the rings point at the Sonivox figures; a host's own figures have none
    auto set = [&](SynthStatusBox b, int id) {
        const Page::Fig& g = p.figs[id];
        if (p.boxes) p.band.set_box(b, g.frame, g.frame);
        else p.band.set_box(b, g.name, g.kind == FK_WIDE ? g.name : g.unit);
    };
    set(SynthStatusBox::RenderNow, L_RENDER);
    set(SynthStatusBox::RenderMax, L_LONGEST);
    set(SynthStatusBox::SlowBlocks, L_LATEBUF);
    set(SynthStatusBox::LateMessages, L_LATEMIDI);
    set(SynthStatusBox::SoundGaps, L_LATEAUDIO);
    set(SynthStatusBox::SoundOutput, S_OUT);
    set(SynthStatusBox::EventBufferFill, Q_EVBUF);
}

// the page's layout, on every size change. The header (meter, volume, Limiter) and the footer (last message, buttons) are
// pinned; the part between them scrolls. The settings groups go into 1, 2 or 3 columns by the width, the figures
// underneath at the left. Everything is placed from the controls' own sizes captured at build time (pixels).
// ADVANCED open shows "Keep up under heavy load", closed hides it (a hidden box is also out of the Tab order).
bool group_visible(const Page& p, size_t i) { return i >= p.groups.size() || !p.groups[i].visible || p.groups[i].visible(); }

bool adv_row_shown(const Page& p, size_t r) { return r >= p.adv_rows.size() || !p.adv_rows[r].visible || p.adv_rows[r].visible(); }

// The design height of ADVANCED's rows hidden now above row `r` (all hidden rows: r = the row count); they leave no gap.
int adv_hidden_above(const Page& p, size_t r)
{
    int h = 0;
    for (size_t i = 0; i < r && i < p.adv_rows.size(); ++i) if (!adv_row_shown(p, i)) h += p.adv_rows[i].h;
    return h;
}

void apply_advanced(Page& p)
{
    if (p.adv_row_of.empty()) {   // (before the rows are known)
        if (p.adv_check) ShowWindow(p.adv_check, p.advanced_open && group_visible(p, p.adv_group) ? SW_SHOWNA : SW_HIDE);
    }
    for (const auto& it : p.adv_row_of)
        ShowWindow(it.first, p.advanced_open && group_visible(p, p.adv_group) && adv_row_shown(p, it.second) ? SW_SHOWNA : SW_HIDE);
    if (p.adv_button) set_text_if_changed(p.adv_button, (std::wstring(L"ADVANCED ") + (p.advanced_open ? ui::label_triangle_down(p.f.ctx->scale_percent())
                                                                                 : ui::label_triangle_right(p.f.ctx->scale_percent()))).c_str());
}

void set_advanced_open(Page& p, bool open, bool save)
{
    p.advanced_open = open;
    if (save && g_panel_saves && !host().settings_file().empty()) {
        const synths::SettingsFileLock lock(host().settings_file());
        IniFile ini;
        ini.load(host().settings_file());
        ini.set_int(key("advanced_open"), open ? 1 : 0);
        ini.save(host().settings_file());
    }
    layout_page(p);
}

// the pinned header (the host's top rows, meter, volume, Limiter) moves into the scrolling part, or back onto the form.
// Its controls keep their order, first of all, so the Tab key goes through the page as before; what they tell their parent reaches the
// form from there too (view_proc). A tooltip belongs to the parent it was made under, so it is taken off and added again.
void scroll_header(Page& p, bool scrolls)
{
    SynthForm& f = p.f;
    if (scrolls == p.header_scrolls) return;
    p.header_scrolls = scrolls;
    std::vector<HWND> all = { p.level_label, p.peak_label, p.clipped_label, p.bar, p.clip, p.vol_label, p.vol_slider, p.vol_value, p.limiter, p.hdr_divider };
    for (const Page::LItem& it : p.top_items) all.push_back(it.h);
    const HWND from = scrolls ? f.hwnd : f.view, to = scrolls ? f.view : f.hwnd;
    std::vector<HWND> moving;
    for (HWND c = GetWindow(from, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        if (std::find(all.begin(), all.end(), c) != all.end()) moving.push_back(c);
    auto tips = [&](UINT what, HWND c, HWND parent) {
        const auto it = f.tip_texts.find(c);
        if (!f.tips || it == f.tip_texts.end()) return;
        wchar_t cls[16] = {};
        GetClassNameW(c, cls, 16);
        TOOLINFOW ti = {};
        ti.cbSize = TTTOOLINFOW_V1_SIZE;
        ti.hwnd = parent;
        ti.lpszText = const_cast<wchar_t*>(it->second.text.c_str());
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.uId = reinterpret_cast<UINT_PTR>(c);
        if (lstrcmpiW(cls, L"STATIC") != 0) SendMessageW(f.tips, what, 0, reinterpret_cast<LPARAM>(&ti));   // (as SynthForm::tip made them)
        ti.uFlags = TTF_SUBCLASS;
        ti.uId = it->second.rect_id;   // (its rectangle: synth_form_update_tips at the layout's end)
        SendMessageW(f.tips, what, 0, reinterpret_cast<LPARAM>(&ti));
    };
    const HWND focus = GetFocus();
    HWND after = HWND_TOP;
    for (HWND c : moving) {
        tips(TTM_DELTOOLW, c, from);
        SetParent(c, to);
        SetWindowPos(c, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        after = c;
        tips(TTM_ADDTOOLW, c, to);
    }
    if (focus && GetFocus() != focus && std::find(moving.begin(), moving.end(), focus) != moving.end()) SetFocus(focus);
}

void layout_page(Page& p)
{
    SynthForm& f = p.f;
    if (!p.ready || p.in_layout || !f.hwnd || !f.view) return;
    if (p.reset_note) SetWindowTextW(p.reset_note, host().own_reset() ? host().reset_note().c_str() : L"Resetting keeps the sound bank and the recent banks.");
    RECT cr;
    GetClientRect(f.hwnd, &cr);
    if (cr.right <= 0 || cr.bottom <= 0) return;
    // at 50 % with the pixel font the settings' rows are wider than designed (their labels grew to the
    // measured text); a column is at least as wide as its widest row, and the window at least as wide as one column.
    int pixelColNeed = 0;
    if (ui::pixel_font_on(f.ctx->scale_percent()) || f.ctx->scale_percent() < 100) {   // also the normal font at 50 %, whose text is wider than designed
        for (const Page::LGroup& g : p.groups)
            for (const Page::LItem& it : g.items) if (!it.stretch) pixelColNeed = std::max<int>(pixelColNeed, it.r.right + f.px(4));
        const int needCW = pixelColNeed + 2 * f.px(10) + GetSystemMetrics(SM_CXVSCROLL);
        RECT wr;
        GetWindowRect(f.hwnd, &wr);
        const int ncw = (wr.right - wr.left) - cr.right;
        f.min_w = std::max(f.min_w, needCW + ncw);
        if (cr.right < needCW && !IsZoomed(f.hwnd)) {
            SetWindowPos(f.hwnd, nullptr, 0, 0, needCW + ncw, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            GetClientRect(f.hwnd, &cr);
        }
    }
    p.in_layout = true;
    apply_advanced(p);
    const int CW = cr.right, CH = cr.bottom;
    const int M = f.px(10), gap = f.px(14), ggap = f.px(12);
    const int fontH = f.ctx->font_height();
    const int th = fontH + 2;
    const UINT fl = SWP_NOZORDER | SWP_NOACTIVATE;
    auto put = [&](HWND h, int x, int y, int w, int hh) { if (h) SetWindowPos(h, nullptr, x, y, w, hh, fl); };

    // header
    // (project decision): measured
    // in the bold font the box draws its word in (the normal font's width left "LIMIT" touching both sides of the box at 50 %)
    const int clipW = std::max(f.px(52), ui::pixel_font_on(f.ctx->scale_percent()) ? text_px(f.ctx->ui_bold_font(), L"LIMIT") + f.px(16) : 0), sbw = GetSystemMetrics(SM_CXVSCROLL);
    // places the header in the width CW and returns its height (HH); from: 0, or how far the page is scrolled when the header scrolls
    auto place_header = [&](int CW, int from) {
    const int rowW = CW - 2 * M;
    int y = f.px(6) - from;
    for (const Page::LItem& it : p.top_items) SetWindowPos(it.h, nullptr, M + it.r.left, y + it.r.top, 0, 0, fl | SWP_NOSIZE);   // the host's pinned top
    const int top_now = p.top_h > 0 ? host().fit_header_top(f, rowW) : -1;   //
    if (p.top_h > 0) y += top_now >= 0 ? top_now : f.px(p.top_h);
    const int lw = rowW * 38 / 100, pw = rowW * 26 / 100;
    put(p.level_label, M, y, lw, th);
    put(p.peak_label, M + lw, y, pw, th);
    put(p.clipped_label, M + lw + pw, y, rowW - lw - pw - (ui::pixel_font_on(f.ctx->scale_percent()) ? f.px(10) : 0), th);   // not at the window edge
    y += th + f.px(4);
    const int barH = th + (ui::pixel_font_on(f.ctx->scale_percent()) ? 2 : 0);   // the bold pixel letters touched the box's lower edge
    put(p.bar, M, y, rowW - clipW - f.px(6), barH);
    put(p.clip, CW - M - clipW, y, clipW, barH);
    y += barH + f.px(6);
    const int volH = f.px(28), volLabelW = std::max(f.px(56), f.text_need(p.vol_label));   // measured with the pixel font
    put(p.vol_label, M, y + f.px(4), volLabelW, th);
    put(p.vol_slider, M + volLabelW, y, rowW - volLabelW - clipW - f.px(6), volH);
    put(p.vol_value, CW - M - clipW, y + f.px(4), clipW, th);
    y += volH + f.px(2);
    if (host().show_limiter()) { put(p.limiter, M, y, std::max(f.px(110), f.text_need(p.limiter)), f.px(20)); y += f.px(24); }   // none for the player's BASSMIDI
    else ShowWindow(p.limiter, SW_HIDE);
    put(p.hdr_divider, M, y, std::max(1, rowW), 2);
    return y + f.px(6) + from;
    };
    const int rowW = CW - 2 * M;
    int HH = place_header(CW, 0);

    // footer: the buttons flow, wrapping when the window is narrow
    struct Placed { HWND h; int x, row, w; bool label; };
    std::vector<Placed> placed;
    int fx = M, row = 0;
    for (const Page::FootItem& it : p.foot) {
        // as wide as its text in any font: in the Synth app at 50 % (no pixel font there) text shrinks less than its box did
        wchar_t words[160] = {};
        GetWindowTextW(it.h, words, 159);
        const int own = f.ctx->text_width(words) + (it.is_label ? f.px(2) : 2 * f.ctx->button_padding() + f.px(4));
        const int w = std::min(std::max(f.px(it.w), std::max(f.text_need(it.h), it.h == p.boxes_check ? 0 : own)), rowW);   //
        if (fx > M && fx + w > CW - M) { fx = M; ++row; }
        placed.push_back({ it.h, fx, row, w, it.is_label });
        fx += w + f.px(6);
    }
    const int rows = row + 1;
    p.status_rows = status_rows_needed(p, rowW);   // as many rows as the message needs
    const int statusH = p.status_rows * fontH + f.px(4);
    // the status line never touches the scrolling view above it; 4 px at 50 % (2 px read as the note
    // overlapping the half-shown row at the view's bottom)
    // at 75 % too (no gap: the view's half-shown "QUEUE" heading touched the note and read as overlap)
    // also above a message of three rows or more
    const int statusGap = (p.status_rows > 0 ||   // above every message (at 100 % it touched the half-shown row)
                           ui::pixel_font_on(f.ctx->scale_percent()) || f.ctx->scale_percent() < 100) ? f.px(8) : 0;
    const int FH = statusGap + statusH + f.px(2) + 2 + f.px(6) + rows * f.px(32) + f.px(2);
    const int footTop = CH - FH;
    put(p.status, M, footTop + statusGap, rowW, statusH);
    put(f.divider, M, footTop + statusGap + statusH + f.px(2), std::max(1, rowW), 2);
    const int btnTop = footTop + statusGap + statusH + f.px(2) + 2 + f.px(6);
    for (const Placed& it : placed) put(it.h, it.x, btnTop + it.row * f.px(32) + (it.label ? f.px(4) : 0), it.w, it.label ? th : it.h == p.boxes_check ? f.px(26) : f.button_height(26));

    // the scrolling part: which columns, which groups where
    // the smallest height leaves room for three to four setting rows between the pinned rows (at 150 and 200 % the settings
    // vanished), counted with a one-row message so that a longer one does not make the window grow; never taller than the screen.
    // where the screen has no room for that (200 % on a 768-pixel screen: the pinned rows alone fill it), the header scrolls
    // with the settings, so that everything is reached by the scroll bar, the wheel and the Tab key; the message and the buttons stay.
    {
        RECT wr;
        GetWindowRect(f.hwnd, &wr);
        const int nch = (wr.bottom - wr.top) - CH;
        const int pinned = HH + FH - std::max(0, p.status_rows - 1) * fontH;
        int least = std::max(f.px(360), pinned + f.px(100)) + nch;
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (screen_info(MonitorFromWindow(f.hwnd, MONITOR_DEFAULTTONEAREST), mi)) least = std::min<int>(least, mi.rcWork.bottom - mi.rcWork.top);
        f.min_h = least;
        if (wr.bottom - wr.top < least && !IsZoomed(f.hwnd)) {
            p.in_layout = false;   // WM_SIZE lays the page out again at the new height
            SetWindowPos(f.hwnd, nullptr, 0, 0, wr.right - wr.left, least, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            keep_on_screen(f.hwnd);   // a window that stood low would have its buttons below the screen's edge
            return;
        }
        scroll_header(p, CH - pinned < f.px(100));
    }
    int top0 = 0;   // where the settings begin in the scrolling part
    if (p.header_scrolls) top0 = HH = place_header(CW - sbw, f.scroll_pos);
    const int VH = std::max(0, p.header_scrolls ? footTop : footTop - HH);
    const size_t G = p.groups.size() - 1;   // the settings groups; the statistics follow
    // only the groups shown now take part (a host's mode switch hides some); a group that changes is hidden or shown
    // whole (its controls that were hidden before stay hidden; ADVANCED's box follows apply_advanced, the voice note the voice limit)
    std::vector<size_t> vis;
    for (size_t i = 0; i < G; ++i) {
        Page::LGroup& g = p.groups[i];
        const bool now = !g.visible || g.visible();
        if (now != g.shown) {
            g.shown = now;
            for (Page::LItem& it : g.items) {
                if (!now) { it.was_visible = (GetWindowLongW(it.h, GWL_STYLE) & WS_VISIBLE) != 0; ShowWindow(it.h, SW_HIDE); }
                else if (it.h != p.adv_check && !p.adv_row_of.count(it.h) && it.was_visible) ShowWindow(it.h, SW_SHOWNA);
            }
            if (i == static_cast<size_t>(p.voice_group) && p.voice_note) ShowWindow(p.voice_note, now && p.voice_extreme ? SW_SHOWNA : SW_HIDE);
        }
        if (now) vis.push_back(i);
    }
    const size_t V = vis.size();
    struct Plan { int n = 1, colW = 0; size_t cut1 = 0, cut2 = 0; int colH[3] = { 0, 0, 0 }; int content = 0; int stats_y = 0; size_t fcut1 = 0, fcut2 = 0; std::vector<int> fh; int fy = 0; };
    auto gh = [&](size_t i) {
        const Page::LGroup& g = p.groups[i];
        int h = f.px((i == G && p.details_open) || (i == p.adv_group && !p.advanced_open) ? g.h2
                     : i == p.adv_group ? g.h - adv_hidden_above(p, p.adv_rows.size()) : g.h);   // (g.h2: Details shown / ADVANCED closed; B2b: hidden rows)
        if (i == p.voice_group && p.voice_extreme) h += f.px(p.voice_extra_h);
        return h;
    };
    auto make_plan = [&](int availW, int fullW) {
        Plan pl;
        const int cwd = MulDiv(availW, 100, std::max(1, f.px(100)));
        const int fwd = MulDiv(fullW, 100, std::max(1, f.px(100)));   // the column count follows the full client width: the scroll bar taking its strip must not drop a column
        pl.n = fwd >= 1208 ? 3 : fwd >= 808 ? 2 : 1;
        const int colD = std::max(380, std::min(480, (cwd - 20 - (pl.n - 1) * 14) / pl.n));
        pl.colW = std::max(f.px(colD), pixelColNeed);   // (0 unless the pixel font is on)
        while (pixelColNeed > 0 && pl.n > 1 && pl.n * pl.colW + (pl.n - 1) * gap + 2 * M > availW) --pl.n;   // (wider columns: fewer fit)
        auto span = [&](size_t a, size_t b) { int h = 0; for (size_t k = a; k < b; ++k) h += gh(vis[k]) + (k > a ? ggap : 0); return h; };
        int best = INT_MAX;
        pl.cut1 = pl.cut2 = V;
        if (pl.n == 1) { pl.cut1 = pl.cut2 = V; pl.colH[0] = span(0, V); }
        else if (pl.n == 2) {
            for (size_t c = 1; c < V; ++c) { const int m = std::max(span(0, c), span(c, V)); if (m < best) { best = m; pl.cut1 = c; pl.cut2 = V; } }
            pl.colH[0] = span(0, pl.cut1); pl.colH[1] = span(pl.cut1, V);
        } else {
            for (size_t c = 1; c < V; ++c) for (size_t d = c + 1; d < V; ++d) {
                const int m = std::max(span(0, c), std::max(span(c, d), span(d, V)));
                if (m < best) { best = m; pl.cut1 = c; pl.cut2 = d; }
            }
            pl.colH[0] = span(0, pl.cut1); pl.colH[1] = span(pl.cut1, pl.cut2); pl.colH[2] = span(pl.cut2, V);
        }
        const int tall = std::max(pl.colH[0], std::max(pl.colH[1], pl.colH[2]));
        pl.stats_y = top0 + M + tall + ggap;
        // the figures' groups flow into the same number of columns (never split), cut where the tallest column is lowest
        const size_t FG = p.fgroups.size();
        pl.fh.assign(FG, 0);
        for (size_t i = 0; i < FG; ++i) pl.fh[i] = layout_figure_group(p, p.fgroups[i], 0, 0, pl.colW, false);
        auto fspan = [&](size_t a, size_t b) { int h = 0, cnt = 0; for (size_t i = a; i < b; ++i) if (pl.fh[i] > 0) { h += pl.fh[i] + (cnt++ ? ggap : 0); } return h; };
        int fbest = INT_MAX;
        pl.fcut1 = pl.fcut2 = FG;
        if (pl.n == 2) {
            for (size_t c = 0; c <= FG; ++c) { const int m = std::max(fspan(0, c), fspan(c, FG)); if (m < fbest) { fbest = m; pl.fcut1 = c; pl.fcut2 = FG; } }
        } else if (pl.n == 3) {
            for (size_t c = 0; c <= FG; ++c) for (size_t d = c; d <= FG; ++d) {
                const int m = std::max(fspan(0, c), std::max(fspan(c, d), fspan(d, FG)));
                if (m < fbest) { fbest = m; pl.fcut1 = c; pl.fcut2 = d; }
            }
        }
        const int ftall = std::max(fspan(0, pl.fcut1), std::max(fspan(pl.fcut1, pl.fcut2), fspan(pl.fcut2, FG)));
        pl.fy = pl.stats_y + gh(G) + f.px(6);
        pl.content = pl.fy + ftall + M;
        return pl;
    };
    Plan pl = make_plan(CW, CW);
    bool bar = pl.content > VH;
    if (bar) pl = make_plan(CW - sbw, CW);
    const int range = bar ? std::max(0, pl.content - VH) : 0;
    p.columns = pl.n;
    p.group_col.assign(p.groups.size(), 0);
    p.col_x0 = M; p.col_pitch = pl.colW + gap; p.col_w = pl.colW;
    if (f.scroll_pos > range) { f.scroll_pos = range; if (p.header_scrolls) place_header(CW - sbw, range); }
    f.scroll_range = range;
    f.view_height = VH;
    SendMessageW(f.view, WM_SETREDRAW, FALSE, 0);
    if (range > 0) {
        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = pl.content - 1;
        si.nPage = static_cast<UINT>(VH);
        si.nPos = f.scroll_pos;
        SetScrollInfo(f.view, SB_VERT, &si, FALSE);
        ShowScrollBar(f.view, SB_VERT, TRUE);
    } else {
        f.scroll_pos = 0;
        f.wheel_rest = 0;
        ShowScrollBar(f.view, SB_VERT, FALSE);
    }
    SetWindowPos(f.view, nullptr, 0, p.header_scrolls ? 0 : HH, CW, VH, fl);
    auto place_group = [&](size_t i, int gx, int gy) {
        const Page::LGroup& g = p.groups[i];
        for (const Page::LItem& it : g.items) {
            const auto row = i == p.adv_group ? p.adv_row_of.find(it.h) : p.adv_row_of.end();   // B2b: ADVANCED's rows below hidden ones move up
            const int x = gx + it.r.left, yy = gy - f.scroll_pos + it.r.top - (row != p.adv_row_of.end() ? f.px(adv_hidden_above(p, row->second)) : 0);
            if (it.stretch) SetWindowPos(it.h, nullptr, x, yy, std::max(f.px(40), pl.colW - static_cast<int>(it.r.left)), it.h_px, fl);
            else SetWindowPos(it.h, nullptr, x, yy, 0, 0, fl | SWP_NOSIZE);
        }
        if (i == p.voice_group && p.voice_note)
            SetWindowPos(p.voice_note, nullptr, gx, gy - f.scroll_pos + f.px(p.voice_row_h), pl.colW, f.px(p.voice_extra_h - 4), fl);
    };
    size_t a = 0;
    for (int c = 0; c < pl.n; ++c) {
        const size_t b = c == 0 ? pl.cut1 : c == 1 ? pl.cut2 : V;
        int gy = top0 + M;
        for (size_t k = a; k < b; ++k) { const size_t i = vis[k]; place_group(i, M + c * (pl.colW + gap), gy); p.group_col[i] = c; gy += gh(i) + ggap; }
        a = b;
    }
    place_group(G, M, pl.stats_y);
    if (p.band.hwnd()) SetWindowPos(p.band.hwnd(), nullptr, 0, 0, pl.n * pl.colW + (pl.n - 1) * gap, gh(G) - f.px(2), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);   // (the status line is as wide as the columns)
    // the figures, in the columns under the status line
    apply_figure_mode(p);
    {
        size_t fa = 0;
        for (int c = 0; c < 3; ++c) {
            const size_t fb = c == 0 ? pl.fcut1 : c == 1 ? pl.fcut2 : p.fgroups.size();
            int gy = pl.fy;
            for (size_t i = fa; i < fb; ++i) {
                const int h = layout_figure_group(p, p.fgroups[i], M + c * (pl.colW + gap), gy - f.scroll_pos, pl.colW, true);
                if (h > 0) gy += h + ggap;
            }
            fa = fb;
        }
    }
    point_rings(p);
    SendMessageW(f.view, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(f.view, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    RedrawWindow(f.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
    synth_form_update_tips(f);
    p.in_layout = false;
}

// Shows or hides the Details rows (under the figures); the page is laid out again.
// "The FM Synth window is a little slow to open"; the Sonivox window too): the Details figures' labels and
// frames (23 figures, 4 each: 92 of the window's 234 labels, all hidden until Details is shown) are made the first time Details is
// shown instead of at every opening. The same calls in the same order as at the opening, under the same parent; layout_page places
// them, and sets the boxes layout's font and alignment on their numbers again (applied_boxes). Made inside the click, before any
// painting, so nothing is drawn where they were made. Measured: the pictures with and without Details, table and boxes, are the same.
void build_detail_figures(Page& p)
{
    if (p.details_built) return;
    p.details_built = true;
    SynthForm& f = p.f;
    const auto saved_parent = f.parent;
    f.parent = f.view;
    const int rowH = p.fig_row_h;
    for (Page::FGroup& g : p.fgroups)
        for (int id : g.ids) {
            Page::Fig& fg = p.figs[id];
            if (!fg.detail || fg.name) continue;
            fg.frame = f.label(L"", 0, 0, 10, 10, SS_ETCHEDFRAME);
            fg.name = f.label(L"", 0, 0, 100, rowH - 1, SS_NOPREFIX | SS_ENDELLIPSIS);
            fg.num = f.label(L"", 0, 0, 50, rowH - 1, SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS);
            fg.unit = f.label(L"", 0, 0, 50, rowH - 1, SS_NOPREFIX | SS_ENDELLIPSIS);
            p.cells[id] = fg.name;
            for (const PanelFigureGroupDef& gd : p.src->groups())   // UISYN4: their tips, as the other figures have
                for (const PanelFigureDef& fd : gd.figs)
                    if (fd.id == id && !fd.tip.empty()) { f.tip(fg.name, fd.tip, fg.num); f.tip(fg.unit, fd.tip); }
        }
    f.parent = saved_parent;
    p.applied_boxes = -1;
}

void show_details(Page& p, bool open)
{
    if (open) build_detail_figures(p);
    p.details_open = open;
    layout_page(p);
    refresh_page(p);
}

// The display pacer while the main window's live update is not running (MIDI In while stopped): on while the synth runs.
void follow_pacer(Page& p, bool on)
{
    LivePages::instance().follow(p.f.hwnd, on);   // with the other live pages, under the shared drawing rule (live_pages.h)
}

bool main_update_running(const Page& p) { return p.last_main_refresh != 0 && static_cast<LONG>(GetTickCount() - p.last_main_refresh) < 300; }   // (signed: see LivePages::recent)

// after a refresh, whether the page shows movement: MIDI arrived since the last look, voices sound, the meter's bar is
// above its floor, or the CLIP/LIMIT light is in its bright or lighter second. Remembers the time it last did.
void note_activity(Page& p)
{
    const uint64_t in = host().output().messages_in();
    const bool arrived = in != p.last_in;
    p.last_in = in;
    const LONG hold = static_cast<LONG>(p.bright_until - GetTickCount());
    if (p.live.open && (arrived || p.host_moving || p.live.s.voices > 0 || p.bar_drawn > 0 || (hold > 0 && hold <= 1000))) p.last_active = GetTickCount() | 1u;
}

// True while the page should follow the display pacer on its own: movement seen within the last second.
bool page_moving(const Page& p) { return p.last_active != 0 && static_cast<LONG>(GetTickCount() - p.last_active) < 1000; }   // (signed: see LivePages::recent)

void fill_recent(Page& p)
{
    SendMessageW(p.recent, CB_RESETCONTENT, 0, 0);
    p.recent_paths = host().output().recent_banks();
    if (p.recent_paths.empty()) SendMessageW(p.recent, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"(none yet: banks you open appear here)"));
    for (const std::wstring& path : p.recent_paths) SendMessageW(p.recent, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(path.c_str()));
    SendMessageW(p.recent, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    EnableWindow(p.recent, !p.recent_paths.empty() && !host().output().bank_loading());
}

// project decision: loading SGM "causes the MIDIBottleneck Player UI to hang"): a bank chosen here loads on a thread
// of its own (SonivoxWinOutput::begin_bank_load). Meanwhile the status line says "Loading ..." and the four bank controls are greyed,
// so no second choice can start beside it. The end is posted to a message-only window made on the window thread at the first
// page, so the choice is saved (and the page, when open, shows it) even when the page was closed during the load.
const UINT kBankLoadedMessage = WM_APP + 1;   // lParam: the SonivoxPanelHost whose page started the load (hosts live as long as the program)
HWND g_bank_reply = nullptr;

// also the "Mono" and "16,000 Hz" boxes and "Reset all settings...", which restart the synth (and load the bank again) on
// the same thread. Controls of a page that is "Not in use" stay greyed (apply_in_use gives them back when it is in use again).
// Windows takes the keyboard from a control that is greyed and gives it to nobody. The one that was used has it again when the
// load or restart is over, unless the user went to another control; from another window, when this one is in front again (refresh_page).
void give_focus_back(Page& p)
{
    if (!p.focus_back) return;
    const HWND page = GetAncestor(p.focus_back, GA_ROOT), k = GetFocus();
    if (GetActiveWindow() != page) return;
    if (k && k != page) p.focus_back = nullptr;
    else if (IsWindowEnabled(p.focus_back)) { SetFocus(p.focus_back); p.focus_back = nullptr; }
}

void set_bank_controls(Page& p)
{
    const bool loading = host().output().bank_loading();
    const bool idle = !loading && !p.unused_on;
    if (loading)
        if (const HWND k = GetFocus())
            for (const HWND c : { p.builtin_button, p.open_button, p.gm_button, p.recent, p.speed_mono, p.speed_16k, p.reset_button })
                if (c == k) p.focus_back = k;
    EnableWindow(p.builtin_button, idle);
    EnableWindow(p.open_button, idle);
    EnableWindow(p.gm_button, idle && SonivoxWinOutput::windows_gm_available());
    EnableWindow(p.recent, idle && !p.recent_paths.empty());
    if (p.speed_mono) EnableWindow(p.speed_mono, idle);
    if (p.speed_16k) EnableWindow(p.speed_16k, idle);
    if (p.reset_button) EnableWindow(p.reset_button, !loading);
    give_focus_back(p);
}

std::vector<SonivoxPanelHost*> g_jobs_unanswered;   // hosts whose load or restart has not reached bank_loaded() yet

void bank_loaded(SonivoxPanelHost* h)
{
    g_jobs_unanswered.erase(std::remove(g_jobs_unanswered.begin(), g_jobs_unanswered.end(), h), g_jobs_unanswered.end());
    const SonivoxWinOutput::BankLoadResult r = h->output().bank_load_result();
    if (r.job != SonivoxWinOutput::kBankJob) {   // a restart for "Mono", "16,000 Hz" or "Reset all settings" (saved already)
        if (!g_page || g_host != h) return;
        Page& p = *g_page;
        if (!r.ok) set_status(p, widen((r.job == SonivoxWinOutput::kResetJob ? "The settings are back to their starting values, but the sound output could not restart. " : "") + r.error));
        else if (h->output().bank_mode() != SonivoxWinOutput::kBuiltIn) set_status(p, L"Sound bank loaded.");
        set_bank_controls(p);
        refresh_page(p);
        return;
    }
    if (r.ok) h->output().bank_load_changed();   // the change callback select_dls_file calls, here on the window thread
    h->save();
    if (!g_page || g_host != h) return;
    Page& p = *g_page;
    if (r.ok) set_status(p, r.mode == SonivoxWinOutput::kWindowsGm ? L"Using Windows' own sounds (gm.dls), read where they are; the file is not copied." : L"Sound bank loaded.");
    else set_status(p, widen((r.mode == SonivoxWinOutput::kWindowsGm ? "Could not load gm.dls. " : "Could not load that file. ") + r.error));
    if (r.ok) p.note_again = true;   // (what the new bank's note says, also when it is the earlier one's words)
    fill_recent(p);
    set_bank_controls(p);
    refresh_page(p);
}

LRESULT CALLBACK bank_reply_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == kBankLoadedMessage) { bank_loaded(reinterpret_cast<SonivoxPanelHost*>(l)); return 0; }
    return DefWindowProcW(h, m, w, l);
}

HWND bank_reply_window()
{
    if (g_bank_reply) return g_bank_reply;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = bank_reply_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MidiBnSonivoxBankReply";
    RegisterClassW(&wc);   // (a second registration fails harmlessly)
    g_bank_reply = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    return g_bank_reply;
}

void start_bank_load(Page& p, SonivoxWinOutput::BankMode mode, const std::wstring& path)
{
    SonivoxPanelHost* h = &host();
    const HWND reply = bank_reply_window();
    if (!reply) {   // no message window (never seen): load here as before
        std::string err;
        const bool ok = mode == SonivoxWinOutput::kWindowsGm ? h->output().select_windows_gm(err) : h->output().select_dls_file(path, err);
        if (ok) set_status(p, mode == SonivoxWinOutput::kWindowsGm ? L"Using Windows' own sounds (gm.dls), read where they are; the file is not copied." : L"Sound bank loaded.");
        else set_status(p, widen((mode == SonivoxWinOutput::kWindowsGm ? "Could not load gm.dls. " : "Could not load that file. ") + err));
        h->save(); fill_recent(p); refresh_page(p);
        return;
    }
    const std::wstring name = mode == SonivoxWinOutput::kWindowsGm ? std::wstring(L"Windows' own gm.dls") : path.substr(path.find_last_of(L"\\/") + 1);
    set_status(p, L"Loading " + name + L"...");
    if (!h->output().begin_bank_load(mode, path, [reply, h] { PostMessageW(reply, kBankLoadedMessage, 0, reinterpret_cast<LPARAM>(h)); })) {
        set_status(p, L"A sound bank is still loading; choose again when it is done.");
        return;
    }
    g_jobs_unanswered.push_back(h);
    if (g_page) set_bank_controls(*g_page);   // (a load Windows refused a thread for has ended already: the posted end re-enables them)
}

// "Mono" and "16,000 Hz" restart the synth when another Sonivox build plays, and the restart loads the chosen
// bank again: on the bank load's thread (SonivoxWinOutput::begin_speed_change), with the same "Loading ..." line and greyed controls.
// `mono` and `rate16k` as set_speed takes them (-1 automatic, 0 off, 1 on).
void start_speed_change(Page& p, int mono, int rate16k)
{
    SonivoxPanelHost* h = &host();
    SonivoxWinOutput& v = h->output();
    const HWND reply = bank_reply_window();
    if (!reply) {   // no message window (never seen): here as before
        std::string err;
        if (!v.set_speed(mono, rate16k, err)) set_status(p, widen(err));
        h->save();
        return;
    }
    const SonivoxWinOutput::RestartStart s = v.begin_speed_change(mono, rate16k, [reply, h] { PostMessageW(reply, kBankLoadedMessage, 0, reinterpret_cast<LPARAM>(h)); });
    if (s == SonivoxWinOutput::kRestartBusy) {   // (the boxes are greyed meanwhile, so only a click already queued gets here)
        set_status(p, L"A sound bank is still loading; choose again when it is done.");
        refresh_page(p);   // the box shows the setting again
        return;
    }
    h->save();
    if (s != SonivoxWinOutput::kRestartStarted) return;
    g_jobs_unanswered.push_back(h);
    if (v.bank_mode() != SonivoxWinOutput::kBuiltIn) set_status(p, L"Loading the sound bank...");
    if (g_page) set_bank_controls(*g_page);
}

void show_voice_note(Page& p, int voices)
{
    // "notes sounding at once" is a tooltip now; the warning shows (under the list, the group grows) only when extreme
    const bool extreme = voices > kVoiceExtreme;
    set_text_if_changed(p.voice_note, L"Extreme: this many voices can slow the PC down a lot. Use it only on a fast PC, for very dense songs.");
    p.f.colors[p.voice_note] = kWarning;
    ShowWindow(p.voice_note, extreme && group_visible(p, static_cast<size_t>(p.voice_group)) ? SW_SHOWNA : SW_HIDE);
    InvalidateRect(p.voice_note, nullptr, TRUE);
    p.f.colors[p.voice_combo] = voice_row_text(voices, false);   // extreme values show in the warning colour
    InvalidateRect(p.voice_combo, nullptr, TRUE);
    if (extreme != p.voice_extreme) { p.voice_extreme = extreme; layout_page(p); }
}

void close_page()
{
    if (!g_page) return;
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    g_page_window = nullptr;
    HWND w = g_page->f.hwnd;
    if (w) { save_window_rect(w); KillTimer(w, 1); }   // the window's place and size are remembered
    LivePages::instance().remove(w);
    // the host may keep controls it re-makes in the next page (the synth app clones them from the old ones). Controls
    // hidden only because their group was hidden (a mode switch) get their own visibility back first, so the next page sees them as
    // the first page did; the style bit only, nothing is painted (the window goes away below).
    for (Page::LGroup& gr : g_page->groups)
        if (!gr.shown)
            for (Page::LItem& it : gr.items)
                if (it.was_visible && it.h) SetWindowLongW(it.h, GWL_STYLE, GetWindowLongW(it.h, GWL_STYLE) | WS_VISIBLE);
    if (g_host) g_host->page_closing();
    // Destroy the window first (its procedure still points at the form), then the form.
    std::unique_ptr<Page> p = std::move(g_page);
    if (w) DestroyWindow(w);
}


void open_page(HWND owner, ui::UiContext* ctx)
{
    if (g_page) {
        ::midibn::back::show(g_page->f.hwnd, SW_SHOWNORMAL);   // (stay_in_back.h)
        ::midibn::back::bring_to_front(g_page->f.hwnd);
        return;
    }
    sfi::open_mark("start");   // test (--open-timing)
#ifdef MIDIBN_WIN98_BUILD
    // Trial 13 ("The Sonivox synth window takes 16 seconds to open (On the Win98 Pentium 200 it took roughly 1.5
    // seconds)"): how long each part of opening takes, written to midibn9x-synthwindow.txt (one block per opening).
    const DWORD open_t0 = GetTickCount();
#endif
    register_drawn_class();
    register_view_class();
    g_page.reset(new Page());
    Page& p = *g_page;
    HostView s = host_view();
    SonivoxWinOutput& sv = s.sonivox;
    p.f.ctx = ctx;
    p.f.on_close_page = [] { close_page(); if (g_host) g_host->closed(); };   // WM_APP + 1 and + 2 of the form window (were calls in its procedure)
    p.f.on_rebuild_page = [](HWND h) {
        HWND owner = GetWindow(h, GW_OWNER);
        ui::UiContext* c = g_page ? g_page->f.ctx : nullptr;
        // no vanishing and fading back on a rebuild (Reset all settings): a still copy holds the old window's place,
        // and neither the old nor the new window animates (for a rebuild only; ordinary openings keep Windows' animation)
        sfi::rebuild_cover_show(h);
        sfi::no_transitions(h);
        // the new window opens where the old one was. Without a saved place (--no-settings, --position) it went to the
        // standard place beside the main window: the first Reset of a test launch moved it about 140 pixels (filmed on Windows 7).
        RECT old_r;
        const bool keep_place = GetWindowRect(h, &old_r) != 0 && !IsIconic(h);
        close_page();
        if (keep_place) {
            sfi::g_form_start_set = true; sfi::g_form_start_x = old_r.left; sfi::g_form_start_y = old_r.top;
            // and its size (without a saved place the new window had the first opening's size)
            g_rebuild_w = old_r.right - old_r.left; g_rebuild_h = old_r.bottom - old_r.top;
        }
        const bool no_anim = sfi::g_open_no_animation;
        sfi::g_open_no_animation = true;
        if (c) open_page(owner, c);
        sfi::g_open_no_animation = no_anim;
        // the new window is painted whole at once (the scrolling area stayed blank after Reset)
        if (g_page && g_page->f.hwnd) RedrawWindow(g_page->f.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        sfi::rebuild_cover_end(g_page ? g_page->f.hwnd : nullptr);
    };
    p.f.soundfont_types = [] { return host().soundfont_types(); };
    p.f.on_soundfont = [&p](const std::wstring& path) {   // what "Open soundfont..." does with a chosen file; nothing while it is greyed
        if (host().open_soundfont(path) || !IsWindowEnabled(p.open_button) || host().output().bank_loading()) return;
        start_bank_load(p, SonivoxWinOutput::kDlsFile, path);
    };
    p.f.on_close = [] { PostMessageW(g_page ? g_page->f.hwnd : nullptr, WM_APP + 1, 0, 0); };
    // the window can be resized. First opening: 560 wide and 720 high (design units), never taller than the work area of the
    // screen the player is on; later openings: the remembered place and size, when that place is still on a screen.
    const DWORD wstyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
    RECT nc = { 0, 0, 0, 0 };
    AdjustWindowRectEx(&nc, wstyle, FALSE, 0);
    int first_h = ui::pixel_font_on(ctx->scale_percent()) ? 1200 : 720;   // /7: the pixel font's rows are taller; 1200 design units show the event buffer section whole (the screen height still caps it)
    {
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        RECT anchor_rect;
        HMONITOR anchor_mon = nullptr;
        sfi::form_anchor(owner, anchor_rect, anchor_mon);   // never the primary screen by default
        // rounded down, so the window is never taller than the screen. MulDiv rounded to the nearest unit: at 200 % on
        // a 1080-pixel screen the window came out 1081 pixels tall (measured), and the Sonivox picture at 200 % was refused for it.
        if (screen_info(anchor_mon, mi))
            first_h = std::min(first_h, static_cast<int>(static_cast<long long>((mi.rcWork.bottom - mi.rcWork.top) - (nc.bottom - nc.top)) * 100 / std::max(1, ctx->px(100))));
        first_h = std::max(first_h, 360);
    }
    // (project decision: the synth windows' opening "is doing unnecessary extra work (this seems to also be happening with the
    // Sonivox synth window)"): made hidden, so the move to the saved place and size and the controls made before the first layout are not
    // drawn; shown once after show_details has laid it out.
    p.f.hwnd = create_form_window(owner, ctx, host().title().c_str(), 560, first_h, &p.f, false, true, true);
    DragAcceptFiles(p.f.hwnd, TRUE);   //
    if (!p.f.hwnd) { g_page.reset(); return; }
    sfi::open_mark("Sonivox: window made");
    {
        RECT mr = { 0, 0, ctx->px(424), ctx->px(360) };
        AdjustWindowRectEx(&mr, wstyle, FALSE, 0);
        p.f.min_w = mr.right - mr.left;
        p.f.min_h = mr.bottom - mr.top;
        IniFile ini;
        if (g_remember_place && !s.ini_path.empty()) ini.load(s.ini_path);   // no saved place under --position / --no-settings
        RECT sr;
        sr.left = ini.get_int(key("window_x"), 0, -100000, 100000);
        sr.top = ini.get_int(key("window_y"), 0, -100000, 100000);
        int w = ini.get_int(key("window_w"), 0, 0, 100000), h = ini.get_int(key("window_h"), 0, 0, 100000);
        sr.right = sr.left + w;
        sr.bottom = sr.top + h;
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        HMONITOR mon = (w > 0 && h > 0) ? MonitorFromRect(&sr, MONITOR_DEFAULTTONULL) : nullptr;   // a place on a screen that is gone is ignored
        if (mon && screen_info(mon, mi)) {
            const RECT& a = mi.rcWork;
            w = std::max<int>(p.f.min_w, std::min<int>(w, a.right - a.left));
            h = std::max<int>(p.f.min_h, std::min<int>(h, a.bottom - a.top));
            const int x = std::max<int>(a.left, std::min<int>(sr.left, a.right - w));
            const int y = std::max<int>(a.top, std::min<int>(sr.top, a.bottom - h));
            SetWindowPos(p.f.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (sfi::g_form_start_set) {   // --position wins over the saved place (hard rule: programs start at an explicit position)
        const bool sized = g_rebuild_w > 0 && g_rebuild_h > 0;   // a rebuild also keeps the old window's size
        SetWindowPos(p.f.hwnd, nullptr, sfi::g_form_start_x, sfi::g_form_start_y, sized ? std::max<int>(p.f.min_w, g_rebuild_w) : 0,
                     sized ? std::max<int>(p.f.min_h, g_rebuild_h) : 0, SWP_NOZORDER | SWP_NOACTIVATE | (sized ? 0u : static_cast<UINT>(SWP_NOSIZE)));
        sfi::g_form_start_set = false;
    }
    g_rebuild_w = g_rebuild_h = 0;
    g_page_window = p.f.hwnd;
    g_hook = SetWindowsHookExW(WH_GETMESSAGE, page_hook, nullptr, GetCurrentThreadId());
    SynthForm& f = p.f;
    const int fhd = std::max(14, MulDiv(ctx->font_height(), 100, std::max(1, ctx->px(100))));   // the text height in design units
    const int th = ctx->font_height() + 2;   // the bar and the CLIP box are as tall as the CLIP text

    // the host's pinned top (the synth app's "Sound engine:" switch), above the meter; layout_page places it
    {
        std::map<HWND, bool> before;
        for (HWND c = GetWindow(f.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) before[c] = true;
        p.top_h = std::max(0, host().build_header_top(f));
        for (HWND c = GetWindow(f.hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            if (!before.count(c)) { Page::LItem it = { c, child_rect(c, f.hwnd), false, 0 }; p.top_items.push_back(it); }
    }

    // ---- the pinned header (children of the form): the meter, the volume, Limiter (the meter next to the volume)
    p.level_label = f.label(L"", 0, 0, 100, 16);
    p.peak_label = f.label(L"", 0, 0, 100, 16, SS_RIGHT);
    p.clipped_label = f.label(L"", 0, 0, 100, 16, SS_RIGHT);
    const int clipW = 52;
    {
        const int bw = 100;
        p.bar = CreateWindowExW(0, L"MidiBnSynthDrawn", L"", WS_CHILD | WS_VISIBLE, 0, 0, ctx->px(bw), th + 2, f.hwnd, nullptr, GetModuleHandleW(nullptr), &p.bar_ctl);
        p.clip = CreateWindowExW(0, L"MidiBnSynthDrawn", L"CLIP", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, ctx->px(clipW), th + 2, f.hwnd, nullptr, GetModuleHandleW(nullptr), &p.clip_ctl);
        midibn::ui::set_screen_reader_push_button(p.clip);   // Tab, Space, Shift+F10 and the Menu key work on it (drawn_proc)
        p.bar_ctl.paint = [&p](HDC dc, const RECT& rc) {
            HBRUSH bg = midibn::ui::paint_brush(GetSysColor(COLOR_WINDOW));
            FillRect(dc, &rc, bg);
            midibn::ui::paint_brush_release(bg);
            const int w = rc.right - rc.left, h = rc.bottom - rc.top;
            const double db = p.live.open ? p.live.level_db : -120.0;
            const double frac = std::max(0.0, std::min(1.0, (std::min(db, 0.0) - kBarMinDb) / (0.0 - kBarMinDb)));
            const int fill = static_cast<int>(frac * (w - 2));
            for (int x = 0; x < fill; ++x) {
                const double d = kBarMinDb + (0.0 - kBarMinDb) * x / static_cast<double>(std::max(1, w - 3));
                HBRUSH b = midibn::ui::paint_brush(bar_colour(d));
                RECT col = { 1 + x, 1, 2 + x, h - 1 };
                FillRect(dc, &col, b);
                midibn::ui::paint_brush_release(b);
            }
            const double peak = p.live.limiter_on ? std::max(p.live.peak_db, p.live.limit_peak_db) : p.live.peak_db;
            if (p.live.open && peak > kBarMinDb) {   // a thin mark where the highest level reached
                const double pf = std::max(0.0, std::min(1.0, (std::min(peak, 0.0) - kBarMinDb) / (0.0 - kBarMinDb)));
                const int px_ = 1 + static_cast<int>(pf * (w - 3));
                HBRUSH b = midibn::ui::paint_brush(peak > 0.05 ? kBad : RGB(60, 60, 60));   // (red above 0 dB, limiter on or off, as on Android)
                RECT mark = { px_, 1, px_ + 2, h - 1 };
                FillRect(dc, &mark, b);
                midibn::ui::paint_brush_release(b);
            }
            HBRUSH border = midibn::ui::paint_brush(GetSysColor(COLOR_3DSHADOW));
            FrameRect(dc, &rc, border);
            midibn::ui::paint_brush_release(border);
        };
        p.clip_ctl.paint = [&p](HDC dc, const RECT& rc) {
            const int state = clip_state(p);
            const bool counted = (state & 4) != 0;   // clipped buffers (limiter on: limited blocks) above 0
            const bool bright = (state & 1) != 0;    // the refresh(es) in which the count grew
            const bool hold = (state & 2) != 0;      // for one second after
            const bool clipped = counted || hold || bright;
            const wchar_t* caption = p.live.limiter_on ? L"LIMIT" : L"CLIP";   // as on Android
            const COLORREF face = GetSysColor(COLOR_BTNFACE);
            const COLORREF fill = bright ? kBad : hold ? blend(face, kBad, 0.25) : face;   // (the lighter red: a quarter of the way)
            HBRUSH bg = midibn::ui::paint_brush(fill);
            FillRect(dc, &rc, bg);
            midibn::ui::paint_brush_release(bg);
            HBRUSH border = midibn::ui::paint_brush(clipped ? kBad : GetSysColor(COLOR_3DSHADOW));
            FrameRect(dc, &rc, border);
            if (counted && !bright) { RECT in = rc; InflateRect(&in, -1, -1); FrameRect(dc, &in, border); }   // a red outline, two pixels, while buffers clipped
            midibn::ui::paint_brush_release(border);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, bright ? RGB(255, 255, 255) : clipped ? kBad : GetSysColor(COLOR_BTNTEXT));
            HGDIOBJ old = SelectObject(dc, p.f.ctx->ui_bold_font());
            RECT t = rc;
            midibn::ui::draw_text(dc, caption, -1, &t, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
            SelectObject(dc, old);
        };
        p.clip_ctl.tap = [&p] {
            p.bright_until = 0; p.last_clipped = 0;
            if (host().own_header()) { refresh_page(p); return; }   // the host's meter: a tap only clears the light)
            set_status(p, widen(host().output().clip_tap()));
            host().save();
            // the volume slider follows
            refresh_page(p);
        };
        p.clip_ctl.hold = [&p] {
            p.bright_until = 0; p.last_clipped = 0;
            if (host().own_header()) { refresh_page(p); return; }
            set_status(p, widen(host().output().clip_normalize()));
            host().save();
            refresh_page(p);
        };
    }
    p.f.tip(p.clip, kClipHint);   // (the text changes to the LIMIT one with the limiter: refresh_page)
    p.vol_label = f.label(L"Volume:", 0, 0, 56, 16);
    p.vol_value = f.label(L"", 0, 0, 52, 16, SS_CENTER);
    auto show_vol = [&p](int v) { SetWindowTextW(p.vol_value, (std::to_wstring(v) + L" %").c_str()); };
    p.own_shown = host().own_header();   // the host's volume and Limiter instead of the engine's (the synth app's BASSMIDI mode)
    const int vol0 = p.own_shown ? host().volume_percent() : static_cast<int>(sv.settings().volume_percent.load());
    show_vol(vol0);
    p.vol_slider = f.slider(0, 200, vol0, 0, 0, 100, [&p, show_vol](int v) { if (host().own_header()) host().set_volume_percent(v); else host().output().set_volume(v); p.bright_until = 0; p.last_clipped = 0; show_vol(v); host().save(); });
    f.tip(p.vol_slider, L"How loud the synth is, from 0 to 200 percent. 100 leaves the sound unchanged.", p.vol_label);
    p.limiter = f.check(L"Limiter", 0, 0, 110, p.own_shown ? host().limiter_on() : sv.settings().limiter_on.load(), [](bool on) {
        if (host().own_header()) host().set_limiter_on(on); else host().output().settings().set_limiter_on(on);
        host().save();
    });
    f.tip(p.limiter, L"Turns very loud sound down smoothly instead of letting it distort.");
    p.hdr_divider = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ, 0, 0, 10, 2, f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);

    // ---- the scrolling part: a view holding the groups, built at its corner and placed by layout_page (design units, 380 wide, x from 0)
    f.view = CreateWindowExW(WS_EX_CONTROLPARENT, kViewClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 100, f.hwnd, nullptr, GetModuleHandleW(nullptr), &f);
    if (!f.view) { close_page(); return; }
    f.parent = f.view;
    // the page's plain text labels are drawn by the view (not with --no-window-labels). where the
    // screen-reader calls are missing (a Windows 95 without oleacc) only while no screen reader runs (synth_form.cpp)
    std::string label_note;
    f.vlabels = sfi::labels_drawn_choice(f.hwnd, &label_note);
    // the choice, in the --open-timing file (the 9x labels smoke test reads it; nothing is written without --open-timing)
    sfi::open_mark(((f.vlabels ? "Sonivox: labels drawn by the window" : "Sonivox: separate labels") + label_note).c_str());
    std::map<HWND, bool> known;
    auto stretch = [&p](HWND h, int drop = 0) { p.stretching[h] = drop; };
    // `visible` (empty: always); the panel's own groups are the Sonivox ones (hidden in the synth app's BASSMIDI mode)
    auto end_group = [&](int h_design, int h2_design = 0, std::function<bool()> visible = std::function<bool()>([] { return host().sonivox_groups_visible(); })) {
        p.groups.emplace_back();
        Page::LGroup& g = p.groups.back();
        g.visible = visible;
        g.h = h_design;
        g.h2 = h2_design ? h2_design : h_design;
        for (HWND c : vl::kids(f.view)) {   // (creation order = Tab order; the labels the view draws are in it too)
            if (known.count(c)) continue;
            known[c] = true;
            if (c == p.voice_note) continue;   // placed by layout_page
            const auto st_it = p.stretching.find(c);
            RECT r = child_rect(c, f.view);
            g.items.push_back({ c, r, st_it != p.stretching.end(), st_it != p.stretching.end() && st_it->second > 0 ? ctx->px(st_it->second) : static_cast<int>(r.bottom - r.top) });
        }
    };
    auto heading = [&](const wchar_t* text, int& y) {
        ++f.shift_group;   // every group starts at row 0 again: at 50 % the widened words of one group pushed the boxes of the others to the right
        HWND h = f.label(text, 0, y, 300, fhd + 2);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_bold_font()), TRUE);
        y += fhd + 8;
    };

    // the host's own groups, built and placed like the panel's (their `build` returns the height added below `y`)
    const std::function<void(HWND, int)> host_stretch = [&p](HWND h, int drop) { p.stretching[h] = drop; };
    auto host_groups = [&](std::vector<PanelGroup> gs) {
        for (PanelGroup& g : gs) {
            int gy = 0;
            if (!g.heading.empty()) heading(g.heading.c_str(), gy);
            if (g.build) gy += std::max(0, g.build(f, gy, host_stretch));
            end_group(gy, 0, g.visible);
        }
    };
    host_groups(host().groups_before());

    // the sound bank (no heading)
    int y = 0;
    f.label(L"Sounds in use:", 0, y, 100);
    p.bank = f.label(L"", 104, y, 276);
    stretch(p.bank);
    SendMessageW(p.bank, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_bold_font()), TRUE);
    y += 26;
    p.builtin_button = f.button(L"Built-in sounds", 0, y, 108, [&p] {
        if (host().output().bank_loading()) return;   // greyed meanwhile (a click already queued does nothing)
        host().output().select_builtin(); host().save(); set_status(p, L"Using the built-in sounds."); refresh_page(p);
    });
    // project decision on all platforms): 100 wide (was 90) for the longer word; gm.dls moves by 10
    // 112 wide, taken from "Built-in sounds": at 75 % the words were cut on both sides, at 100 % they touched the edges
    p.open_button = f.button(L"Open soundfont...", 112, y, 112, [&p] {   // SF2 soundfonts are converted to a DLS bank in memory
        if (host().output().bank_loading()) return;
        const std::wstring path = synth_open_file_dialog(p.f.hwnd, L"Open a soundfont (DLS, SF2 or SFZ)",
            L"Sound banks (*.dls; *.sf2; *.sfz)\0*.dls;*.sf2;*.sfz\0DLS sound banks (*.dls)\0*.dls\0SF2 soundfonts (*.sf2)\0*.sf2\0SFZ instruments (*.sfz)\0*.sfz\0All files\0*.*\0");
        if (path.empty() || !g_page || &p != g_page.get()) return;   // (the page can close while the file box is open)
        start_bank_load(p, SonivoxWinOutput::kDlsFile, path);   // on a thread of its own; bank_loaded() finishes
    });
    f.tip(p.builtin_button, L"Uses the instrument sounds that are part of Sonivox.");
    f.tip(p.open_button, L"Uses the instrument sounds of a file on this PC (DLS, SF2 or SFZ). You can also drag a soundfont file into this window.");
    p.gm_button = f.button(L"Windows' own gm.dls", 228, y, 152, [&p] {
        if (host().output().bank_loading()) return;
        start_bank_load(p, SonivoxWinOutput::kWindowsGm, std::wstring());
    });
    y += 32;
    const bool gm = SonivoxWinOutput::windows_gm_available();
    // Trial 11: the note names the place the player really checks (Windows 98: C:\WINDOWS\SYSTEM32\DRIVERS or the
    // registry's path), not a fixed Windows 10 path in which the user found the file while the player looked elsewhere.
    const std::wstring gm_path = SonivoxWinOutput::windows_gm_path();
    const std::wstring gm_text = gm ? L"Windows' own file " + gm_path + L" is read where it is; it is never copied."
                                    : L"Windows' own sound file gm.dls was not found on this PC (it would be " + gm_path + L"), so that button is greyed out.";
    // as many lines as it needs in a column's width (at 50 % it needs more than three: "it is never copied" was cut)
    int gm_h = 3 * fhd;
    {
        HDC dc = GetDC(nullptr);
        HGDIOBJ old = SelectObject(dc, ctx->ui_font());
        RECT r = { 0, 0, ctx->px(380), 0 };
        midibn::ui::draw_text(dc, gm_text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        gm_h = std::max(gm_h, MulDiv(r.bottom, 100, std::max(1, ctx->px(100))) + 2);
    }
    p.gm_note = f.label(gm_text.c_str(), 0, y, 380, gm_h);
    stretch(p.gm_note);
    y += gm_h + 6;
    f.label(L"Recent banks:", 0, y + 3, 100);
    {
        int id;
        p.recent = f.make(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 104, y, 276, 200, &id);
        stretch(p.recent, 200);
        f.on_command[id] = [&p](int code) {
            if (code == CBN_DROPDOWN) ui::wide_list_open(p.recent);   // whole paths
            if (!ui::combo_is_choice(p.recent, code)) return;
            const int i = static_cast<int>(SendMessageW(p.recent, CB_GETCURSEL, 0, 0));
            if (i < 0 || i >= static_cast<int>(p.recent_paths.size()) || host().output().bank_loading()) return;
            const std::wstring path = p.recent_paths[static_cast<size_t>(i)];
            start_bank_load(p, SonivoxWinOutput::kDlsFile, path);   // on a thread of its own; bank_loaded() finishes
        };
        fill_recent(p);
    }
    set_bank_controls(p);   // greyed when the page opens during a load (gm.dls also when Windows has none)
    y += 30;
    end_group(y);

    // VOICES
    y = 0;
    heading(L"VOICES", y);
    HWND voice_label = f.label(synth_word(app::UiWord::VoiceLimit, L":").c_str(), 0, y + 4, 100);
    {
        // Voice limit is a scrub-or-type box with a list of common values (as the main window's fields); applies at once
        p.voice_sel = sv.settings().voice_limit.load();
        p.voice_combo = count_field(f, p.voice_sel, 1, SonivoxWinOutput::max_voices(), 106, y, 128, app::CommonBox::VoiceLimit, SonivoxWinOutput::kDefaultVoices, [&p](int64_t v) {
            p.voice_sel = static_cast<int>(v);
            host().output().settings().set_voice_limit(static_cast<int>(v));
            show_voice_note(p, static_cast<int>(v));
            host().save();
        });
        f.tip(p.voice_combo, L"How many notes can sound at once. A higher limit cuts off fewer notes in busy songs but needs a faster PC. Drag to change, click to type, double-click for common values.", voice_label);
    }
    y += 28;
    {
        // "Automatic voice limit" (project decision of 12-10: a default-off tick box in all synths; label: the recommended option of
        // QUESTIONS.md "Automatic voice limit", still open with the user, so the words are kept in this one place)
        p.auto_voices = f.check(L"Automatic voice limit", 0, y, 270, sv.settings().auto_voices.load(), [](bool on) {
            host().output().settings().set_auto_voices(on);
            host().save();
        });
        f.tip(p.auto_voices, L"When the PC falls behind, the voice limit is lowered for a while (oldest notes end); it rises again up to your Voice limit.");
    }
    y += 28;
    {
        // Voices per key (Sonivox's same-key limit): the same scrub-or-type box with a list; 0 = "No limit"
        HWND key_label = f.label(synth_word(app::UiWord::VoicesPerKey, L":").c_str(), 0, y + 4, 100);
        auto self = std::make_shared<HWND>(nullptr);
        p.key_field = *self = f.scrub(sv.settings().same_key_limit.load(), 0, 65535, 106, y, 128, 22, false, [](int64_t v) {
            host().output().settings().set_same_key_limit(static_cast<int>(v));
            host().save();
        }, [self] {
            ui::CommonList l;
            const int64_t now = ui::scrub_field_value(*self);
            for (int64_t v : { 1, 2, 4, 8, 16, 0 }) {
                app::CommonEntry e;
                e.value = v;
                e.is_default = v == android::SynthSettings::kDefaultSameKey;
                e.label = (v == 0 ? std::string("No limit") : std::to_string(v)) + (e.is_default ? " (default)" : "");
                l.entries.push_back(e);
            }
            l.selected = app::common_index_of(l.entries, now);
            return l;
        }, [](int64_t v) { return v == 0 ? std::wstring(L"No limit") : std::to_wstring(v); },
        [](const std::wstring& t, int64_t& v) {
            std::wstring a;
            for (wchar_t c : t) if (c != L' ' && c != L',') a += static_cast<wchar_t>(towlower(c));
            if (a == L"nolimit" || a == L"none") { v = 0; return true; }
            if (a.empty() || a.size() > 9) return false;
            for (wchar_t c : a) if (c < L'0' || c > L'9') return false;
            v = std::stoll(a);
            return true;
        });
        static const std::wstring key_help = synth_word(app::UiWord::VoicesPerKeyHelp);
        f.tip(p.key_field, key_help.c_str(), key_label);
    }
    p.voice_note = f.label(L"", 0, 0, 380, 3 * fhd);   // shown, under the list, only when the value is extreme
    p.voice_row_h = y + 28;
    p.voice_extra_h = 3 * fhd + 4;
    show_voice_note(p, p.voice_sel);
    y += 28;
    p.voice_group = static_cast<int>(p.groups.size());
    end_group(y);

    // SOUND
    y = 0;
    int soundStep = ui::pixel_font_on(f.ctx->scale_percent()) ? 34 : 28;   // the pixel font's drop-downs are taller than 14 px; the row below must not touch them
    heading(L"SOUND", y);
    HWND reverb_label = f.label(L"Reverb:", 0, y + 4, 100);
    {
        const bool on = sv.settings().reverb_on.load();
        const int preset = sv.settings().reverb_preset.load();
        p.amount = nullptr;
        const HWND reverb_box = f.combo({ L"Off", L"Large hall", L"Hall", L"Chamber", L"Room" }, on ? preset + 1 : 0, 106, y, 130, [&p](int i) {
            SonivoxWinOutput& v = host().output();
            v.settings().set_reverb_on(i > 0);
            if (i > 0) v.settings().set_reverb_preset(i - 1);
            if (p.amount) { EnableWindow(p.amount, i > 0); EnableWindow(p.amount_label, i > 0); }
            host().save();
        });
        if (f.ctx->scale_percent() < 100) {   // (100 % and up: unchanged): the rows below start under the drop-down as it really is (at 50 % without the pixel font it is 18 px, over 14)
            RECT br;
            GetWindowRect(reverb_box, &br);
            const int sp = std::max<int>(1, static_cast<int>(f.ctx->scale_percent()));
            soundStep = std::max<int>(soundStep, ((br.bottom - br.top) * 100 + sp - 1) / sp + 4);
        }
        // the Amount is a scrub-or-type box (percent, 0 to 100) beside the Reverb choice; greyed while Reverb is Off
        f.tip(reverb_box, L"Adds the echo of a room to the sound, from a small room to a large hall. Off gives a dry sound.", reverb_label);
        p.amount_label = f.label(L"Amount:", 244, y + 4, 52);
        p.amount = count_field(f, sv.settings().reverb_amount.load(), 0, 100, 298, y, 82, app::CommonBox::ReverbAmount, 85, [](int64_t v) {
            host().output().settings().set_reverb_amount(static_cast<int>(v));
            host().save();
        });
        f.tip(p.amount, L"How much reverb is mixed in, in percent (0 to 100). Drag to change, click to type, double-click for common values.", p.amount_label);
        EnableWindow(p.amount, on);
        EnableWindow(p.amount_label, on);
    }
    y += soundStep;
    // both choices restart the audio output: the tooltips say so
    HWND buffer_label = f.label(L"Sound buffer:", 0, y + 4, 100);
    {
        // the scrub-or-type box with the list of common values (the engine takes 20 to 500 ms)
        HWND c = f.ms_box([] { return host().output().ahead_ms(); }, 20, 500, 40, 0, 106, y, 128, [&p](int ms) {
            std::string err;
            const bool ok = host().output().set_ahead_ms(ms, err);
            if (!ok) set_status(p, widen(err));
            host().save();
            return ok;
        });
        f.tip(c, L"How much sound is prepared ahead. A smaller buffer makes notes sound sooner but needs a faster PC; if the sound crackles, choose a larger one. Changing it restarts the sound.\nDrag to change, click to type, double-click for common values.", buffer_label);
        p.buffer = c;
        p.auto_buffer = f.check(L"Automatic", 246, y + 2, 134, sv.auto_buffer(), [](bool on) {
            host().output().set_auto_buffer(on);
            host().save();
        });
        ui::set_screen_reader_name(p.auto_buffer, L"Automatic sound buffer");
        f.tip(p.auto_buffer, L"Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to 300 ms. Each step stops the sound for a moment. It never lowers the value; you can always set it yourself.");
    }
    y += soundStep;
    HWND delay_label = f.label(synth_word(app::UiWord::FixedDelay, L":").c_str(), 0, y + 4, 100);
    {
        std::vector<std::wstring> items;
        int sel = 0;
        // a saved delay that is not one of the list's own (40 ms) has its own line; the list showed the next lower one.
        std::vector<int> delays(std::begin(kDelayValues), std::end(kDelayValues));
        const auto place = std::lower_bound(delays.begin(), delays.end(), sv.delay_ms());
        if (place == delays.end() || *place != sv.delay_ms()) delays.insert(place, sv.delay_ms());
        for (size_t i = 0; i < delays.size(); ++i) {
            items.push_back(delays[i] == 0 ? std::wstring(L"One buffer") : std::to_wstring(delays[i]) + L" ms");
            if (delays[i] == sv.delay_ms()) sel = static_cast<int>(i);
        }
        HWND c = f.combo(items, sel, 106, y, 130, [&p, delays](int i) {
            std::string err;
            if (!host().output().set_delay_ms(delays[static_cast<size_t>(i)], err)) set_status(p, widen(err));
            host().save();
        });
        f.tip(c, L"Every note waits this long, so notes keep their exact spacing. Changing it restarts the sound.", delay_label);
    }
    y += soundStep;
    {   // the "evenly later" catch-up beside the fixed delay; read by the audio thread at every block, so a
        // change takes effect at once, also while playing. Ticked = 25 % per second (SynthSettings::kSmoothCatchupOn), off by default.
        p.even_catchup = f.check(synth_word(app::UiWord::EvenCatchUp).c_str(), 0, y, 270, sv.settings().smooth_catchup_on(), [](bool on) {
            host().output().settings().set_smooth_catchup_on(on);
            host().save();
        });
        f.tip(p.even_catchup, synth_word(app::UiWord::EvenCatchUpHelp));
    }
    y += 26;
    {   // project decision): two boxes for
        // slow PCs. Each shows what plays now; untouched it stays automatic (the processor class decides, SynthSettings::mono_on), a
        // click stores on or off. Another Sonivox build plays, so set_speed restarts the synth (the bank is loaded again).
        p.speed_mono = f.check(synth_word(app::UiWord::SonivoxMono).c_str(), 0, y, 270, sv.settings().mono_on(), [&p](bool on) {
            start_speed_change(p, on ? 1 : 0, host().output().settings().rate16k.load());   // the restart off the window's thread
        });
        f.tip(p.speed_mono, speed_help(app::UiWord::SonivoxMonoHelp));
    }
    y += 26;
    {
        p.speed_16k = f.check(synth_word(app::UiWord::SonivoxRate16k).c_str(), 0, y, 270, sv.settings().rate16k_on(), [&p](bool on) {
            start_speed_change(p, host().output().settings().mono.load(), on ? 1 : 0);   // the restart off the window's thread
        });
        f.tip(p.speed_16k, speed_help(app::UiWord::SonivoxRate16kHelp));
    }
    y += 26;
    end_group(y);

    // QUEUE: the synthesizer's own queue behind the event buffer, in messages
    y = 0;
    heading(L"QUEUE", y);
    HWND queue_label = f.label(L"Synthesizer queue size:", 0, y + 4, 140);
    {
        // the queue size is a scrub-or-type box with a list of common sizes; a new size still counts at Apply
        p.queue_size = count_field(f, sv.queue_messages(), android::SynthSettings::kQueueMin, android::SynthSettings::kQueueMax, 146, y, 86,
                                   app::CommonBox::SynthQueueSize, SonivoxWinOutput::kDefaultQueueMessages, [&p](int64_t) { update_queue_apply(p); }, true);
    }
    f.tip(p.queue_size, L"How many MIDI messages can wait inside the synthesizer after their time, when it cannot keep up. Messages that find no room are not played, and are counted under \"Not played\". Press Apply to use a new size.", queue_label);
    HWND queue_reset = f.button(L"Reset", 238, y - 1, 52, [&p] { ui::scrub_field_set_value(p.queue_size, SonivoxWinOutput::kDefaultQueueMessages); update_queue_apply(p); }, 24);
    f.tip(queue_reset, L"Puts the usual size in the box. Press Apply to use it.");
    p.queue_apply = f.button(L"Apply", 294, y - 1, 52, [&p] {
        wchar_t text[40] = {};
        GetWindowTextW(p.queue_size, text, 39);
        const long v = parse_queue_size(text);
        if (v < android::SynthSettings::kQueueMin || v > android::SynthSettings::kQueueMax) {
            set_status(p, L"Type a whole number for the synthesizer queue size, from " + widen(synths::format_count(android::SynthSettings::kQueueMin)) +
                L" to " + widen(synths::format_count(android::SynthSettings::kQueueMax)) + L".");
            return;
        }
        host().output().set_queue_messages(static_cast<int>(v));
        host().save();
        refresh_page(p);
    }, 24);
    f.tip(p.queue_apply, L"Uses the size in the box. The button is grey when that size is already in use or is not allowed.");
    y += 28;
    int queueLines = 2;
    if (ui::pixel_font_on(ctx->scale_percent())) {   // the longest sentence, measured with the pixel font at the design width
        RECT qr = { 0, 0, ctx->px(380), 0 };
        HDC dc = GetDC(nullptr);
        HGDIOBJ old = SelectObject(dc, ctx->ui_font());
        midibn::ui::draw_text(dc, L"Synthesizer queue: at most 1,000,000 messages waiting past their time (not applied yet: 1,000,000)", -1, &qr,
                              DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
        queueLines = std::max(2, (static_cast<int>(qr.bottom) + ctx->font_height() - 1) / std::max(1, ctx->font_height()));
    }
    p.queue_line = f.label(L"", 0, y, 380, queueLines * fhd + 2);
    stretch(p.queue_line);
    y += queueLines * fhd + 4;
    end_group(y);

    // EVENT BUFFER (the event buffer in front of the synth), then Stop and jump last (read by the audio
    // thread at every block, so it takes effect at once, also while playing)
    y = 0;
    heading(L"EVENT BUFFER", y);
    add_event_buffer_controls(f, y, [] { return host().output().event_buffer(); }, [](const output::EventBufferSettings& s) {
        host().output().set_event_buffer(s);
        host().save();   // as after every change; the Synth app's own rows and what it tells the programs follow from it
    }, true, true, true);
    y += 4;
    {
        HWND stop_label = f.label(synth_word(app::UiWord::StopAndJump, L":").c_str(), 0, y + 4, 100);
        HWND c = f.combo({ synth_choice(app::UiWord::StopAndJump, 0), synth_choice(app::UiWord::StopAndJump, 1) }, sv.settings().stop_cut.load() ? 0 : 1, 106, y, 190,
                         [](int i) { host().output().settings().set_stop_cut(i != 1); host().save(); });
        f.tip(c, synth_word(app::UiWord::StopAndJumpHelp) + L" The reverb dies away on its own either way.", stop_label);
    }
    y += 28;
    y += std::max(0, host().build_event_buffer_extra(f, y, host_stretch));   // the host's rows (the player has none)
    end_group(y);

    // PERFORMANCE (project decision of 11-27, "Lets put them under Performance."): settings that save processor time at
    // some cost in sound, after the sound settings and before the host's groups and ADVANCED. Read by the audio thread at every
    // block, so a change takes effect at once, also while playing.
    y = 0;
    heading(synth_word(app::UiWord::GroupPerformance).c_str(), y);
    {
        p.fast_release = f.check(synth_word(app::UiWord::FastRelease).c_str(), 0, y, 270, sv.settings().fast_release.load(), [](bool on) {
            host().output().settings().set_fast_release(on);
            host().save();
        });
        f.tip(p.fast_release, synth_word(app::UiWord::FastReleaseHelp));
    }
    y += 26;
    end_group(y);
    host_groups(host().groups_after());

    // ADVANCED: a fold-open group at the end of the settings, closed at first and remembered; it holds only
    // "Keep up under heavy load" for now. The heading is a flat button (Space or Enter folds it).
    y = 0;
    {
        IniFile ini;
        if (!host().settings_file().empty()) ini.load(host().settings_file());
        p.advanced_open = ini.get_int(key("advanced_open"), 0, 0, 1) != 0;
    }
    p.adv_button = f.button(L"ADVANCED", 0, y - 2, 130, [&p] { set_advanced_open(p, !p.advanced_open, true); }, fhd + 6);
    SetWindowLongPtrW(p.adv_button, GWL_STYLE, GetWindowLongPtrW(p.adv_button, GWL_STYLE) | BS_FLAT | BS_LEFT);
    SendMessageW(p.adv_button, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_bold_font()), TRUE);
    if (f.letters_grow()) {   // as wide as its bold word with the triangle (at 50 % both were cut)
        const std::wstring word = L"ADVANCED ";
        const int need = std::max(text_px(ctx->ui_bold_font(), (word + midibn::ui::label_triangle_down(ctx->scale_percent())).c_str()),
                                  text_px(ctx->ui_bold_font(), (word + midibn::ui::label_triangle_right(ctx->scale_percent())).c_str())) + 2 * ctx->button_padding() + f.px(4);
        RECT r;
        GetWindowRect(p.adv_button, &r);
        if (need > r.right - r.left) SetWindowPos(p.adv_button, nullptr, 0, 0, need, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    f.tip(p.adv_button, L"Shows or hides the advanced settings.");
    y += fhd + 8;
    p.adv_check = f.check(L"Keep up under heavy load", 0, y, 270, sv.keep_up(), [&p](bool on) {
        std::string err;
        if (!host().output().set_keep_up(on, err)) set_status(p, widen(err));
        host().save();
    });
    f.tip(p.adv_check, L"When the PC cannot keep up, notes that are already fading are cut short; never a held note.");
    // project decision): "Per-block time limit in Wait" (provisional name), saved
    // with the event buffer settings; greyed unless When full = Wait and "Keep each audio block on time" is off (refresh_page).
    p.wait_block = f.check(synth_word(app::UiWord::WaitBlockLimit).c_str(), 0, y + 26, 270, sv.event_buffer().wait_block_limit, [&p](bool on) {
        output::EventBufferSettings s = host().output().event_buffer();
        s.wait_block_limit = on;
        host().output().set_event_buffer(s);
        host().save();
        refresh_page(p);
    });
    f.tip(p.wait_block, synth_word(app::UiWord::WaitBlockLimitHelp));
    // project decision): "Cheaper voice cutting when behind" (provisional name), on by
    // default; saved as sonivox.burst_cheap_steal; read by the audio thread at every block (takes effect at once).
    p.cheap_steal = f.check(synth_word(app::UiWord::CheapStealWhenBehind).c_str(), 0, y + 52, 270, sv.settings().cheap_steal_when_behind.load(), [](bool on) {
        host().output().settings().set_cheap_steal_when_behind(on);
        host().save();
    });
    f.tip(p.cheap_steal, synth_word(app::UiWord::CheapStealWhenBehindHelp));
    // -B2b: the rows, "Keep up under heavy load" first (a Sonivox setting), then the host's (the player has none)
    p.adv_rows.clear();
    p.adv_row_of.clear();
    p.adv_rows.push_back({ y, 78, [] { return host().sonivox_groups_visible(); } });   // three boxes)
    p.adv_row_of[p.adv_check] = 0;
    p.adv_row_of[p.wait_block] = 0;
    p.adv_row_of[p.cheap_steal] = 0;
    y += 78;
    // project decision): "Voice cutting", a choice of four with a Reset to the default (Least audible); shown where the host says so (the player's window,
    // and the Synth app's since an earlier change). Read by the audio thread at every block (takes effect at once); saved as sonivox.steal_rule.
    {
        p.steal_combo = nullptr;
        p.steal_reset = nullptr;
        HWND steal_label = f.label(synth_word(app::UiWord::StealRule, L":").c_str(), 0, y + 4, 100);
        p.steal_combo = f.combo({ synth_word(app::UiWord::StealRuleLeast) + synth_widen(app::ui_word(app::UiWord::DefaultMark)),
                                  synth_word(app::UiWord::StealRuleSonivox), synth_word(app::UiWord::StealRuleOldest), synth_word(app::UiWord::StealRuleQuietest) },
                                sv.settings().steal_rule.load(), 106, y, 150, [&p](int i) { host().output().settings().set_steal_rule(i); host().save(); });
        p.steal_reset = f.button(L"Reset", 262, y - 1, 52, [&p] {
            host().output().settings().set_steal_rule(0);
            host().save();
            refresh_page(p);
        }, 24);
        f.tip(p.steal_combo, synth_word(app::UiWord::StealRuleHelp), steal_label);
        f.tip(p.steal_reset, L"Back to Least audible, the default.");
        const auto steal_visible = [] { return host().sonivox_groups_visible() && host().show_steal_rule(); };
        p.adv_rows.push_back({ y, 28, steal_visible });
        const size_t steal_row = p.adv_rows.size() - 1;
        p.adv_row_of[steal_label] = steal_row;
        p.adv_row_of[p.steal_combo] = steal_row;
        p.adv_row_of[p.steal_reset] = steal_row;
        y += 28;
    }
    for (SonivoxPanelHost::AdvancedRow& row : host().advanced_rows()) {
        std::map<HWND, bool> before;
        for (HWND c : vl::kids(f.view)) before[c] = true;
        const int h = row.build ? std::max(0, row.build(f, y, host_stretch)) : 0;
        p.adv_rows.push_back({ y, h, row.visible });
        for (HWND c : vl::kids(f.view))
            if (!before.count(c)) p.adv_row_of[c] = p.adv_rows.size() - 1;
        y += h;
    }
    p.adv_group = p.groups.size();
    end_group(y, fhd + 8, [&p] {   // open height, closed height (the heading line); shown in Sonivox mode or while a host row is
        if (host().sonivox_groups_visible()) return true;
        for (size_t r = 1; r < p.adv_rows.size(); ++r) if (adv_row_shown(p, r)) return true;
        return false;
    });
    apply_advanced(p);

    // the statistics: the status line (a group of its own), then the figures in groups, three labels each (name, number, unit) and, in the
    // boxes layout, a frame; layout_page sizes and places them
    const int rowH = fhd + 1;   // design units
    p.fig_row_h = rowH;
    y = 0;
    p.band.create(f, 0, y, 524, rowH + 2);   // (decision 12): the status line, right above the figures it outlines
    y += rowH + 4;
    end_group(y);
    {   // layout A (a table) or B (boxes): remembered like the window's place (default A)
        IniFile ini;
        if (!host().settings_file().empty()) ini.load(host().settings_file());
        p.boxes = ini.get_int(key("figures_boxes"), 0, 0, 1) != 0;
    }
    {   // the figures come from a source: the host's, or the panel's own Sonivox one (the player)
        PanelFigureSource* hs = host().figures();
        if (hs) p.src = hs;
        else {
            p.own_src = make_sonivox_figure_source(host().output(), false);
            p.src = p.own_src.get();
            p.sv_src = static_cast<SonivoxFigures*>(p.src);
            if (!host().own_header()) p.sv_src->shared = &p.live;   // (refresh_page reads the engine once for the meter and the figures)
        }
    }
    const int nfig = std::max(0, p.src->count());
    p.rows.assign(static_cast<size_t>(nfig), PanelFigureRow());
    if (!p.sv_src) p.src->read(p.rows, -1);   // (a host's figures give their names here: the name column's width)
    p.cells.assign(static_cast<size_t>(nfig), nullptr);
    p.figs.assign(static_cast<size_t>(nfig), Page::Fig());
    {
        const wchar_t* sample[] = { L"1,234,567", L"working now", L"not needed", L"never waited", L"not timed", L"+12.3" };
        p.num_px = 0;
        for (const wchar_t* s : sample) p.num_px = std::max(p.num_px, text_px(ctx->ui_font(), s));
        p.num_px += f.px(6);
        for (const PanelFigureGroupDef& gd : p.src->groups()) {
            p.fgroups.emplace_back();
            Page::FGroup& g = p.fgroups.back();
            g.title = gd.title;
            g.head = f.label(gd.title.c_str(), 0, 0, 100, fhd + 2, SS_NOPREFIX);
            SendMessageW(g.head, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->ui_bold_font()), TRUE);
            g.line = f.label(L"", 0, 0, 100, 2, SS_ETCHEDHORZ);
            for (const PanelFigureDef& fd : gd.figs) {
                if (fd.id < 0 || fd.id >= nfig) continue;
                Page::Fig& fg = p.figs[fd.id];
                fg.kind = static_cast<int>(fd.kind); fg.detail = fd.detail; fg.span = fd.span;
                fg.name_px = text_px(ctx->ui_font(), p.sv_src ? p.sv_src->name(fd.id) : p.rows[static_cast<size_t>(fd.id)].name) + f.px(6);
                if (fg.kind != FK_WIDE) g.name_px = std::max(g.name_px, fg.name_px);   // a whole sentence has no number beside it (as in refresh_page)
                g.ids.push_back(fd.id);
                if (fd.detail) continue;   // made the first time Details is shown (build_detail_figures)
                fg.frame = f.label(L"", 0, 0, 10, 10, SS_ETCHEDFRAME);
                fg.name = f.label(L"", 0, 0, 100, rowH - 1, SS_NOPREFIX | SS_ENDELLIPSIS);
                {
                    fg.num = f.label(L"", 0, 0, 50, rowH - 1, SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS);
                    fg.unit = f.label(L"", 0, 0, 50, rowH - 1, SS_NOPREFIX | SS_ENDELLIPSIS);
                }
                if (!fd.tip.empty()) { f.tip(fg.name, fd.tip, fg.num); f.tip(fg.unit, fd.tip); }
                p.cells[fd.id] = fg.name;
            }
        }
    }
    point_rings(p);
    f.on_paint = [&p](HDC dc) { p.band.paint_rings(dc); };
    f.parent = nullptr;

    // ---- the pinned footer (children of the form): the last message, a divider, the buttons (they wrap when the window is narrow)
    p.status = f.label(L"", 0, 0, 100, 2 * fhd + 2);
    if (host().output().bank_loading()) SetWindowTextW(p.status, L"Loading the sound bank...");   // opened during a load
    f.divider = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ, 0, 0, 10, 2, f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    auto foot_button = [&](const wchar_t* text, int w, std::function<void()> fn) { HWND b = f.button(text, 0, 0, w, std::move(fn)); p.foot.push_back({ b, w, false }); return b; };
    f.tip(foot_button(L"Stop all sound", 130, [] { if (!host().stop_all_sound()) host().output().stop_all_sound(); }), L"Ends every note that sounds now.");
    HWND reset_figures = foot_button(synth_word(app::UiWord::ResetCounters).c_str(), 110, [&p] { host().output().clear_levels(); if (p.src && !p.sv_src) p.src->reset(); p.bright_until = 0; p.last_clipped = 0; refresh_page(p); });
    // Details: folded at first (remembered while the player runs); the Details rows open under the figures.
    f.tip(reset_figures, L"Sets the figures and their counts back to zero. Your settings stay as they are.");
    static bool s_details_open = false;
    p.details_button = foot_button(L"Show details", 158, [&p] { s_details_open = !p.details_open; show_details(p, s_details_open); });
    // the figures as a table (A) or as boxes (B); remembered in the synth settings file.
    // (project decision of 11-20): the switch reads "Compact view" (ticked = the table, the default; unticked = the boxes).
    // The saved key stays key("figures_boxes") (1 = boxes), so a user who chose boxes keeps boxes; no migration is needed.
    p.boxes_check = f.check(L"Compact view", 0, 0, 130, !p.boxes, [&p](bool on) {
        p.boxes = !on;
        HostView s = host_view();
        if (g_panel_saves && !s.ini_path.empty()) {
            const synths::SettingsFileLock lock(s.ini_path);
            IniFile ini;
            ini.load(s.ini_path);
            ini.set_int(key("figures_boxes"), p.boxes ? 1 : 0);
            ini.save(s.ini_path);
        }
        layout_page(p);
        refresh_page(p);
    });
    f.tip(p.boxes_check, L"Compact view: show the figures as a compact table. Untick it to show them as boxes.");
    p.foot.push_back({ p.boxes_check, 130, false });
    if (host().show_close_button()) foot_button(L"Close", 108, [&f] { if (f.on_close) f.on_close(); });
    // (SYN-E): every tuning setting back to its starting value, after a Yes/No question. The sound bank choice and the recent
    // banks are not tuning settings and stay. The page is rebuilt afterwards (posted, so it is not destroyed inside its own handler).
    if (host().show_reset_button()) p.reset_button = foot_button(L"Reset all settings...", 150, [&p] {   // the player's BASSMIDI has none
        const bool own = host().own_reset();   // the synth app's BASSMIDI mode resets its own settings
        const std::wstring text = own ? host().reset_box_text() :
            std::wstring(L"Put every setting on this page back to its starting value?\n\nThis also covers the advanced settings. The sound bank and the recent banks are kept.");
        const HWND page = p.f.hwnd;   // R12FIX: the page can close while the box is open
        if (MessageBoxW(page, text.c_str(), L"Reset all settings", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        if (!IsWindow(page)) return;
        std::string err;
        bool ok;
        SonivoxPanelHost* h = &host();
        const HWND reply = own ? nullptr : bank_reply_window();
        if (reply) {   // a restart (when another Sonivox build plays) loads the bank again, on the bank load's thread
            const SonivoxWinOutput::RestartStart started = h->output().begin_reset(err, [reply, h] { PostMessageW(reply, kBankLoadedMessage, 0, reinterpret_cast<LPARAM>(h)); });
            if (started == SonivoxWinOutput::kRestartBusy) { set_status(p, L"A sound bank is still loading; reset again when it is done."); return; }
            if (started == SonivoxWinOutput::kRestartStarted) g_jobs_unanswered.push_back(h);
            ok = err.empty();
        } else {
            ok = own ? h->reset_own_settings(err) : h->output().reset_settings(err);
        }
        h->save();
        if (!ok) {   // the page shows the starting values here too: rebuilt first, then the message on the new page
            g_after_rebuild = widen("The settings are back to their starting values, but the sound output could not restart. " + err);
        }
        PostMessageW(p.f.hwnd, WM_APP + 2, 0, 0);   // the rebuilt page says "Loading ..." and greys the controls while the restart runs
    });
    if (host().show_reset_button()) {
        p.reset_note = f.label(L"Resetting keeps the sound bank and the recent banks.", 0, 0, 300);
        p.foot.push_back({ p.reset_note, 300, true });
    }
    set_bank_controls(p);   // the speed boxes and the reset button too, when the page opens (or is rebuilt) during a restart
    for (PanelFooterButton& fb : host().footer_buttons()) {   // the host's own buttons (the player has none)
        HWND b = foot_button(fb.text.c_str(), fb.width, fb.click);
        if (!fb.tip.empty()) f.tip(b, fb.tip.c_str());
    }

    // the screen became smaller or its taskbar moved: the window is made to fit as at the opening. A maximised or minimised
    // one is left alone until it is restored (WM_SIZE runs on_layout).
    f.on_screen = [&p] {
        p.screen_changed = IsIconic(p.f.hwnd) || IsZoomed(p.f.hwnd);
        if (IsIconic(p.f.hwnd)) return;
        layout_page(p);
        fit_on_screen(p.f.hwnd);
    };
    f.on_layout = [&p] {
        layout_page(p);
        if (p.screen_changed && !IsIconic(p.f.hwnd) && !IsZoomed(p.f.hwnd)) { p.screen_changed = false; fit_on_screen(p.f.hwnd); }
    };
    f.fit_monitor = MonitorFromWindow(f.hwnd, MONITOR_DEFAULTTONEAREST);
    f.on_moved = [&p] {
        // on another screen the smallest height and whether the header scrolls are found again; a window taller than that
        // screen is made to fit it, so that its buttons can be reached
        const HMONITOR now = MonitorFromWindow(p.f.hwnd, MONITOR_DEFAULTTONEAREST);
        if (now != p.f.fit_monitor && !IsZoomed(p.f.hwnd)) {
            p.f.fit_monitor = now;
            layout_page(p);
            RECT r;
            MONITORINFO mi;
            mi.cbSize = sizeof(mi);
            if (screen_info(now, mi) && GetWindowRect(p.f.hwnd, &r) && r.bottom - r.top > mi.rcWork.bottom - mi.rcWork.top) fit_on_screen(p.f.hwnd);
        }
        save_window_rect(p.f.hwnd);
    };
    p.ready = true;
#ifdef MIDIBN_WIN98_BUILD
    const DWORD open_t1 = GetTickCount();
#endif
    sfi::open_mark("Sonivox: controls built");
    show_details(p, s_details_open);   // lays everything out and draws it
    fit_on_screen(f.hwnd);
    if (!g_after_rebuild.empty()) { set_status(p, g_after_rebuild); g_after_rebuild.clear(); }
    sfi::open_mark("Sonivox: show_details (layout and figures)");
    if (f.vlabels) {   // the controls named after a drawn label get that name for screen readers (after
        vl::acc::name_controls(f.view);   // the layout, which decides what is hidden; shown/hidden later: named again by vl::ShowWindow)
        sfi::open_mark("Sonivox: accessible names");
    }
    sfi::open_before_show(f.hwnd);
    ::midibn::back::show(f.hwnd, SW_SHOWNORMAL);   // made hidden (above); no activation while staying in the back
    sfi::open_mark("Sonivox: shown");
#ifdef MIDIBN_WIN98_BUILD
    const DWORD open_t2 = GetTickCount();
    if (f.hwnd) RedrawWindow(f.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    const DWORD open_t3 = GetTickCount();
    {
        int windows = 0;
        struct Counter { static BOOL CALLBACK count(HWND, LPARAM n) { ++*reinterpret_cast<int*>(n); return TRUE; } };
        EnumChildWindows(f.hwnd, &Counter::count, reinterpret_cast<LPARAM>(&windows));
        MEMORYSTATUS ms = {};
        ms.dwLength = sizeof ms;
        GlobalMemoryStatus(&ms);
        char line[400];
        std::snprintf(line, sizeof line, "Synth window opened: build %lu ms (%d windows), layout and figures %lu ms, first drawing %lu ms, "
                      "total %lu ms; free memory %lu MB of %lu MB, free page file %lu MB\r\n",
                      static_cast<unsigned long>(open_t1 - open_t0), windows, static_cast<unsigned long>(open_t2 - open_t1),
                      static_cast<unsigned long>(open_t3 - open_t2), static_cast<unsigned long>(open_t3 - open_t0),
                      static_cast<unsigned long>(ms.dwAvailPhys >> 20), static_cast<unsigned long>(ms.dwTotalPhys >> 20),
                      static_cast<unsigned long>(ms.dwAvailPageFile >> 20));
        w98_log_file("synthwindow.txt", line, false);
    }
#endif
    // the main window's live update refreshes the panel (synth_page_live_refresh); this timer looks twice a second
    // whether the synth runs without it (MIDI In while stopped: then the panel follows the display pacer itself).
    // only while something moves (note_activity) and for one second after; an open but silent synth (the output stays
    // open after Stop) is refreshed by this 500 ms timer alone.
    SetTimer(f.hwnd, 1, 500, nullptr);
    // (project decision of 12-07): the
    // page's own following of the pacer goes through LivePages, which draws it under the shared drawing rule (the processor budget
    // and its tiers, half the figures per update in the half-statistics tier) and not at all while the window is hidden or minimised.
    LivePages::instance().add(f.hwnd, [&p](int half) {
        if (main_update_running(p)) return false;   // the main window's live update draws the page
        refresh_page(p, half);
        note_activity(p);
        return page_moving(p);                      // quiet for a second: back to the 500 ms timer
    }, false);
    f.on_timer = [&p] {
        if (main_update_running(p)) { follow_pacer(p, false); return; }
        if (!LivePages::shown(p.f.hwnd)) { follow_pacer(p, false); return; }   // hidden or minimised: nothing is drawn
        if (!LivePages::instance().following(p.f.hwnd)) { refresh_page(p); note_activity(p); }   // (while the pacer is followed, it refreshes)
        follow_pacer(p, page_moving(p));
    };
    f.on_pace = [&p](WPARAM token) { LivePages::instance().on_pace(p.f.hwnd, token); };
    SetFocus(p.vol_slider);
}


} // namespace

// ------------------------------------------------------------------------------------------------ the panel's interface

bool synth_page_hook_takes_message(unsigned message) { return is_dialog_keyboard_message(message); }

void sonivox_panel_set_test_env(std::function<PanelTestEnv()> env) { g_test_env = std::move(env); }
std::string sonivox_panel_status_line_text() { return g_page ? g_page->band.text() : std::string(); }
void sonivox_panel_set_status_test(int mode) { g_status_test = mode; }
void sonivox_panel_force_in_use() { g_test_in_use = 1; }   // test: pictures of the page "in use" without playing

std::unique_ptr<PanelFigureSource> make_sonivox_figure_source(SonivoxWinOutput& out, bool programs)
{
    return std::unique_ptr<PanelFigureSource>(new SonivoxFigures(out, programs));
}

struct SonivoxPanel::Impl { SonivoxPanelHost* host; ui::UiContext* ctx; };

SonivoxPanel::SonivoxPanel(SonivoxPanelHost& h, ui::UiContext* ctx) : impl_(new Impl{ &h, ctx }) { if (!g_host) g_host = &h; }   // never takes an open page's host
SonivoxPanel::~SonivoxPanel()
{
    if (g_host == impl_->host) { close(); g_host = nullptr; }
}

bool SonivoxPanel::open(HWND owner, bool show)
{
    // one panel window at a time: another host's open window (the player's Sonivox or BASSMIDI window) closes first.
    if (g_page && g_host && g_host != impl_->host) close_page();
    g_host = impl_->host;
    if (!impl_->ctx) return false;
    open_page(owner, impl_->ctx);
    if (g_page && !show) ShowWindow(g_page->f.hwnd, SW_HIDE);
    return g_page != nullptr;
}

void SonivoxPanel::set_remember_place(bool on) { g_remember_place = on; }
void SonivoxPanel::set_saving(bool on) { g_panel_saves = on; }
void SonivoxPanel::set_test_area(int width, int height) { g_test_area = { 0, 0, width, height }; }
void SonivoxPanel::set_start_position(int x, int y) { sfi::g_form_start_set = true; sfi::g_form_start_x = x; sfi::g_form_start_y = y; }
void SonivoxPanel::close() { close_page(); }

void SonivoxPanel::finish_jobs()
{
    while (!g_jobs_unanswered.empty()) {
        SonivoxPanelHost* h = g_jobs_unanswered.back();
        g_jobs_unanswered.pop_back();
        h->output().wait_for_job();   // under a second for SGM (the destructor would wait for it anyway)
        const SonivoxWinOutput::BankLoadResult r = h->output().bank_load_result();
        if (r.job == SonivoxWinOutput::kBankJob && r.ok) h->output().bank_load_changed();   // the change callback saves (the player)
        h->save();   // (the restarts' settings were saved when they were chosen; saving again is harmless)
    }
}
HWND SonivoxPanel::window() const { return g_page_window; }

std::string synth_window_refresh_report()
{
    const PanelRefreshMeter& m = g_panel_meter;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (m.n == 0 || f.QuadPart <= 0) return "synth_window_refresh_us none\n";
    // (whole microseconds from whole-number arithmetic: on the 386 without a maths chip the report itself costs no floating point)
    auto us = [&f, &m](int64_t ticks) { return static_cast<long long>(ticks * 1000000 / f.QuadPart / m.n); };
    char t[240];
    std::snprintf(t, sizeof t, "synth_window_refresh_us refreshes=%lld per_refresh=%lld (engine_and_meter=%lld figure_texts=%lld set_labels=%lld status_and_boxes=%lld) worst=%lld\n",
        static_cast<long long>(m.n), us(m.head + m.read + m.figures + m.tail), us(m.head), us(m.read), us(m.figures), us(m.tail),
        static_cast<long long>(m.worst * 1000000 / f.QuadPart));
    return t;
}

void SonivoxPanel::refresh(int half)
{
    if (!g_page || !g_page->f.hwnd || IsIconic(g_page->f.hwnd)) return;
    g_page->last_main_refresh = GetTickCount() | 1u;   // (never 0: 0 means "not seen yet")
    follow_pacer(*g_page, false);
    refresh_page(*g_page, half);
}

void SonivoxPanel::relayout() { if (g_page) layout_page(*g_page); }
// -B2b: the settings' column count at the last layout (the synth app's --layout-check; 0 before the first layout)
int SonivoxPanel::columns() const
{
    if (!g_page || g_page->group_col.empty()) return 0;
    int n = 0;
    for (size_t i = 0; i + 1 < g_page->groups.size() && i < g_page->group_col.size(); ++i)
        if (group_visible(*g_page, i)) n = std::max(n, g_page->group_col[i] + 1);
    return n;
}
void SonivoxPanel::set_status(const std::wstring& text) { if (g_page) win32::set_status(*g_page, text); }

void SonivoxPanel::reset_counters()
{
    if (g_page) {
        if (g_page->src && !g_page->sv_src) g_page->src->reset();   // (a host's figures; the player clears the engine's itself)
        g_page->bright_until = 0; g_page->last_clipped = 0; refresh_page(*g_page);
    }
}

SynthForm& SonivoxPanel::form() { return g_page->f; }

// ------------------------------------------------------------------------------------------------ the panel's self-tests (the player)

// self-test: with every way of losing a message counted once (different numbers), the Dropped figure is their total and
// the Details parts add up to it; with the limiter on the meter counts limited blocks (LIMIT), with it off clipped buffers (CLIP).
bool synth_page_selftest_figures(std::string& why)
{
    SonivoxWinOutput::Live l;
    l.open = true;
    l.event_buffer.dropped = 1; l.event_buffer.dropped_oldest = 2; l.event_buffer.timed_out = 3; l.event_buffer.aborted = 4; l.event_buffer.invalid = 5;
    l.s.evbuf.dropped = 6;   // the inner pass-through's refusals are holds that are played later, so neither Not played nor its parts count them: 74 - 6 = 68)
    l.s.queue_drops[android::SynthStats::kDropFull][android::SynthStats::kAll] = 7;
    l.s.queue_drops[android::SynthStats::kDropOldest][android::SynthStats::kAll] = 8;
    l.s.queue_drops[android::SynthStats::kDropLate][android::SynthStats::kAll] = 9;
    l.s.overflow_writes = 10; l.s.no_output_drops = 11; l.s.not_running_writes = 12;
    SonivoxWinOutput::count_dropped(l);
    StatText t[kCells];
    stat_texts(l, 0, 40, 0, t);
    uint64_t sum = 0;
    const int parts[] = { D_NEWEST, D_OLDEST, D_WAITLIMIT, D_OTHER, D_NOOUT, D_STOPPED, D_QFULL, D_QOLDEST, D_QLATE };
    for (int id : parts) {
        const size_t sp = t[id].text.find_last_of(L' ');
        sum += std::wcstoull(t[id].text.c_str() + (sp == std::wstring::npos ? 0 : sp + 1), nullptr, 10);
        if (t[id].tone != 2) { why = "a Dropped part above 0 is not red"; return false; }
    }
    if (l.dropped != 68 || sum != 68) { why = "Not played " + std::to_string(l.dropped) + ", parts " + std::to_string(sum) + ", expected 68"; return false; }
    if (t[Q_DROPPED].text.compare(0, 14, L"Not played 68 ") != 0) { why = "the Not played figure does not show the total"; return false; }
    if (l.released_by_stop != 4 || t[D_RELSTOP].text != L"Released by Stop 4") { why = "the Released by Stop line is not its own count of 4"; return false; }
    // (review F1): the figures carry the shared table's names (Android's), not the old Windows ones
    {
        const struct { int id; const wchar_t* start; } names[] = {
            { V_SOUNDING, L"Sounding " }, { V_MOST, L"Most at once " }, { V_STOLEN, L"Notes stolen " }, { L_RENDER, L"Render time " },
            { L_LONGEST, L"Slowest block " }, { L_LATEBUF, L"Slow blocks " }, { L_LATEAUDIO, L"Sound gaps " }, { L_LATEMIDI, L"Late messages " },
            { L_LATENESS, L"Lateness " }, { L_SHED, L"Cut short " }, { Q_EVBUF, L"Event buffer " }, { D_NOOUT, L"No sound output " }, { D_STOPPED, L"While stopped " },
            { D_AVG, L"Render time, average " }, { D_LIMITED, L"Limited blocks " } };
        for (const auto& n : names)
            if (t[n.id].text.compare(0, wcslen(n.start), n.start) != 0) { why = "figure " + std::to_string(n.id) + " does not start with the table's name"; return false; }
        if (stat_title(T_NOT_PLAYED) != L"NOT PLAYED" || stat_title(T_VOICES) != L"VOICES") { why = "the group titles are not the table's"; return false; }
    }
    {   // the present lateness: red only while late, a dash once the output stopped
        SonivoxWinOutput::Live w;
        StatText tl[kCells];
        const struct { bool ended, timed; uint64_t us; const wchar_t* text; int tone; } said[] = {
            { false, true, 0, L"Lateness 0 ms", 0 }, { false, true, 3120, L"Lateness 3.1 ms", 2 }, { false, false, 3120, L"Lateness not timed", 0 }, { true, true, 3120, L"Lateness -", 0 } };
        w.open = true;
        for (const auto& c : said) {
            w.ended = c.ended; w.s.timed_events = c.timed; w.s.late_now_us = c.us;
            stat_texts(w, 0, 40, 0, tl);
            if (tl[L_LATENESS].text != c.text || tl[L_LATENESS].tone != c.tone) { why = "the Lateness figure reads \"" + narrow_ascii(tl[L_LATENESS].text.c_str()) + "\""; return false; }
        }
    }
    // the figures are in groups, every figure exactly once; each text is its name, its number and its unit: the three
    // parts joined are the text (same words, same values; runs of spaces count as one) and the name is how the text starts
    {
        std::vector<int> seen(kCells, 0);
        for (const FigGroupDef& gd : fig_groups()) for (const FigDef& fd : gd.figs) if (fd.id >= 0 && fd.id < kCells) ++seen[fd.id];
        for (int id = 0; id < kCells; ++id)
            if (seen[id] != 1) { why = "figure " + std::to_string(id) + " is in " + std::to_string(seen[id]) + " groups"; return false; }
        auto squash = [](const std::wstring& s) {
            std::wstring o;
            for (wchar_t c : s) if (c != L' ' || (!o.empty() && o.back() != L' ')) o += c;
            while (!o.empty() && o.back() == L' ') o.pop_back();
            return o;
        };
        SonivoxWinOutput::Live closed;
        StatText tc[kCells];
        stat_texts(closed, 0, 40, 0, tc);
        for (int pass = 0; pass < 2; ++pass) {
            const StatText* tt = pass == 0 ? t : tc;
            for (int id = 0; id < kCells; ++id) {
                std::wstring name, num, unit;
                split_figure(id, tt[id].text, name, num, unit);
                const std::wstring joined = squash(name + L" " + num + L" " + unit);
                if (joined != squash(tt[id].text)) { why = "figure " + std::to_string(id) + " split in three does not give its text back"; return false; }
                if (id != S_OUT && (name.empty() || tt[id].text.compare(0, name.size(), name) != 0)) { why = "figure " + std::to_string(id) + " does not start with its name"; return false; }
            }
        }
        // "Player waited never" and "1 times" read badly: the words must make a sentence, in one line and as name and value
        {
            const struct { uint64_t waited; const wchar_t *text, *name, *num; } said[] = {
                { 0, L"Player never waited", L"Player", L"never waited" }, { 1, L"Player waited 1 time, total ", L"Player waited", L"1" },
                { 2, L"Player waited 2 times, total ", L"Player waited", L"2" } };
            SonivoxWinOutput::Live w;
            w.open = true;
            for (const auto& c : said) {
                w.event_buffer.waited = c.waited;
                stat_texts(w, 1, 40, 0, tc);
                std::wstring name, num, unit;
                split_figure(Q_WAITED, tc[Q_WAITED].text, name, num, unit);
                if (tc[Q_WAITED].text.compare(0, wcslen(c.text), c.text) != 0 || name != c.name || num != c.num) {
                    why = "the Player waited figure reads \"" + narrow_ascii(tc[Q_WAITED].text.c_str()) + "\""; return false;
                }
            }
            if (tc[D_RECEIVED].text != L"Received 1 message") { why = "one received message is not \"1 message\""; return false; }
        }
        ui::UiContext* ctx = panel_test_env().ctx;
        if (ctx) {
            const wchar_t* widest[] = {
                L"Render time 1234 % of the buffer", L"Slow blocks 12,345 of 12,345,678", L"Cut short 1,234,567", L"Late messages 12,345 (worst 123 ms)",
                L"Event buffer 65,536 of 65,536 (most 65,536)", L"Event buffer: newest 1,234,567", L"Discarded on Stop or jump 123.4 MB" };
            for (const wchar_t* w : widest)
                if (ctx->text_width(w) > ctx->px(480 - 6)) { why = "\"" + narrow_ascii(w) + "\" is wider than a column"; return false; }
            // the boxes layout, three boxes to a column: the widest value of each longer figure must fit its box ("Late messages 1,234,567 (worst 10000 ms)" was cut)
            const struct { int id; const wchar_t *num, *unit; } in_box[] = {
                { L_RENDER, L"1234", L"% of the buffer" }, { L_LATEBUF, L"12,345", L"of 12,345,678" }, { L_LATEMIDI, L"1,234,567", L"(worst 10000 ms)" },
                { L_LATENESS, L"10000", L"ms" }, { L_SHED, L"1,234,567", L"" }, { Q_EVBUF, L"65,536", L"of 65,536 (most 65,536)" } };
            for (const auto& b : in_box) {
                int wide = 1;
                for (const FigGroupDef& gd : fig_groups()) for (const FigDef& fd : gd.figs) if (fd.id == b.id) wide = fd.span;
                const int gap = ctx->px(4), box = wide * ((ctx->px(478) - 2 * gap) / 3 + gap) - gap;   // (as box_geometry, layout_figure_group and fit_box_value)
                if (text_px(ctx->ui_bold_font(), b.num) + ctx->px(3) + gap + text_px(ctx->ui_font(), b.unit) > box - 2 * ctx->px(5)) { why = "\"" + narrow_ascii(b.num) + " " + narrow_ascii(b.unit) + "\" is wider than its box"; return false; }
            }
        }
    }
    l.s.clipped_buffers = 3; l.s.limited_blocks = 5;
    l.limiter_on = false;
    if (meter_count(l) != 3) { why = "the CLIP count is not the clipped buffers"; return false; }
    l.limiter_on = true;
    if (meter_count(l) != 5) { why = "the LIMIT count is not the limited blocks"; return false; }
    return true;
}

// self-test: the status line reads the page's own figures: Render time at or above 100 % now (not once the output
// stopped), Slowest block, Slow blocks, Late messages (none when not timed), Sound gaps, the lost output, a full event buffer in Wait only.
bool synth_page_selftest_status_line(std::string& why)
{
    SonivoxWinOutput::Live l;
    output::EventBufferSettings set;
    if (status_reading(l, set).known) { why = "a closed synth gives figures"; return false; }
    l.open = true;
    l.render_now_percent = 120; l.render_worst_percent = 130;
    l.s.slow_buffers = 3; l.s.timed_events = true; l.s.late_events = 2; l.underruns = 4;
    l.event_buffer.size = 4; l.event_buffer.fill = 4; l.event_buffer.wait_total_us = 25000;
    set.size = 4; set.when_full = output::WhenFull::Wait;
    app::SynthStatusReading r = status_reading(l, set);
    if (!r.known || !r.render_over || !r.render_max_over || r.slow_blocks != 3 || r.late_messages != 2 || r.gaps != 4 || !r.buffer_full || r.busy_held_ms != 25 || r.output_lost) {
        why = "the figures are not read as the page shows them"; return false;
    }
    l.ended = true; l.s.timed_events = false; set.when_full = output::WhenFull::DropOldest;
    r = status_reading(l, set);
    if (r.render_over || !r.output_lost || r.late_messages != -1 || r.buffer_full) { why = "a stopped output, Late messages not timed or a full buffer outside Wait is read wrongly"; return false; }
    return true;
}

// self-test: a number box with a list of common values (the helper the synth page's boxes use, on a hidden window): the list
// has the default marked, a pick puts the value into the box as typing it would (the same text the box's own parsing accepts), "Custom..."
// only focuses the box, a greyed box opens nothing, and a destroyed box leaves nothing behind. (The menu itself is modal and is not opened.)
namespace {
// the memory Windows 95 reported on the 4 MB 386 emulator (ram_total_kb=3592, run 386-4mb-t3-pkg11). The two event-buffer
// self-tests below also run as if the computer had this much, so every computer checks the small-memory case the 386 found.
const uint64_t kSmallPcRam = 3592ull * 1024;
const char* const kSmallPcName = "as on a computer with 3,592 kB of memory: ";
output::SizeVerdict judge_size_for(const std::string& typed, uint64_t ram)   // ram 0 = this computer (the player's own call)
{
    return ram ? output::judge_event_buffer_size(typed, ram) : output::judge_event_buffer_size(typed);
}

bool common_values_case(uint64_t ram, std::string& why)
{
    HWND top = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 100, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!top) { why = "no test window"; return false; }
    HWND box = CreateWindowExW(0, L"EDIT", L"4096", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 80, 22, top, nullptr, GetModuleHandleW(nullptr), nullptr);
    bool ok = false;
    do {
        if (!box) { why = "no test box"; break; }
        app::CommonEntry picked;
        int picks = 0;
        // the list is bounded as the synth page bounds it (synth_form.cpp, add_event_buffer_controls: the most this computer allows);
        // the test used to bound it at 1,000,000 and pick 262,144, which is more than a computer under about 18 MB allows (the 4 MB 386 refused it)
        const int64_t most = ram ? output::max_event_buffer_size(ram) : output::max_event_buffer_size();
        ui::attach_common_values(box, [most] {
            ui::CommonList l;
            l.entries = app::common_values(app::CommonBox::EventBufferSize, 1, most, output::EventBufferSettings::kDefaultSize, 4096);
            l.selected = app::common_index_of(l.entries, 4096);
            return l;
        }, [&](const app::CommonEntry& e) {
            picked = e;
            ++picks;
            SetWindowTextW(box, widen_ascii(app::common_value_box_text(app::CommonBox::EventBufferSize, e.value).c_str()).c_str());
        });
        const std::vector<app::CommonEntry> entries = ui::common_values_entries(box);
        int defaults = 0, at = -1;
        bool refused = false;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].is_default) ++defaults;
            else at = static_cast<int>(i);   // the largest size that is not the default (the list is in order)
            if (!judge_size_for(app::common_value_box_text(app::CommonBox::EventBufferSize, entries[i].value), ram).applicable()) refused = true;
        }
        if (entries.size() < 4 || defaults != 1 || at < 0) { why = "the list of sizes is wrong"; break; }
        if (refused) { why = "the list offers a size this computer refuses"; break; }
        const int64_t want = entries[at].value;
        if (!ui::common_values_pick(box, at) || picks != 1 || picked.value != want) { why = "choosing an entry did not reach the box's owner"; break; }
        wchar_t text[32] = {};
        GetWindowTextW(box, text, 31);
        if (std::wstring(text) != widen_ascii(app::common_value_box_text(app::CommonBox::EventBufferSize, want).c_str())) { why = "the box does not show the picked value"; break; }
        if (!judge_size_for(narrow_ascii(text), ram).applicable()) { why = "the picked size is not accepted as typed text"; break; }
        if (ui::common_values_pick(box, 99) || picks != 1) { why = "a place past the list did something"; break; }
        if (!ui::common_values_pick(box, -1) || picks != 1) { why = "Custom... changed the box or did nothing"; break; }
        EnableWindow(box, FALSE);
        if (ui::common_values_open(box)) { why = "a greyed box opened its list"; break; }
        ok = true;
    } while (false);
    if (top) DestroyWindow(top);
    return ok;
}
} // namespace

bool synth_page_selftest_common_values(std::string& why)
{
    if (!common_values_case(0, why)) return false;
    if (!common_values_case(kSmallPcRam, why)) { why = kSmallPcName + why; return false; }
    return true;
}

#ifdef MIDIBN_WIN98_BUILD
// Windows 98 (Sonivox S3): gcc for i386 converts a lambda only to a cdecl function pointer, not to EnumChildWindows' CALLBACK
// (stdcall) type; within the self-test below the lambda goes through a stdcall trampoline instead.
namespace {
BOOL (*g_w98_enum_fn)(HWND, LPARAM) = nullptr;
BOOL CALLBACK w98_enum_trampoline(HWND w, LPARAM p) { return g_w98_enum_fn(w, p); }
BOOL w98_enum_children(HWND parent, BOOL (*fn)(HWND, LPARAM), LPARAM p) { g_w98_enum_fn = fn; return EnumChildWindows(parent, w98_enum_trampoline, p); }
} // namespace
#define EnumChildWindows w98_enum_children
#endif
// self-test: an event-buffer block on a hidden form whose setter refuses the new size (as when the memory cannot be had):
// after Apply the verdict shows the "not enough free memory" sentence and keeps it through further refreshes; changing the size clears it.
namespace {
bool no_memory_case(int64_t narrow, std::string& why)   // narrow 0 = the box keeps its own range; else its range becomes 1..narrow
{
    ui::UiContext* ctx = panel_test_env().ctx;
    if (!ctx) { why = "(no interface context)"; return false; }
    SynthForm f;
    f.ctx = ctx;
    register_form_class();
    f.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MidiBnSynthForm", L"memory test", WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, 200, 200, nullptr, nullptr, GetModuleHandleW(nullptr), &f);
    if (!f.hwnd) { why = "(no test window)"; return false; }
    output::EventBufferSettings cur;   // the setter keeps the earlier size
    int y = 10;
    add_event_buffer_controls(f, y, [&cur] { return cur; }, [](const output::EventBufferSettings&) {}, false, true);
    struct Found { HWND size = nullptr, apply = nullptr, verdict = nullptr; } found;
    EnumChildWindows(f.hwnd, [](HWND w, LPARAM p) -> BOOL {
        Found* r = reinterpret_cast<Found*>(p);
        wchar_t cls[16] = {}, txt[160] = {};
        GetClassNameW(w, cls, 15);
        GetWindowTextW(w, txt, 159);
        if (!_wcsicmp(cls, L"Edit") && !r->size) r->size = w;
        if (!wcscmp(txt, L"Apply")) r->apply = w;
        if (wcsstr(txt, L"events wait") || wcsstr(txt, L"Size 1")) r->verdict = w;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    bool ok = true;
    if (!found.size || !found.apply || !found.verdict) { why = "(the event buffer controls were not found)"; ok = false; }
    auto shows_sentence = [&] {
        wchar_t txt[160] = {};
        GetWindowTextW(found.verdict, txt, 159);
        return std::wstring(txt) == kNoMemorySentence;
    };
    // the size is a scrub-or-type field; setting its value and sending the field message is what a scrub or a typed value does
    auto set_size = [&](int64_t v) {
        ui::scrub_field_set_value(found.size, v);
        SendMessageW(GetParent(found.size), ui::WM_MIDIBN_FIELD, GetDlgCtrlID(found.size), reinterpret_cast<LPARAM>(&v));
    };
    if (ok && narrow > 0) ui::scrub_field_set_range(found.size, 1, narrow);
    // both sizes lie inside the box's range (the same bound add_event_buffer_controls gives it). The test used to set 131,072 and
    // then 131,073; on a computer under about 9 MB the box's most is smaller, both were held to the same most, so the size never changed
    // and the sentence rightly stayed.
    const int64_t most = narrow > 0 ? narrow : static_cast<int64_t>(std::min<uint32_t>(output::max_event_buffer_size(), 0x7FFFFFFFu));
    int64_t first = std::min<int64_t>(131072, most - 1);
    if (first == static_cast<int64_t>(cur.size)) --first;   // a size other than the current one
    const int64_t second = first + 1;
    if (ok && first < 1) { why = "(the box allows too few sizes for this test)"; ok = false; }
    if (ok) {
        set_size(first);   // a valid size other than the current one
        SendMessageW(found.apply, BM_CLICK, 0, 0);
        if (!shows_sentence()) { why = "(the sentence was not shown after Apply)"; ok = false; }
    }
    if (ok) {
        set_size(first);   // a refresh with the same value
        if (!shows_sentence()) { why = "(the next refresh overwrote the sentence)"; ok = false; }
    }
    if (ok) {
        set_size(second);
        if (shows_sentence()) { why = "(the sentence stayed after the size changed)"; ok = false; }
    }
    DestroyWindow(f.hwnd);
    return ok;
}
} // namespace

bool synth_page_selftest_no_memory(std::string& why)
{
    if (!no_memory_case(0, why)) return false;
    if (!no_memory_case(static_cast<int64_t>(output::max_event_buffer_size(kSmallPcRam)), why)) { why = kSmallPcName + why; return false; }
    return true;
}
#ifdef MIDIBN_WIN98_BUILD
#undef EnumChildWindows
#endif

// self-test: the Sonivox page is opened (then hidden) and sized 560, 1000, 1215, 1240, 810 and 424 design units wide: 1, 2, 3, 3, 2 and 1 columns of
// settings; no two visible setting controls overlap, each lies inside its column; the pinned header and footer rows stay inside the window.
// (The window's place is not saved: the settings path is blanked while the test runs.)
bool synth_page_selftest_layout(std::string& why)
{
    PanelTestEnv s = panel_test_env();
    if (g_page || !s.ctx) { why = g_page ? "the page is already open" : "no UI context"; return false; }
    const std::wstring saved_ini = s.ini_path;
    s.ini_path.clear();
    open_page(s.main, s.ctx);
    bool ok = false;
    do {
        if (!g_page) { why = "the page did not open"; break; }
        Page& p = *g_page;
        HWND hw = p.f.hwnd;
        ShowWindow(hw, SW_HIDE);
        const DWORD wstyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
        const int sizes[6] = { 560, 1000, 1215, 1240, 810, 424 }, want[6] = { 1, 2, 3, 3, 2, 1 };   // 1215 and 810: just wide enough, the scroll bar must not drop a column
        bool bad = false;
        for (int t = 0; t < 6 && !bad; ++t) {
            RECT r = { 0, 0, s.ctx->px(sizes[t]), s.ctx->px(720) };
            AdjustWindowRectEx(&r, wstyle, FALSE, 0);
#ifdef MIDIBN_WIN98_BUILD
            // Trial 6 (11-23): Windows 98 limits a window to its largest tracking size (about the screen: 652 at 640x480), so the
            // 1000, 1215 and 1240 wide steps cannot be made there; those steps are left out where the screen is too small.
            if (r.right - r.left > GetSystemMetrics(SM_CXMAXTRACK)) continue;
#endif
            SetWindowPos(hw, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            layout_page(p);
            const std::string at = " at " + std::to_string(sizes[t]) + " wide";
            if (s.ctx->scale_percent() < 100 ? (p.columns > want[t] || p.columns < 1) : p.columns != want[t])   /* at 50 % the rows are wider than designed, a column is as wide as its widest row, so fewer columns may fit */ { why = "columns " + std::to_string(p.columns) + ", expected " + std::to_string(want[t]) + at; bad = true; break; }
            RECT cr;
            GetClientRect(hw, &cr);
            struct Box { HWND h; RECT r; size_t g; };
            std::vector<Box> boxes;
            const size_t G = p.groups.size() - 1;   // the settings groups (the statistics are the last group)
            for (size_t g = 0; g < G; ++g)
                for (const Page::LItem& it : p.groups[g].items) {
                    if (!(GetWindowLongW(it.h, GWL_STYLE) & WS_VISIBLE)) continue;
                    RECT wr;
                    GetWindowRect(it.h, &wr);
                    MapWindowPoints(nullptr, p.f.view, reinterpret_cast<POINT*>(&wr), 2);
                    boxes.push_back({ it.h, wr, g });
                }
            for (size_t i = 0; i < boxes.size() && !bad; ++i) {
                const int col = p.group_col[boxes[i].g];
                const int cx0 = p.col_x0 + col * p.col_pitch, cx1 = cx0 + p.col_w;
                if (boxes[i].r.left < cx0 || boxes[i].r.right > cx1) { wchar_t tb[40] = {}; GetWindowTextW(boxes[i].h, tb, 40); std::string tn; for (wchar_t* c = tb; *c; ++c) tn += *c < 128 ? static_cast<char>(*c) : 0x3f; why = "a control leaves its column (\"" + tn + "\" " + std::to_string(boxes[i].r.left) + ".." + std::to_string(boxes[i].r.right) + " in " + std::to_string(cx0) + ".." + std::to_string(cx1) + ")" + at; bad = true; break; }
                for (size_t j = i + 1; j < boxes.size(); ++j) {
                    RECT x;
                    if (IntersectRect(&x, &boxes[i].r, &boxes[j].r)) { { auto nm = [](HWND h) { wchar_t b[48] = {}; GetWindowTextW(h, b, 48); std::string o; for (wchar_t* c = b; *c; ++c) o += *c < 128 ? static_cast<char>(*c) : 0x3f; return o; }; auto rc = [](const RECT& q) { return "[" + std::to_string(q.left) + "," + std::to_string(q.top) + "," + std::to_string(q.right) + "," + std::to_string(q.bottom) + "]"; }; why = "two setting controls overlap (\"" + nm(boxes[i].h) + rc(boxes[i].r) + "\" and \"" + nm(boxes[j].h) + rc(boxes[j].r) + "\")" + at; } bad = true; break; }
                }
            }
            if (bad) break;
            // the pinned rows: header and footer controls lie inside the client area and never over the scrolling view
            RECT vr;
            GetWindowRect(p.f.view, &vr);
            MapWindowPoints(nullptr, hw, reinterpret_cast<POINT*>(&vr), 2);
            const HWND pinned[] = { p.level_label, p.bar, p.clip, p.vol_slider, p.limiter, p.status };
            for (HWND h : pinned) {
                RECT pr;
                GetWindowRect(h, &pr);
                MapWindowPoints(nullptr, hw, reinterpret_cast<POINT*>(&pr), 2);
                RECT x;
                if (pr.left < 0 || pr.right > cr.right || pr.top < 0 || pr.bottom > cr.bottom) { why = "a header or footer control leaves the window" + at; bad = true; break; }
                if (IntersectRect(&x, &pr, &vr)) { why = "a header or footer control is covered by the scrolling part" + at; bad = true; break; }
            }
        }
        // the figures, in both layouts (table, boxes), without and with Details, at 560, 1000 and 1240 wide: no figure label
        // or frame overlaps another figure, a settings control or the status line; none leaves the view's width
        for (int mode = 0; mode < 8 && !bad; ++mode) {   // (bit 4: ADVANCED open; the closed group is one heading line)
            for (int t = 0; t < 3 && !bad; ++t) {
                p.boxes = (mode & 1) != 0;
                p.details_open = (mode & 2) != 0;
                if (p.details_open) build_detail_figures(p);
                p.advanced_open = (mode & 4) != 0;
                const int w = t == 0 ? 560 : t == 1 ? 1000 : 1240;
                RECT r = { 0, 0, s.ctx->px(w), s.ctx->px(720) };
                AdjustWindowRectEx(&r, wstyle, FALSE, 0);
                SetWindowPos(hw, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                layout_page(p);
                refresh_page(p);
                for (size_t id = 0; id < p.figs.size(); ++id) {   // the widest likely numbers, as a busy synth would show them
                    if (!p.figs[id].num) continue;
                    SetWindowTextW(p.figs[id].num, L"1,234,567");
                    fit_box_value(p, static_cast<int>(id));
                }
                const std::string at = std::string(p.boxes ? " in the boxes layout" : " in the table layout") + (p.details_open ? " with Details" : "") + (p.advanced_open ? " with ADVANCED open" : " with ADVANCED closed") + " at " + std::to_string(w) + " wide";
                RECT vc;
                GetClientRect(p.f.view, &vc);
                auto vis = [](HWND h) { return h && (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0; };
                // every figure stands alike: left in the boxes, right in the table
                for (size_t id = 0; id < p.figs.size() && !bad; ++id)
                    if (vis(p.figs[id].num) && static_cast<DWORD>(GetWindowLongW(p.figs[id].num, GWL_STYLE) & SS_TYPEMASK) != static_cast<DWORD>(p.boxes ? SS_LEFT : SS_RIGHT)) {
                        why = "figure " + std::to_string(id) + " is aligned unlike the others" + at;
                        bad = true;
                    }
                auto vrect = [&](HWND h) { RECT q; GetWindowRect(h, &q); MapWindowPoints(nullptr, p.f.view, reinterpret_cast<POINT*>(&q), 2); return q; };
                struct Part { RECT r; int fig; bool frame; };   // fig: -1 for a heading or its line
                std::vector<Part> parts;
                std::vector<RECT> controls;
                for (const Page::FGroup& g : p.fgroups) for (HWND h : { g.head, g.line }) if (vis(h)) parts.push_back({ vrect(h), -1, false });
                for (size_t id = 0; id < p.figs.size(); ++id) {
                    const Page::Fig& fg = p.figs[id];
                    for (HWND h : { fg.name, fg.num, fg.unit }) if (vis(h)) { const RECT q = vrect(h); if (q.right > q.left) parts.push_back({ q, static_cast<int>(id), false }); }
                    if (vis(fg.frame)) parts.push_back({ vrect(fg.frame), static_cast<int>(id), true });
                }
                for (const Page::LGroup& g : p.groups) for (const Page::LItem& it : g.items) if (vis(it.h)) controls.push_back(vrect(it.h));
                if (p.boxes) {   // every box has the same width and height (within a column; the columns are as wide as each other); a figure with a long value takes two boxes and the gap between them
                    int bw = -1, bh = -1;
                    for (const Part& pt : parts) {
                        if (!pt.frame) continue;
                        const int w2 = pt.r.right - pt.r.left, h2 = pt.r.bottom - pt.r.top;
                        const Page::Fig& bf = p.figs[static_cast<size_t>(pt.fig)];
                        const bool two = bw > 0 && bf.kind == FK_NORMAL && bf.span == 2 && w2 == 2 * bw + p.f.px(4);
                        if (bw < 0) { bw = w2; bh = h2; }
                        else if ((w2 != bw && !two) || h2 != bh) { why = "boxes of different sizes" + at; bad = true; break; }
                    }
                }
                for (size_t i = 0; i < parts.size() && !bad; ++i) {
                    const RECT& a = parts[i].r;
                    if (a.left < 0 || a.right > vc.right) { why = "a figure leaves the window's width" + at; bad = true; break; }
                    for (const RECT& c : controls) { RECT x; if (IntersectRect(&x, &a, &c)) { why = "a figure overlaps a setting control or the status line" + at; bad = true; break; } }
                    for (size_t j = i + 1; j < parts.size() && !bad; ++j) {
                        const Part& b = parts[j];
                        if (parts[i].fig >= 0 && parts[i].fig == b.fig && parts[i].frame != b.frame) continue;   // (a figure's labels lie inside its own frame)
                        RECT x;
                        if (IntersectRect(&x, &a, &b.r)) { why = "two figures overlap" + at; bad = true; }
                    }
                }
            }
        }
        p.boxes = false;
        p.details_open = false;
        p.advanced_open = false;
        ok = !bad;
    } while (false);
    close_page();
    s.ini_path = saved_ini;
    return ok;
}

// self-test: a long message at the bottom of the Sonivox page is shown whole (its row grows with it) and a short one gives the
// rows back, in a normal and a narrow window. The text's height is measured here, not taken from the page's own sum.
bool synth_page_selftest_message_rows(std::string& why)
{
    PanelTestEnv s = panel_test_env();
    if (g_page || !s.ctx) { why = g_page ? "the page is already open" : "no UI context"; return false; }
    const std::wstring saved_ini = s.ini_path;
    s.ini_path.clear();
    open_page(s.main, s.ctx);
    bool ok = false;
    do {
        if (!g_page) { why = "the page did not open"; break; }
        Page& p = *g_page;
        ShowWindow(p.f.hwnd, SW_HIDE);
        const std::wstring brief = L"Built-in sounds.", full = L"Loaded 182 of 513 instruments of A Soundfont With A Long Name.sf2: this computer does not have enough "
            L"free memory for the whole soundfont. Instruments that were left out play with the nearest instrument that was loaded. Close other programs and "
            L"open the soundfont again to load more of it.";
        auto height = [&] { RECT r = {}; GetWindowRect(p.status, &r); return static_cast<int>(r.bottom - r.top); };
        bool bad = false;
        const int sizes[2] = { 560, 424 };
        for (int t = 0; t < 2 && !bad; ++t) {
            RECT r = { 0, 0, s.ctx->px(sizes[t]), s.ctx->px(720) };
            AdjustWindowRectEx(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, FALSE, 0);
            SetWindowPos(p.f.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            set_status(p, brief);
            layout_page(p);
            const int normal = height();
            set_status(p, full);
            RECT text = {};
            GetClientRect(p.status, &text);
            HDC dc = GetDC(nullptr);
            HGDIOBJ old = SelectObject(dc, s.ctx->ui_font());
            midibn::ui::draw_text(dc, full.c_str(), -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(dc, old);
            ReleaseDC(nullptr, dc);
            const int grown = height(), needed = static_cast<int>(text.bottom);
            RECT box = {}, client = {};
            GetWindowRect(p.status, &box);
            MapWindowPoints(nullptr, p.f.hwnd, reinterpret_cast<POINT*>(&box), 2);
            GetClientRect(p.f.hwnd, &client);
            set_status(p, brief);
            const std::string at = " (" + std::to_string(sizes[t]) + " wide: " + std::to_string(normal) + ", " + std::to_string(grown) + ", " + std::to_string(height())
                + " pixels; the long text needs " + std::to_string(needed) + ")";
            if (needed <= normal) { why = "the test's long text fits in the normal rows" + at; bad = true; }
            else if (grown < needed) { why = "the long message is cut off" + at; bad = true; }
            else if (box.bottom > client.bottom) { why = "the message reaches below the window" + at; bad = true; }
            else if (height() != normal) { why = "the rows do not go back after a short message" + at; bad = true; }
        }
        ok = !bad;
    } while (false);
    close_page();
    s.ini_path = saved_ini;
    return ok;
}

// self-test: "Keep up under heavy load" sits in the ADVANCED group, which is closed at first (the box hidden), shows the box when
// opened, hides it again when closed, and the open or closed state is saved as sonivox.advanced_open and read back by the next page.
// (A scratch settings file stands in for the real one.)
bool synth_page_selftest_advanced(std::string& why)
{
    PanelTestEnv s = panel_test_env();
    if (g_page || !s.ctx) { why = g_page ? "the page is already open" : "no UI context"; return false; }
    const std::wstring saved_ini = s.ini_path;
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    // this process's own file (two self-tests at once shared the fixed name)
    s.ini_path = std::wstring(tmp) + L"midibn-advanced-selftest-" + std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId())) + L".ini";
    DeleteFileW(s.ini_path.c_str());
    auto saved = [&]() { IniFile ini; ini.load(s.ini_path); return ini.get_int("sonivox.advanced_open", -1, -1, 1); };
    const TestInUse in_use(1);   // not greyed, whatever output the player started on
    bool ok = false;
    do {
        open_page(s.main, s.ctx);
        if (!g_page) { why = "the page did not open"; break; }
        Page* p = g_page.get();
        ShowWindow(p->f.hwnd, SW_HIDE);
        auto shown = [&]() { return p->adv_check && (GetWindowLongW(p->adv_check, GWL_STYLE) & WS_VISIBLE) != 0; };
        if (!p->adv_button || !p->adv_check) { why = "the ADVANCED heading or its box is missing"; break; }
        if (p->advanced_open || shown()) { why = "ADVANCED is not closed at first, or the box shows"; break; }
        SendMessageW(GetParent(p->adv_button), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(p->adv_button), BN_CLICKED), reinterpret_cast<LPARAM>(p->adv_button));
        if (!p->advanced_open || !shown()) { why = "opening ADVANCED did not show the box"; break; }
        if (saved() != 1) { why = "the open state was not saved"; break; }
        {   // "Voice cutting" is there, shown with ADVANCED open, fits the window, sits below the other rows, and a choice reaches the settings and the file
            android::SynthSettings& st = s.sonivox.settings();
            const int old_rule = st.steal_rule.load();
            if (!p->steal_combo || !p->steal_reset) { why = "the Voice cutting choice or its Reset is missing"; break; }
            if (!(GetWindowLongW(p->steal_combo, GWL_STYLE) & WS_VISIBLE)) { why = "the Voice cutting choice is not shown with ADVANCED open"; break; }
            if (SendMessageW(p->steal_combo, CB_GETCOUNT, 0, 0) != android::SynthSettings::kStealRuleCount) { why = "the Voice cutting choice does not list every rule"; break; }
            RECT rc = {}, rr = {}, rp = {}, rb = {};
            GetWindowRect(p->steal_combo, &rc); GetWindowRect(p->steal_reset, &rr); GetWindowRect(p->cheap_steal, &rb); GetClientRect(GetParent(p->steal_combo), &rp);
            POINT pr = { rr.right, rr.bottom };
            ScreenToClient(GetParent(p->steal_combo), &pr);
            if (rc.top < rb.bottom || rr.left < rc.right - 2 || pr.x > rp.right || pr.x <= 0) { why = "the Voice cutting row does not fit (below the other boxes, Reset right of the choice, inside the window)"; break; }
            auto ini_rule = [&]() { IniFile ini; ini.load(s.ini_path); return ini.get_int("sonivox.steal_rule", -1, -1, 99); };
            bool good = true;
            for (int want : { 3, 1, 2, 0 }) {
                SendMessageW(p->steal_combo, CB_SETCURSEL, want, 0);
                SendMessageW(GetParent(p->steal_combo), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(p->steal_combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(p->steal_combo));
                if (st.steal_rule.load() != want) { why = "choosing Voice cutting " + std::to_string(want) + " did not reach the settings"; good = false; break; }
                if (ini_rule() != want) { why = "choosing Voice cutting " + std::to_string(want) + " was not saved as sonivox.steal_rule"; good = false; break; }
            }
            if (good) {
                SendMessageW(p->steal_combo, CB_SETCURSEL, 2, 0);
                SendMessageW(GetParent(p->steal_combo), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(p->steal_combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(p->steal_combo));
                // greyed while another MIDI output is chosen, usable again when the built-in synth is
                { const TestInUse other(0); refresh_page(*p); }
                const bool greyed = !IsWindowEnabled(p->steal_reset) && !IsWindowEnabled(p->steal_combo);
                refresh_page(*p);
                if (!greyed) { why = "Voice cutting and its Reset are not greyed while another MIDI output is chosen"; good = false; }
            }
            if (good) {
                const bool clicked = test_click(p->steal_reset);
                const int set_now = st.steal_rule.load(), box_now = static_cast<int>(SendMessageW(p->steal_combo, CB_GETCURSEL, 0, 0)), file_now = ini_rule();
                if (set_now != 0 || box_now != 0 || file_now != 0) {
                    why = "Reset did not put Voice cutting back to Least audible (0): the setting is " + std::to_string(set_now) + ", the box shows " + std::to_string(box_now) + ", the settings file has " + std::to_string(file_now) + (clicked ? "" : "; the button is greyed or hidden, so nothing was clicked");
                    good = false;
                }
            }
            // the list open with the pointer on the last line: the page's refresh leaves the highlight there, also when the
            // setting changes meanwhile; the setting shows once the list is closed.
            if (good) {
                st.set_steal_rule(0);
                refresh_page(*p);
                const int last = android::SynthSettings::kStealRuleCount - 1;
                const int hovered = ui::test_combo_open_and_hover(p->steal_combo, last);
                if (hovered != last) { why = "the Voice cutting list did not open with the pointer on its last line (" + std::to_string(hovered) + ")"; good = false; }
                refresh_page(*p);
                if (good && SendMessageW(p->steal_combo, CB_GETCURSEL, 0, 0) != last) { why = "a refresh moved the highlight of the open Voice cutting list"; good = false; }
                st.set_steal_rule(1);
                refresh_page(*p);
                if (good && SendMessageW(p->steal_combo, CB_GETCURSEL, 0, 0) != last) { why = "a changed setting moved the highlight of the open Voice cutting list"; good = false; }
                ui::test_combo_cancel(p->steal_combo);
                const std::string cancelled = ui::test_combo_state(p->steal_combo);
                refresh_page(*p);
                if (good && st.steal_rule.load() != 1) { why = "closing the Voice cutting list with Escape wrote its old line over the changed setting (" + std::to_string(st.steal_rule.load()) + ")"; good = false; }
                if (good && SendMessageW(p->steal_combo, CB_GETCURSEL, 0, 0) != 1) { why = "the changed setting was not shown after the Voice cutting list closed (after Escape: " + cancelled + "; after the refresh: " + ui::test_combo_state(p->steal_combo) + ")"; good = false; }
            }
            if (good) {   // the next real choice after a cancelled list still counts
                SendMessageW(p->steal_combo, CB_SETCURSEL, 3, 0);
                SendMessageW(GetParent(p->steal_combo), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(p->steal_combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(p->steal_combo));
                if (st.steal_rule.load() != 3) { why = "a Voice cutting choice after a cancelled list was not taken"; good = false; }
            }
            st.set_steal_rule(old_rule);
            if (!good) break;
        }
        SendMessageW(GetParent(p->adv_button), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(p->adv_button), BN_CLICKED), reinterpret_cast<LPARAM>(p->adv_button));
        if (p->advanced_open || shown()) { why = "closing ADVANCED did not hide the box"; break; }
        if (saved() != 0) { why = "the closed state was not saved"; break; }
        set_advanced_open(*p, true, true);
        close_page();
        open_page(s.main, s.ctx);
        if (!g_page) { why = "the page did not open again"; break; }
        p = g_page.get();
        ShowWindow(p->f.hwnd, SW_HIDE);
        if (!p->advanced_open || !(p->adv_check && (GetWindowLongW(p->adv_check, GWL_STYLE) & WS_VISIBLE))) { why = "the saved open state was not restored"; break; }
        ok = true;
    } while (false);
    close_page();
    DeleteFileW(s.ini_path.c_str());
    s.ini_path = saved_ini;
    return ok;
}

// self-test: Voice limit and Reverb Amount are scrub-or-type boxes: a new value (what a scrub, a typed number or a list pick sends) reaches the synth
// settings at once, the box shows it, an out-of-range value is held in range, and the Amount box is greyed while Reverb is Off and live while it is On.
bool synth_page_selftest_fields(std::string& why)
{
    PanelTestEnv s = panel_test_env();
    if (g_page || !s.ctx) { why = g_page ? "the page is already open" : "no UI context"; return false; }
    const std::wstring saved_ini = s.ini_path;
    s.ini_path.clear();
    const TestInUse in_use(1);
    SonivoxWinOutput& sv = s.sonivox;
    const int old_key = sv.settings().same_key_limit.load(), old_voices = sv.settings().voice_limit.load(), old_amount = sv.settings().reverb_amount.load();
    const bool old_on = sv.settings().reverb_on.load(), old_fast = sv.settings().fast_release.load();
    const int old_catch = sv.settings().smooth_catchup_pct.load(), old_catch_max = sv.settings().smooth_max_ms.load();   //
    const int old_mono = sv.settings().mono.load(), old_rate16k = sv.settings().rate16k.load();   //
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; ++pass) {
        sv.settings().set_reverb_on(pass == 1);
        sv.settings().set_fast_release(pass == 1);
        sv.settings().set_smooth_catchup(pass == 1 ? sv.settings().smooth_on_pct.load() : 0, android::SynthSettings::kSmoothMaxMsDefault);   //
        { std::string err; sv.set_speed(pass == 1 ? 1 : 0, pass == 1 ? 1 : 0, err); }   // both boxes off, then on
        open_page(s.main, s.ctx);
        if (!g_page) { why = "the page did not open"; ok = false; break; }
        Page& p = *g_page;
        ShowWindow(p.f.hwnd, SW_HIDE);
        const std::string at = pass == 0 ? " (Reverb Off)" : " (Reverb On)";
        if (!p.voice_combo || !p.amount) { why = "a field is missing" + at; ok = false; }
        else if ((IsWindowEnabled(p.amount) != FALSE) != (pass == 1)) { why = "the Reverb Amount box is not greyed exactly while Reverb is Off" + at; ok = false; }
        else {
            auto send = [](HWND h, int64_t v) {
                ui::scrub_field_set_value(h, v);
                int64_t now = ui::scrub_field_value(h);
                SendMessageW(GetParent(h), ui::WM_MIDIBN_FIELD, GetDlgCtrlID(h), reinterpret_cast<LPARAM>(&now));
            };
            send(p.voice_combo, 77);
            if (sv.settings().voice_limit.load() != 77 || ui::scrub_field_value(p.voice_combo) != 77) { why = "the Voice limit value did not reach the settings" + at; ok = false; }
            send(p.voice_combo, -5);
            if (sv.settings().voice_limit.load() < 1) { why = "the Voice limit went below 1" + at; ok = false; }
            if (!p.key_field) { why = "the Voices per key box is missing" + at; ok = false; }
            else {
                send(p.key_field, 8);
                if (sv.settings().same_key_limit.load() != 8 || ui::scrub_field_value(p.key_field) != 8) { why = "the Voices per key value did not reach the settings" + at; ok = false; }
                send(p.key_field, 0);
                wchar_t kt[64] = {};
                GetWindowTextW(p.key_field, kt, 63);
                if (sv.settings().same_key_limit.load() != 0 || !wcsstr(kt, L"No limit")) { why = "0 does not show No limit" + at; ok = false; }
                send(p.key_field, 1);
                if (sv.settings().same_key_limit.load() != 1) { why = "Voices per key 1 was not kept" + at; ok = false; }
                send(p.key_field, 70000);
                if (sv.settings().same_key_limit.load() != 65535) { why = "Voices per key was not held at 65535" + at; ok = false; }
                send(p.key_field, -3);
                if (sv.settings().same_key_limit.load() != 0) { why = "Voices per key below 0 was not held at 0" + at; ok = false; }
            }
            // the Sound buffer box: a drag applies once, at its end; a typed value, a list pick; a refused value
            if (!p.buffer) { why = "the Sound buffer box is missing" + at; ok = false; }
            else {
                const int before = sv.ahead_ms();
                const int a = before == 60 ? 80 : 60, b = before == 120 ? 200 : 120;
                bool early = false;
                ui::scrub_field_test_drag(p.buffer, { a, b }, [&] { if (sv.ahead_ms() != before) early = true; });
                if (early) { why = "the Sound buffer changed during a drag" + at; ok = false; }
                if (sv.ahead_ms() != b) { why = "the Sound buffer drag did not apply at its end" + at; ok = false; }
                auto type = [&p](const wchar_t* text) {
                    SendMessageW(p.buffer, WM_KEYDOWN, VK_RETURN, 0);
                    SetWindowTextW(p.buffer, text);
                    SendMessageW(p.buffer, WM_KEYDOWN, VK_RETURN, 0);
                };
                type(L"70 ms");
                if (sv.ahead_ms() != 70) { why = "a typed Sound buffer was not applied" + at; ok = false; }
                type(L"10");
                if (sv.ahead_ms() != 70 || ui::scrub_field_value(p.buffer) != 70) { why = "a Sound buffer below 20 ms was not refused" + at; ok = false; }
                if (!ui::scrub_field_test_pick(p.buffer, 0) || sv.ahead_ms() != 20) { why = "the first list entry of the Sound buffer (20 ms) was not applied" + at; ok = false; }
                std::string err;
                // the setting changed from outside (Reset all settings): the box follows, and the value it applied before applies again
                type(L"70");
                sv.set_ahead_ms(90, err);
                refresh_page(p);
                if (ui::scrub_field_value(p.buffer) != 90) { why = "the Sound buffer box did not follow an outside change" + at; ok = false; }
                type(L"70");
                if (sv.ahead_ms() != 70) { why = "the Sound buffer chosen before an outside change did not apply again" + at; ok = false; }
                sv.set_ahead_ms(before, err);
                refresh_page(p);
            }
            send(p.amount, 40);
            if (sv.settings().reverb_amount.load() != 40) { why = "the Reverb Amount value did not reach the settings" + at; ok = false; }
            send(p.amount, 1000);
            if (sv.settings().reverb_amount.load() != 100) { why = "the Reverb Amount was not held at 100" + at; ok = false; }
            wchar_t txt[64] = {};
            GetWindowTextW(p.amount, txt, 63);
            if (!wcsstr(txt, L"100")) { why = "the Reverb Amount box does not show its value" + at; ok = false; }
            // the PERFORMANCE group's "Faster release fade" box shows the setting, and a click reaches the settings
            if (ok && !p.fast_release) { why = "the Faster release fade box is missing" + at; ok = false; }
            if (ok && (SendMessageW(p.fast_release, BM_GETCHECK, 0, 0) == BST_CHECKED) != (pass == 1)) { why = "the Faster release fade box does not show the setting" + at; ok = false; }
            if (ok) {
                if (!test_click(p.fast_release)) { why = "a box to click is greyed or hidden" + at; ok = false; }
                else if (sv.settings().fast_release.load() != (pass == 0)) { why = "a click on Faster release fade did not reach the settings" + at; ok = false; }
            }
            // the SOUND group's "Catch up evenly when behind" box shows the setting, and a click sets 25 % or off
            if (ok && !p.even_catchup) { why = "the Catch up evenly box is missing" + at; ok = false; }
            if (ok && (SendMessageW(p.even_catchup, BM_GETCHECK, 0, 0) == BST_CHECKED) != (pass == 1)) { why = "the Catch up evenly box does not show the setting" + at; ok = false; }
            if (ok) {
                if (!test_click(p.even_catchup)) { why = "a box to click is greyed or hidden" + at; ok = false; }
                else if (sv.settings().smooth_catchup_pct.load() != (pass == 0 ? sv.settings().smooth_on_pct.load() : 0)) { why = "a click on Catch up evenly did not reach the settings" + at; ok = false; }
            }
            // the SOUND group's "Mono (faster)" and "16,000 Hz (faster, duller)" boxes (provisional names) show the
            // setting; a click stores on or off and, with the synth open, restarts it with the matching Sonivox build
            const struct { HWND box; const char* name; bool mono; } speed_boxes[2] = { { p.speed_mono, "Mono", true }, { p.speed_16k, "16,000 Hz", false } };
            for (const auto& b : speed_boxes) {
                if (ok && !b.box) { why = std::string("the ") + b.name + " box is missing" + at; ok = false; }
                if (ok && (SendMessageW(b.box, BM_GETCHECK, 0, 0) == BST_CHECKED) != (pass == 1)) { why = std::string("the ") + b.name + " box does not show the setting" + at; ok = false; }
                if (!ok) break;
                const bool was_open = sv.is_open();
                if (!test_click(b.box)) { why = "a box to click is greyed or hidden" + at; ok = false; }
                else if ((b.mono ? sv.settings().mono.load() : sv.settings().rate16k.load()) != (pass == 0 ? 1 : 0)) { why = std::string("a click on ") + b.name + " did not reach the settings" + at; ok = false; }
                else if (was_open && (!sv.is_open() || sv.synth().library() != android::SonivoxSynth::library_for(sv.settings().mono_on(), sv.settings().rate16k_on())))
                    { why = std::string("a click on ") + b.name + " did not restart the synth with its build" + at; ok = false; }
            }
        }
        close_page();
    }
    sv.settings().set_fast_release(old_fast);
    { std::string err; sv.set_speed(old_mono, old_rate16k, err); }   // back as before (restarts the synth when the build differs)
    sv.settings().set_smooth_catchup(old_catch, old_catch_max);   //
    sv.settings().set_same_key_limit(old_key);
    sv.settings().set_voice_limit(old_voices);
    sv.settings().set_reverb_amount(old_amount);
    sv.settings().set_reverb_on(old_on);
    s.ini_path = saved_ini;
    return ok;
}


} // namespace win32
} // namespace midibn
