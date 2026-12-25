#include "midibn/app/channel_presets.h"

#include <cstdlib>

namespace midibn {
namespace app {
namespace {

std::string hex4(uint16_t v)
{
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (int shift = 12; shift >= 0; shift -= 4) s += digits[(v >> shift) & 0xF];
    return s;
}

bool parse_hex16(const std::string& s, uint16_t& out)
{
    if (s.empty() || s.size() > 4) return false;
    unsigned v = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
        else return false;
        v = v * 16 + d;
    }
    out = static_cast<uint16_t>(v);
    return true;
}

bool parse_small_int(const std::string& s, long long minimum, long long maximum, long long& out)
{
    if (s.empty() || s.size() > 11) return false;
    size_t i = s[0] == '-' ? 1 : 0;
    if (i == s.size()) return false;
    for (size_t k = i; k < s.size(); ++k)
        if (s[k] < '0' || s[k] > '9') return false;
    long long n = std::atoll(s.c_str());
    if (n < minimum || n > maximum) return false;
    out = n;
    return true;
}

} // namespace

std::string clean_preset_name(const std::string& name)
{
    std::string s;
    for (size_t i = 0; i < name.size(); ++i)
        if (static_cast<unsigned char>(name[i]) >= 0x20 && name[i] != 0x7F) s += name[i];
    size_t a = 0, b = s.size();
    while (a < b && s[a] == ' ') ++a;
    while (b > a && s[b - 1] == ' ') --b;
    s = s.substr(a, b - a);
    if (s.size() > kMaximumPresetNameLength) {
        size_t cut = kMaximumPresetNameLength;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;   // not inside a UTF-8 character
        s.resize(cut);
        while (!s.empty() && s[s.size() - 1] == ' ') s.erase(s.size() - 1);
    }
    return s;
}

std::vector<ChannelPreset> builtin_channel_presets()
{
    std::vector<ChannelPreset> list;
    ChannelPreset release;
    release.name = "Release all forces";
    release.release_all = true;
    release.covered = 0;
    list.push_back(release);
    ChannelPreset mute;
    mute.name = "Mute all channels except 1";
    mute.sets_enabled = true;
    mute.covered = 0xFFFF;
    mute.off_mask = 0xFFFE;   // every channel but channel 1
    list.push_back(mute);
    return list;
}

ChannelPreset capture_channel_preset(const std::string& name, const ChannelGridModel& model, uint16_t channels)
{
    ChannelPreset p;
    p.name = clean_preset_name(name);
    p.covered = channels;
    p.sets_enabled = true;
    for (int c = 0; c < 16; ++c) {
        if (((channels >> c) & 1u) == 0) continue;
        if (!model.row_enabled(c)) p.off_mask = static_cast<uint16_t>(p.off_mask | (1u << c));
        for (int a = 0; a < kChannelAttributeCount; ++a) {
            ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
            if (model.is_forced(c, attribute))
                p.set_value(c, attribute, ChannelGridModel::forced_value(model.channel_state(c), attribute));
        }
    }
    return p;
}

std::string serialize_channel_preset(const ChannelPreset& p)
{
    std::string values;
    for (int c = 0; c < 16; ++c) {
        if (((p.covered >> c) & 1u) == 0) continue;
        for (int a = 0; a < kChannelAttributeCount; ++a) {
            int32_t v = p.value(c, static_cast<ChannelAttribute>(a));
            if (v == ChannelPreset::kNone) continue;
            if (!values.empty()) values += ",";
            values += std::to_string(c) + "." + std::to_string(a) + "=" + std::to_string(v);
        }
    }
    return hex4(p.covered) + ";" + hex4(p.off_mask) + ";" + (p.sets_enabled ? "o" : "-") + ";" + values + ";" + clean_preset_name(p.name);
}

bool parse_channel_preset(const std::string& line, ChannelPreset& out)
{
    std::string fields[4];
    size_t pos = 0;
    for (int i = 0; i < 4; ++i) {
        size_t semi = line.find(';', pos);
        if (semi == std::string::npos) return false;
        fields[i] = line.substr(pos, semi - pos);
        pos = semi + 1;
    }
    ChannelPreset p;
    p.name = clean_preset_name(line.substr(pos));
    if (p.name.empty()) return false;
    if (!parse_hex16(fields[0], p.covered) || !parse_hex16(fields[1], p.off_mask)) return false;
    if (fields[2] == "o") p.sets_enabled = true;
    else if (fields[2] != "-") return false;
    p.off_mask = static_cast<uint16_t>(p.off_mask & p.covered);
    size_t at = 0;
    const std::string& v = fields[3];
    while (at < v.size()) {
        size_t comma = v.find(',', at);
        if (comma == std::string::npos) comma = v.size();
        std::string item = v.substr(at, comma - at);
        at = comma + 1;
        size_t dot = item.find('.'), eq = item.find('=');
        if (dot == std::string::npos || eq == std::string::npos || eq < dot) return false;
        long long c = 0, a = 0, value = 0;
        if (!parse_small_int(item.substr(0, dot), 0, 15, c) || !parse_small_int(item.substr(dot + 1, eq - dot - 1), 0, kChannelAttributeCount - 1, a) ||
            !parse_small_int(item.substr(eq + 1), -100000, 100000, value))
            return false;
        if (((p.covered >> c) & 1u) == 0) return false;
        p.set_value(static_cast<int>(c), static_cast<ChannelAttribute>(a), static_cast<int32_t>(value));
    }
    out = p;
    return true;
}

std::string export_channel_presets(const std::vector<ChannelPreset>& presets)
{
    std::string text = "# MIDIBottleneck Player channel presets. One preset per line; Import reads this file.\n";
    for (size_t i = 0; i < presets.size(); ++i)
        if (!presets[i].release_all) text += serialize_channel_preset(presets[i]) + "\n";
    return text;
}

std::vector<ChannelPreset> import_channel_presets(const std::string& text, int& bad)
{
    std::vector<ChannelPreset> list;
    bad = 0;
    size_t pos = 0;
    std::string t = text;
    if (t.compare(0, 3, "\xEF\xBB\xBF") == 0) t.erase(0, 3);
    while (pos <= t.size()) {
        size_t end = t.find_first_of("\r\n", pos);
        if (end == std::string::npos) end = t.size();
        std::string line = t.substr(pos, end - pos);
        pos = end + 1;
        size_t a = 0;
        while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) ++a;
        line = line.substr(a);
        if (line.empty() || line[0] == '#') continue;
        if (line.compare(0, 7, "preset=") == 0) line = line.substr(7);   // a line copied from the settings file
        ChannelPreset p;
        if (parse_channel_preset(line, p) && list.size() < kMaximumChannelPresets) list.push_back(p);
        else ++bad;
    }
    return list;
}

std::string describe_preset_result(const ChannelPreset& preset, const PresetApplyResult& r)
{
    std::string text = preset.name + ": ";
    std::string parts;
    auto add = [&parts](const std::string& s) { if (!parts.empty()) parts += ", "; parts += s; };
    if (r.values_set > 0) add(std::to_string(r.values_set) + (r.values_set == 1 ? " value forced" : " values forced"));
    if (r.values_released > 0) add(std::to_string(r.values_released) + (r.values_released == 1 ? " forced value released" : " forced values released"));
    if (r.channels_switched > 0) add(std::to_string(r.channels_switched) + (r.channels_switched == 1 ? " channel switched" : " channels switched"));
    text += parts.empty() ? "nothing needed to change" : parts;
    if (!r.error.empty()) text += ". Not everything could be applied: " + r.error;
    return text;
}

} // namespace app
} // namespace midibn
