// reads very large songs in place (the file is mapped read-only, never copied): counts per millisecond of the whole song,
// and the messages of one section, without a list of every event. Windows only (file mapping).
#pragma once
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct Ev { double us; uint32_t tick; uint8_t m[3]; uint8_t n; };

class XSong {
public:
    std::string error; uint32_t div = 0, tracks = 0; uint64_t bytes = 0;
    ~XSong() { if (b_) UnmapViewOfFile(b_); if (m_) CloseHandle(m_); if (f_ != INVALID_HANDLE_VALUE) CloseHandle(f_); }
    bool open(const char* path)
    {
        f_ = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (f_ == INVALID_HANDLE_VALUE) return fail("no such file");
        LARGE_INTEGER s; GetFileSizeEx(f_, &s); bytes = static_cast<uint64_t>(s.QuadPart);
        if (bytes < 22) return fail("too short");
        m_ = CreateFileMappingA(f_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        b_ = m_ ? static_cast<const uint8_t*>(MapViewOfFile(m_, FILE_MAP_READ, 0, 0, 0)) : nullptr;
        if (!b_) return fail("cannot map the file");
        if (std::memcmp(b_, "MThd", 4) != 0) return fail("no MThd");
        div = be(12, 2); if (!div || (div & 0x8000)) return fail("time division not supported");
        for (uint64_t p = 8 + be(4, 4); p + 8 <= bytes;) {
            const uint64_t e = std::min<uint64_t>(bytes, p + 8 + be(p + 4, 4));
            if (std::memcmp(b_ + p, "MTrk", 4) == 0) t_.push_back({p + 8, e});
            p = e;
        }
        tracks = static_cast<uint32_t>(t_.size());
        std::map<uint32_t, uint32_t> tempo; tempo[0] = 500000;
        for (const T& t : t_) raw(t, [&](uint32_t tick, uint8_t st, const uint8_t* d) { if (st == 0) tempo[tick] = (uint32_t(d[0]) << 16) | (d[1] << 8) | d[2]; return true; });
        double us = 0; uint32_t last = 0, cur = 500000;
        for (auto& x : tempo) { us += double(x.first - last) * cur / div; last = x.first; cur = x.second; tm_.push_back({x.first, us, double(cur) / div}); }
        return true;
    }
    // f(track, us, tick, status, data) for every channel message; false ends that track
    template <class F> void walk(F f) const
    {
        for (size_t k = 0; k < t_.size(); ++k) {
            size_t i = 0;
            raw(t_[k], [&](uint32_t tick, uint8_t st, const uint8_t* d) {
                if (st == 0) return true;
                while (i + 1 < tm_.size() && tm_[i + 1].tick <= tick) ++i;
                return f(k, tm_[i].us + (tick - tm_[i].tick) * tm_[i].per, tick, st, d);
            });
        }
    }
    // state messages before from_s (last of each kind, in the song's order) at time 0, then the messages up to to_s, times from from_s
    void section(double from_s, double to_s, std::vector<Ev>& out) const
    {
        const double a = from_s * 1e6, z = to_s * 1e6;
        std::map<uint32_t, Ev> state;
        std::vector<Ev> v;
        walk([&](size_t, double us, uint32_t tick, uint8_t st, const uint8_t* d) {
            if (us >= z) return false;
            const int k = st >> 4; const uint8_t n = k == 12 || k == 13 ? 2 : 3;
            const Ev e{us - a, tick, {st, d[0], static_cast<uint8_t>(n == 3 ? d[1] : 0)}, n};
            if (us >= a) v.push_back(e);
            else if (k > 10 && k != 13) { Ev& s = state[(uint32_t(st) << 8) | (k == 11 ? d[0] : 0)]; if (!s.n || tick >= s.tick) { s = e; s.us = 0; } }
            return true;
        });
        std::stable_sort(v.begin(), v.end(), [](const Ev& x, const Ev& y) { return x.tick < y.tick; });
        out.clear(); out.reserve(v.size() + state.size());
        for (auto& s : state) out.push_back(s.second);
        out.insert(out.end(), v.begin(), v.end());
    }
private:
    struct T { uint64_t p, e; }; struct M { uint32_t tick; double us, per; };
    bool fail(const char* m) { error = m; return false; }
    uint32_t be(uint64_t p, int n) const { uint32_t r = 0; for (int i = 0; i < n; ++i) r = r << 8 | (p + i < bytes ? b_[p + i] : 0); return r; }
    template <class F> void raw(const T& t, F f) const   // f(tick, 0 = tempo or status, data)
    {
        uint64_t q = t.p; const uint64_t e = t.e; uint32_t tick = 0; uint8_t run = 0;
        auto var = [&] { uint32_t r = 0; while (q < e) { const uint8_t c = b_[q++]; r = r << 7 | (c & 127); if (!(c & 128)) break; } return r; };
        while (q < e) {
            tick += var(); if (q >= e) break;
            uint8_t c = b_[q];
            if (c & 128) { ++q; if (c < 240) run = c; } else c = run;
            if (c == 255) { if (q >= e) break; const uint8_t ty = b_[q++]; const uint32_t n = var(); if (ty == 81 && n == 3 && q + 3 <= e) f(tick, uint8_t(0), b_ + q); q += n; if (ty == 47) break; }
            else if (c >= 240) { const uint32_t n = var(); q += n; }
            else if (c < 128) break;
            else { const int n = (c >> 4) == 12 || (c >> 4) == 13 ? 1 : 2; if (q + n > e) break; if (!f(tick, c, b_ + q)) break; q += n; }
        }
    }
    HANDLE f_ = INVALID_HANDLE_VALUE, m_ = nullptr; const uint8_t* b_ = nullptr;
    std::vector<T> t_; std::vector<M> tm_;
};
