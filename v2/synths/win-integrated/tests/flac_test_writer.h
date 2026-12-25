// a small FLAC file writer for tests only (our own generated audio; no encoder library, nothing from the user's files).
// Writes a STREAMINFO block and fixed-size frames with whole CRC-8 / CRC-16 checks, so the decoder's own checks run. Subframe kinds:
//   kVerbatim  raw samples                      (any depth up to 32)
//   kFixed     fixed predictor of order 2, Rice residuals (partition order 0, 5-bit parameters)   (depth up to 24)
//   kMidSide   stereo only: mid and side channels (the side channel has one bit more), each a fixed predictor of order 1   (depth up to 24)
// The frame header leaves the sample rate and depth to STREAMINFO (code 0), so every rate and depth can be written.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace flacw {

enum Kind { kVerbatim = 0, kFixed = 1, kMidSide = 2 };

struct Bits {
    std::vector<uint8_t> b; uint32_t acc = 0; int n = 0;   // acc holds n pending bits (n < 8)
    void put(uint64_t v, int count)
    {
        for (int i = count - 1; i >= 0; --i) {
            acc = (acc << 1) | static_cast<uint32_t>((v >> i) & 1); ++n;
            if (n == 8) { b.push_back(static_cast<uint8_t>(acc)); acc = 0; n = 0; }
        }
    }
    void align() { while (n) put(0, 1); }
};

inline uint8_t crc8(const uint8_t* p, size_t len)
{
    uint8_t c = 0;
    for (size_t i = 0; i < len; ++i) { c ^= p[i]; for (int k = 0; k < 8; ++k) c = static_cast<uint8_t>((c & 0x80) ? (c << 1) ^ 0x07 : c << 1); }
    return c;
}
inline uint16_t crc16(const uint8_t* p, size_t len)
{
    uint16_t c = 0;
    for (size_t i = 0; i < len; ++i) { c ^= static_cast<uint16_t>(p[i] << 8); for (int k = 0; k < 8; ++k) c = static_cast<uint16_t>((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1); }
    return c;
}

// x: one channel's samples (signed, `bits` deep); k: 0 verbatim, 1 or 2 fixed predictor order.
inline void subframe(Bits& w, const std::vector<int64_t>& x, int bits, int order)
{
    w.put(0, 1);
    if (static_cast<size_t>(order) >= x.size()) order = 0;   // a block too short for the predictor's warm-up is written raw
    if (order == 0) { w.put(1, 6); w.put(0, 1); for (int64_t v : x) w.put(static_cast<uint64_t>(v) & ((bits == 64 ? ~0ull : (1ull << bits) - 1)), bits); return; }
    w.put(8 + order, 6); w.put(0, 1);
    for (int i = 0; i < order; ++i) w.put(static_cast<uint64_t>(x[i]) & ((1ull << bits) - 1), bits);   // warm-up
    std::vector<uint64_t> u;
    for (size_t i = order; i < x.size(); ++i) {
        const int64_t pred = order == 1 ? x[i - 1] : 2 * x[i - 1] - x[i - 2];
        const int64_t r = x[i] - pred;
        u.push_back(r >= 0 ? static_cast<uint64_t>(r) << 1 : (static_cast<uint64_t>(-r) << 1) - 1);   // zigzag: what FLAC's Rice code stores
    }
    int best = 0; uint64_t best_bits = ~0ull;
    for (int p = 0; p <= 30; ++p) {
        uint64_t t = 0; for (uint64_t v : u) t += (v >> p) + 1 + p;
        if (t < best_bits) { best_bits = t; best = p; }
    }
    w.put(1, 2); w.put(0, 4); w.put(static_cast<uint64_t>(best), 5);   // method 1 (5-bit parameters), partition order 0
    for (uint64_t v : u) { for (uint64_t q = v >> best; q; --q) w.put(0, 1); w.put(1, 1); w.put(v & ((1ull << best) - 1), best); }
}

inline void utf8_number(Bits& w, uint32_t v)
{
    if (v < 0x80) w.put(v, 8);
    else if (v < 0x800) { w.put(0xC0 | (v >> 6), 8); w.put(0x80 | (v & 63), 8); }
    else { w.put(0xE0 | (v >> 12), 8); w.put(0x80 | ((v >> 6) & 63), 8); w.put(0x80 | (v & 63), 8); }   // frame numbers stay below 65,536
}

// interleaved: frames * channels samples (signed, within `bits`). channels 1 or 2.
inline std::vector<uint8_t> make(int bits, int channels, int rate, const std::vector<int32_t>& interleaved, Kind kind, int block = 1000)
{
    const uint64_t frames = interleaved.size() / channels;
    std::vector<uint8_t> out = {'f', 'L', 'a', 'C', 0x80, 0, 0, 34};
    Bits si;
    si.put(block, 16); si.put(block, 16); si.put(0, 24); si.put(0, 24);
    si.put(static_cast<uint64_t>(rate), 20); si.put(static_cast<uint64_t>(channels - 1), 3); si.put(static_cast<uint64_t>(bits - 1), 5); si.put(frames, 36);
    for (int i = 0; i < 16; ++i) si.put(0, 8);   // MD5 left zero (not checked by the decoder)
    out.insert(out.end(), si.b.begin(), si.b.end());
    uint32_t number = 0;
    for (uint64_t at = 0; at < frames; at += block, ++number) {
        const int n = static_cast<int>(std::min<uint64_t>(block, frames - at));
        Bits h;
        h.put(0xFFF8, 16);                       // sync, fixed block size
        h.put(7, 4); h.put(0, 4);                // block size: 16-bit value follows; sample rate from STREAMINFO
        const bool ms = kind == kMidSide && channels == 2;
        h.put(channels == 1 ? 0 : (ms ? 10 : 1), 4); h.put(0, 3); h.put(0, 1);   // channel assignment; depth from STREAMINFO
        utf8_number(h, number);
        h.put(static_cast<uint64_t>(n - 1), 16);
        h.b.push_back(crc8(h.b.data(), h.b.size()));
        Bits w; w.b = h.b;
        const int order = kind == kVerbatim ? 0 : (ms ? 1 : 2);
        if (ms) {
            std::vector<int64_t> mid(n), side(n);
            for (int i = 0; i < n; ++i) {
                const int64_t l = interleaved[(at + i) * 2], r = interleaved[(at + i) * 2 + 1];
                mid[i] = (l + r) >> 1; side[i] = l - r;
            }
            subframe(w, mid, bits, order); subframe(w, side, bits + 1, order);
        } else {
            for (int c = 0; c < channels; ++c) {
                std::vector<int64_t> x(n);
                for (int i = 0; i < n; ++i) x[i] = interleaved[(at + i) * channels + c];
                subframe(w, x, bits, order);
            }
        }
        w.align();
        const uint16_t c = crc16(w.b.data(), w.b.size());
        w.b.push_back(static_cast<uint8_t>(c >> 8)); w.b.push_back(static_cast<uint8_t>(c));
        out.insert(out.end(), w.b.begin(), w.b.end());
    }
    return out;
}

} // namespace flacw
