// renders MIDI files (the harness fixtures, never the user's files) through the player's offline FM output with a stored Operator
// limit and prints one SHA-256 per render, so two builds (before / after the operator-limit import) can be compared line by line.
// Usage: midibn-fm-oplimit-identity-probe <seconds> <limit,limit,...> <file.mid> [file.mid ...]   ("song" instead of a file = the generated song of fm_port_cases.h)
// Limits are the player's STORED values (0 off, 1..4 = 4..1 operators, 5 = 5 operators). Output: "<file> <case> limit=<n> <sha256>". Channel messages only (SysEx is skipped).
#include "fm_win_output.h"
#include "fm_port_cases.h"
#include "midibn/sha256.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using midibn::synths::fmport::Event;

static bool read_smf(const char* path, std::vector<Event>& out)
{
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::vector<unsigned char> d;
    unsigned char b[4096];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
    std::fclose(f);
    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) return false;
    const unsigned ntrk = (d[10] << 8) | d[11];
    const unsigned div = (d[12] << 8) | d[13];
    if (div == 0 || (div & 0x8000)) return false;
    struct Raw { uint64_t tick; Event e; };
    std::vector<Raw> ev;
    std::vector<std::pair<uint64_t, uint32_t>> tempi;   // tick, microseconds per quarter
    size_t pos = 8 + ((d[4] << 24) | (d[5] << 16) | (d[6] << 8) | d[7]);
    for (unsigned t = 0; t < ntrk && pos + 8 <= d.size(); t++) {
        const size_t len = (d[pos + 4] << 24) | (d[pos + 5] << 16) | (d[pos + 6] << 8) | d[pos + 7];
        size_t p = pos + 8; const size_t end = p + len < d.size() ? p + len : d.size();
        pos = p + len;
        uint64_t tick = 0; unsigned run = 0;
        while (p < end) {
            uint32_t dt = 0; int k = 0;
            while (p < end && k++ < 4) { const unsigned c = d[p++]; dt = (dt << 7) | (c & 0x7F); if (!(c & 0x80)) break; }
            tick += dt;
            if (p >= end) break;
            unsigned st = d[p];
            if (st >= 0x80) { p++; if (st < 0xF0) run = st; } else st = run;
            if (st == 0xFF) {
                const unsigned type = p < end ? d[p++] : 0;
                uint32_t l = 0; k = 0;
                while (p < end && k++ < 4) { const unsigned c = d[p++]; l = (l << 7) | (c & 0x7F); if (!(c & 0x80)) break; }
                if (type == 0x51 && l == 3 && p + 3 <= end) tempi.push_back({ tick, (uint32_t)((d[p] << 16) | (d[p + 1] << 8) | d[p + 2]) });
                p += l;
            } else if (st == 0xF0 || st == 0xF7) {
                uint32_t l = 0; k = 0;
                while (p < end && k++ < 4) { const unsigned c = d[p++]; l = (l << 7) | (c & 0x7F); if (!(c & 0x80)) break; }
                p += l;
            } else if (st >= 0x80) {
                const int need = (st >> 4 == 0xC || st >> 4 == 0xD) ? 1 : 2;
                if (p + need > end) break;
                Raw r; r.tick = tick; r.e.ms = 0; r.e.bytes[0] = (uint8_t)st; r.e.bytes[1] = d[p]; r.e.bytes[2] = need == 2 ? d[p + 1] : 0; r.e.len = (uint8_t)(need + 1);
                p += need; ev.push_back(r);
            } else break;
        }
    }
    // tempo map: sort tempi by tick, convert each event's tick to ms
    for (size_t i = 1; i < tempi.size(); ++i) for (size_t j = i; j > 0 && tempi[j - 1].first > tempi[j].first; --j) std::swap(tempi[j - 1], tempi[j]);
    for (size_t i = 1; i < ev.size(); ++i) for (size_t j = i; j > 0 && ev[j - 1].tick > ev[j].tick; --j) std::swap(ev[j - 1], ev[j]);   // stable
    for (size_t i = 0; i < ev.size(); ++i) {
        double us = 0; uint64_t last = 0; uint32_t tp = 500000;
        for (size_t k = 0; k < tempi.size() && tempi[k].first < ev[i].tick; ++k) { us += double(tempi[k].first - last) * tp / div; last = tempi[k].first; tp = tempi[k].second; }
        us += double(ev[i].tick - last) * tp / div;
        ev[i].e.ms = (uint32_t)(us / 1000.0);
        out.push_back(ev[i].e);
    }
    return !out.empty();
}

namespace midibn {
namespace synths {
struct FmOfflineProbe {
    // "" = no result ("open failed" stood where the hash belongs with exit 0, so two broken builds compared equal)
    static std::string run(FmWinOutput& o, const fmport::Case& c, const std::vector<Event>& ev, uint64_t total, int limit)
    {
        for (size_t i = 0; i < c.settings.size(); ++i) o.put_setting(c.settings[i].first, c.settings[i].second);
        o.put_setting(0x0809, limit);
        if (o.setting(0x0809) != limit) return std::string();   // the limit was not taken: another one would be hashed under its name
        if (!o.test_open()) return std::string();
        o.test_queued_ = 0;
        std::vector<int16_t> pcm;
        uint64_t at = 0; size_t k = 0;
        while (at < total) {
            while (k < ev.size() && fmport::frame_of(ev[k], c.rate) <= at) { o.deliver(ev[k].bytes, ev[k].len); ++k; }
            uint64_t next = k < ev.size() ? fmport::frame_of(ev[k], c.rate) : total;
            if (next > total) next = total;
            uint32_t n = static_cast<uint32_t>(next - at);
            if (n > fmport::kChunk) n = fmport::kChunk;
            if (n == 0) n = 1;
            const size_t base = pcm.size();
            pcm.resize(base + 2u * n);
            o.render(pcm.data() + base, n);
            at += n;
        }
        o.test_close();
        if (std::all_of(pcm.begin(), pcm.end(), [](int16_t v) { return v == 0; })) return std::string();   // silence (or no frame at all) hashes the same in every build
        Sha256 h;
        h.update(pcm.data(), pcm.size() * sizeof(int16_t));
        return h.hex_digest();
    }
};
}
}

int main(int argc, char** argv)
{
    using namespace midibn::synths;
    if (argc < 4) { std::fprintf(stderr, "usage: midibn-fm-oplimit-identity-probe <seconds> <limit,limit,...> <file.mid|song> ...\n"); return 2; }
    char* e = nullptr;
    const long secs_l = std::strtol(argv[1], &e, 10);
    if (*e || secs_l < 1 || secs_l > 36000) { std::fprintf(stderr, "seconds: 1 to 36000\n"); return 2; }
    const unsigned secs = (unsigned)secs_l;
    std::vector<int> limits;
    for (const char* s = argv[2]; *s;) {
        const long v = std::strtol(s, &e, 10);
        if (e == s || (*e && *e != ',') || v < 0 || v > 5) { std::fprintf(stderr, "limits: numbers from 0 to 5 with commas\n"); return 2; }
        limits.push_back((int)v); s = *e ? e + 1 : e;
    }
    if (limits.empty()) { std::fprintf(stderr, "no limit given\n"); return 2; }
    const std::vector<fmport::Case> cases = fmport::cases();
    int bad = 0, shown = 0;
    for (int a = 3; a < argc; ++a) {
        std::vector<Event> ev; uint64_t secs_total = secs;
        if (std::strcmp(argv[a], "song") == 0) ev = fmport::song();
        else if (!read_smf(argv[a], ev)) { std::printf("%s ERROR cannot read\n", argv[a]); bad = 1; continue; }
        for (size_t i = 0; i < cases.size(); ++i) {
            if (cases[i].name.compare(0, 8, "r44100-g") != 0) continue;   // the General MIDI sound sets at 44,100 Hz
            for (size_t l = 0; l < limits.size(); ++l) {
                FmWinOutput o;
                const std::string h = FmOfflineProbe::run(o, cases[i], ev, secs_total * cases[i].rate, limits[l]);
                ++shown;
                if (h.empty()) { std::printf("%s %s limit=%d ERROR not rendered (limit refused, not opened, or silent)\n", argv[a], cases[i].name.c_str(), limits[l]); bad = 1; continue; }
                std::printf("%s %s limit=%d %s\n", argv[a], cases[i].name.c_str(), limits[l], h.c_str());
                std::fflush(stdout);
            }
        }
    }
    if (!shown) { std::printf("ERROR nothing was rendered\n"); bad = 1; }
    return bad;
}
