// POSIX file operations for the remembered settings (app/settings_store.h) of the GTK player.
// The file is $XDG_CONFIG_HOME/midibottleneck/settings.ini (fallback ~/.config/midibottleneck/settings.ini), unless a regular
// file named "MIDIBottleneck Player.ini" exists in the folder of the running program, or, when that folder is named "bin", in the folder above it (the package's main
// folder; the program's own folder is checked first; portable use, as on Windows); then
// that file is used. Writes go to
// a temporary file in the same folder, are flushed, and replace the old file with rename(), so a crash or a full disk
// leaves the old file intact.
#pragma once

#include "midibn/app/settings_store.h"

#include <memory>
#include <string>

namespace midibn {
namespace gtkui {

// The folder that holds the running program (from /proc/self/exe); empty when it cannot be found.
std::string program_folder();
// The settings file for a program in `programFolder`: the portable file when it exists there, otherwise the XDG path.
// Empty when there is no portable file and neither XDG_CONFIG_HOME nor HOME is set. `portable` (optional) tells which one.
std::string default_settings_path(const std::string& programFolder, bool* portable);
// The same for the running program.
std::string default_settings_path();
// The built-in synth's settings file beside the settings file: "synth.ini", or "MIDIBottleneck Player synth.ini" beside the program in portable mode.
// `explicitSettingsPath` (--settings FILE) given: "synth.ini" in that file's folder. Empty when no folder is usable.
std::string default_synth_settings_path(const std::string& explicitSettingsPath);
// The folder Open MIDI was last used in, kept in "last-folder.txt" ("MIDIBottleneck Player last-folder.txt" in portable mode) beside the
// settings file (Windows keeps it for a program by itself). read: empty when there is none or the folder is gone. Failures are silent.
std::string read_last_folder(const std::string& explicitSettingsPath);
void write_last_folder(const std::string& explicitSettingsPath, const std::string& folder);
// `explicitPath` empty: the default path.
std::unique_ptr<app::SettingsIo> make_settings_io(const std::string& explicitPath);

}   // namespace gtkui
}   // namespace midibn
