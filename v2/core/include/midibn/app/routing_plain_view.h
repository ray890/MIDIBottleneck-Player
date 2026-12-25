// The plain-words layer of the redesigned Track routing window (project decision "Track routing
// redesign", 11-20; internal design notes). Shared by Windows, Linux and Android
// (Android through player_jni.cpp): the decided words, the intro and channel lines, the result banner with its
// fix buttons, the parts list in plain words with its filters, the specific confirmation sentence and the line
// above Apply. Everything is read from an app::RoutingDialogModel; the model, its saved settings and its v1
// behaviour (status_text, preview, rows, confirm_text) are unchanged and still drive the v1 comparison tests.
// Texts are UTF-16; numbers follow the model's culture.
#pragma once

#include "midibn/app/routing_dialog_model.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace app {

// The fixed words of the new window (design section 4, all accepted; button "Turn routing off").
struct RoutingWords {
    static const char16_t* channels_question();      // "How many channels can your output use?"
    static const char16_t* channels_label();         // "Channels for instruments:"
    static const char16_t* keep_drums();             // "Keep channel 10 for drums"
    static const char16_t* more_choices();           // "More choices"
    static const char16_t* usable_label();           // "Channels it may use"
    static const char16_t* fit_question();           // "When parts don't fit, what may change?"
    static const char16_t* fit_choice(int index);    // 0..2: "Keep every sound exact", "Allow similar instruments", "Fit at any cost"
    static const char16_t* fit_explanation(int index);   // one line under each choice
    static const char16_t* parts_heading();          // "Parts of the song"
    static const char16_t* column(int index);        // 0..4: "Part", "Instrument", "Notes", "Plays on", "What happens"
    static const char16_t* filter_name(int index);   // 0..3: "All", "Changed", "Left out", "Problems"
    static const char16_t* details_heading();        // "Full plan details"
    static const char16_t* apply();                  // "Apply"
    static const char16_t* cancel();                 // "Cancel"
    static const char16_t* turn_off();               // "Turn routing off" (was "Use original routing")
    static const char16_t* turn_off_disabled_tip();  // "Track routing is not in use now, ..."
    // "Plays on" items: 0 "Automatic", 1..16 "Channel N" (the drop-down list; the selected Automatic item of a row
    // shows routing_part_rows' plays_on text, e.g. "Automatic (channel 4)").
    static std::u16string plays_on_item(int comboIndex);
};

// "Your output plays up to 16 instruments at once. This song has 214 parts. Choose how they share the channels.
// The song file is never changed." (without the part count until the first plan exists).
std::u16string routing_intro(const RoutingDialogModel& model);
// The line under "Channels for instruments": "8 channels in total: 7 for instruments and channel 10 for drums."
std::u16string routing_channels_summary(const RoutingDialogModel& model);

// ---- result banner (design 3.4 and 5)
enum class RoutingBannerState : int32_t {
    Calculating = 0,   // grey, with a moving bar and the seconds so far
    FitsExact = 1,     // green
    FitsChanged = 2,   // yellow
    FitsLossy = 3,     // orange
    CannotFit = 4,     // red, with fix buttons
    Failed = 5         // red: the planner gave up (memory, limits)
};

enum class RoutingFix : int32_t {
    AllowSimilar = 0,      // choose "Allow similar instruments"
    FitAtAnyCost = 1,      // choose "Fit at any cost"
    OpenMoreChoices = 2,   // window only: open "More choices"
    TurnChannel10On = 3,   // tick channel 10 under "Channels it may use"
    UntickKeepDrums = 4,   // untick "Keep channel 10 for drums"
    ShowProblems = 5,      // window only: switch the parts list to the Problems filter
    ResetManual = 6,       // every hand-set part back to Automatic
    UseChannels = 7        // set "Channels for instruments" to `value`
};

struct RoutingFixButton {
    RoutingFix fix = RoutingFix::ShowProblems;
    int32_t value = 0;     // UseChannels: the number of channels
    std::u16string label;  // "Allow similar instruments", "Use 9 channels", "Show the parts", ...
};

struct RoutingBanner {
    RoutingBannerState state = RoutingBannerState::Calculating;
    std::u16string headline;    // first, bold: "Everything fits." / "This doesn't fit." / "Working out the plan… 12 s."
    std::u16string text;        // the sentences after the headline (may be empty)
    std::vector<RoutingFixButton> fixes;   // CannotFit only
};

// `elapsedSeconds`: how long the current plan has been calculating (the window measures it; used only while
// Calculating, which a window shows from plan_pending()).
RoutingBanner routing_banner(const RoutingDialogModel& model, int64_t elapsedSeconds);
// Applies a fix that changes the settings (starts a new plan like any other change); false for the window-only
// fixes (OpenMoreChoices, ShowProblems), which the window carries out itself.
bool apply_routing_fix(RoutingDialogModel& model, const RoutingFixButton& fix);
// One planner error in plain words (design section 5), for one error on its own; the banner groups them.
std::u16string routing_error_sentence(const std::string& plannerError, const RoutingDialogModel& model);

// ---- parts list (design 3.5)
enum RoutingFilterBit : uint32_t { kRoutingChanged = 1, kRoutingLeftOut = 2, kRoutingProblem = 4 };
enum class RoutingFilter : int32_t { All = 0, Changed = 1, LeftOut = 2, Problems = 3 };

struct RoutingPartRow {
    routing::TrackLaneKey lane;
    std::u16string part;              // "Melody · ch 3"
    std::u16string instrument;        // "Acoustic Grand Piano", "Drums", "No instrument set"
    std::u16string instrument_tip;    // describe_patch: program, bank
    std::u16string notes;             // "12,004"
    std::u16string notes_tip;         // "12,004 notes, 13,880 MIDI events"
    int32_t plays_on_index = 0;       // the drop-down: 0 Automatic, 1..16 Channel N, -1 none (an unusable saved channel)
    std::u16string plays_on;          // "Automatic (channel 4)", "Channel 4", "Automatic (left out)", "Automatic (no channel)"
    std::u16string what_happens;      // "Own channel", "Shares channel 4 (same instrument)", "Plays as Grand Piano", ...
    std::u16string what_happens_tip;  // the planner's warnings, or the error, in its own words; may be empty
    routing::RouteRowStyle style = routing::RouteRowStyle::Normal;   // the row tint, as today
    uint32_t filters = 0;             // RoutingFilterBit
};

// The rows in the model's row order (row i here is rows()[i] there, so set_row_destination(i, ...) applies).
// Empty while no plan exists. Build them once per plan (after plan_ready / plan_failed), not per paint.
// The tooltip of a part's instrument, in plain words (describe_patch keeps version 1's).
std::u16string routing_instrument_tip(const routing::MidiPatchIdentity& patch);
std::vector<RoutingPartRow> routing_part_rows(const RoutingDialogModel& model);
bool routing_row_matches(const RoutingPartRow& row, RoutingFilter filter);
std::array<int32_t, 4> routing_filter_counts(const std::vector<RoutingPartRow>& rows);
// "All (214)", "Changed (23)", "Left out (9)", "Problems (0)".
std::u16string routing_filter_label(RoutingFilter filter, int32_t count);

// ---- confirm and apply (design 3.7)
// The tick box text while lossy_confirmation_visible(), e.g. "I accept that 23 parts play with a similar instrument
// and 9 parts (12,340 notes) are left out."; empty when the tick box is hidden.
std::u16string routing_confirmation_text(const RoutingDialogModel& model);
// The line above Apply while the tick box is hidden: "Nothing is lost: no confirmation needed." / "Waiting for the
// plan…" / "Fix the problem above first."; empty while the tick box is shown.
std::u16string routing_apply_note(const RoutingDialogModel& model);

} // namespace app
} // namespace midibn
