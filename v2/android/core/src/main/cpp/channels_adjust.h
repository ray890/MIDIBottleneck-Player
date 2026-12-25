// "Adjust channels" on the Android Channels page: what the page asks for, on the shared app::ChannelSession and
// app::ChannelGridModel, without any Java. The rules, limits, words and lists of common values are the shared ones that the windows
// on Windows and Linux use; nothing is decided here. player_jni.cpp hands it to PlayerBridge.channelsAdjust*;
// host-tests/channels_adjust_test.cpp runs it on the PC with the real engine.
#pragma once

#include "midibn/app/channel_session.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace android {

// For each number (app::ChannelAdjustNumber): whether the chosen channels differ, the (first channel's) value, the least and the
// most it can be now, and the one that leaves the song as it is. PlayerBridge.ADJ_*.
enum { ADJ_MIXED, ADJ_VALUE, ADJ_MIN, ADJ_MAX, ADJ_UNCHANGED, ADJ_FIELDS };

struct AdjustState {
    bool ready = false;   // a song is open and at least one channel is chosen
    std::array<int, ADJ_FIELDS * app::kChannelAdjustNumberCount> numbers{};
    std::array<std::string, app::kChannelAdjustNumberCount> texts;   // "80%", "+10"; empty while the channels differ
};

inline AdjustState adjust_state(const app::ChannelGridModel& model, uint16_t channels, int value)
{
    AdjustState s;
    s.ready = model.has_snapshot() && !model.detached() && channels != 0;
    for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) {
        const app::ChannelAdjustView v = model.adjustment(channels, value, i);
        int* n = &s.numbers[static_cast<size_t>(i * ADJ_FIELDS)];
        n[ADJ_MIXED] = v.mixed ? 1 : 0;
        n[ADJ_VALUE] = v.value;
        n[ADJ_MIN] = v.minimum;
        n[ADJ_MAX] = v.maximum;
        n[ADJ_UNCHANGED] = app::channel_adjust_info(value, i).unchanged;
        if (s.ready && !v.mixed) s.texts[static_cast<size_t>(i)] = app::channel_adjust_text(i, v.value);
    }
    return s;
}

// One number for exactly these channels; heard at once while a song plays. An error sentence, or empty.
inline std::string adjust_set(app::ChannelSession& session, uint16_t channels, int value, int number, int n)
{
    if (number < 0 || number >= app::kChannelAdjustNumberCount || channels == 0) return std::string();
    const app::ChannelGridModel& model = session.model();
    if (!model.has_snapshot() || model.detached()) return "No MIDI file is loaded.";
    // Minimum and Maximum must not cross on any chosen channel, and a finger on the slider may be a moment behind.
    const app::ChannelAdjustView v = model.adjustment(channels, value, number);
    return session.request_adjustment(channels, value, number, n < v.minimum ? v.minimum : n > v.maximum ? v.maximum : n);
}

// A typed number: refused with a sentence when it is none or outside its limits (nothing is changed then); left empty: no change.
inline std::string adjust_type(app::ChannelSession& session, uint16_t channels, int value, int number, const std::string& text)
{
    if (number < 0 || number >= app::kChannelAdjustNumberCount || channels == 0) return std::string();
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 3, "\xE2\x88\x92") == 0) { plain += '-'; i += 2; }   // the real minus sign
        else if (text[i] != ' ') plain += text[i];
    }
    if (plain.empty()) return std::string();
    const app::ChannelAdjustView v = session.model().adjustment(channels, value, number);
    int n = 0;
    if (!app::read_channel_adjust(number, plain, n) || n < v.minimum || n > v.maximum)
        return "Type a whole number from " + app::channel_adjust_text(number, v.minimum) + " to " + app::channel_adjust_text(number, v.maximum) + ".";
    return adjust_set(session, channels, value, number, n);
}

// The list of common values: value and label in turn ("100", "100% (default)").
inline std::vector<std::string> adjust_common(const app::ChannelGridModel& model, uint16_t channels, int value, int number)
{
    std::vector<std::string> out;
    if (number < 0 || number >= app::kChannelAdjustNumberCount) return out;
    const app::ChannelAdjustView v = model.adjustment(channels, value, number);
    for (const app::CommonEntry& e : app::channel_adjust_common_values(value, number, v.minimum, v.maximum, v.mixed, v.value)) {
        out.push_back(std::to_string(e.value));
        out.push_back(e.label);
    }
    return out;
}

// The names of the values (Velocity, Volume and so on), then the names of the five numbers (Transpose, Scale and so on).
inline std::vector<std::string> adjust_names()
{
    std::vector<std::string> out;
    for (int v = 0; v < app::kChannelAdjustValueCount; ++v) out.push_back(app::channel_adjust_value_name(v));
    for (int i = 0; i < app::kChannelAdjustNumberCount; ++i) out.push_back(app::channel_adjust_info(0, i).label);
    return out;
}

} // namespace android
} // namespace midibn
