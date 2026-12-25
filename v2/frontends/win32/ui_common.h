// Shared Win32 frontend helpers: metrics (DPI and Application scale), fonts,
// string conversion, and the custom window messages between the controls and
// the main window. Plain Win32 only; everything newer than Windows XP SP3 is
// resolved at run time.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <unknwn.h>   // declares IUnknown before the old SDK's objbase.h (XP toolset, /permissive-)

#include "midibn/midi_output.h"

#include <algorithm>
#include <string>
#include <vector>

namespace midibn {
namespace ui {

// Custom messages (sent to a control's parent).
const UINT WM_MIDIBN_FIELD = WM_APP + 10;      // wParam = control id, lParam = new value (pointer to int64_t)
const UINT WM_MIDIBN_SEEK = WM_APP + 11;       // wParam = control id, lParam = pointer to int64_t position (us)
const UINT WM_MIDIBN_SPEEDMENU = WM_APP + 12;  // statistics view: right click on Effective speed; lParam = screen point
const UINT WM_MIDIBN_WAKE = WM_APP + 13;       // posted by the engine/loader threads
const UINT WM_MIDIBN_DRAGGING = WM_APP + 14;   // timeline: wParam = dragging (0/1)
const UINT WM_MIDIBN_CAPTION = WM_APP + 15;    // caption button clicked: wParam = id
const UINT WM_MIDIBN_HELP = WM_APP + 17;        // main window: open Help; wParam = topic index (F1 in the Track routing editor)
const UINT WM_MIDIBN_ACCESSIBLE_NAMES = WM_APP + 16;   // main window: set the accessible names collected during construction

// Windows gives the keyboard focus back to the right control only in dialog boxes, which none of our windows is: after About,
// Track routing, Help or Alt+Tab the focus was on the window itself and Tab began again at the first control. A window calls leaving() at
// WM_ACTIVATE with WA_INACTIVE and back() at WM_SETFOCUS (true: a control has the focus now).
struct FocusKeeper {
    HWND last = nullptr;
    void leaving(HWND window);
    bool back(HWND window);
};
// EnableWindow for a control that may have the focus: turned off, it hands the focus to the control before it in the Tab order (Stop: Play),
// otherwise Windows leaves the focus with nobody and Tab and F1 do nothing until the mouse is used. Turned on again before a key or the
// mouse was used (focus_was_used), it gets the focus back: opening a song turns Play off for a moment.
void turn_control(HWND control, bool on);
void focus_was_used();
// A rich text box that is only read keeps Tab (and Esc) for itself, so the keyboard could not leave it.
void let_tab_leave(HWND richEdit);
// Hides a small window beside the player and makes its owner the active window again.
void hide_and_go_back(HWND window);

std::wstring W(const std::string& utf8);
std::string U(const std::wstring& wide);

// Start-up timing marks (DD-055): the performance-counter reading at named points of the start-up. The first mark is
// the origin; --report prints every mark as "mark_<name>_ms=<ms since the first mark>". Cheap (a counter read).
void startup_mark(const char* name);
std::string startup_marks_text();

// DD-057: Windows takes tens of milliseconds to list the MIDI output devices (WinMM starts every installed driver),
// and the window is built meanwhile. prefetch_output_devices() starts the listing on a worker thread (call it first
// thing); take_output_devices() returns its result, waiting if needed, or lists the devices right there if no
// prefetch was started. The result is the same list either way.
void prefetch_output_devices();

// DD-058: sets the accessible names collected while the main window was built (main_window.cpp).
void flush_accessible_names();
std::vector<platform::OutputDeviceInfo> take_output_devices();

// Metrics and fonts of one window family (the main window and its companions).
// px() is the canonical-pixel -> device-pixel mapping: dpi/96 * scale/100.
class UiContext {
public:
    UiContext();
    ~UiContext();
    UiContext(const UiContext&) = delete;
    UiContext& operator=(const UiContext&) = delete;

    void set_scale(int percent);          // 50..200 (Application scale)
    int scale_percent() const { return scale_percent_; }
    int dpi() const { return dpi_; }
    int px(int canonical) const;          // v1 ScaleMetric (signed, rounds half up, at least 1 for positive)
    int px_min1(int canonical) const;     // Math.Max(1, (v*p+50)/100)

    HFONT ui_font() const { return ui_; }
    HFONT ui_bold_font() const { return ui_bold_; }
    HFONT caption_font() const { return caption_; }      // statistics captions (8.5 pt)
    HFONT mono_font() const { return mono_; }            // timeline time (Consolas 9 pt)
    HFONT mono_bold_font() const { return mono_bold_; }  // statistics values (Consolas 9 pt bold)
    int font_height() const { return font_height_; }     // tmHeight of the UI font
    int text_width(HFONT font, const std::wstring& text) const;
    int text_width(const std::wstring& text) const { return text_width(ui_, text); }
    int font_height_of(HFONT font) const;
    int measure_font_height(HFONT font) const;
    // DD-099: room that does not shrink with the Application scale. Windows draws a check box's box at the system size
    // and a push button's text inside a fixed border, while the font shrinks less than the layout below 100 %, so at
    // 50 % check-box labels ("KDMAPI", "Queue length limit:", "Playback statistics", channels 10-16) and the lower
    // part of button texts were cut off. At 100 % and above (and 75 % for buttons) the values are unchanged.
    // check boxes and radio buttons are now drawn at the Application scale (controls.h
    // attach_scaled_button), so their room follows the scale like everything else.
    int check_box_space(int canonical = 22) const { return px(canonical); }
    // the colour of disabled (greyed-out) text: the system's grey-text colour at 100 % and above, a little
    // darker below 100 % (small fonts are thin, so the system grey was hard to read at 75 % and 50 %).
    COLORREF disabled_text_color() const;
    int button_padding(int canonical = 8) const { return std::max(px(canonical), 8); }

    // v1 UiScaleFont families: Segoe UI / Consolas at or above 100%, Tahoma / Lucida Console below.
    static bool font_exists(const wchar_t* face);

private:
    void rebuild();
    void release();
    HFONT make(const wchar_t* canonicalFace, const wchar_t* smallFace, double points, bool bold);

    int dpi_ = 96;
    int scale_percent_ = 100;
    HFONT ui_ = nullptr, ui_bold_ = nullptr, caption_ = nullptr, mono_ = nullptr, mono_bold_ = nullptr;
    int font_height_ = 15;
    mutable HFONT height_cache_font_[5] = {};
    mutable int height_cache_[5] = {};
};

// A message box owned by `owner` with the icon of `kind` (0 info, 1 warning, 2 error).
void show_message(HWND owner, const std::string& title, const std::string& text, int kind);

// in an automated run (--auto-close-ms) nobody can click a message box, and a box that waits for a click would hold
// the run open. With this on, show_message writes the message to the debug output and standard error instead of showing a box.
// Interactive runs keep the box. messages_logged_count() says how many were logged this way (for the self-test).
void set_messages_logged_only(bool on);
int messages_logged_count();
std::string messages_last_logged();   // the last logged message as "title: text" (for the self-test result)

// DD-098: every secondary window and dialog opens on the monitor of the window it belongs to (v1 Screen.FromControl /
// FormStartPosition.CenterParent), never on the primary monitor merely because it is the primary one, and never partly
// outside that monitor's work area.
// The work area of the monitor that holds most of `window` (the nearest one; the primary monitor's when `window` is
// null or no longer exists).
RECT monitor_work_area(HWND window);
// the program's own main window (the first visible window of this thread with no owner), or null. A window with
// no usable owner is placed on this window's monitor, then on the pointer's monitor; never on the primary one by default.
HWND process_main_window();
// The monitor a new window with this (possibly null) owner belongs on: the owner's, else the main window's, else the pointer's.
HMONITOR placement_monitor(HWND owner);
// Moves a width x height window whose top-left corner would be (x, y) inside `work` (not resized; when it is larger
// than the work area its left and top edges stay inside). Pure arithmetic.
POINT keep_in_work_area(int x, int y, int width, int height, const RECT& work);
// v1 Form.CenterToParent: centred over `owner`, then kept inside `work`. Pure arithmetic.
POINT centre_in_work_area(const RECT& owner, const RECT& work, int width, int height);
// DD-106 (v1 FormStartPosition.CenterScreen): where the main window opens. `monitors` and `works` are the
// monitor rectangles and work areas (same order, `count` of them); the window is centred in the work area of the
// monitor that contains `mouse` (the nearest one when the point is outside all of them), then kept inside it. Pure
// arithmetic. Returns the window's rectangle; for count 0 it returns the rectangle at (0, 0).
RECT startup_window_rect(const RECT* monitors, const RECT* works, int count, POINT mouse, int width, int height);
// The same for this PC's monitors and the current mouse position.
POINT startup_window_origin(int width, int height);
// a first window wider than 75 % of the work area starts at 75 % of it (workWidth <= 0: unknown, unchanged).
int limit_start_width(int width, int workWidth);
int startup_work_width();   // width of the work area of the monitor the window opens on (0 when unknown)
// DD-099: the narrowest client width at which a fixed dialog with this style shows its whole title in the caption
// (icon, title in the system caption font, close button). The caption font does not follow the Application scale, so
// at 50 % a dialog sized by the scale cut its title off with "...".
int caption_fit_client_width(const std::wstring& title, DWORD style, DWORD exStyle);
// Where a width x height window owned by `owner` opens: centred over the owner on the owner's monitor (centred on the
// primary work area when there is no owner).
POINT centre_on_owner(HWND owner, int width, int height);

// Brings the standard resize/caption behaviour of a borderless window to a child:
// returns HTTRANSPARENT from WM_NCHITTEST when the point lies in the parent's edge band.
bool install_edge_passthrough(HWND child, int keepWholeArea);   // keepWholeArea != 0: the child keeps its whole area (caption buttons), no edge band
void set_edge_band(int pixels);   // the current band width, read by every installed subclass
int edge_band();

// "add the thin line"): a thin grey line in a drop-down list box above each item index in
// `above` (between the MIDI output devices and the built-in synths). The list keeps its own drawing (font, colours,
// highlight, row height, the closed box); the line is drawn on top of it, on the row of the two neighbours that is not
// highlighted, and is not an item. An empty `above` removes the lines.
void set_list_dividers(HWND combo, const std::vector<int>& above);

// The pixel font of the 50 % Application scale (the default look of 50 %, not a setting; never at other
// scales): the FM1 project's 5 x 7 pixel font, built into the program as a Windows raster font
// (v2/assets/pixel-font/midibn-pixel.fon) and loaded privately. apply_pixel_font replaces the face and height in
// logfont with the pixel font (8 pixels, or 16 at 168 dpi and above, so each font pixel stays on whole screen pixels)
// and returns true when the scale is 50 % (and the font could be loaded). The test switch --no-pixel-font turns it off
// (comparison pictures only).
void set_pixel_font_disabled(bool off);
bool pixel_font_on(int scalePercent);   // true when fonts made at this scale are the pixel font
bool apply_pixel_font(LOGFONTW& logfont, int scalePercent, int dpi);
// Fallback ("2. A"): a string with any character the pixel font lacks (accented letters, other scripts,
// arrows, thin space ...) is drawn whole in the normal 50 % font. pixel_font_can_draw tells whether every character of
// text has a glyph; pixel_fallback_font returns the normal font standing in for a pixel font (nullptr when font is not
// a pixel font). draw_text and text_extent are DrawTextW and GetTextExtentPoint32W with that fallback applied to the
// font selected in dc; standard controls (STATIC, BUTTON, EDIT, COMBOBOX, LISTBOX) switch fonts by themselves through
// a message hook installed with the font.
bool pixel_font_can_draw(const wchar_t* text, int count);
HFONT pixel_fallback_font(HFONT font);
int draw_text(HDC dc, const wchar_t* text, int count, RECT* rect, UINT format);
BOOL text_extent(HDC dc, const wchar_t* text, int count, SIZE* size);
// Our own labels with ▸ ▾ (triangles) and − (minus): the pixel font has no such glyphs (Windows maps no
// raster-font slot to them), so at 50 % these labels use ASCII ">", "v" and "-" and stay in the pixel font.
const wchar_t* label_triangle_right(int scalePercent);
const wchar_t* label_triangle_down(int scalePercent);
const wchar_t* label_minus(int scalePercent);


// (test switches, off by default; see internal design notes):
//  --paint-priority-low  the window thread runs at Below Normal only while it paints (WM_PAINT, the refresh tick);
//  --paint-cache         paint keeps its double-buffer bitmap and its solid brushes between paints.
void set_paint_priority_low(bool on);
bool paint_priority_low();
void set_paint_cache(bool on);
bool paint_cache();
class PaintPriorityScope {   // lowers the calling thread to Below Normal for its lifetime when the switch is on
public:
    explicit PaintPriorityScope(bool active = true);
    ~PaintPriorityScope();
    PaintPriorityScope(const PaintPriorityScope&) = delete;
    PaintPriorityScope& operator=(const PaintPriorityScope&) = delete;
private:
    HANDLE thread_ = nullptr;
    int old_ = 0;
};
HBRUSH paint_brush(COLORREF color);       // a solid brush: owned by the cache with --paint-cache, else new
void paint_brush_release(HBRUSH brush);   // deletes it unless the cache owns it
void paint_cache_release();               // frees the cache's DC, bitmap and brushes (before our fonts go; at exit)
class PaintSurface {   // an off-screen bitmap + DC compatible with target, at least w x h; the cache keeps one when on
public:
    PaintSurface(HDC target, int w, int h);
    ~PaintSurface();
    PaintSurface(const PaintSurface&) = delete;
    PaintSurface& operator=(const PaintSurface&) = delete;
    HDC dc() const { return dc_; }
    // false when Windows has no memory left for the picture (Windows 9x): draw straight onto the target then
    bool ready() const { return cached_ || old_ != nullptr; }
private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_ = nullptr;
    bool cached_ = false;
};

} // namespace ui
} // namespace midibn
