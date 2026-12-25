// where a song is hardest and what it is made of there. Reads in place.
//   song_look SONG.mid            totals and the densest windows
//   song_look SONG.mid FROM_S SECONDS   that section: message kinds, notes on the same key at the same moment, loudness, lengths
#include "xsong.h"
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
static int windows(const XSong& s)
{
    std::vector<uint32_t> on, off, cc, bend, other; std::vector<int32_t> hold;
    std::vector<uint32_t> keys(2048);
    size_t track = size_t(-1); uint64_t loose = 0; uint32_t start = 0;
    s.walk([&](size_t k, double us, uint32_t tick, uint8_t st, const uint8_t* d) {
        if (k != track) { track = k; std::fill(keys.begin(), keys.end(), 0); }
        (void)tick; (void)start;
        const size_t ms = static_cast<size_t>(us / 1000);
        if (ms >= on.size()) { const size_t n = ms + 1; on.resize(n); off.resize(n); cc.resize(n); bend.resize(n); other.resize(n); hold.resize(n); }
        const int kind = st >> 4; uint32_t& key = keys[(st & 15) * 128 + (d[0] & 127)];
        if (kind == 9 && d[1]) { ++on[ms]; ++hold[ms]; ++key; }
        else if (kind == 9 || kind == 8) { ++off[ms]; if (key) { --key; --hold[ms]; } else ++loose; }
        else if (kind == 11) ++cc[ms]; else if (kind == 14) ++bend[ms]; else ++other[ms];
        return true;
    });
    const size_t n = on.size(); if (!n) { std::printf("RESULT: ERROR no events\n"); return 2; }
    std::vector<uint64_t> A(n + 1), O(n + 1); std::vector<int64_t> H(n); int64_t h = 0, hp = 0; size_t hat = 0; uint64_t t[5] = {};
    for (size_t i = 0; i < n; ++i) {
        A[i + 1] = A[i] + on[i] + off[i] + cc[i] + bend[i] + other[i]; O[i + 1] = O[i] + on[i];
        t[0] += on[i]; t[1] += off[i]; t[2] += cc[i]; t[3] += bend[i]; t[4] += other[i];
        h += hold[i]; H[i] = h; if (h > hp) { hp = h; hat = i; }
    }
    std::printf("tracks %u, division %u, length %.1f s, messages %llu: starts %llu, releases %llu (%llu without a start), controllers %llu, bends %llu, other %llu\n", s.tracks, s.div, n / 1000.0, A[n], t[0], t[1], loose, t[2], t[3], t[4]);
    std::printf("most notes held at once %lld at %.3f s\n", hp, hat / 1000.0);
    for (int pass = 0; pass < 2; ++pass) for (size_t w : {1, 10, 100, 1000, 10000, 15000}) {
        const std::vector<uint64_t>& P = pass ? O : A; uint64_t best = 0; size_t at = 0;
        for (size_t i = 0; i < n; ++i) { const uint64_t c = P[std::min(n, i + w)] - P[i]; if (c > best) { best = c; at = i; } }
        const size_t e = std::min(n, at + w); int64_t hm = 0; for (size_t i = at; i < e; ++i) hm = std::max(hm, H[i]);
        std::printf("densest %5zu ms by %s: at %.3f s, messages %llu, starts %llu, most held %lld\n", w, pass ? "starts  " : "messages", at / 1000.0, A[e] - A[at], O[e] - O[at], hm);
    }
    // moments in which many notes start: how the load is spread
    uint64_t s10[4] = {}; const uint64_t lim[4] = {1000, 10000, 100000, 1000000};
    for (size_t i = 0; i + 1000 <= n; i += 1000) for (int k = 0; k < 4; ++k) if (O[i + 1000] - O[i] >= lim[k]) ++s10[k];
    std::printf("seconds with at least 1,000 / 10,000 / 100,000 / 1,000,000 starts: %llu / %llu / %llu / %llu\n", s10[0], s10[1], s10[2], s10[3]);
    return 0;
}
static int part(const XSong& s, double from, double len)
{
    std::vector<Ev> v; s.section(from, from + len, v);
    size_t first = 0; while (first < v.size() && v[first].us <= 0 && (v[first].m[0] >> 4) > 9) ++first;
    uint64_t on = 0, off = 0, cc = 0, bend = 0, other = 0, same_tick = 0, same10 = 0, drums = 0, ccsame = 0, ccrep = 0; uint64_t vel[5] = {}, len_[6] = {}; uint64_t paired = 0;
    std::vector<uint32_t> last_tick(2048, UINT32_MAX); std::vector<int64_t> last10(2048, -1); std::vector<std::vector<double>> open(2048);
    std::vector<int> ccv(4096, -1); uint32_t mask = 0;
    for (const Ev& e : v) {
        const int k = e.m[0] >> 4, ch = e.m[0] & 15; const size_t key = size_t(ch) * 128 + (e.m[1] & 127);
        if (k == 9 && e.m[2]) {
            ++on; if (ch == 9) ++drums; mask |= 1u << ch;
            if (last_tick[key] == e.tick) ++same_tick; last_tick[key] = e.tick;
            const int64_t b = int64_t(e.us / 11610); if (last10[key] == b) ++same10; last10[key] = b;
            ++vel[e.m[2] <= 10 ? 0 : e.m[2] <= 40 ? 1 : e.m[2] <= 80 ? 2 : e.m[2] <= 110 ? 3 : 4]; open[key].push_back(e.us);
        } else if (k == 8 || k == 9) {
            ++off; auto& o = open[key]; if (!o.empty()) { const double d = e.us - o.front(); o.erase(o.begin()); ++paired; ++len_[d < 1000 ? 0 : d < 11610 ? 1 : d < 50000 ? 2 : d < 200000 ? 3 : d < 1e6 ? 4 : 5]; }
        } else if (k == 11 || k == 14) {
            k == 11 ? ++cc : ++bend; const size_t c = k == 11 ? key : 2048 + size_t(ch); const int val = k == 11 ? e.m[2] : e.m[2] * 128 + e.m[1];
            if (ccv[c] == val) ++ccsame; ccv[c] = val;
        } else ++other;
    }
    (void)ccrep;
    const double N = on ? double(on) : 1;
    std::printf("section %.3f s + %.1f s: messages %zu, starts %llu (%.0f per s), releases %llu, controllers %llu, bends %llu, other %llu; channels %d; drums %.1f %% of starts\n", from, len, v.size(), on, on / len, off, cc, bend, other, __popcnt(mask), 100 * drums / N);
    std::printf("starts on a key that already started in the same tick %.1f %%, in the same 11.6 ms audio block %.1f %%\n", 100 * same_tick / N, 100 * same10 / N);
    std::printf("loudness of starts (velocity) 1-10 %.1f %%, 11-40 %.1f %%, 41-80 %.1f %%, 81-110 %.1f %%, 111-127 %.1f %%\n", 100 * vel[0] / N, 100 * vel[1] / N, 100 * vel[2] / N, 100 * vel[3] / N, 100 * vel[4] / N);
    const double P = paired ? double(paired) : 1;
    std::printf("length <1 ms %.1f %%, <11.6 ms %.1f %%, <50 ms %.1f %%, <200 ms %.1f %%, <1 s %.1f %%, longer %.1f %%; controllers and bends that change nothing %.1f %%\n", 100 * len_[0] / P, 100 * len_[1] / P, 100 * len_[2] / P, 100 * len_[3] / P, 100 * len_[4] / P, 100 * len_[5] / P, cc + bend ? 100.0 * ccsame / (cc + bend) : 0.0);
    return 0;
}
int main(int argc, char** argv)
{
    if (argc != 2 && argc != 4) { std::printf("RESULT: ERROR usage: song_look SONG.mid [FROM_S SECONDS]\n"); return 2; }
    XSong s; if (!s.open(argv[1])) { std::printf("RESULT: ERROR %s\n", s.error.c_str()); return 2; }
    const int r = argc == 2 ? windows(s) : part(s, std::atof(argv[2]), std::atof(argv[3]));
    if (!r) std::printf("RESULT: MEASURED\n");
    return r;
}
