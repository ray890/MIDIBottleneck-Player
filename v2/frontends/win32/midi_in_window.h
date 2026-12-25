// (step 3.3): the MIDI In window. A small tool window that stays open beside the player (not modal): the on/off tick, the
// list of MIDI input devices with a tick each, and the real state in plain words (listening, waiting for a device, reconnecting).
// MIDI In may be switched on with no device chosen; a chosen device that is unplugged stays in the list and is picked up again by
// itself (the session does that: app::LiveInputSession). Plain window code that also runs on Windows XP.
#pragma once
#include "midibn/app/player_controller.h"
#include "synth_page.h"
#include "ui_common.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace midibn {
namespace win32 {

class MidiInWindow {
public:
    explicit MidiInWindow(app::PlayerController* controller);
    ~MidiInWindow();
    MidiInWindow(const MidiInWindow&) = delete;
    MidiInWindow& operator=(const MidiInWindow&) = delete;

    // The main window decides what the ticks do (it asks the same-device question before MIDI In goes on).
    std::function<void()> toggle_on;                                  // the "Use MIDI In" tick was clicked
    std::function<void()> skip_changed;                               // "Live notes skip the song's queue" was clicked (the program saves its settings)
    std::function<void(const std::string& name, bool ticked)> set_device;

    void show(HWND owner, ui::UiContext* ctx);    // opens the window (first use) or brings it to the front
    void scale_changed();                         // the Application scale changed: built again at the same place
    void refresh();                               // reads the controller; cheap when nothing changed
    bool refresh_parts(bool devices);             // the same, the device look only when asked or due; true when something changed
    bool visible() const;
    HWND hwnd() const;

private:
    void destroy();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    app::PlayerController* controller_;
};

} // namespace win32
} // namespace midibn
