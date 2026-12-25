// the Sound buffer as a scrub-or-type box in milliseconds with the list of common values (Windows: SynthForm::ms_box),
// for the Sonivox page and the FM page. A change restarts the sound, so a drag applies once, when it ends.
#pragma once
#include "scrub_entry.h"
#include <algorithm>
#include <cctype>
#include <climits>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace gtkui {

// `current` reads the setting in force; `apply` returns false when the sound output did not restart (the same value can then be
// chosen again); `refused` (may be empty) is told why a typed value was not taken. `follow` comes back set: run it at every
// refresh, so a change from outside (Reset all settings) shows in the box.
inline ScrubEntry* ms_box(std::function<int()> current, int lo, int hi, int def, int design_w,
                          std::function<void(const std::string&)> refused, std::function<bool(int)> apply, std::function<void()>& follow,
                          std::vector<std::pair<int, const char*>> names = {})   // values always listed, with a name beside the number
{
    ScrubEntry* se = new ScrubEntry();   // lives as long as the program, as the pages' other per-row state does
    se->init(4);
    set_design_width(se->entry, design_w);
    app::NumericFieldView v;
    v.value = current(); v.minimum = lo; v.maximum = hi; v.increment = 1;
    v.coarse_units = 1; v.coarse_pixels = 2; v.fine_units = 1; v.fine_pixels = 4;
    v.scrub = app::ScrubKind::Queue;
    se->view = v;
    se->mapper = [lo, hi](int64_t start, int64_t px) {
        return static_cast<int64_t>(app::log_scrub_value(static_cast<int>(start), px, lo, hi));
    };
    std::shared_ptr<int> seen = std::make_shared<int>(current());   // the setting as last read
    std::shared_ptr<bool> failed = std::make_shared<bool>(false);
    auto run = [current, apply, seen, failed](int64_t ms) {
        if (!*failed && static_cast<int>(ms) == current()) return;   // a drag that came back restarts nothing
        *failed = !apply(static_cast<int>(ms));
        *seen = current();
    };
    se->commit = [se, run](int64_t nv) {
        se->view.value = nv;
        se->show_value();
        if (!se->scrubbing) run(nv);
    };
    se->drag_end = [se, run] { run(se->view.value); };
    se->to_text = [](int64_t ms) { return std::to_string(ms) + " ms"; };
    se->from_text = [lo, hi, refused](const std::string& text, int64_t& ms) {   // "40" or "40 ms"
        std::string a;
        for (char c : text) if (c != ' ') a += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (a.size() > 2 && a.compare(a.size() - 2, 2, "ms") == 0) a.resize(a.size() - 2);
        if (a.empty() || a.size() > 6 || a.find_first_not_of("0123456789") != std::string::npos) return false;
        ms = std::stoll(a);
        if (ms >= lo && ms <= hi) return true;
        if (refused) refused("Enter a sound buffer from " + std::to_string(lo) + " ms through " + std::to_string(hi) + " ms.");
        return false;
    };
    attach_common_values(se->entry, [se, lo, hi, def, names] {
        CommonList l;
        l.entries = app::common_values(app::CommonBox::SoundBufferMs, lo, hi, def, se->view.value);
        for (const auto& n : names) {   // a named value is in the list even where the common values have none
            if (n.first < lo || n.first > hi) continue;
            auto it = l.entries.begin();
            while (it != l.entries.end() && it->value < n.first) ++it;
            if (it == l.entries.end() || it->value != n.first) {
                app::CommonEntry e;
                e.value = n.first;
                e.is_default = n.first == def;
                l.entries.insert(it, e);
            }
        }
        for (app::CommonEntry& e : l.entries) {
            std::string name;
            for (const auto& n : names) if (n.first == e.value) name = std::string(", ") + n.second;
            e.label = std::to_string(e.value) + " ms" + name + (e.is_default ? " (default)" : "") + (e.is_current && name.empty() ? " (current)" : "");
        }
        l.selected = app::common_index_of(l.entries, se->view.value);
        return l;
    }, [se](const app::CommonEntry& e) { se->commit(e.value); });
    se->show_value();
    follow = [se, current, seen, failed] {
        const int now = current();
        if (now == *seen || se->typing || se->scrubbing) return;
        se->view.value = now;
        se->show_value();
        *seen = now;
        *failed = false;
    };
    return se;
}

} // namespace gtkui
} // namespace midibn
