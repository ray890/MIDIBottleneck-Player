// what the player (synth_page.cpp) needs from the Sonivox panel beyond sonivox_panel.h: the self-tests' view of the
// player, the status line's text and the status-line test option. The synth app does not use this file.
#pragma once
#include "sonivox_panel.h"

#include <functional>
#include <string>

namespace midibn {
namespace win32 {

// The player's state the panel's self-tests change (ini_path is pointed at a temporary file and put back).
struct PanelTestEnv {
    HWND main;
    ui::UiContext* ctx;
    std::wstring& ini_path;
    synths::SonivoxWinOutput& sonivox;
};
void sonivox_panel_set_test_env(std::function<PanelTestEnv()> env);
std::string sonivox_panel_status_line_text();   // the status line above the figures (SynthUi::status_line_text)
void sonivox_panel_set_status_test(int mode);   // --status-line-test
void sonivox_panel_force_in_use();   // --sonivox-in-use (pictures)

} // namespace win32
} // namespace midibn
