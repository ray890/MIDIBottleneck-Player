// Port of the grid logic of v1 ChannelMonitorForm.cs (UpdateSnapshot, SetCell,
// SetAttributeCell, DisplayedAttributeValue, FormatAttribute, ...).
#include "midibn/app/channel_grid.h"

#include "midibn/app/channel_catalog.h"

#include <algorithm>
#include <climits>

namespace midibn {
namespace app {

namespace {

const char kDash[] = "\xE2\x80\x94";            // U+2014, v1's "no value"
const char kNewLine[] = "\r\n";                  // Environment.NewLine

const char kEditHelp[] =
    " Click to type a value, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again.";

std::vector<ChannelColumnInfo> make_columns()
{
    std::vector<ChannelColumnInfo> c;
    std::string edit = kEditHelp;
    ChannelColumnInfo info;
    info.is_attribute = false;
    info.attribute = ChannelAttribute::BankMsb;
    struct Spec {
        const char* name;
        const char* caption;
        int width;
        std::string tooltip;
        int attribute;   // -1: none
    };
    const Spec specs[kChannelColumnCount] = {
        { "Channel", "Ch", 48, "Click to mute or unmute this MIDI channel. The song's messages for a muted channel are not sent and take no room in the queue.", -1 },
        { "KeysDown", "Polyphony", 72, "How many notes are held down on this channel now, counted from the notes sent. The synthesizer may be playing more or fewer sounds than this.", -1 },
        { "PeakKeys", "Peak polyphony", 90, "The most notes held down at once on this channel since the statistics were reset.", -1 },
        { "Sent", "Sent", 76, "How many of the song's messages were sent to this channel. Values you set yourself are not counted.", -1 },
        { "Dropped", "Dropped", 68, "How many messages for this channel were dropped because of the queue limit.", -1 },
        { "Suppressed", "Forced or rewritten", 108, "How many of the song's messages were left out because you set that value yourself. They take no room in the queue and are not counted as dropped. Notes that Adjust channels changes or leaves out are counted here too.", -1 },
        { "BankMsb", "Bank MSB", 72, "The last bank number sent, first part (Bank Select MSB, CC0)." + edit, static_cast<int>(ChannelAttribute::BankMsb) },
        { "BankLsb", "Bank LSB", 72, "The last bank number sent, second part (Bank Select LSB, CC32)." + edit, static_cast<int>(ChannelAttribute::BankLsb) },
        { "Program", "Program", 158, "The last instrument (Program Change) sent, from 1 to 128. The names are the General MIDI ones; channel 10 shows drum kits, by name where the bank is a known one. Your synthesizer may play a different sound." + edit, static_cast<int>(ChannelAttribute::Program) },
        { "Volume", "Volume", 60, "The last channel volume sent (CC7)." + edit, static_cast<int>(ChannelAttribute::Volume) },
        { "Expression", "Expr", 54, "The last expression value sent (CC11). It works like a second volume." + edit, static_cast<int>(ChannelAttribute::Expression) },
        { "Pan", "Pan", 48, "The last pan value sent (CC10): where the sound is between left and right." + edit, static_cast<int>(ChannelAttribute::Pan) },
        { "Sustain", "Sustain", 68, "The last sustain pedal state sent (CC64). When playback stops, the pedal is always released first; if you set it to On, it is sent again at the next start." + edit, static_cast<int>(ChannelAttribute::Sustain) },
        { "Bend", "Pitch bend", 76, "The last pitch bend sent; 0 is the middle. Dragging changes it in steps of 16, or of 1 while you hold Shift." + edit, static_cast<int>(ChannelAttribute::PitchBend) },
        { "Aftertouch", "Aftertouch", 72, "The last channel aftertouch (channel pressure) sent." + edit, static_cast<int>(ChannelAttribute::Aftertouch) },
        { "Position", "Position", 72, "The place in the song of the last message sent to this channel.", -1 },
    };
    for (int i = 0; i < kChannelColumnCount; ++i) {
        info.name = specs[i].name;
        info.caption = specs[i].caption;
        info.canonical_width = specs[i].width;
        info.tooltip = specs[i].tooltip;
        info.is_attribute = specs[i].attribute >= 0;
        info.attribute = specs[i].attribute >= 0 ? static_cast<ChannelAttribute>(specs[i].attribute) : ChannelAttribute::BankMsb;
        c.push_back(info);
    }
    return c;
}

std::string count_text(int64_t value, const format::NumberCulture& culture) { return format::format_n0(value, culture); }

} // namespace

const ChannelColumnInfo& channel_column_info(int column)
{
    static const std::vector<ChannelColumnInfo> columns = make_columns();
    return columns[static_cast<size_t>(column)];
}

int channel_column_for_attribute(ChannelAttribute attribute)
{
    return ColBankMsb + static_cast<int>(attribute);
}

// ---------------------------------------------------------------- rules in words

std::string channel_attribute_name(ChannelAttribute attribute)
{
    return attribute == ChannelAttribute::Expression ? std::string("Expression")
        : channel_column_info(channel_column_for_attribute(attribute)).caption;
}

namespace {
int rule_offset(ChannelAttribute attribute) { return attribute == ChannelAttribute::Program ? 1 : 0; }

std::string signed_text(int value) { return (value > 0 ? "+" : "") + format::format_integer(value); }

// A whole number with an optional sign and percent sign; false when the text is anything else.
bool read_number(const std::string& text, bool percent, int& value)
{
    std::string s;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 3, "\xE2\x88\x92") == 0) { s += '-'; i += 2; }   // U+2212
        else if (text[i] != ' ') s += text[i];
    }
    if (percent && !s.empty() && s[s.size() - 1] == '%') s.erase(s.size() - 1);
    size_t i = !s.empty() && (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i == s.size() || s.size() - i > 6) return false;
    int v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    value = s[0] == '-' ? -v : v;
    return true;
}
} // namespace

std::string channel_rule_text(ChannelAttribute attribute, const engine::ChannelRule& r)
{
    std::string text;
    auto add = [&text](const std::string& part) { text += (text.empty() ? "" : " \xC2\xB7 ") + part; };
    if (r.percent != 100) add("\xC3\x97" + format::format_integer(r.percent) + "%");
    if (r.shift != 0) add(signed_text(r.shift));
    const bool low = r.low != engine::ChannelRule::kNoLow, high = r.high != engine::ChannelRule::kNoHigh;
    const int offset = rule_offset(attribute);
    if (low && high) add(format::format_integer(r.low + offset) + " to " + format::format_integer(r.high + offset));
    else if (low) add("at least " + format::format_integer(r.low + offset));
    else if (high) add("at most " + format::format_integer(r.high + offset));
    return text;
}

std::string with_access_key(const std::string& text, size_t key, char mark)
{
    std::string marked = text;
    marked.insert(key < marked.size() ? key : 0, 1, mark);
    return marked;
}

std::string channel_note_rule_text(const engine::ChannelNoteRule& r)
{
    std::string text;
    if (r.key_shift != 0) text = "transpose " + signed_text(r.key_shift);
    if (r.velocity.active()) text += (text.empty() ? "velocity " : " \xC2\xB7 velocity ") + channel_rule_text(ChannelAttribute::Volume, r.velocity);
    return text;
}

namespace {
// the value's place among the forced values; Velocity has none (its rule is part of the note rule)
const ChannelAttribute kAdjustAttribute[kChannelAdjustValueCount] = { ChannelAttribute::Volume, ChannelAttribute::Volume, ChannelAttribute::Expression,
    ChannelAttribute::Pan, ChannelAttribute::PitchBend, ChannelAttribute::Aftertouch };
int adjust_value(int value) { return value >= 0 && value < kChannelAdjustValueCount ? value : 0; }
// Velocity starts at 1: 0 would be a release.
int adjust_least(int value) { return value == AdjustVelocity ? 1 : engine::ChannelOverrideState::minimum(kAdjustAttribute[adjust_value(value)]); }
int adjust_most(int value) { return engine::ChannelOverrideState::maximum(kAdjustAttribute[adjust_value(value)]); }

std::vector<ChannelAdjustInfo> make_adjust_infos()
{
    std::vector<ChannelAdjustInfo> all;
    const int octaves = engine::ChannelNoteRule::kMaximumKeyShift, percent = engine::ChannelRule::kMaximumPercent;
    for (int v = 0; v < kChannelAdjustValueCount; ++v) {
        const int least = adjust_least(v), most = adjust_most(v), span = v == AdjustVelocity ? 127 : most - least;
        const bool bend = v == AdjustPitchBend;
        all.push_back({ "Transpose", 0, -octaves, octaves, 0, { -24, -12, -7, -5, 0, 5, 7, 12, 24 } });
        all.push_back({ "Scale", 0, 0, percent, 100, { 25, 50, 75, 90, 100, 110, 125, 150, 200 } });
        all.push_back({ "Shift", 1, -span, span, 0, bend ? std::vector<int>{ -4096, -2048, -1024, 0, 1024, 2048, 4096 } : std::vector<int>{ -40, -30, -20, -10, 0, 10, 20, 30, 40 } });
        all.push_back({ "Minimum", 0, least, most, least, bend ? std::vector<int>{ -8192, -4096, -2048, 0 } : std::vector<int>{ least, 20, 40, 60, 80, 100 } });
        all.push_back({ "Maximum", 2, least, most, most, bend ? std::vector<int>{ 0, 2048, 4096, 8191 } : std::vector<int>{ 40, 60, 80, 100, 127 } });
    }
    return all;
}
} // namespace

ChannelAttribute channel_adjust_attribute(int value) { return kAdjustAttribute[adjust_value(value)]; }

const char* channel_adjust_value_name(int value)
{
    static const char* const names[kChannelAdjustValueCount] = { "Velocity", "Volume", "Expression", "Pan", "Pitch bend", "Aftertouch" };
    return names[adjust_value(value)];
}

int channel_adjust_value_for_column(int column)
{
    switch (column) {
    case ColKeysDown: return AdjustVelocity;
    case ColVolume: return AdjustVolume;
    case ColExpression: return AdjustExpression;
    case ColPan: return AdjustPan;
    case ColBend: return AdjustPitchBend;
    case ColAftertouch: return AdjustAftertouch;
    default: return -1;
    }
}

const ChannelAdjustInfo& channel_adjust_info(int value, int number)
{
    static const std::vector<ChannelAdjustInfo> all = make_adjust_infos();
    return all[static_cast<size_t>(adjust_value(value) * kChannelAdjustNumberCount + (number >= 0 && number < kChannelAdjustNumberCount ? number : 0))];
}

int channel_adjust_number(const engine::ChannelRule& r, int value, int number)
{
    switch (number) {
    case AdjustScale: return r.percent;
    case AdjustShift: return r.shift;
    case AdjustMinimum: return r.low == engine::ChannelRule::kNoLow ? adjust_least(value) : r.low;
    default: return r.high == engine::ChannelRule::kNoHigh ? adjust_most(value) : r.high;
    }
}

engine::ChannelRule with_channel_adjust_number(const engine::ChannelRule& rule, int value, int number, int n)
{
    const ChannelAdjustInfo& info = channel_adjust_info(value, number);
    const int16_t v = static_cast<int16_t>(std::max(info.minimum, std::min(info.maximum, n)));
    engine::ChannelRule r = rule;
    switch (number) {
    case AdjustScale: r.percent = v; break;
    case AdjustShift: r.shift = v; break;
    case AdjustMinimum: r.low = v == info.unchanged ? static_cast<int16_t>(engine::ChannelRule::kNoLow) : v; break;
    case AdjustMaximum: r.high = v == info.unchanged ? static_cast<int16_t>(engine::ChannelRule::kNoHigh) : v; break;
    default: break;
    }
    return r;
}

std::string channel_adjust_text(int number, int n)
{
    return number == AdjustScale ? format::format_integer(n) + "%" : number == AdjustTranspose || number == AdjustShift ? signed_text(n) : format::format_integer(n);
}

bool read_channel_adjust(int number, const std::string& text, int& n) { return read_number(text, number == AdjustScale, n); }

std::vector<CommonEntry> channel_adjust_common_values(int value, int number, int minimum, int maximum, bool mixed, int current)
{
    const ChannelAdjustInfo& info = channel_adjust_info(value, number);
    std::vector<int> values = info.common;
    if (!mixed && std::find(values.begin(), values.end(), current) == values.end()) values.push_back(current);
    std::sort(values.begin(), values.end());
    std::vector<CommonEntry> out;
    for (int v : values) {
        if (v < minimum || v > maximum) continue;
        CommonEntry e;
        e.value = v;
        e.is_default = v == info.unchanged;
        e.is_current = std::find(info.common.begin(), info.common.end(), v) == info.common.end();
        e.label = channel_adjust_text(number, v) + (e.is_default ? " (default)" : e.is_current ? " (current)" : "");
        out.push_back(e);
    }
    return out;
}

ChannelGridModel::ChannelGridModel(const format::NumberCulture& culture)
    : culture_(culture)
{
    for (size_t i = 0; i < channels_.size(); ++i) channels_[i] = engine::ChannelPlaybackSnapshot::unknown(static_cast<int>(i));
    for (size_t i = 0; i < readouts_.size(); ++i) readouts_[i] = unknown_channel_readout();
    clear_displayed_state();
}

std::string ChannelGridModel::title_for(const std::string& fileName)
{
    return std::string("MIDIBottleneck Player \xE2\x80\x94 MIDI Channel Monitor \xE2\x80\x94 ") + fileName;
}

std::string ChannelGridModel::title() const
{
    return detached_ ? title_for("no file") : title_for(file_name_);
}

const std::string& ChannelGridModel::explanation()
{
    static const std::string text =
        "The table shows what was last sent to each channel. Click a Ch cell to mute or unmute the channel. Click a value to type it, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again. Blue and bold: set by you. Gray and italic: from earlier, perhaps not what you hear now.";
    return text;
}

// ---------------------------------------------------------------- values

int ChannelGridModel::observed_value(const engine::MidiChannelSnapshot& s, ChannelAttribute attribute)
{
    switch (attribute) {
    case ChannelAttribute::BankMsb: return s.bank_msb;
    case ChannelAttribute::BankLsb: return s.bank_lsb;
    case ChannelAttribute::Program: return s.program;
    case ChannelAttribute::Volume: return s.volume;
    case ChannelAttribute::Expression: return s.expression;
    case ChannelAttribute::Pan: return s.pan;
    case ChannelAttribute::Sustain: return s.sustain;
    case ChannelAttribute::PitchBend: return s.pitch_bend;
    default: return s.channel_pressure;
    }
}

int ChannelGridModel::forced_value(const engine::MidiChannelSnapshot& s, ChannelAttribute attribute)
{
    switch (attribute) {
    case ChannelAttribute::BankMsb: return s.forced_bank_msb;
    case ChannelAttribute::BankLsb: return s.forced_bank_lsb;
    case ChannelAttribute::Program: return s.forced_program;
    case ChannelAttribute::Volume: return s.forced_volume;
    case ChannelAttribute::Expression: return s.forced_expression;
    case ChannelAttribute::Pan: return s.forced_pan;
    case ChannelAttribute::Sustain: return s.forced_sustain;
    case ChannelAttribute::PitchBend: return s.forced_pitch_bend;
    default: return s.forced_aftertouch;
    }
}

int ChannelGridModel::readout_value(const ChannelReadout& r, ChannelAttribute attribute)
{
    switch (attribute) {
    case ChannelAttribute::BankMsb: return r.bank_msb;
    case ChannelAttribute::BankLsb: return r.bank_lsb;
    case ChannelAttribute::Program: return r.program;
    case ChannelAttribute::Volume: return r.volume;
    case ChannelAttribute::Expression: return r.expression;
    case ChannelAttribute::Pan: return r.pan;
    case ChannelAttribute::Sustain: return r.sustain;
    case ChannelAttribute::PitchBend: return r.pitch_bend;
    default: return r.channel_pressure;
    }
}

bool ChannelGridModel::is_unknown_attribute(ChannelAttribute attribute, int value)
{
    return attribute == ChannelAttribute::PitchBend ? value == INT32_MIN : value < 0;
}

int ChannelGridModel::default_editor_seed(ChannelAttribute attribute)
{
    switch (attribute) {
    case ChannelAttribute::Volume: return 100;
    case ChannelAttribute::Expression: return 127;
    case ChannelAttribute::Pan: return 64;
    default: return 0;
    }
}

int ChannelGridModel::displayed_attribute_value(int channel, ChannelAttribute attribute,
    const engine::MidiChannelSnapshot& state, bool& sourceDerived) const
{
    int bit = 1 << static_cast<int>(attribute);
    bool forced = (state.forced_attribute_mask & bit) != 0;
    int displayed = forced ? forced_value(state, attribute) : observed_value(state, attribute);
    sourceDerived = false;
    if (!forced && is_unknown_attribute(attribute, displayed) && has_readouts_) {
        int source = readout_value(readouts_[static_cast<size_t>(channel)], attribute);
        if (!is_unknown_attribute(attribute, source)) {
            displayed = is_ruled(channel, attribute) ? rule(channel, attribute).apply(attribute, source) : source;   // what would be sent
            sourceDerived = true;
        }
    }
    return displayed;
}

bool ChannelGridModel::is_forced(int channel, ChannelAttribute attribute) const
{
    if (!has_snapshot_ || channel < 0 || channel >= 16) return false;
    return (channels_[static_cast<size_t>(channel)].forced_attribute_mask & (1 << static_cast<int>(attribute))) != 0;
}

bool ChannelGridModel::is_historical(int channel, ChannelAttribute attribute) const
{
    if (!has_snapshot_ || channel < 0 || channel >= 16) return false;
    const engine::MidiChannelSnapshot& state = channels_[static_cast<size_t>(channel)];
    if ((state.historical_attribute_mask & (1 << static_cast<int>(attribute))) != 0) return true;
    return has_readouts_ && !is_forced(channel, attribute) && is_unknown_attribute(attribute, observed_value(state, attribute)) &&
        !is_unknown_attribute(attribute, readout_value(readouts_[static_cast<size_t>(channel)], attribute));
}

bool ChannelGridModel::is_ruled(int channel, ChannelAttribute attribute) const
{
    if (!has_snapshot_ || channel < 0 || channel >= 16) return false;
    return (channels_[static_cast<size_t>(channel)].rule_attribute_mask & (1 << static_cast<int>(attribute))) != 0;
}

bool ChannelGridModel::any_rules() const
{
    if (has_snapshot_)
        for (const engine::MidiChannelSnapshot& c : channels_)
            if (c.rule_attribute_mask != 0 || c.note_rule.active()) return true;
    return false;
}

int ChannelGridModel::channel_changes(int channel) const
{
    const engine::ChannelNoteRule notes = note_rule(channel);
    int n = (notes.key_shift != 0 ? 1 : 0) + (notes.velocity.active() ? 1 : 0);
    for (int a = 0; a < kChannelAttributeCount; ++a) {
        const ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
        if (is_forced(channel, attribute) || is_ruled(channel, attribute)) ++n;
    }
    return n;
}

engine::ChannelNoteRule ChannelGridModel::note_rule(int channel) const
{
    if (!has_snapshot_ || channel < 0 || channel >= 16) return engine::ChannelNoteRule();
    return channels_[static_cast<size_t>(channel)].note_rule;
}

ChannelAdjustView ChannelGridModel::adjustment(uint16_t channels, int value, int number) const
{
    const ChannelAdjustInfo& info = channel_adjust_info(value, number);
    ChannelAdjustView view;
    view.value = info.unchanged;
    view.minimum = info.minimum;
    view.maximum = info.maximum;
    bool first = true;
    for (int c = 0; c < 16; ++c) {
        if (((channels >> c) & 1) == 0) continue;
        const engine::ChannelNoteRule notes = note_rule(c);
        const engine::ChannelRule r = value == AdjustVelocity ? notes.velocity : rule(c, kAdjustAttribute[adjust_value(value)]);
        const int n = number == AdjustTranspose ? notes.key_shift : channel_adjust_number(r, value, number);
        if (first) view.value = n;
        else if (n != view.value) view.mixed = true;
        first = false;
        if (number == AdjustMinimum) view.maximum = std::min(view.maximum, channel_adjust_number(r, value, AdjustMaximum));
        if (number == AdjustMaximum) view.minimum = std::max(view.minimum, channel_adjust_number(r, value, AdjustMinimum));
    }
    return view;
}

engine::ChannelRule ChannelGridModel::rule(int channel, ChannelAttribute attribute) const
{
    if (!is_ruled(channel, attribute)) return engine::ChannelRule();
    return channels_[static_cast<size_t>(channel)].rules[static_cast<size_t>(attribute)];
}

int ChannelGridModel::current_attribute_value(int channel, ChannelAttribute attribute) const
{
    if (!has_snapshot_ || channel < 0 || channel >= 16) return default_editor_seed(attribute);
    const engine::MidiChannelSnapshot& state = channels_[static_cast<size_t>(channel)];
    int bit = 1 << static_cast<int>(attribute);
    int value = (state.forced_attribute_mask & bit) != 0 ? forced_value(state, attribute) : observed_value(state, attribute);
    if (is_unknown_attribute(attribute, value) && has_readouts_)
        value = readout_value(readouts_[static_cast<size_t>(channel)], attribute);
    return value == INT32_MIN || (value < 0 && attribute != ChannelAttribute::PitchBend) ? default_editor_seed(attribute) : value;
}

std::string ChannelGridModel::format_attribute(int channel, ChannelAttribute attribute, int value) const
{
    if (value == INT32_MIN || (value < 0 && attribute != ChannelAttribute::PitchBend)) return kDash;
    if (attribute == ChannelAttribute::Program) {
        int bankMsb = -1;
        int bankLsb = -1;
        if (has_snapshot_ && channel >= 0 && channel < 16) {
            bool ignored;
            const engine::MidiChannelSnapshot& state = channels_[static_cast<size_t>(channel)];
            bankMsb = displayed_attribute_value(channel, ChannelAttribute::BankMsb, state, ignored);
            bankLsb = displayed_attribute_value(channel, ChannelAttribute::BankLsb, state, ignored);
        }
        return format::format_integer(static_cast<int64_t>(value) + 1) + " " + kDash + " " +
            channel_program_name(channel, bankMsb, bankLsb, value);
    }
    if (attribute == ChannelAttribute::Sustain) return value == 0 ? "Off" : "On";
    if (attribute == ChannelAttribute::PitchBend) {
        // "+#;-#;0": the sign of the culture's negative pattern is the ASCII minus (UD-001).
        return value > 0 ? "+" + format::format_integer(value) : value < 0 ? format::format_integer(value) : std::string("0");
    }
    return format::format_integer(value);
}

std::string ChannelGridModel::attribute_help(ChannelAttribute attribute, int channel)
{
    switch (attribute) {
    case ChannelAttribute::BankMsb:
    case ChannelAttribute::BankLsb:
        return "0–127. What a bank number means depends on the synthesizer. Drag one step per eight pixels, or one per sixteen with Shift.";
    case ChannelAttribute::Program:
        return channel == 9
            ? "Program 1–128 with a Bank-aware GM2, GS, or XG drum-kit reference when recognized; device-specific mappings can differ. Drag one step per sixteen pixels, or one per thirty-two with Shift."
            : "Program 1–128 with a General MIDI reference name; actual sounds may differ. Drag one step per sixteen pixels, or one per thirty-two with Shift.";
    case ChannelAttribute::Volume:
        return "MIDI channel volume, 0–127. Drag one step per eight pixels, or one per sixteen with Shift.";
    case ChannelAttribute::Expression:
        return "MIDI expression, 0–127. Drag one step per eight pixels, or one per sixteen with Shift.";
    case ChannelAttribute::Pan:
        return "0 left, 64 center, 127 right. Drag one step per eight pixels, or one per sixteen with Shift.";
    case ChannelAttribute::Sustain:
        return "Off/On. When playback stops, the pedal is always released first; On is sent again at the next start.";
    case ChannelAttribute::PitchBend:
        return "−8192 through +8191. Drag by 16 units per pixel; hold Shift for one unit per pixel.";
    default:
        return "0–127 channel-wide pressure; drag one step per eight pixels or one per sixteen with Shift. The synthesizer may map or ignore it.";
    }
}

std::string ChannelGridModel::format_clock(int64_t microseconds)
{
    int64_t us = std::max<int64_t>(0, microseconds);
    if (us > INT64_MAX / 10) us = INT64_MAX / 10;
    int64_t ticks = us * 10;
    int64_t minutes = ticks / 600000000LL;
    int64_t seconds = (ticks / 10000000LL) % 60;
    int64_t millis = (ticks / 10000LL) % 1000;
    auto two = [](int64_t v) { return v < 10 ? "0" + format::format_integer(v) : format::format_integer(v); };
    std::string ms = format::format_integer(millis);
    while (ms.size() < 3) ms = "0" + ms;
    return two(minutes) + ":" + two(seconds) + "." + ms;
}

// ---------------------------------------------------------------- cells

void ChannelGridModel::set_cell(Row& row, int column, const std::string& value, bool forced, bool historical,
    bool pending) const
{
    ChannelCell& cell = row.cells[static_cast<size_t>(column)];
    cell.text = value;
    cell.color = forced ? CellColor::Forced : historical ? CellColor::Historical : CellColor::Normal;
    cell.font = forced ? CellFont::Bold : historical ? CellFont::Italic : CellFont::Regular;
    cell.pending = forced && pending;
    cell.tooltip = forced
        ? (pending
            ? "You set this value, but it has not been sent to the output yet."
            : "You set this value. The song's own changes to it are left out.")
        : historical ? (column == ColPosition
            // DD-046: the Position cell is not an attribute and has no restore action (v1 gave it the attribute text).
            ? "This is the position last sent. The song may no longer be there."
            : "This is the value last sent, perhaps not what you hear now. Right-click to send the song's own value for this position again.")
                     : "";
    if (!value.empty() && value != kDash) cell.tooltip = cell.tooltip.empty() ? value : value + kNewLine + cell.tooltip;
}

void ChannelGridModel::set_attribute_cell(int channel, Row& row, ChannelAttribute attribute,
    const engine::MidiChannelSnapshot& state) const
{
    int column = channel_column_for_attribute(attribute);
    int bit = 1 << static_cast<int>(attribute);
    bool forced = (state.forced_attribute_mask & bit) != 0;
    bool pending = (state.pending_forced_attribute_mask & bit) != 0;
    bool historical = !forced && (state.historical_attribute_mask & bit) != 0;
    bool sourceDerived;
    int displayed = displayed_attribute_value(channel, attribute, state, sourceDerived);
    if (sourceDerived) historical = true;
    std::string value = format_attribute(channel, attribute, displayed);
    set_cell(row, column, value, forced, historical, pending);
    ChannelCell& cell = row.cells[static_cast<size_t>(column)];
    if (sourceDerived)
        cell.tooltip = value + kNewLine +
            "The song's own value just before this position. It has not been sent yet, so the synthesizer may have another value now.";
    if (attribute == ChannelAttribute::Program && channel == 9 && displayed >= 0) {
        bool ignored;
        int bankMsb = displayed_attribute_value(channel, ChannelAttribute::BankMsb, state, ignored);
        int bankLsb = displayed_attribute_value(channel, ChannelAttribute::BankLsb, state, ignored);
        std::string reference = channel_program_reference(channel, bankMsb, bankLsb, displayed);
        cell.tooltip = cell.tooltip.empty() ? reference : cell.tooltip + kNewLine + reference;
    }
    if (!forced && is_ruled(channel, attribute)) {
        // A rule: the sent value looks like a forced one, with the song's value and the rule under it.
        const std::string ruleText = channel_rule_text(attribute, rule(channel, attribute));
        std::string songText = kDash;
        if (has_song_readouts_) {
            const int song = readout_value(song_readouts_[static_cast<size_t>(channel)], attribute);
            if (!is_unknown_attribute(attribute, song)) songText = format_attribute(channel, attribute, song);
        }
        cell.color = CellColor::Forced;
        cell.font = CellFont::Bold;
        std::string sentence = "The song's values are changed by a rule: " + ruleText + ".";
        if (songText != kDash) sentence += " The song itself has " + songText + " here.";
        if (show_song_values_) cell.song_line = "song " + songText + " \xC2\xB7 " + ruleText;
        cell.tooltip = cell.tooltip.empty() ? sentence : sentence + kNewLine + cell.tooltip;
    }
    if (show_song_values_ && forced) {
        // Item 3: only forced cells get a second line: the state symbol (unusual cases only) and the song's own value.
        std::string songText = kDash;
        if (has_song_readouts_) {
            int song = readout_value(song_readouts_[static_cast<size_t>(channel)], attribute);
            if (!is_unknown_attribute(attribute, song)) songText = format_attribute(channel, attribute, song);
        }
        const std::string& refusal = refused_[static_cast<size_t>(channel)][static_cast<size_t>(attribute)];
        CellState cellState = !refusal.empty() ? CellState::Refused : pending ? CellState::Waiting : CellState::Applied;
        const char* symbol = cellState == CellState::Refused ? "\xE2\x9C\x95 " : cellState == CellState::Waiting ? "\xE2\x97\x8B " : "";
        cell.state = cellState;
        cell.song_line = std::string(symbol) + "song " + songText;
        std::string sentence;
        if (cellState == CellState::Refused)
            sentence = "The output refused this forced value." + std::string(kNewLine) + "Details: " + refusal;
        else if (cellState == CellState::Waiting)
            sentence = "Waiting: this forced value has not been sent to the output yet; it is sent at the next start.";
        else
            sentence = "Sent to the output as forced. The song itself has " + songText + " here.";
        cell.tooltip = cell.tooltip.empty() ? sentence : sentence + kNewLine + cell.tooltip;
    }
}

void ChannelGridModel::set_song_readouts(const std::array<ChannelReadout, 16>* readouts)
{
    has_song_readouts_ = readouts != nullptr;
    if (readouts) song_readouts_ = *readouts;
}

void ChannelGridModel::set_refused(int channel, ChannelAttribute attribute, const std::string& message)
{
    if (channel < 0 || channel >= 16) return;
    refused_[static_cast<size_t>(channel)][static_cast<size_t>(attribute)] = message.empty() ? std::string("no details") : message;
}

void ChannelGridModel::clear_refused(int channel, ChannelAttribute attribute)
{
    if (channel < 0 || channel >= 16) return;
    refused_[static_cast<size_t>(channel)][static_cast<size_t>(attribute)].clear();
}

bool ChannelGridModel::is_refused(int channel, ChannelAttribute attribute) const
{
    if (channel < 0 || channel >= 16) return false;
    return !refused_[static_cast<size_t>(channel)][static_cast<size_t>(attribute)].empty();
}

void ChannelGridModel::build_row(int channel, Row& row) const
{
    const engine::MidiChannelSnapshot& state = channels_[static_cast<size_t>(channel)];
    row.enabled = state.enabled;
    std::string number = format::format_integer(channel + 1);
    ChannelCell& chCell = row.cells[ColChannel];
    chCell.text = state.enabled ? number : number + " off";
    chCell.tooltip = state.enabled
        ? "This channel plays. Click to mute it."
        : "This channel is muted; " + count_text(state.muted_filtered_events, culture_) +
            " of the song's messages were left out. Click to unmute it; values the song changed meanwhile are not sent again.";
    set_cell(row, ColKeysDown, count_text(state.keys_down, culture_), false, false, false);
    if (state.note_rule.active()) {   // the sign that these are not the song's own notes: always shown
        ChannelCell& keys = row.cells[ColKeysDown];
        keys.color = CellColor::Forced;
        keys.font = CellFont::Bold;
        keys.song_line = channel_note_rule_text(state.note_rule);
        keys.tooltip = "This channel's notes are changed: " + keys.song_line + ". Adjust channels changes this or switches it off.";
    }
    set_cell(row, ColPeakKeys, count_text(state.peak_keys_down, culture_), false, false, false);
    set_cell(row, ColSent, count_text(state.sent_events, culture_), false, false, false);
    set_cell(row, ColDropped, count_text(state.dropped_events, culture_), false, false, false);
    set_cell(row, ColSuppressed, count_text(state.override_suppressed_events + state.rewritten_events + state.left_out_events, culture_), false, false, false);
    if (state.rewritten_events != 0)
        row.cells[ColSuppressed].tooltip += kNewLine + count_text(state.override_suppressed_events, culture_) +
            " left out because a value is forced, " + count_text(state.rewritten_events, culture_) + " changed by a rule.";
    if (state.left_out_events != 0)
        row.cells[ColSuppressed].tooltip += kNewLine + count_text(state.left_out_events, culture_) +
            " note messages left out because Transpose moves them off the keyboard.";
    for (int a = 0; a < kChannelAttributeCount; ++a) set_attribute_cell(channel, row, static_cast<ChannelAttribute>(a), state);
    set_cell(row, ColPosition, state.last_dispatched_microseconds < 0 ? std::string(kDash) : format_clock(state.last_dispatched_microseconds),
        false, state.last_position_historical, false);
    row.tall = false;
    for (int c = 0; c < kChannelColumnCount && !row.tall; ++c) row.tall = !row.cells[static_cast<size_t>(c)].song_line.empty();
}

bool ChannelGridModel::rebuild(ChannelGridChanges* changes)
{
    for (int channel = 0; channel < 16; ++channel) {
        Row next;
        build_row(channel, next);
        Row& row = rows_[static_cast<size_t>(channel)];
        if (changes) {
            if (next.enabled != row.enabled || next.tall != row.tall) changes->rows[static_cast<size_t>(channel)] = 0xFFFF;
            for (int c = 0; c < kChannelColumnCount; ++c)
                if (!next.cells[static_cast<size_t>(c)].same_look(row.cells[static_cast<size_t>(c)]))
                    changes->rows[static_cast<size_t>(channel)] = static_cast<uint16_t>(changes->rows[static_cast<size_t>(channel)] | (1u << c));
        }
        row = next;
    }
    return true;
}

bool ChannelGridModel::update_snapshot(const engine::ChannelPlaybackSnapshot& snapshot, ChannelGridChanges* changes)
{
    if (detached_) return false;
    channels_ = snapshot.channels;
    has_snapshot_ = true;
    return rebuild(changes);
}

bool ChannelGridModel::refresh_from_last(ChannelGridChanges* changes)
{
    if (!has_snapshot_) return false;
    return rebuild(changes);
}

void ChannelGridModel::set_source_readouts(const std::array<ChannelReadout, 16>* readouts)
{
    has_readouts_ = readouts != nullptr;
    if (readouts) readouts_ = *readouts;
}

void ChannelGridModel::clear_displayed_state()
{
    for (int channel = 0; channel < 16; ++channel) {
        Row& row = rows_[static_cast<size_t>(channel)];
        row.enabled = true;
        row.tall = false;
        for (int c = 0; c < kChannelColumnCount; ++c) {
            ChannelCell& cell = row.cells[static_cast<size_t>(c)];
            if (c == ColChannel) {
                cell.text = format::format_integer(channel + 1);
                cell.tooltip.clear();
                continue;
            }
            cell = ChannelCell();
        }
    }
}

void ChannelGridModel::detach(const std::string& message, ChannelGridChanges* changes)
{
    has_snapshot_ = false;
    has_readouts_ = false;
    clear_displayed_state();
    if (changes) changes->mark_all();
    detached_ = true;
    detached_message_ = message.empty() ? "No MIDI file is loaded." : message;
}

void ChannelGridModel::attach(const std::string& fileName)
{
    detached_ = false;
    file_name_ = fileName;
}

} // namespace app
} // namespace midibn
