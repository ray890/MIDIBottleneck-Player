// MIDIBottleneck Player 9x (stage B, step B1): stand-ins, part 2 (see w98_standins.cpp): the KDMAPI and Direct WinMM outputs (never
// open, with a plain sentence), the built-in synth's window part (no entry, no "Synth..." button, no page), and the two tool-form
// functions the MIDI In window needs (the real code of synth_page.cpp and sonivox_panel.cpp). Nothing here is compiled for v2-rewrite.
#include "kdmapi_midi_output.h"
#include "winmm_direct_output.h"
#include "synth_page.h"
#include "synth_form_internal.h"

#include <windows.h>

#include <algorithm>

namespace midibn {
namespace win32 {

namespace {
const char kNoKdmApi[] = "KDMAPI is not part of the Windows 9x version.";
const char kNoDirect[] = "Direct WinMM is not part of the Windows 9x version.";
platform::OutputStatus not_supported(const char* why)
{
    return platform::OutputStatus::failure(platform::OutputErrorKind::NotSupported, why);
}
} // namespace

// ---- KDMAPI output: never opens ----
KdmApiMidiOutput::KdmApiMidiOutput() {}
KdmApiMidiOutput::~KdmApiMidiOutput() {}
platform::OutputStatus KdmApiMidiOutput::open(uint32_t) { return not_supported(kNoKdmApi); }
platform::OutputStatus KdmApiMidiOutput::close() { return platform::OutputStatus::success(); }
platform::OutputStatus KdmApiMidiOutput::send_short(uint32_t) { return not_supported(kNoKdmApi); }
bool KdmApiMidiOutput::try_send_short(uint32_t, platform::OutputStatus& failure) { failure = not_supported(kNoKdmApi); return false; }
platform::OutputStatus KdmApiMidiOutput::send_long(const output::SystemExclusiveEvent&) { return not_supported(kNoKdmApi); }
platform::OutputStatus KdmApiMidiOutput::reset() { return platform::OutputStatus::success(); }
platform::OutputStatus KdmApiMidiOutput::panic() { return platform::OutputStatus::success(); }
std::string KdmApiMidiOutput::sysex_disabled_reason() const { return kNoKdmApi; }
bool KdmApiMidiOutput::try_send_short_group(const uint32_t*, uint32_t, uint32_t& processed, platform::OutputStatus& failure) { processed = 0; failure = not_supported(kNoKdmApi); return false; }   // P21-9XMERGE: never opens on 9x
bool KdmApiMidiOutput::try_send_short_due(uint32_t, int64_t, platform::OutputStatus& failure) { failure = not_supported(kNoKdmApi); return false; }   // SVMS time stamps; no KDMAPI on 9x
void KdmApiMidiOutput::flush_group() {}   // v2-rewrite called by the header's inline batch functions; nothing is ever collected here
// P21-9XSSE2B: (a86be3db) made synth_page.cpp call kdmapi_companion_live, which lives in the left-out
// kdmapi_midi_output.cpp, so the 9x player stopped linking at an earlier commit. 9x has no KDMAPI and so no MIDIBottleneck Synth
// bridge: never live, the Statistics group shows no synth rows (SynthUi::brief returns an empty brief).
bool kdmapi_companion_live(KdmApiCompanionLive& out) { out = KdmApiCompanionLive(); return false; }

// ---- Direct WinMM output: never opens ----
WinMmDirectOutput::WinMmDirectOutput() {}
WinMmDirectOutput::~WinMmDirectOutput() {}
std::vector<platform::OutputDeviceInfo> WinMmDirectOutput::enumerate() const { return std::vector<platform::OutputDeviceInfo>(); }
platform::OutputStatus WinMmDirectOutput::open(uint32_t) { return not_supported(kNoDirect); }
platform::OutputStatus WinMmDirectOutput::close() { return platform::OutputStatus::success(); }
platform::OutputStatus WinMmDirectOutput::send_short(uint32_t) { return not_supported(kNoDirect); }
bool WinMmDirectOutput::try_send_short(uint32_t, platform::OutputStatus& failure) { failure = not_supported(kNoDirect); return false; }
platform::OutputStatus WinMmDirectOutput::send_long(const output::SystemExclusiveEvent&) { return not_supported(kNoDirect); }
bool WinMmDirectOutput::direct_short_call(DirectShortCall&) const { return false; }   // P21-9XMERGE: no Direct WinMM shortcut on 9x
bool WinMmDirectOutput::finish_direct_short_call(uint32_t, uint32_t, platform::OutputStatus& failure) { failure = not_supported(kNoDirect); return false; }
void WinMmDirectOutput::begin_send_batch() {}
void WinMmDirectOutput::end_send_batch() {}
platform::OutputStatus WinMmDirectOutput::reset() { return platform::OutputStatus::success(); }
platform::OutputStatus WinMmDirectOutput::panic() { return platform::OutputStatus::success(); }
uint32_t WinMmDirectOutput::long_completions() const { return 0; }
uint32_t WinMmDirectOutput::calls_in_progress() const { return 0; }
uint32_t WinMmDirectOutput::control_call_elapsed_milliseconds() const { return 0; }
int64_t WinMmDirectOutput::milliseconds_since_last_data() const { return -1; }
double WinMmDirectOutput::ticksPerSecond() { return 1000.0; }
const char* WinMmDirectOutput::call_name(uint32_t) { return "none"; }

// ---- the built-in synth: its output, its window, the synth page's self-tests and the tool forms (the MIDI In window) are the
// real code of synth_page.cpp, sonivox_panel.cpp and synth_status_widget.cpp since Sonivox step S3 ----


} // namespace win32
} // namespace midibn
