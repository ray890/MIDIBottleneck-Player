// The built-in synth (Sonivox) in the GTK player: the output-list entry "Built-in synth (Sonivox)" (integrated Sonivox, user decision
// 2026-11-01: the same as the Windows player), the small "Synth..." button beside the output list that opens the synth page
// (sounds, settings, level meter and statistics), and the Licences screen text. main_window.cpp refers to SynthUi only.
// Product (a): the GPLv3 player; nothing here refers to BASS.
#pragma once

#include <gtk/gtk.h>

#include "midibn/app/player_controller.h"
#include "midibn/app/synth_brief.h"

#include <functional>
#include <string>

namespace midibn {
namespace gtkui {

class SynthUi {
public:
    static SynthUi& get();

    // Before the controller is made: adds the output "Built-in synth (Sonivox)" to the output list (it looks like one more ALSA
    // destination to the controller), routes opening it to the synth, and reads the saved synth settings.
    // `remember` false: nothing is read or saved (automated launches). `explicit_settings_file` (--settings): the synth settings go to "synth.ini" beside it;
    // empty: beside the player's own settings file ("synth.ini", or "MIDIBottleneck Player synth.ini" in
    // portable mode). The environment variable MIDIBN_SYNTHS_INI names another file.
    void install(app::PlayerEnvironment& env, bool remember, const std::string& explicit_settings_file);

    // The "Synth..." button; hidden until the built-in synth is the selected output. Packed beside the output list by the caller.
    GtkWidget* make_button(GtkWidget* parent_window);
    // The caller tells which output is selected now (after every view update).
    void set_selected_output(const std::string& name);
    // Test only (--output sonivox-simulated): the synth plays into a simulated sound card instead of a real one.
    void use_simulated_card();
    // Opens (or raises) the synth page.
    void show_page(GtkWidget* parent_window);
    void scale_changed();   // LINREST: the Application scale changed: the open synth window (Sonivox or FM) follows a moment later
    void close_page();
    void finish_jobs();   // after gtk_main(): a bank load or restart still running ends and its choice is saved
    static int advanced_check();   // test (--synth-advanced-check): Keep up sits in the closed, remembered ADVANCED expander; 0 = pass
    void reset_peak();   // the player's "Reset statistics" clears the Peak shown on the synth page
    bool page_open() const;
    // the four synth figures of the Statistics group (shown = false unless the built-in Sonivox is the chosen output).
    app::SynthBrief brief();
    bool sound_lost();   // LINUXGAPS: the chosen built-in synth's playback device was removed or changed; it is opened again by itself
    // "Built-in synth (FM)" (MIDIBN_HAVE_FM): its output name, its settings window (the "Synth..." button opens it while it is
    // the selected output), and the scripted check (fm_page.h) used by --show fm with MIDIBN_FM_PAGE_CHECK=<folder>.
    static const char* fm_output_name() { return "Built-in synth (FM)"; }
    void show_fm_page(GtkWidget* parent_window);
    int fm_page_check(GtkWidget* parent_window, const std::string& folder);
    GtkWidget* page_window() const;
    // a MIDI file dropped on the synth window goes to the main window as if dropped there (the addresses, one per line).
    void on_song_dropped(std::function<void(const std::string& uri_list)> to_player);

    // The path of the synth settings file ("" when nothing is saved).
    const std::string& settings_path() const;
    static const char* output_name() { return "Built-in synth (Sonivox)"; }

    // The text of the Licences screen (the part about the included Sonivox).
    static std::string licences_text();
    // The Licences screen of the About dialog.
    static void show_licences(GtkWidget* parent_window);

private:
    SynthUi() {}
};

}   // namespace gtkui
}   // namespace midibn
