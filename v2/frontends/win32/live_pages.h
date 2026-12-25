// The live pages beside the main window (the Sonivox window, the FM window, the MIDI In window) under the shared drawing rule.
//
// Source: project decision of 12-07, and "We are always supposed to use a shared adaptive drawing mechanism for UI elements throughout
// MIDIBottleneck." (design note adaptdraw-design-1207.md, step 8 "Windows leftovers".)
//
// While the main window's live update runs (a song plays or loads), it draws these pages itself, once per update, so their cost is
// part of the update the one adapter measures (MainWindow::refresh_companions -> main_update; the Sonivox window through
// SynthUi::live_refresh as before). While it does not run (stopped, MIDI In played live, the synth app), a page that shows movement
// follows the display pacer (display_pacer.h) and is drawn once per screen refresh, and less often when drawing costs too much:
// an adapter of the same kind as the main window's (midibn/app/display_adapter.h: 10 % of a processor with one, 15 % with two,
// 50 % with three or more), one for all these pages together, measures each refresh with its painting and skips frames by the
// tier's rate. A page that shows nothing moving goes back to its slow look (its own timer), as the Sonivox window did since
// A hidden or minimised page is not drawn.
// Nothing here needs more than Windows 95: QueryPerformanceCounter, GetProcessAffinityMask, RedrawWindow.
#pragma once

#include "midibn/app/display_tier.h"

#include <windows.h>

#include <functional>

namespace midibn {
namespace win32 {

class LivePages {
public:
    static LivePages& instance();

    // The main window's test switches (--display-budget-pct, --display-tier, --adaptive-display), so both adapters follow them.
    void set_test_options(int budgetPermille, int fixedTier, bool adaptive);

    // A page: `draw(half)` refreshes its figures (half: -1 all of them, 0 or 1 one half of the statistics, as the main update's
    // half-statistics tier) and returns whether the page should keep following the pacer (it shows movement). `inMainUpdate`: the
    // main window's live update draws it through main_update (false for the Sonivox window, which the main window refreshes itself).
    void add(HWND window, std::function<bool(int half)> draw, bool inMainUpdate);
    void remove(HWND window);

    // Starts or stops following the display pacer on the page's own (the page's window receives the pacer's message).
    void follow(HWND window, bool on);
    bool following(HWND window) const;
    // For the FM window's self-test: every other page stops following (its own slow look starts it again). Returns how many did.
    int stop_others(HWND window);
    // The pacer's message arrived at the page's window (wParam: the token). Always answers the pacer.
    void on_pace(HWND window, WPARAM token);

    // One live update of the main window: draws the pages added with inMainUpdate that are shown. Called inside the timed update.
    void main_update(int half);
    bool main_update_running() const;
    // The rate cap of the pages' own adapter (updates per second; 0 = the screen's rate or not started). It is what limits the
    // pages while the main update is not running (on_pace skips the frames it does not allow); the display pacer's rate_limit()
    // is the main window's cap and stays 0 then. P21-386FM: the FM window self-test reads it.
    int rate_cap_hz() const;
    // P21-486LIVE (the FM window self-test): the pages' adapter closes a 500 ms measuring window and steps one rung per window, and
    // the first window starts when a page starts following, so a slow PC needs 2 to 3 seconds to reach the 15 or 10 rung.
    // settled(): at least one window has closed with updates in it, and either the last one was within the budget or the ladder is at its
    // bottom (no step is pending). cost_per_update_us(): what one update (drawing and painting) cost in the last closed window (0: none).
    bool settled() const;
    int64_t cost_per_update_us() const;
    int windows_closed() const;
    int tier() const;

    // True when the window is on screen: visible and not minimised.
    static bool shown(HWND window);
    // The pages' common "movement" rule (the Sonivox window's since an earlier change): true while something changed within the last
    // second. `lastActive` is the page's own memory (0 at first).
    static bool recent(DWORD& lastActive, bool changedNow);

private:
    LivePages();
    LivePages(const LivePages&) = delete;
    LivePages& operator=(const LivePages&) = delete;
    struct Impl;
    Impl* impl_;
};

} // namespace win32
} // namespace midibn
