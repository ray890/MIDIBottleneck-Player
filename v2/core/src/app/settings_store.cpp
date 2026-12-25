#include "midibn/app/settings_store.h"
#include "midibn/app/channel_presets.h"

#include <algorithm>
#include <cstdlib>

namespace midibn {
namespace app {
namespace {


std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

bool parse_bool(const std::string& v, bool& out)
{
    if (v == "1") { out = true; return true; }
    if (v == "0") { out = false; return true; }
    return false;
}

bool parse_int(const std::string& v, long long minimum, long long maximum, long long& out)
{
    if (v.empty() || v.size() > 12) return false;
    size_t i = (v[0] == '-') ? 1 : 0;
    if (i == v.size()) return false;
    for (size_t k = i; k < v.size(); ++k)
        if (v[k] < '0' || v[k] > '9') return false;
    long long n = std::atoll(v.c_str());
    if (n < minimum || n > maximum) return false;
    out = n;
    return true;
}

bool valid_scale(long long p) { return p == 50 || p == 75 || p == 100 || p == 125 || p == 150 || p == 200; }

// A name is text without control characters (a line break would break the file).
bool valid_name(const std::string& v)
{
    if (v.empty() || v.size() > 512) return false;
    for (size_t i = 0; i < v.size(); ++i)
        if (static_cast<unsigned char>(v[i]) < 0x20) return false;
    return true;
}

// A stored channel preset: text without control characters, longer than a name (up to 16 x 9 values).
bool valid_preset_line(const std::string& v)
{
    if (v.empty() || v.size() > 4096) return false;
    { ChannelPreset parsed; if (!parse_channel_preset(v, parsed)) return false; }   // must also be a well-formed preset
    for (size_t i = 0; i < v.size(); ++i)
        if (static_cast<unsigned char>(v[i]) < 0x20) return false;
    return true;
}

// The entries added and removed between two lists, done to a third.
template <class Same>
void carry_list(const std::vector<std::string>& before, const std::vector<std::string>& now, std::vector<std::string>& target, Same replaces)
{
    auto has = [](const std::vector<std::string>& list, const std::string& item) { return std::find(list.begin(), list.end(), item) != list.end(); };
    for (const std::string& item : before)
        if (!has(now, item)) target.erase(std::remove(target.begin(), target.end(), item), target.end());
    for (const std::string& item : now) {
        if (has(before, item) || has(target, item)) continue;
        auto at = std::find_if(target.begin(), target.end(), [&](const std::string& old) { return replaces(item, old); });
        if (at != target.end()) *at = item;
        else target.push_back(item);
    }
}

bool blank_text(const std::string& bytes)
{
    const size_t start = bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    return bytes.find_first_not_of(" \t\r\n", start) == std::string::npos;
}

// A line with a key this version does not know: kept as it stands, unless it holds control characters (a tab is text).
bool valid_unknown_line(const std::string& line)
{
    for (char c : line)
        if (static_cast<unsigned char>(c) < 0x20 && c != '\t') return false;
    return true;
}

// a list is full at 64 (kMaximumChannelPresets), but two Players that each add one can save more together; all are read
// back, or the newest would be gone at the next start. 100: the Windows menu's room for them (kMenuUser to kMenuSaveAs).
constexpr size_t kMaximumStoredPresets = 100;

struct IoLock {
    explicit IoLock(SettingsIo& io) : io_(io) { io_.lock(); }
    ~IoLock() { io_.unlock(); }
    IoLock(const IoLock&) = delete;
    IoLock& operator=(const IoLock&) = delete;
    SettingsIo& io_;
};

bool same_preset_name(const std::string& a, const std::string& b)
{
    ChannelPreset x, y;
    return parse_channel_preset(a, x) && parse_channel_preset(b, y) && x.name == y.name;
}

} // namespace

void carry_changed_settings(const RememberedSettings& before, const RememberedSettings& now, RememberedSettings& target)
{
    auto carry = [&](auto member) { if (!(before.*member == now.*member)) target.*member = now.*member; };
    typedef RememberedSettings R;
    carry(&R::kdmapi);
    if (before.output_name != now.output_name) {   // an output can be chosen from the list only without KDMAPI
        target.output_name = now.output_name;
        target.kdmapi = now.kdmapi;
    }
    carry(&R::direct_winmm);
    carry(&R::chase_midi_state);
    carry(&R::preserve_queue);
    carry(&R::output_paced);
    carry(&R::output_paced_allowance_us);
    if (before.apply_queue_limit != now.apply_queue_limit || before.queue_age_limit != now.queue_age_limit) {   // they exclude each other
        target.apply_queue_limit = now.apply_queue_limit;
        target.queue_age_limit = now.queue_age_limit;
    }
    carry(&R::scale_note_interval);
    carry(&R::speed_window_us);
    carry(&R::always_on_top);
    carry(&R::borderless);
    carry(&R::borderless_style);
    carry(&R::show_processing);
    carry(&R::show_statistics);
    carry(&R::scale_percent);
    carry(&R::few_cpu_yield);
    carry(&R::timer_mode);
    carry(&R::live_skips_queue);
    if (before.kdmapi_provider != now.kdmapi_provider || before.kdmapi_providers_seen != now.kdmapi_providers_seen) {   // one choice
        target.kdmapi_provider = now.kdmapi_provider;
        target.kdmapi_providers_seen = now.kdmapi_providers_seen;
    }
    carry(&R::channel_preset_mode);
    carry_list(before.midi_in_names, now.midi_in_names, target.midi_in_names, [](const std::string&, const std::string&) { return false; });
    carry_list(before.channel_presets, now.channel_presets, target.channel_presets, same_preset_name);
}

bool RememberedSettings::operator==(const RememberedSettings& o) const
{
    return output_name == o.output_name && kdmapi == o.kdmapi && direct_winmm == o.direct_winmm &&
        chase_midi_state == o.chase_midi_state && preserve_queue == o.preserve_queue && output_paced == o.output_paced && output_paced_allowance_us == o.output_paced_allowance_us &&
        apply_queue_limit == o.apply_queue_limit && queue_age_limit == o.queue_age_limit &&
        scale_note_interval == o.scale_note_interval && speed_window_us == o.speed_window_us &&
        always_on_top == o.always_on_top && borderless == o.borderless && borderless_style == o.borderless_style &&
        show_processing == o.show_processing && show_statistics == o.show_statistics && scale_percent == o.scale_percent &&
        few_cpu_yield == o.few_cpu_yield && timer_mode == o.timer_mode && midi_in_names == o.midi_in_names && live_skips_queue == o.live_skips_queue && kdmapi_provider == o.kdmapi_provider &&
        kdmapi_providers_seen == o.kdmapi_providers_seen && channel_preset_mode == o.channel_preset_mode &&
        channel_presets == o.channel_presets;
}

SettingsLoad parse_settings(const std::string& bytes)
{
    SettingsLoad result;
    RememberedSettings& s = result.settings;
    std::string text = bytes;
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);   // a UTF-8 byte order mark from an editor
    {
        bool blank = true;
        for (size_t i = 0; i < text.size(); ++i)
            if (text[i] != ' ' && text[i] != '\t' && text[i] != '\r' && text[i] != '\n') { blank = false; break; }
        if (blank) { result.state = SettingsLoadState::Ok; return result; }   // empty file: all defaults (also how portable mode is switched on)
    }
    // The limit is on the whole file as read, a byte order mark included: a reader stops at the limit plus one byte, so
    // checking the text after the mark was removed would take a cut-off oversized file for a whole one.
    if (bytes.size() > kMaximumSettingsFileBytes || text.find('\0') != std::string::npos) {
        result.state = SettingsLoadState::Damaged;
        result.bad_items = 1;
        return result;
    }
    int version = -1;
    int bad = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find_first_of("\r\n", pos);   // \n, \r\n or a lone \r
        if (end == std::string::npos) end = text.size();
        const std::string raw = text.substr(pos, end - pos);
        const std::string line = trim(raw);
        pos = end + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) { ++bad; continue; }
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        // Windows cuts a device name at 31 characters, so a name can end in a space, and it is looked up exactly. A line
        // as this program writes it (no space round the sign) keeps the spaces at the end; typed with spaces round it, they go.
        std::string name = value;
        if (!value.empty() && line[eq - 1] != ' ' && line[eq - 1] != '\t' && line[eq + 1] != ' ' && line[eq + 1] != '\t')
            name = raw.substr(raw.find('=') + 1);
        while (!name.empty() && name.back() == '\t') name.pop_back();   // a tab is never part of a name
        bool b = false;
        long long n = 0;
        if (key == "format") {
            if (parse_int(value, 0, 1000000, n)) version = static_cast<int>(n);
            else ++bad;
        }
        else if (key == "output") { if (valid_name(name)) s.output_name = (value == "FM (Built-in)" ? "Built-in synth (FM)" : name); else ++bad; }   // the Linux FM output's earlier name
        else if (key == "kdmapi") { if (parse_bool(value, b)) s.kdmapi = b; else ++bad; }
        else if (key == "direct_winmm") { if (parse_bool(value, b)) s.direct_winmm = b; else ++bad; }
        else if (key == "chase_midi_state") { if (parse_bool(value, b)) s.chase_midi_state = b; else ++bad; }
        else if (key == "preserve_queue") { if (parse_bool(value, b)) s.preserve_queue = b; else ++bad; }
        else if (key == "output_paced") { if (parse_bool(value, b)) s.output_paced = b; else ++bad; }
        else if (key == "output_paced_allowance_us") {
            if (parse_int(value, 0, 1000000, n)) s.output_paced_allowance_us = n; else ++bad;
        }
        else if (key == "apply_queue_limit") { if (parse_bool(value, b)) s.apply_queue_limit = b; else ++bad; }
        else if (key == "queue_age_limit") { if (parse_bool(value, b)) s.queue_age_limit = b; else ++bad; }
        else if (key == "scale_note_interval") { if (parse_bool(value, b)) s.scale_note_interval = b; else ++bad; }
        else if (key == "speed_window_us") {
            if (parse_int(value, 0, 10000000, n) && (n == 0 || n >= 25000)) s.speed_window_us = n; else ++bad;
        }
        else if (key == "always_on_top") { if (parse_bool(value, b)) s.always_on_top = b; else ++bad; }
        else if (key == "borderless") { if (parse_bool(value, b)) s.borderless = b; else ++bad; }
        else if (key == "borderless_style") { if (parse_int(value, 0, 5, n)) s.borderless_style = static_cast<int>(n); else ++bad; }
        else if (key == "show_processing") { if (parse_bool(value, b)) s.show_processing = b; else ++bad; }
        else if (key == "show_statistics") { if (parse_bool(value, b)) s.show_statistics = b; else ++bad; }
        else if (key == "scale_percent") { if (parse_int(value, 1, 1000, n) && valid_scale(n)) s.scale_percent = static_cast<int>(n); else ++bad; }
        else if (key == "few_cpu_yield") {
            if (value == "auto") s.few_cpu_yield = -1;
            else if (parse_bool(value, b)) s.few_cpu_yield = b ? 1 : 0;
            else ++bad;
        }
        else if (key == "timer_mode") {   //
            TimerMode m;
            if (timer_mode_from_word(value, m)) s.timer_mode = static_cast<int>(m); else ++bad;
        }
        else if (key == "midi_in") {
            if (valid_name(name)) { if (s.midi_in_names.size() < 16) s.midi_in_names.push_back(name); }
            else ++bad;
        }
        else if (key == "live_skips_queue") { if (parse_bool(value, b)) s.live_skips_queue = b; else ++bad; }
        else if (key == "kdmapi_provider") { if (valid_name(value)) s.kdmapi_provider = value; else ++bad; }
        else if (key == "kdmapi_providers_seen") { if (valid_name(value)) s.kdmapi_providers_seen = value; else ++bad; }
        else if (key == "channel_preset_mode") { if (parse_int(value, 0, 1, n)) s.channel_preset_mode = static_cast<int>(n); else ++bad; }
        else if (key == "channel_preset") {
            if (valid_preset_line(value)) { if (s.channel_presets.size() < kMaximumStoredPresets) s.channel_presets.push_back(value); }
            else ++bad;
        }
        else if (valid_unknown_line(raw)) result.unknown_lines.push_back(raw);   // another version wrote it; it is saved again
    }
    if (s.apply_queue_limit && s.queue_age_limit) s.apply_queue_limit = false;   // the two exclude each other
    result.bad_items = bad;
    result.has_format = version >= 0;
    if (version < 0) { result.state = SettingsLoadState::Damaged; if (bad == 0) result.bad_items = 1; }   // no version line: not our file
    else if (version > kSettingsFormatVersion) result.state = SettingsLoadState::Newer;
    else result.state = bad > 0 ? SettingsLoadState::Damaged : SettingsLoadState::Ok;
    return result;
}

std::string serialize_settings(const RememberedSettings& s, const std::vector<std::string>& unknown_lines)
{
    auto flag = [](bool v) { return v ? "1" : "0"; };
    std::string name;
    for (size_t i = 0; i < s.output_name.size(); ++i)
        if (static_cast<unsigned char>(s.output_name[i]) >= 0x20) name += s.output_name[i];
    std::string out;
    out += "# MIDIBottleneck Player settings. Safe to edit or delete; a missing or unreadable key uses its standard value.\n";
    out += "format=" + std::to_string(kSettingsFormatVersion) + "\n";
    if (!name.empty()) out += "output=" + name + "\n";
    out += std::string("kdmapi=") + flag(s.kdmapi) + "\n";
    out += std::string("direct_winmm=") + flag(s.direct_winmm) + "\n";
    out += std::string("chase_midi_state=") + flag(s.chase_midi_state) + "\n";
    out += std::string("preserve_queue=") + flag(s.preserve_queue) + "\n";
    out += std::string("output_paced=") + flag(s.output_paced) + "\n";
    out += "output_paced_allowance_us=" + std::to_string(s.output_paced_allowance_us) + "\n";
    out += std::string("apply_queue_limit=") + flag(s.apply_queue_limit) + "\n";
    out += std::string("queue_age_limit=") + flag(s.queue_age_limit) + "\n";
    out += std::string("scale_note_interval=") + flag(s.scale_note_interval) + "\n";
    out += "speed_window_us=" + std::to_string(s.speed_window_us) + "\n";
    out += std::string("always_on_top=") + flag(s.always_on_top) + "\n";
    out += std::string("borderless=") + flag(s.borderless) + "\n";
    out += "borderless_style=" + std::to_string(s.borderless_style) + "\n";
    out += std::string("show_processing=") + flag(s.show_processing) + "\n";
    out += std::string("show_statistics=") + flag(s.show_statistics) + "\n";
    out += "scale_percent=" + std::to_string(s.scale_percent) + "\n";
    out += s.few_cpu_yield < 0 ? "few_cpu_yield=auto\n" : s.few_cpu_yield ? "few_cpu_yield=1\n" : "few_cpu_yield=0\n";
    if (s.timer_mode >= 0 && s.timer_mode <= 3)   // only once chosen (no line: the standard mode, kDefaultTimerMode)
        out += std::string("timer_mode=") + timer_mode_word(static_cast<TimerMode>(s.timer_mode)) + "\n";
    for (const std::string& device : s.midi_in_names) {   // MIDI In devices; no line at all when none is chosen
        std::string clean;
        for (size_t i = 0; i < device.size(); ++i)
            if (static_cast<unsigned char>(device[i]) >= 0x20) clean += device[i];
        if (!clean.empty()) out += "midi_in=" + clean + "\n";
    }
    if (!s.live_skips_queue) out += "live_skips_queue=0\n";   // only when switched off (the default is on)
    if (valid_name(s.kdmapi_provider)) out += "kdmapi_provider=" + s.kdmapi_provider + "\n";   // only when chosen among several
    if (valid_name(s.kdmapi_providers_seen)) out += "kdmapi_providers_seen=" + s.kdmapi_providers_seen + "\n";
    if (s.channel_preset_mode != 0) out += "channel_preset_mode=" + std::to_string(s.channel_preset_mode) + "\n";
    for (const std::string& preset : s.channel_presets)   // only what the user saved; no line at all when there is none
        if (valid_preset_line(preset)) out += "channel_preset=" + preset + "\n";
    for (const std::string& line : unknown_lines) out += line + "\n";
    return out;
}

std::string damaged_settings_copy_name(const std::string& path, int number)
{
    const size_t slash = path.find_last_of("\\/"), dot = path.find_last_of('.');
    const size_t end = dot == std::string::npos || (slash != std::string::npos && dot < slash) ? path.size() : dot;
    return path.substr(0, end) + (number <= 1 ? std::string(" (damaged copy)") : " (damaged copy " + std::to_string(number) + ")") + path.substr(end);
}

bool timer_mode_from_word(const std::string& word, TimerMode& mode)
{
    if (word == "steady") mode = TimerMode::Steady;
    else if (word == "light") mode = TimerMode::Light;
    else if (word == "precise") mode = TimerMode::Precise;
    else if (word == "original") mode = TimerMode::Original;
    else return false;
    return true;
}

const char* timer_mode_word(TimerMode mode)
{
    switch (mode) {
    case TimerMode::Light: return "light";
    case TimerMode::Precise: return "precise";
    case TimerMode::Original: return "original";
    case TimerMode::Steady: break;
    }
    return "steady";
}

bool few_cpu_default_on(uint32_t usableLogicalProcessors, bool onePhysicalCore)
{
    return usableLogicalProcessors == 1 || onePhysicalCore;
}

bool few_cpu_effective(int stored, uint32_t usableLogicalProcessors, bool onePhysicalCore)
{
    if (stored == 0) return false;
    if (stored == 1) return true;
    return few_cpu_default_on(usableLogicalProcessors, onePhysicalCore);
}

SettingsLoad SettingsStore::load()
{
    SettingsLoad result;
    if (!io_) return result;
    std::string bytes, detail;
    const IoLock lock(*io_);
    SettingsIo::ReadResult r = io_->read(bytes, detail);
    if (r == SettingsIo::ReadResult::Missing) {
        result.state = SettingsLoadState::Missing;
    }
    else if (r == SettingsIo::ReadResult::Failed) {
        result.state = SettingsLoadState::Unreadable;
        unread_ = true;
        note_.text = "Your saved settings could not be read, so the standard settings are used.";
        note_.detail = detail.empty() ? std::string("The settings file could not be opened.") : detail;
    }
    else {
        result = parse_settings(bytes);
        if (result.state == SettingsLoadState::Damaged) {
            note_.text = "Your saved settings could not be fully read, so the standard settings are used for those options.";
            note_.detail = std::to_string(result.bad_items) + " entr" + (result.bad_items == 1 ? "y" : "ies") +
                " in the settings file could not be understood. The file is rewritten the next time you change an option" +
                (io_->keeps_copies() ? "; a copy of the damaged file is kept beside it." : ".");
        }
        else if (result.state == SettingsLoadState::Newer) {
            note_newer_file();
            read_only_ = true;
        }
    }
    good_ = result.state == SettingsLoadState::Ok;
    saved_ = result.settings;
    unknown_lines_ = result.unknown_lines;
    return result;
}

void SettingsStore::note_newer_file()
{
    note_.text = "Your saved settings were written by a newer version of this program and are left unchanged.";
    note_.detail = "Options this version knows are used. Changes made now are not saved, so the newer version keeps its file.";
}

// a save that was refused (a virus scanner held the file, the disk was full) was not tried again until another option
// changed, so the last change before closing was lost although the file had long been free again.
SettingsStore::~SettingsStore()
{
    if (!refused_) return;
    try {
        const RememberedSettings last = *refused_;
        refused_.reset();
        save_if_changed(last);
    }
    catch (...) {}   // no memory: the file stays as it was
}

bool SettingsStore::save_if_changed(const RememberedSettings& current)
{
    if (!io_ || read_only_) return false;
    if (current == saved_ && (!refused_ || unread_)) { refused_.reset(); return false; }   // (back to the saved state after a failed write: written, which ends the note)
    if (refused_ && current == *refused_) return false;   // not tried again on every refresh; a later different change tries again
    // the file is read again before every write, and only what was changed in this run goes into it. Before, the whole of
    // this run's settings replaced it, so of two open Players the one that saved last undid the other's changes, and a file a newer
    // version had written since the start was overwritten.
    std::string bytes, detail;
    const IoLock lock(*io_);
    const SettingsIo::ReadResult r = io_->read(bytes, detail);
    if (r == SettingsIo::ReadResult::Failed) {   // there, but not readable: never replaced by settings that were not read from it
        if (!unread_) note_write_failure(detail);   // (unreadable since the start: that note stands already)
        refused_.reset(new RememberedSettings(current));   // saved_ stays: a later try carries every change
        return false;
    }
    unread_ = false;
    RememberedSettings target = current;
    std::vector<std::string> unknown;   // the file's lines this version does not know (none when the file is gone or empty)
    bool damaged = false;
    if (r == SettingsIo::ReadResult::Ok && !blank_text(bytes)) {
        const SettingsLoad late = parse_settings(bytes);
        if (late.state == SettingsLoadState::Newer) {
            read_only_ = true;
            note_newer_file();
            return false;
        }
        // A file damaged since this run read or wrote it whole says less than what this run knows: written whole, as before.
        damaged = late.state == SettingsLoadState::Damaged;
        const bool damaged_since = damaged && good_;
        if (late.has_format) unknown = late.unknown_lines;   // (without its format line the text is not ours: only the copy keeps it)
        else if (damaged_since) unknown = unknown_lines_;
        if (!damaged_since && !(late.settings == saved_)) {
            target = late.settings;
            carry_changed_settings(saved_, current, target);
        }
    }
    const std::string text = serialize_settings(target, unknown);
    // A file larger than the readers accept would be called damaged at the next start and every option lost, so it is
    // not written: the old file stays and the usual "could not be saved" note says why.
    detail.clear();
    const bool too_big = text.size() > kMaximumSettingsFileBytes;
    if (too_big) detail = "The settings would make the file larger than " + std::to_string(kMaximumSettingsFileBytes / 1024) +
        " KB, the most this program reads back, so the file was left unchanged. Removing some channel presets or long names makes room.";
    // a damaged file is replaced only after a copy of it was kept (its channel presets, for example, may be saved by hand).
    bool copied = true;
    if (!too_big && damaged && io_->keeps_copies() && (copied_to_.empty() || copied_bytes_ != bytes)) {   // (not again after a refused write)
        std::string where, why;
        copied = io_->keep_copy(where, why);
        if (copied) { copied_to_ = where; copied_bytes_ = bytes; }
        else detail = "The settings file is damaged and no copy of it could be kept, so it was left unchanged. " + why;
    }
    if (!too_big && copied && io_->write_atomic(text, detail)) {
        if (damaged && !copied_to_.empty()) {
            copy_note_.text = "Your settings file was damaged. It was replaced, and a copy of the damaged file was kept.";
            copy_note_.detail = "The copy: " + copied_to_;
            copied_to_.clear();
            copied_bytes_.clear();
        }
        unknown_lines_ = unknown;
        saved_ = current;
        refused_.reset();
        good_ = true;
        ++writes_;
        return true;
    }
    refused_.reset(new RememberedSettings(current));
    note_write_failure(detail);
    return false;
}

void SettingsStore::note_write_failure(const std::string& detail)
{
    if (write_failed_) return;
    write_failed_ = true;
    note_.text = "Your settings could not be saved, so they are kept only until the program closes.";
    note_.detail = detail.empty() ? std::string("The settings file could not be written.") : detail;
}

} // namespace app
} // namespace midibn
