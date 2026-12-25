// device names in the settings file. Windows cuts a device name at 31 characters, so a name can end in a space;
// the player looks the remembered name up exactly as Windows gives it.
#include "midibn/app/settings_store.h"

#include <cstdio>
#include <string>

using namespace midibn::app;

namespace {
int g_checks = 0, g_failures = 0;
void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what); }
}
} // namespace

int main()
{
    RememberedSettings s;
    s.output_name = "A Very Long Synthesizer Device ";
    s.midi_in_names.push_back("Another Long Keyboard Name Usb ");
    s.midi_in_names.push_back("Plain");
    const std::string text = serialize_settings(s);
    SettingsLoad back = parse_settings(text);
    check(back.state == SettingsLoadState::Ok && back.settings.output_name == s.output_name, "an output name that ends in a space comes back whole");
    check(back.settings.midi_in_names == s.midi_in_names, "MIDI In names that end in a space come back whole");
    check(back.settings == s, "the whole file round-trips");

    std::string windows;   // the same file saved by an editor with Windows line ends
    for (char c : text) { if (c == '\n') windows += '\r'; windows += c; }
    check(parse_settings(windows).settings == s, "the same with Windows line ends");

    // Typed by hand with spaces round the sign: the spaces are not part of the name.
    back = parse_settings("format=1\r\n  output = My Synth  \r\nmidi_in = Keys \r\nkdmapi = 1 \r\n");
    check(back.state == SettingsLoadState::Ok && back.settings.output_name == "My Synth" && back.settings.kdmapi, "spaces round the sign are ignored");
    check(back.settings.midi_in_names.size() == 1 && back.settings.midi_in_names[0] == "Keys", "the same for MIDI In");
    back = parse_settings("format=1\noutput=My Synth\t\n");
    check(back.state == SettingsLoadState::Ok && back.settings.output_name == "My Synth", "a tab at the end is ignored");
    back = parse_settings("format=1\noutput=   \nkdmapi=1 \nscale_percent=75\t\n");
    check(back.settings.output_name.empty() && back.bad_items == 1, "a name of spaces only is a wrong value");
    check(back.settings.kdmapi && back.settings.scale_percent == 75, "spaces after other values are ignored");
    std::printf("%s: %d checks, %d failures\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
