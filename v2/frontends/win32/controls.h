// The main window's custom controls (plain Win32 + GDI): the timeline, the
// statistics grid, a flat label, caption buttons, the scrub-or-type numeric
// field, the Rate model popup, and the shared tooltip host.
#pragma once

#include "ui_common.h"

#include "midibn/app/player_controller.h"
#include "midibn/app/common_values.h"
#include "midibn/app/synth_brief.h"

#include <functional>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

void register_control_classes(HINSTANCE instance);

// ---------------------------------------------------------------- flat label
// Single- or two-line text (a line break splits the box in half like v1's
// BufferedStatusLabel), optional end ellipsis, no flicker. A label is transparent to the mouse (clicks reach the
// window below) unless it has LabelTooltip: such a label takes the mouse wherever its parent window would treat the
// point as ordinary client area, so its tooltip can appear (a borderless drag zone or resize edge stays the parent's).
// The whole label is repainted when its size changes (the text is aligned or shortened to the new width).
const wchar_t kLabelClass[] = L"MidiBnLabel";
enum LabelStyle { LabelLeft = 0, LabelRight = 1, LabelCenter = 2, LabelEllipsis = 4, LabelDim = 8, LabelTooltip = 16 };
HWND create_label(HWND parent, int id, int style, UiContext* ctx);

// ---------------------------------------------------------------- check boxes and radio buttons
// Windows draws a check box's box (and a radio button's circle) at the system size whatever the font, so at
// 125-200 % the box looked small next to the text and at 50-75 % it was too large and cut the label off. This
// subclasses a BS_AUTOCHECKBOX / BS_AUTORADIOBUTTON (or BS_CHECKBOX / BS_RADIOBUTTON) button so it draws itself at the
// Application scale (box = 13 canonical pixels), in the theme's look when a visual style is active (else the classic
// look), with the usual disabled colour, hot / pressed states and keyboard focus rectangle. The button stays a real
// BUTTON control: clicks, Space, BM_GETCHECK / BM_SETCHECK, tab order and the accessible role are Windows' own.
void attach_scaled_button(HWND button, UiContext* ctx);

// ---------------------------------------------------------------- timeline
const wchar_t kTimelineClass[] = L"MidiBnTimeline";
HWND create_timeline(HWND parent, int id, UiContext* ctx);
struct TimelineApi {
    static void set_timeline(HWND window, int64_t position, int64_t duration);
    static bool dragging(HWND window);
    static void scale_changed(HWND window);
};

// ---------------------------------------------------------------- statistics grid
const wchar_t kStatsClass[] = L"MidiBnStatistics";
HWND create_statistics(HWND parent, int id, UiContext* ctx);
struct StatisticsApi {
    // cellMask: bit i set = the value of cell i is updated now (the others keep what is shown). The adaptive display
    // rate uses it to draw half of the statistics on one update and half on the next. Everything else always updates.
    static void set_values(HWND window, const app::StatisticsText& text, unsigned cellMask = 0xFF);
    static void set_compact(HWND window, bool compact);
    static bool set_synth(HWND window, const app::SynthBrief& brief);   // true when the group's height changed
    static void set_paint_all(bool all);   // test: paint every cell on every paint (the behaviour before the cells were skipped)
    static int preferred_height(HWND window);
    static void scale_changed(HWND window);
};

// ---------------------------------------------------------------- caption button
const wchar_t kCaptionButtonClass[] = L"MidiBnCaptionButton";
enum CaptionGlyph { GlyphMenu, GlyphMinimize, GlyphMaximize, GlyphRestore, GlyphClose };
HWND create_caption_button(HWND parent, int id, CaptionGlyph glyph, UiContext* ctx, const wchar_t* accessibleName);
void set_caption_glyph(HWND button, CaptionGlyph glyph);
// how a caption button is drawn. Modern: flat, hover shading, red close (Windows 10/11). Classic: the
// system's raised 3D caption buttons (DrawFrameControl) and the program icon on the window-menu button (the Windows
// 98-7 classic title bar). Bevelled: the modern glyphs on a raised 3D bevel in the strip's own colour.
// Windows2000: the classic 3D caption buttons in Windows 2000's own colours (face #D4D0C8), drawn by
// Windows (DrawFrameControl) and recoloured, for the Retro title bar where a visual style would give pale colours.
enum CaptionLook { CaptionLookModern, CaptionLookClassic, CaptionLookBevelled, CaptionLookWindows2000 };
void set_caption_look(HWND button, CaptionLook look);
// (project decision): a pressed button looks pressed only while the pointer is over it, and acts only when
// released over it. Tests read the state.
bool caption_button_shows_pressed(HWND button);
// The message time (GetMessageTime) of the last left-button press on the button: the window-menu button's double-click.
DWORD caption_button_last_press_time(HWND button);
// True when a visual style draws the windows (Windows XP and later with a theme on). False on Windows 98/2000, with
// the classic or a high-contrast theme, or for a program started with visual styles off. uxtheme.dll is loaded at run
// time; its absence means classic. A test can force the answer (1 themed, 0 classic, -1 ask Windows).
bool caption_visual_styles_active();
void set_caption_visual_styles_override(int value);
// The system title bar's metrics at the Application scale (the system-DPI metrics times scale/100).
struct SystemCaptionMetrics {
    int height;     // SM_CYCAPTION: the title bar including its one-pixel bottom line
    int button_w;   // one caption button's cell: SM_CXSIZE (SM_CYSIZE where a visual style makes SM_CXSIZE wide)
    int button_h;   // SM_CYSIZE
    int gap;        // the classic gap left of the close button and right of it (2 pixels at 100 %)
};
SystemCaptionMetrics system_caption_metrics(int scalePercent);
// (project decision): the title bar a visual style
// really draws: from the window's top edge to its client area for a standard framed window (AdjustWindowRectEx of
// WS_OVERLAPPEDWINDOW: 31 pixels on Windows 10/11 at 96 dpi, the 1-pixel top border included), with Windows 10/11's
// 46-pixel caption button width; button_h = height, gap 0.
SystemCaptionMetrics themed_title_bar_metrics(int scalePercent);
// Windows 2000's caption metrics at 96 dpi (caption 19 with its bottom line, cells 18 x 18 giving 16 x 14
// buttons, 2-pixel gap), for the Retro title bar's Windows 2000 look.
SystemCaptionMetrics windows2000_caption_metrics(int scalePercent);
// Tahoma 8 pt bold (Windows 2000's caption font) at the Application scale, or the system caption font in bold where
// Tahoma is missing; the caller deletes it.
HFONT create_windows2000_caption_font(int scalePercent);
// The system caption font (NONCLIENTMETRICS lfCaptionFont) at the Application scale; the caller deletes it.
HFONT create_system_caption_font(int scalePercent);

// ---------------------------------------------------------------- scrub-or-type numeric field
// A read-only EDIT that scrubs on drag and types on click (v1 ScrubOrTypeTextBox, numeric mode).
HWND create_scrub_field(HWND parent, int id, UiContext* ctx, const format::NumberCulture* culture,
    std::function<int64_t(int64_t start, int64_t pixels)> mapper);
void scrub_field_apply(HWND field, const app::NumericFieldView& view);
// only the range changes (the value is clamped into it); the self-test uses it to give a box the range a smaller computer has.
void scrub_field_set_range(HWND field, int64_t minimum, int64_t maximum);
bool scrub_field_active(HWND field);                 // typing or scrubbing
int scrub_field_preferred_width(HWND field);
void scrub_field_set_mapper(HWND field, std::function<int64_t(int64_t start, int64_t pixels)> mapper);
// true while a sideways drag gives the values (WM_MIDIBN_FIELD); `ended` runs once when a drag that moved ends
bool scrub_field_scrubbing(HWND field);
void scrub_field_set_drag_end(HWND field, std::function<void()> ended);
// Self-test only: a drag through `values` as the mouse gives one (each value requested while `scrubbing`, then the
// drag's end), without the mouse: the real drag moves the pointer. `each` runs after every step. And the pick of list entry
// `index` as the menu does it.
void scrub_field_test_drag(HWND field, const std::vector<int64_t>& values, const std::function<void()>& each);
bool scrub_field_test_pick(HWND field, int index);
void scrub_field_finish(HWND field, bool commit);
// v1 ScrubOrTypeTextBox field palette: the face of a blank themed drop-down list (enabled or disabled), measured
// from a hidden combo box (again after a theme change); system colours when that cannot be measured. Without a visual style
// the window colour, greyed the face colour, and the field draws a sunken edge as a classic drop-down list has.
// With a visual style the field has a drop-down list's thin edge, in the colour and width measured from the same hidden list.
// The parent answers the field's WM_CTLCOLOR* with these.
// Whoever places a box of `height` pixels puts it this much higher (0 or 1): at the smallest scales the edge would touch the
// digits, so the box goes up a pixel while its number stays in line with the labels.
int scrub_field_lift(HWND field, int height);
// true while number boxes (and drop-down lists) are drawn without a visual style; for other typed boxes that go with them
bool number_boxes_classic();
COLORREF scrub_field_back_color(bool enabled);
HBRUSH scrub_field_back_brush(bool enabled);

// ---------------------------------------------------------------- list of common values
// Double-click (or Alt+Down, F4) on a number box opens a menu under it with common values for that box (the default marked), then
// "Custom...", which only puts the caret in the box. A pick is handed to `pick`, which puts the value into the box the way typing it
// would (SetWindowText, so the box's own EN_CHANGE, validation and Apply rules apply). Works on a plain EDIT.
struct CommonList {
    std::vector<app::CommonEntry> entries;
    int selected = -1;   // the entry equal to the value in use (checked), or -1
};
void attach_common_values(HWND edit, std::function<CommonList()> list, std::function<void(const app::CommonEntry&)> pick);
bool common_values_open(HWND edit);                  // shows the menu; true when something was chosen
bool common_values_pick(HWND edit, int index);       // what choosing entry `index` does (the menu and the self-test both use it)
std::vector<app::CommonEntry> common_values_entries(HWND edit);
// shows the menu for `list` under `owner`: the index of the chosen entry, -1 = "Custom...", -2 = nothing chosen.
int common_menu_choose(HWND owner, const CommonList& list);
// The list a scrub-or-type field of the main window offers now, from the controller's view of it (NumericFieldView::common_box);
// empty when the box has none.
CommonList common_list_for(const app::NumericFieldView& view);
// The scrub-or-type fields (Tempo, Queue length, Processing value) take the same double-click, F4 and Alt+Down; a pick goes through
// the same path as typing the value and pressing Enter, and "Custom..." starts typing.
void scrub_field_set_common(HWND field, std::function<CommonList()> list);
// (DD-563): while a box with a list is in typing mode (a plain list box: while it has the focus) a drop-down arrow button
// overlays just right of it; clicking it opens the list. This returns that arrow window while it is showing, else nullptr (tests).
HWND scrub_field_arrow(HWND field);
// own text for a field (plain digits, milliseconds for microseconds) and its parse; value get/set that notify nobody.
void scrub_field_set_text(HWND field, std::function<std::wstring(int64_t)> to_text, std::function<bool(const std::wstring&, int64_t&)> from_text);
int64_t scrub_field_value(HWND field);
void scrub_field_set_value(HWND field, int64_t value);

// ---------------------------------------------------------------- slider
// Native trackbar plus v1's click-to-position behaviour (ProcessingTrackBar).
HWND create_slider(HWND parent, int id, UiContext* ctx);

// ---------------------------------------------------------------- Rate model popup
// Installs the grouped popup on a native drop-down-list combo box.
void install_rate_popup(HWND combo, UiContext* ctx);
void rate_popup_set_forward_only(HWND combo, bool forward);
int rate_choice_to_index(app::RateModelChoice choice);
app::RateModelChoice rate_index_to_choice(int index);
// WM_MEASUREITEM / WM_DRAWITEM for the popup's owner-drawn menu items; true when handled.
bool rate_popup_measure(MEASUREITEMSTRUCT* item, UiContext* ctx);
bool rate_popup_draw(DRAWITEMSTRUCT* item, UiContext* ctx);

// ---------------------------------------------------------------- tooltips
class TooltipHost {
public:
    TooltipHost() {}
    ~TooltipHost();
    void create(HWND owner);
    // Text is requested lazily through TTN_GETDISPINFO (handled by handle_notify).
    void add_control(HWND control);
    void remove_control(HWND control);
    void set_maximum_width(int pixels);
    HWND window() const { return tip_; }
    // Returns true when `header` was a tooltip request; fills the text through `provider`.
    bool handle_notify(NMHDR* header, const std::function<std::wstring(HWND)>& provider);

private:
    HWND tip_ = nullptr;
    HWND owner_ = nullptr;
    std::wstring text_;
};

// the one place that sets how long a hover tooltip waits before it shows (500 ms) and how long it stays (30 s).
void set_hover_tip_delays(HWND tooltip);

// Windows leaves a tooltip the program places itself (TTF_TRACK) where it was put, also past the screen's edge. This moves a
// shown one back onto the screen it stands on: to the left at the right edge, and at the lower edge so that it ends at `above` (the
// upper edge of what it belongs to).
void keep_tip_on_screen(HWND tooltip, LONG above);

// the name a screen reader gives `control` instead of its own text (a tick box that shows only "5"); an empty name takes it
// away again (do that before the control is destroyed). Does nothing where Windows has no such service (before XP).
void set_screen_reader_name(HWND control, const std::wstring& name);
void set_screen_reader_push_button(HWND control);   // a drawn box that works like a button is announced as one

// A transient error tooltip under a control (v1 ToolTip.Show(text, control, 0, Height, 2500)).
void show_transient_tip(HWND control, const std::wstring& text, int milliseconds);

} // namespace ui
} // namespace midibn
