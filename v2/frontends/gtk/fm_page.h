// the settings window of "Built-in synth (FM)" in the GTK player: the same tabs (Sound, Effects, Performance, Advanced,
// Statistics), controls, labels and tooltips as the Windows FM window (frontends/win32/fm_settings_page.inc), built from FmCore's rows.
// project decision of 12-05; project decision: one sound list on
// every platform (General MIDI banks, a divider, the other banks; picking a bank sets the mode), settings in the same tabs as Windows.
// Not modal; every change applies at once. Opened by SynthUi (synth_page.cpp) when "Built-in synth (FM)" is the selected output.
#pragma once

#include <gtk/gtk.h>

#include "fm_linux_output.h"

#include <functional>
#include <string>

namespace midibn {
namespace gtkui {

// Opens (or raises) the window for `fm`. `song_dropped`: takes a MIDI file dropped on the window (its address, soundfont_drop.h); empty: such a file is refused in words.
void fm_page_open(GtkWidget* parent, synths::FmLinuxOutput& fm, std::function<void(const std::string& uri_list)> song_dropped = {});
void fm_page_close();
void fm_page_scale_changed();   // LINREST: the Application scale changed and its new letters are in force: the open window gets the size it opens with
GtkWidget* fm_page_window();   // nullptr while closed

// Scripted check (MIDIBN_FM_PAGE_CHECK=<folder> with --show fm; also reachable from tests): opens each tab, changes one setting per kind
// (tick, number, list), reads it back from FmCore, saves a screenshot of every tab to <folder>/fm-tab-N.png. 0 = every step passed.
int fm_page_check(GtkWidget* parent, synths::FmLinuxOutput& fm, const std::string& folder);

}   // namespace gtkui
}   // namespace midibn
