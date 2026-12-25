// the Windows output's own offline render (FmWinOutput's self-test engine, no sound card), hashed per case.
// Recorded before the FM core moved to v2/synths/fm-common (fms1-1205.md) and again after: the hashes must be equal. The same song and
// cases as midibn-fm-port-wav-test (fm_port_cases.h), so that test's values (FmCore::offline_render, every platform) can be compared too.
#include "fm_win_output.h"
#include "fm_port_cases.h"
#include "midibn/sha256.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace midibn {
namespace synths {
struct FmOfflineProbe {
    // "" = no result ("open failed" stood where the hash belongs with exit 0, so two broken builds compared equal)
    static std::string run(FmWinOutput& o, const fmport::Case& c, size_t& bytes)
    {
        for (size_t i = 0; i < c.settings.size(); ++i) o.put_setting(c.settings[i].first, c.settings[i].second);
        for (size_t i = 0; i < c.settings.size(); ++i) if (o.setting(c.settings[i].first) != c.settings[i].second) return std::string();   
        if (!o.test_open()) return std::string();
        o.test_queued_ = 0;   // the self-test's virtual clock: nothing depends on the PC's speed
        const std::vector<fmport::Event> ev = fmport::song();
        std::vector<int16_t> pcm;
        uint64_t at = 0;
        size_t k = 0;
        const uint64_t total = fmport::total_frames(c.rate);
        while (at < total) {
            while (k < ev.size() && fmport::frame_of(ev[k], c.rate) <= at) { o.deliver(ev[k].bytes, ev[k].len); ++k; }
            uint64_t next = k < ev.size() ? fmport::frame_of(ev[k], c.rate) : total;
            if (next > total) next = total;
            uint32_t n = static_cast<uint32_t>(next - at);
            if (n > fmport::kChunk) n = fmport::kChunk;
            const size_t base = pcm.size();
            pcm.resize(base + 2u * n);
            o.render(pcm.data() + base, n);
            at += n;
        }
        o.test_close();
        bytes = pcm.size() * 2u;
        if (std::all_of(pcm.begin(), pcm.end(), [](int16_t v) { return v == 0; })) return std::string();   // silence hashes the same in every build
        Sha256 h;
        h.update(pcm.data(), pcm.size() * sizeof(int16_t));
        return h.hex_digest();
    }
};
}
}

int main()
{
    int bad = 0;
    using namespace midibn::synths;
    const std::vector<fmport::Case> cases = fmport::cases();
    for (size_t i = 0; i < cases.size(); ++i) {
        FmWinOutput o;
        size_t bytes = 0;
        const std::string h = FmOfflineProbe::run(o, cases[i], bytes);
        if (h.empty()) { std::printf("%s ERROR not rendered (setting refused, not opened, or silent)\n", cases[i].name.c_str()); bad = 1; continue; }
        std::printf("%s %s %zu\n", cases[i].name.c_str(), h.c_str(), bytes);
    }
    return cases.empty() ? 1 : bad;
}
