// The built-in synths' settings file (synth.ini) with two Players open. A save writes every value of this run's
// synths, so before, the Player that saved last undid what the other had changed. SynthSettingsKeeper remembers what this run last
// knew of the file and what its own synths held: a value somebody else changed in the file since, and this run did not, stays theirs.
// With one Player the file is written exactly as before. Ini: the synths' IniFile (items, has, get, set), one copy per platform.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace synths {

template <class Ini> class SynthSettingsKeeper {
public:
    static const size_t kRecentMost = 8;   // the outputs' kMaxRecentBanks

    void read(const Ini& file) { seen_ = file; }          // the file as read at the start
    void loaded(const Ini& file_and_own) { mine_ = file_and_own; }   // the same with the synths' own values put in, right after they were loaded
    void written(const Ini& now) { seen_ = now; mine_ = now; }       // after a successful save (`now` as given to merged, not what it returned:
                                                                     // a value left to the other Player stays known as not this run's)

    // disk: the file as it is now; now: the same with this run's values put in. Returns what to write.
    Ini merged(const Ini& disk, const Ini& now) const
    {
        if (disk.items().empty()) return now;   // gone or emptied: written whole
        Ini out = now;
        std::vector<std::string> done;
        for (const auto& kv : disk.items()) {
            const std::string group = group_of(kv.first);
            if (group.empty()) {
                if (!same(disk, seen_, kv.first) && same(now, mine_, kv.first)) out.set(kv.first, kv.second);
                continue;
            }
            if (std::find(done.begin(), done.end(), group) != done.end()) continue;
            done.push_back(group);
            merge_group(disk, now, group, out);
        }
        // a list the other Player emptied is not in the file at all
        for (const auto& kv : now.items()) {
            const std::string group = group_of(kv.first);
            if (group.empty() || std::find(done.begin(), done.end(), group) != done.end()) continue;
            done.push_back(group);
            if (!members(seen_, group).empty()) merge_group(disk, now, group, out);
        }
        return out;
    }

private:
    typedef std::vector<std::pair<std::string, std::string>> Items;

    // Keys that only mean something together: a numbered list, and the kind of sound bank with its file.
    static std::string group_of(const std::string& key)
    {
        for (const char* part : { ".recent.", ".font." }) {
            const size_t at = key.find(part);
            if (at != std::string::npos) return key.substr(0, at) + part;
        }
        const size_t at = key.find(".bank_");
        if (at != std::string::npos && (key.compare(at, std::string::npos, ".bank_mode") == 0 || key.compare(at, std::string::npos, ".bank_path") == 0))
            return key.substr(0, at) + ".bank_";
        return std::string();
    }
    static bool same(const Ini& a, const Ini& b, const std::string& key) { return a.has(key) == b.has(key) && a.get(key) == b.get(key); }
    static Items members(const Ini& ini, const std::string& group)
    {
        Items list;
        for (const auto& kv : ini.items()) if (group_of(kv.first) == group) list.push_back(kv);
        std::sort(list.begin(), list.end());
        return list;
    }
    void merge_group(const Ini& disk, const Ini& now, const std::string& group, Ini& out) const
    {
        Items theirs = members(disk, group);
        const Items ours = members(now, group), before = members(mine_, group);
        if (theirs == members(seen_, group)) return;   // nobody else changed it
        if (ours != before) {
            if (group.size() < 8 || group.compare(group.size() - 8, 8, ".recent.") != 0) return;   // both changed one choice: the last one stands
            // both opened files: this run's list, then what only the other opened
            auto has = [](const Items& list, const std::string& value) {
                return std::any_of(list.begin(), list.end(), [&](const std::pair<std::string, std::string>& kv) { return kv.second == value; });
            };
            Items both = ours;
            for (const auto& kv : theirs)
                if (both.size() < kRecentMost && !has(ours, kv.second) && !has(before, kv.second)) both.push_back(kv);
            for (size_t i = 0; i < both.size(); ++i) both[i].first = group + std::to_string(i);
            theirs = both;
        }
        out.erase_prefix(group);
        for (const auto& kv : theirs) out.set(kv.first, kv.second);
    }

    Ini seen_, mine_;
};

} // namespace synths
} // namespace midibn
