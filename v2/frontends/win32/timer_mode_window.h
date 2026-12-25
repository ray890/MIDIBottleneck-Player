// (project decision of 12-14): the Timer mode
// window. Playback > "Timer mode..." in the title-bar menu opens this small tool window beside the player, as "Output-paced
// timeline" opens its own: a "Timer mode:" dropdown (Steady, Light on processor (default), Most precise (heavy on processor),
// Original) and below it a caption that says what the chosen mode costs and gains. A choice applies at once, also while
// playing, and is remembered. The names are proposals the user may change. Plain window code that also runs on Windows XP
// and 9x.
#pragma once
#include "synth_page.h"
#include "ui_common.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace midibn {
namespace win32 {

// The dropdown's lines and captions, by app::TimerMode's values (0 Steady, 1 Light, 2 Precise, 3 Original).
const wchar_t* timer_mode_label(int mode);
const wchar_t* timer_mode_caption(int mode);

class TimerModeWindow {
public:
    TimerModeWindow();
    ~TimerModeWindow();
    TimerModeWindow(const TimerModeWindow&) = delete;
    TimerModeWindow& operator=(const TimerModeWindow&) = delete;

    std::function<int()> current;              // the mode in force (app::TimerMode's value)
    std::function<void(int mode)> choose;      // the user chose a mode (the main window applies and saves it)

    void show(HWND owner, ui::UiContext* ctx);   // opens the window beside `owner` (first use) or brings it to the front
    void refresh();                              // reads current(); cheap when nothing changed
    void scale_changed();                        // the Application scale changed: built again at the same place
    void close();                                // hides it
    bool visible() const;
    HWND hwnd() const;
    HWND box_hwnd() const;                       // the self-test's handles
    HWND caption_hwnd() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    void destroy();
};

} // namespace win32
} // namespace midibn
