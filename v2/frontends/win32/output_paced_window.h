// user about 1:35 AM and 1:55 AM 11-27): the Output-paced timeline window. Ticking "Output-paced timeline" in
// the title-bar menu (only a menu click, never at start-up or from saved settings) turns it on and opens this small tool window beside
// the player: the "Output-paced timeline" tick (unticking turns it off; the window stays open with the allowance box greyed, so it can be
// ticked again) and the allowance as the player's usual number box (drag to scrub, click to type, double-click / F4 / Alt+Down for the
// common values None, 5, 10, 20, 50 and 100 ms; any value from 0 to 1,000 ms can be typed). Plain window code that also runs on
// Windows XP.
#pragma once
#include "midibn/app/player_controller.h"
#include "synth_page.h"
#include "ui_common.h"

#include <windows.h>

#include <functional>
#include <memory>

namespace midibn {
namespace win32 {

class OutputPacedWindow {
public:
    explicit OutputPacedWindow(app::PlayerController* controller);
    ~OutputPacedWindow();
    OutputPacedWindow(const OutputPacedWindow&) = delete;
    OutputPacedWindow& operator=(const OutputPacedWindow&) = delete;

    std::function<void()> toggle_on;                  // the tick was clicked (the main window toggles and saves)
    std::function<void(int64_t us)> set_allowance;    // the box has a new value (microseconds)

    void show(HWND owner, ui::UiContext* ctx);   // opens the window beside `owner` on its monitor (first use) or brings it to the front
    void refresh();                              // reads the controller; cheap when nothing changed
    void scale_changed();                        // the Application scale changed: built again at the same place
    void close();                                // hides it
    bool visible() const;
    HWND hwnd() const;
    HWND check_hwnd() const;                     // the self-test's handles
    HWND box_hwnd() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    app::PlayerController* controller_;
    void destroy();
};

} // namespace win32
} // namespace midibn
