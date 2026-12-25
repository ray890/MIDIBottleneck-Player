// a song's messages between two places, read in place (from held_back_tests.cpp). Needs Ev { double us; uint8_t m[3]; uint8_t n; } before it.
static uint32_t be(const std::vector<uint8_t>& b, size_t p, int n) { uint32_t r = 0; for (int i = 0; i < n; ++i) r = r << 8 | (p + i < b.size() ? b[p + i] : 0); return r; }
static bool section(const char* path, double from, double to, std::vector<Ev>& out)
{
    std::ifstream f(path, std::ios::binary);
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 22 || std::memcmp(b.data(), "MThd", 4) != 0) return false;
    struct T { uint32_t tick; uint8_t m[3], n; uint32_t tempo; };
    std::vector<T> all;
    const uint32_t div = be(b, 12, 2);
    for (size_t p = 8 + be(b, 4, 4); p + 8 <= b.size();) {
        const size_t e = std::min(b.size(), p + 8 + be(b, p + 4, 4));
        size_t q = p + 8;
        auto var = [&] { uint32_t r = 0; while (q < e) { const uint8_t c = b[q++]; r = r << 7 | (c & 127); if (!(c & 128)) break; } return r; };
        uint32_t t = 0; uint8_t st = 0;
        if (std::memcmp(&b[p], "MTrk", 4) == 0) while (q < e) {
            t += var();
            uint8_t c = b[q];
            if (c & 128) { ++q; if (c < 240) st = c; } else c = st;
            if (c == 255) { const uint8_t ty = b[q++]; const uint32_t n = var(); if (ty == 81) all.push_back({t, {0, 0, 0}, 0, be(b, q, 3)}); q += n; if (ty == 47) break; }
            else if (c >= 240) { const uint32_t n = var(); q += n; }
            else { const int n = (c >> 4) == 12 || (c >> 4) == 13 ? 1 : 2; all.push_back({t, {c, b[q], static_cast<uint8_t>(n == 2 ? b[q + 1] : 0)}, static_cast<uint8_t>(n + 1), 0}); q += n; }
        }
        p = e;
    }
    std::stable_sort(all.begin(), all.end(), [](const T& x, const T& y) { return x.tick < y.tick; });
    double us = 0, tempo = 500000; uint32_t last = 0;
    for (const T& x : all) {
        us += (x.tick - last) * tempo / div; last = x.tick;
        if (!x.n) { tempo = x.tempo; continue; }
        if (us >= to * 1e6) break;
        const bool note = (x.m[0] >> 5) == 4;
        if (us < from * 1e6 && note) continue;
        out.push_back({std::max(0.0, us - from * 1e6), {x.m[0], x.m[1], x.m[2]}, x.n});
    }
    return !out.empty();
}
