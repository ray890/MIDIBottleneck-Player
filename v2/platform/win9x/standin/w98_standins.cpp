// MIDIBottleneck Player 9x (stage B, step B1): stand-ins for the parts the Windows 98 version leaves out (KDMAPI, Direct WinMM,
// the built-in synth, the developer thread report). They are defined against the REAL headers, so the shared front end compiles
// and links unchanged; every output among them refuses to open with a plain sentence. Nothing here is compiled for v2-rewrite.
#include "thread_report.h"
#include "kdmapi_midi_output.h"
#include "midi_driver_discovery.h"
#include "kdmapi_provider_dialog.h"

#include <windows.h>

namespace midibn {
namespace win32 {

// ---- thread report (developer tool; OpenThread is missing on Windows 98) ----
std::vector<ThreadInfo> snapshot_threads() { return std::vector<ThreadInfo>(); }
std::string format_thread_table(const std::vector<ThreadInfo>&, const std::set<uint32_t>*, uint32_t) { return std::string(); }
uint32_t usable_logical_processors() {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors ? static_cast<uint32_t>(info.dwNumberOfProcessors) : 1u;
}

// ---- KDMAPI: never found on Windows 98 ----
std::vector<KdmApiProvider> kdmapi_found_providers() { return std::vector<KdmApiProvider>(); }
void set_kdmapi_provider_choice(const std::wstring&) {}
std::string kdmapi_provider_set_key(const std::vector<KdmApiProvider>&) { return std::string(); }

// ---- Direct WinMM: never available on Windows 98 ----
bool driver_unresponsive(const std::wstring&, std::string*) { return false; }
DirectResolution resolve_direct_device(uint32_t) {
    DirectResolution r;
    r.reason = "Direct WinMM is not part of the Windows 9x version.";
    return r;
}

} // namespace win32
} // namespace midibn

namespace midibn {
namespace win32ui {
int show_kdmapi_provider_dialog(HWND, const std::vector<ProviderChoiceItem>&, int, int) { return -1; }
} // namespace win32ui
} // namespace midibn

// Part 2 (outputs, synth window part, tool forms): w98_standins_outputs.cpp.
