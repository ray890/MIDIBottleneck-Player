// the fixed song and cases of the FM render-identity checks (fm_port_wav_probe.cpp on Windows, midibn-fm-port-wav-test
// on every platform). A generated song only (no user file): four melodic channels with program changes, controllers and pitch bends, and
// drums on channel 10, about 4 seconds. Each case: sample rate and sound-set settings (from fm_rows(), so a public build has fewer cases).
#pragma once
#include "fm_core.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace synths {
namespace fmport {

struct Event { uint32_t ms; uint8_t bytes[3]; uint8_t len; };
struct Case { std::string name; unsigned rate; std::vector<std::pair<uint16_t, int>> settings; };
const uint32_t kChunk = 441;   // render calls of this many frames at most (cuts engine blocks, as a sound card's callbacks do)

inline uint64_t frame_of(const Event& e, unsigned rate) { return static_cast<uint64_t>(e.ms) * rate / 1000u; }
inline uint64_t total_frames(unsigned rate) { return static_cast<uint64_t>(rate) * 4300u / 1000u; }

inline std::vector<Event> song()
{
    std::vector<Event> v;
    auto add = [&](uint32_t ms, uint8_t a, uint8_t b, uint8_t c, uint8_t len) { Event e; e.ms = ms; e.bytes[0] = a; e.bytes[1] = b; e.bytes[2] = c; e.len = len; v.push_back(e); };
    const uint8_t progs[4] = { 0, 33, 48, 80 };
    for (uint8_t ch = 0; ch < 4; ++ch) {
        add(0, static_cast<uint8_t>(0xC0 | ch), progs[ch], 0, 2);
        add(0, static_cast<uint8_t>(0xB0 | ch), 7, static_cast<uint8_t>(90 + ch * 8), 3);
        add(0, static_cast<uint8_t>(0xB0 | ch), 10, static_cast<uint8_t>(16 + ch * 32), 3);
    }
    for (uint32_t step = 0; step < 32; ++step) {
        const uint32_t t = 10 + step * 125;
        for (uint8_t ch = 0; ch < 4; ++ch) {
            const uint8_t note = static_cast<uint8_t>(48 + ch * 7 + (step * 5 + ch * 3) % 12);
            add(t + ch * 3, static_cast<uint8_t>(0x90 | ch), note, static_cast<uint8_t>(70 + (step * 11) % 50), 3);
            add(t + 110, static_cast<uint8_t>(0x80 | ch), note, 0, 3);
        }
        add(t, 0x99, static_cast<uint8_t>(step % 2 ? 38 : 36), 100, 3);
        add(t + 60, 0x99, 42, 80, 3);
        if (step % 8 == 4) add(t + 20, 0xE1, 0x00, static_cast<uint8_t>(0x40 + step), 3);   // pitch bend up, then back
        if (step % 8 == 6) add(t + 20, 0xE1, 0x00, 0x40, 3);
        if (step == 16) add(t, 0xC2, 19, 0, 2);
        if (step % 4 == 0) add(t + 5, 0xB3, 1, static_cast<uint8_t>(step * 3), 3);   // modulation
    }
    // stable order by time (the generator adds a few out of order)
    for (size_t i = 1; i < v.size(); ++i)
        for (size_t j = i; j > 0 && v[j - 1].ms > v[j].ms; --j) std::swap(v[j - 1], v[j]);
    return v;
}

// rate x (each General MIDI sound set, mode GM) and rate x (each "GM off" sound set). The mode row 0x0C00's default is General MIDI.
inline std::vector<Case> cases()
{
    std::vector<Case> out;
    const std::vector<FmRow>& rows = fm_rows();
    const FmRow* mode = nullptr; const FmRow* gm = nullptr; const FmRow* part = nullptr;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].id == 0x0C00) mode = &rows[i];
        if (rows[i].id == 0x0C04) gm = &rows[i];
        if (rows[i].id == kFmPartBank) part = &rows[i];
    }
    const unsigned rates[2] = { 44100u, 48000u };
    for (unsigned r : rates) {
        if (gm && mode)
            for (size_t o = 0; o < gm->opts.size(); ++o)
                out.push_back({ "r" + std::to_string(r) + "-gm" + std::to_string(gm->opts[o].first), r,
                                { { kFmRateHz, static_cast<int>(r) }, { 0x0C00, mode->def }, { 0x0C04, gm->opts[o].first }, { kFmPartBank, part ? part->def : 0 }, { 0x0550, 1 } } });
        std::vector<int> modes;   // the mode row is a list or a tick box (lo..hi)
        if (mode) {
            for (size_t m = 0; m < mode->opts.size(); ++m) modes.push_back(mode->opts[m].first);
            if (mode->opts.empty()) for (int m = mode->lo; m <= mode->hi; ++m) modes.push_back(m);
        }
        if (part && mode)
            for (size_t m = 0; m < modes.size(); ++m) {
                if (modes[m] == mode->def) continue;
                for (size_t o = 0; o < part->opts.size(); ++o)
                    out.push_back({ "r" + std::to_string(r) + "-mode" + std::to_string(modes[m]) + "-part" + std::to_string(part->opts[o].first), r,
                                    { { kFmRateHz, static_cast<int>(r) }, { 0x0C00, modes[m] }, { 0x0C04, gm ? gm->def : 0 }, { kFmPartBank, part->opts[o].first }, { 0x0550, 1 } } });
            }
    }
    return out;
}

} // namespace fmport
} // namespace synths
} // namespace midibn
