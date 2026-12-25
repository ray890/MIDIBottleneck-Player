// Channel presets (item 2): a named set of forced channel values and channel on/off states that the Channels
// window applies in one click. Pure data and text: no drawing, no engine. A preset is saved only when the user presses
// Save (it records what the grid shows at that moment); the built-in entries need no saving.
//
// Text form (one line per preset, used by the remembered-settings file and by Import / Export):
//     <covered channels hex>;<channels off hex>;<flags>;<values>;<name>
// `values` is a comma-separated list of "<channel 0..15>.<attribute 0..8>=<value>"; flags: letter "o" = the preset also
// sets the on/off state of the covered channels. The name comes last and may contain anything except control characters.
#pragma once

#include "midibn/app/channel_grid.h"
#include "midibn/channel_index.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace midibn {
namespace app {

// What applying a preset does with forced values it does not mention (a setting; default: release them first).
enum class PresetMode { ReleaseOthersFirst = 0, AddOnTop = 1 };

struct ChannelPreset {
    static constexpr int32_t kNone = INT32_MIN;
    std::string name;
    uint16_t covered = 0xFFFF;      // channels the preset describes (a preset saved from a selection covers only those)
    uint16_t off_mask = 0;          // covered channels that are switched off (only used when sets_enabled)
    bool sets_enabled = false;      // also switch the covered channels on or off
    bool release_all = false;       // built-in "Release all forces": releases in every mode (never stored)
    std::array<int32_t, 16 * kChannelAttributeCount> values;   // forced value per channel and attribute, kNone: not forced

    ChannelPreset() { values.fill(kNone); }
    int32_t value(int channel, ChannelAttribute a) const { return values[static_cast<size_t>(channel * kChannelAttributeCount + static_cast<int>(a))]; }
    void set_value(int channel, ChannelAttribute a, int32_t v) { values[static_cast<size_t>(channel * kChannelAttributeCount + static_cast<int>(a))] = v; }
    bool operator==(const ChannelPreset& o) const
    { return name == o.name && covered == o.covered && off_mask == o.off_mask && sets_enabled == o.sets_enabled &&
        release_all == o.release_all && values == o.values; }
};

constexpr size_t kMaximumChannelPresets = 64;
constexpr size_t kMaximumPresetNameLength = 60;

// The two built-in entries: "Release all forces", "Mute all channels except 1".
std::vector<ChannelPreset> builtin_channel_presets();
// Records what the grid shows now: every forced value and the on/off state of the `channels` bits (0xFFFF: all).
ChannelPreset capture_channel_preset(const std::string& name, const ChannelGridModel& model, uint16_t channels);

// A name without control characters, trimmed, at most kMaximumPresetNameLength bytes (never cut inside a UTF-8 character).
std::string clean_preset_name(const std::string& name);

std::string serialize_channel_preset(const ChannelPreset& preset);
bool parse_channel_preset(const std::string& line, ChannelPreset& out);

// Import / Export text: a comment line, then one preset line each. Import returns the presets it could read;
// `bad` counts lines that could not be read (comment and blank lines do not count).
std::string export_channel_presets(const std::vector<ChannelPreset>& presets);
std::vector<ChannelPreset> import_channel_presets(const std::string& text, int& bad);

// What applying a preset did.
struct PresetApplyResult {
    int values_set = 0;
    int values_released = 0;
    int channels_switched = 0;   // channels whose on/off state was asked to change
    std::string error;           // first engine error, empty when none
};
// A short plain-English account of it (shown once under the grid).
std::string describe_preset_result(const ChannelPreset& preset, const PresetApplyResult& result);

} // namespace app
} // namespace midibn
