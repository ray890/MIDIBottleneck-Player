// decided 2026-11-17): the list of common values a number box of a synth panel offers when it is
// double-clicked (Windows and Linux; Android uses touch and hold with the same base values, android/words CommonValues.java).
// Pure data and text, no window code: each frontend shows the entries in its own list (a menu), puts the picked value into the box
// the way typing it would, and adds "Custom..." after the last entry, which starts typing.
//
// The base values of a box are the same on every platform. Each frontend gives its own default (marked "(default)"; -1 = the box
// has none) and the value in use now (marked "(current)" when it is none of the listed ones). Only values inside the box's own
// range are listed, so a pick always passes the box's own validation.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "midibn/app/extreme_values.h"   // an event buffer size of 1 or 2 is listed with "(extreme)", as on Android

namespace midibn {
namespace app {

enum class CommonBox {
    VoiceLimit,        // voices
    ReverbAmount,      // percent
    SynthQueueSize,    // messages
    EventBufferSize,   // messages
    EventBufferStepUs, // microseconds (the PC's box shows milliseconds; see common_value_step_ms_text)
    // the main windows' number boxes. Their meaning changes with the chosen model, so the controller says which list a
    // box offers right now (NumericFieldView::common_box holds one of these as an int, -1 = none).
    TempoPercent,               // percent
    QueueLength,                // events
    QueueWaitUs,                // microseconds (the queue waiting-time limit)
    QueuePolyphony,             // note messages in one interval
    ProcessingBitrate,          // bits per second
    ProcessingEventsPerSecond,  // events (or note starts) per second
    ProcessingMicroseconds,     // microseconds per event (or the minimum NoteOn duration)
    ProcessingMilliseconds,     // the same values (microseconds) listed and typed as milliseconds with three decimals
    // the Output-paced timeline allowance, in microseconds, listed and typed as milliseconds; 0 is "None"
    OutputPacedAllowanceUs,
    // the Sound buffer's scrub-or-type box, in milliseconds (a box lists only the values inside its own range)
    SoundBufferMs
};

struct CommonEntry {
    int64_t value = 0;
    bool is_default = false;
    bool is_current = false;   // the value in use, and not one of the listed ones
    std::string label;         // "4,096 (default)", "5,000 (current)", "1,024"
};

inline const std::vector<int64_t>& common_base_values(CommonBox box)
{
    static const std::vector<int64_t> voices = { 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65535 };   // only those up to the build's maximum are listed (32,768 and 65,535 added)
    static const std::vector<int64_t> reverb = { 0, 25, 50, 75, 100 };
    static const std::vector<int64_t> queue = { 1000, 6000, 20000, 100000, 400000 };
    static const std::vector<int64_t> buffer = { 512, 1024, 4096, 16384, 65536, 262144 };
    static const std::vector<int64_t> step = { 500, 1000, 2000, 5000, 10000, 20000, 50000 };
    static const std::vector<int64_t> tempo = { 50, 75, 90, 100, 110, 125, 150, 200 };
    static const std::vector<int64_t> qlen = { 100, 500, 2000, 10000, 100000 };
    static const std::vector<int64_t> qwait = { 10000, 50000, 100000, 500000, 1000000, 5000000 };
    static const std::vector<int64_t> qpoly = { 16, 32, 64, 128 };   // the box goes up to 128 (dropped 256-1,024)
    static const std::vector<int64_t> bitrate = { 31250, 62500, 125000, 250000, 500000, 1000000, 10000000 };
    static const std::vector<int64_t> eps = { 1000, 5000, 10000, 20000, 50000, 100000, 500000 };
    static const std::vector<int64_t> micros = { 10, 50, 100, 500, 1000, 5000, 10000 };
    static const std::vector<int64_t> allowance = { 0, 5000, 10000, 20000, 50000, 100000, 125000 };   // None, 5, 10, 20, 50, 100 ms (project decision) and 125 ms (owner, 12-10: "Add 125ms to the allowance choices, and make it the default")
    static const std::vector<int64_t> sound = { 5, 10, 20, 30, 40, 60, 80, 120, 200, 300 };   // ms; below 20 only where the box allows it
    switch (box) {
    case CommonBox::SoundBufferMs: return sound;
    case CommonBox::TempoPercent: return tempo;
    case CommonBox::QueueLength: return qlen;
    case CommonBox::QueueWaitUs: return qwait;
    case CommonBox::QueuePolyphony: return qpoly;
    case CommonBox::ProcessingBitrate: return bitrate;
    case CommonBox::ProcessingEventsPerSecond: return eps;
    case CommonBox::ProcessingMicroseconds: return micros;
    case CommonBox::ProcessingMilliseconds: return micros;
    case CommonBox::OutputPacedAllowanceUs: return allowance;
    case CommonBox::VoiceLimit: return voices;
    case CommonBox::ReverbAmount: return reverb;
    case CommonBox::SynthQueueSize: return queue;
    case CommonBox::EventBufferSize: return buffer;
    default: return step;
    }
}

// A whole number with thousands separators: 262144 -> "262,144".
inline std::string common_group_digits(int64_t value)
{
    std::string digits = std::to_string(value < 0 ? -value : value);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return value < 0 ? "-" + out : out;
}

// The step box shows milliseconds ("1", "0.5", "1.83"): the text a picked step (microseconds) puts into it, as the box writes its own
// value (whole milliseconds without decimals, otherwise two decimals).
inline std::string common_value_step_ms_text(int64_t microseconds)
{
    char text[32];
    if (microseconds % 1000 == 0) std::snprintf(text, sizeof text, "%lld", static_cast<long long>(microseconds / 1000));
    else std::snprintf(text, sizeof text, "%.2f", static_cast<double>(microseconds) / 1000.0);
    return text;
}

// microseconds shown as milliseconds with exactly three decimals: 100 -> "0.100", 4163 -> "4.163", 2000 -> "2.000".
inline std::string common_value_us_as_ms3_text(int64_t microseconds)
{
    const bool negative = microseconds < 0;
    const int64_t a = negative ? -microseconds : microseconds;
    char text[40];
    std::snprintf(text, sizeof text, "%s%lld.%03lld", negative ? "-" : "", static_cast<long long>(a / 1000), static_cast<long long>(a % 1000));
    return text;
}

// The reverse: text in milliseconds ("4.163", "2", "0.1", an optional trailing "ms", thousands commas ignored) to whole microseconds,
// rounded half up from the fourth decimal. False when it is not a plain non-negative decimal number or is absurdly large.
inline bool common_value_ms_text_to_us(const std::string& raw, int64_t& microseconds)
{
    std::string t;
    for (char c : raw) if (c != ',' && c != ' ' && c != '\t') t += c;
    if (t.size() >= 2 && (t.compare(t.size() - 2, 2, "ms") == 0 || t.compare(t.size() - 2, 2, "MS") == 0 || t.compare(t.size() - 2, 2, "Ms") == 0)) t.resize(t.size() - 2);
    if (t.empty()) return false;
    int64_t whole = 0, frac = 0;
    int fracDigits = 0;
    bool dot = false, any = false, roundUp = false;
    for (char c : t) {
        if (c == '.' && !dot) { dot = true; continue; }
        if (c < '0' || c > '9') return false;
        any = true;
        if (!dot) { whole = whole * 10 + (c - '0'); if (whole > 4000000) return false; }
        else if (fracDigits < 3) { frac = frac * 10 + (c - '0'); ++fracDigits; }
        else if (fracDigits == 3) { roundUp = c >= '5'; ++fracDigits; }
    }
    if (!any) return false;
    while (fracDigits < 3) { frac *= 10; ++fracDigits; }
    microseconds = whole * 1000 + frac + (roundUp ? 1 : 0);
    return true;
}

// The text a picked entry puts into its box (a whole number; the step box takes milliseconds).
inline std::string common_value_box_text(CommonBox box, int64_t value)
{
    return box == CommonBox::EventBufferStepUs || box == CommonBox::OutputPacedAllowanceUs ? common_value_step_ms_text(value)
        : box == CommonBox::ProcessingMilliseconds ? common_value_us_as_ms3_text(value) : std::to_string(value);
}

// The list for a box, ascending: the base values inside [minimum, maximum], plus `def` and `current` when inside the range and not
// listed already.
inline std::vector<CommonEntry> common_values(CommonBox box, int64_t minimum, int64_t maximum, int64_t def, int64_t current)
{
    std::vector<int64_t> values;
    for (int64_t v : common_base_values(box)) if (v >= minimum && v <= maximum) values.push_back(v);
    const std::vector<int64_t> base = values;
    auto add = [&](int64_t v) {
        if (v >= minimum && v <= maximum && std::find(values.begin(), values.end(), v) == values.end()) values.push_back(v);
    };
    add(def);
    add(current);
    std::sort(values.begin(), values.end());
    std::vector<CommonEntry> out;
    for (int64_t v : values) {
        CommonEntry e;
        e.value = v;
        e.is_default = v == def;
        e.is_current = !e.is_default && v == current && std::find(base.begin(), base.end(), v) == base.end();
        const bool allowanceNone = box == CommonBox::OutputPacedAllowanceUs && v == 0;   // "0 (None)"; "0 (None, default)" only where a caller names 0 as its default (the players name 125 ms)
        if (allowanceNone) { e.label = e.is_default ? "0 (None, default)" : "0 (None)"; out.push_back(e); continue; }
        e.label = (box == CommonBox::OutputPacedAllowanceUs ? common_value_step_ms_text(v) + " ms"
                  : box == CommonBox::EventBufferStepUs ? common_value_step_ms_text(v) + " ms"
                  : box == CommonBox::ProcessingMilliseconds ? common_value_us_as_ms3_text(v) : common_group_digits(v))
                + (box == CommonBox::EventBufferSize && is_extreme(ExtremeBox::EventBufferSize, v) ? " (extreme)" : "")
                + (e.is_default ? " (default)" : e.is_current ? " (current)" : "");
        out.push_back(e);
    }
    return out;
}

// Index of `value` in `list`, or -1 (the entry to mark as the one in use).
inline int common_index_of(const std::vector<CommonEntry>& list, int64_t value)
{
    for (size_t i = 0; i < list.size(); ++i) if (list[i].value == value) return static_cast<int>(i);
    return -1;
}

} // namespace app
} // namespace midibn
