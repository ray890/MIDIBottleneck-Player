// "Several KDMAPI providers were found" - a small modal choice shown when KDMAPI is ticked and more than one provider file
// exists (OmniMIDI installed on the PC, a copy beside the player, the MIDIBottleneck Synth bridge, ...). Plain window code that also runs
// on Windows XP (no task dialog).
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace midibn {
namespace win32ui {

struct ProviderChoiceItem {
    std::string description;   // UTF-8, plain words
    std::string path;          // UTF-8
};

// Returns the chosen index, or -1 when the user cancelled. `preselect` is highlighted first.
int show_kdmapi_provider_dialog(HWND owner, const std::vector<ProviderChoiceItem>& items, int preselect, int scalePercent);

} // namespace win32ui
} // namespace midibn
