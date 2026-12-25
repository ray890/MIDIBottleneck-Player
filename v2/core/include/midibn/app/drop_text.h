// what the player says when what was dropped on its window cannot be opened (PlayerController::show_notice). Shared by
// Windows and Linux.
#pragma once

#include <string>

namespace midibn {
namespace app {

struct DropNotice {
    std::string text, detail;   // one short line; the rest is for its tooltip
};

// The file names the player opens: .mid, .midi, .kar, .rmi and .zip (a ZIP file with MIDI files inside), in any case.
inline bool is_midi_file_name(const std::string& name)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string end = name.substr(dot);
    for (char& c : end) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return end == ".mid" || end == ".midi" || end == ".kar" || end == ".rmi" || end == ".zip";
}

// `count` things were dropped. For one: its path, and whether it is a folder. Nothing to say (an empty text) for one MIDI file.
inline DropNotice drop_notice(size_t count, const std::string& path, bool folder)
{
    DropNotice out;
    const char* const kinds = "The player opens MIDI files (.mid, .midi, .kar and .rmi) and ZIP files with MIDI files inside.";
    if (count > 1) {
        out.text = "Please drop one file at a time. " + std::to_string(count) + " were dropped, none was opened.";
        out.detail = kinds;
    }
    else if (count == 1 && folder) {
        out.text = "A folder cannot be opened. Please drop one MIDI file.";
        out.detail = path;
    }
    else if (count == 1 && !is_midi_file_name(path)) {
        const size_t slash = path.find_last_of("\\/");
        out.text = "This is not a MIDI file: " + (slash == std::string::npos ? path : path.substr(slash + 1));
        out.detail = std::string(kinds) + "\r\n" + path;
    }
    else if (count == 0) out.text = "What was dropped is not a file. Please drop one MIDI file.";
    return out;
}

} // namespace app
} // namespace midibn
