// The player's companion windows (Help, Analysis, Channels, Track routing) and how the main window hosts them. A
// companion window is a top-level window that the main window owns; it reads everything through the PlayerController
// and never touches the engine on its own timer: the main window calls on_refresh() after each refresh (frame-clock
// paced while playing, otherwise only after an action), so an idle player repaints nothing.
#pragma once

#include "gtk_util.h"

#include "midibn/app/player_controller.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

class CompanionWindow {
public:
    virtual ~CompanionWindow() {}
    virtual GtkWidget* widget() const = 0;
    // The main window refreshed (statistics, position, state changed or may have changed).
    virtual void on_refresh() = 0;
    // The Application scale changed (the CSS provider is already updated).
    virtual void on_scale_changed() {}
    // Close the window (the main window is closing or a new file replaces the song).
    virtual void close() = 0;
    // False once the user closed it.
    virtual bool alive() const = 0;
};

struct CompanionHost {
    app::PlayerController* controller = nullptr;
    GtkWidget* main_window = nullptr;
    std::function<void(int64_t microseconds)> analysis_seek;   // v1 PerformAnalysisSeek
    std::function<void()> toggle_transport;                    // the same as pressing Play/Pause on the main window
    std::function<void()> open_channels;                       // open or raise the Channels window
    std::function<void()> request_refresh;                     // ask the main window for a refresh now
    std::function<void()> open_routing;                        // the same as the Window menu's Track routing item (does nothing while routing is unavailable)
    // The Channels window's presets: the remembered mode (0: applying one releases other forced values first, 1: adds to them) and the
    // saved presets (app/channel_presets.h, one line each). Setting them writes the settings file at once.
    std::function<void(int& mode, std::vector<std::string>& lines)> get_channel_presets;
    std::function<void(int mode, const std::vector<std::string>& lines)> set_channel_presets;
    std::function<void(int topic)> show_help;                  // open Help at a topic
    std::function<void(GtkWidget* parent)> set_help_parent;    // put an open Help window above `parent` (a dialog); null puts it back over the main window
};

// help_window.cpp: the Help window (eight topics); creates it or raises the existing one.
std::unique_ptr<CompanionWindow> create_help_window(CompanionHost& host, int topic);
void help_window_select(CompanionWindow* window, int topic);
void help_window_set_parent(CompanionWindow* window, GtkWidget* parent);   // the window it sits above (not blocked by a modal dialog)
// analysis_window.cpp: opens a new Analysis window for the current song (v1 ShowAnalysisClicked).
std::unique_ptr<CompanionWindow> create_analysis_window(CompanionHost& host);
// channels_window.cpp: the single Channels window (v1 ShowChannelMonitor); null when no song is loaded.
std::unique_ptr<CompanionWindow> create_channels_window(CompanionHost& host);
// companion_windows.cpp: the MIDI In window (as Windows' midi_in_window.cpp): stays open beside the main window.
struct MidiInActions {
    std::function<void()> toggle_on;                                   // turn MIDI In on or off (may ask first)
    std::function<void(const std::string& name, bool ticked)> set_device;   // may ask first
    std::function<void()> skip_changed;                                // a remembered option changed
    bool look_often = false;                                           // nobody tells when a device comes or goes: look twice a second
};
std::unique_ptr<CompanionWindow> create_midi_in_window(CompanionHost& host, const MidiInActions& actions);
void midi_in_window_look(CompanionWindow* window);                     // devices came or went: read them again
// routing_dialog.cpp: the modal Track routing editor (v1 ShowTrackRoutingDialog). Applies the result to the controller itself and
// shows its own error messages. `window_out` holds the dialog while it is open (for pictures and for closing it).
void show_track_routing_dialog(CompanionHost& host, GtkWidget** window_out);

}   // namespace gtkui
}   // namespace midibn
