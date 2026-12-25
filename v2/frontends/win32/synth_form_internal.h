// helpers of synth_form.cpp that the Sonivox panel (sonivox_panel.cpp) and the player's synth page use. Not for other code.
#pragma once
#include "synth_page.h"
#include "midibn/app/common_values.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace midibn {
namespace win32 {

// The player's interface context and main window, for synth_form_selftest_fit (the player sets them when its synth button is made).
void synth_form_set_test_owner(ui::UiContext* ctx, HWND main);

namespace sfi {

// An owner-drawn control (the level bar, the CLIP box): `paint` draws it, `tap` runs on a left click, `hold` on a right click.
struct DrawnCtl {
    std::function<void(HDC dc, const RECT& rc)> paint;
    std::function<void()> tap;
    std::function<void()> hold;
    bool pressed = false;
    DWORD last_hold_time = 0;   // message time of the last right click that ran the action
    bool has_hold = false;
};

// test (--open-timing FILE): a step of a synth window's opening, in ms since its "start" mark; nothing when off.
extern std::wstring g_open_timing_file;
extern bool g_window_labels;   
// whether a window draws its labels; `note` says why when not plainly drawn with the screen-reader library
// (" (--no-window-labels)" or " (screen-reader calls missing: ...; <what Windows says about a running screen reader>)"); empty otherwise
extern int g_reader_test;      // test: --test-screen-reader on (1) | late (2)
extern bool g_no_msaa_test;    // test: --test-no-oleacc
bool labels_drawn_choice(HWND form, std::string* note);
void form_reader_check(HWND form, bool drawn, bool can_rebuild);   // a reader started: rebuild a page drawn without the library
extern bool g_open_no_animation;   // --open-no-animation: no Windows open animation on the synth windows (the timing test's comparison)
void open_mark(const char* step);
void open_before_show(HWND form);
void no_transitions(HWND form);          // no Windows open/close animation on this window (Vista and later; nothing before)
void rebuild_cover_show(HWND page);      // a still copy of the screen at `page`'s place, just below it, during a rebuild
void rebuild_cover_end(HWND new_page = nullptr);   // ... removed once the new window (new_page) has painted
// test: time spent in each part of making the controls, summed from "start" and printed at a "... shown" mark
enum OpenCost { kCostCreate, kCostFont, kCostNeed, kCostTip, kCostComboFill, kCostCount };
int64_t open_cost_now();                          // 0 when --open-timing is off
void open_cost_add(int which, int64_t since);     // adds (now - since) to `which` when since != 0
void open_cost_named(const char* name, int64_t since, int count = 1);   // the same into a bucket by name (at most 24 names)

extern const wchar_t kViewClass[];
extern const double kBarMinDb;
extern const COLORREF kWarning;
extern const COLORREF kBad;
extern const wchar_t* const kNoMemorySentence;

HWND create_form_window(HWND owner, ui::UiContext* ctx, const wchar_t* title, int width, int height, SynthForm* f, bool owned, bool sizable = false,
                        bool hidden = false);   // hidden = made without showing; the caller shows it (back::show) once built
// a program's --position: the next ownerless form window is created there (never first at a default place, then moved)
extern bool g_form_start_set;
extern int g_form_start_x, g_form_start_y;
void form_anchor(HWND owner, RECT& o, HMONITOR& mon);   // owner, else the main window, else the --position point, else the pointer's screen
void register_view_class();
void register_form_class();
void register_drawn_class();
RECT child_rect(HWND c, HWND parent);
COLORREF blend(COLORREF a, COLORREF b, double t);
COLORREF bar_colour(double db);
std::wstring db_text(double db);
std::wstring widen_ascii(const std::string& s);
std::string narrow_ascii(const wchar_t* w);
HWND count_field(SynthForm& f, int64_t value, int64_t lo, int64_t hi, int x, int y, int w, app::CommonBox box, int64_t def,
                 std::function<void(int64_t)> changed, bool plain = false);

} // namespace sfi
} // namespace win32
} // namespace midibn
