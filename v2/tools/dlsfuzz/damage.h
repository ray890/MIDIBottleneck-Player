// (from ../readfuzz/damage.h): the damage. Every case has its own random numbers (from the seed and the case's number), so a case can be made again alone.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
typedef std::vector<uint8_t> Bytes;
static uint64_t g_rng = 1;
static uint32_t rnd(uint32_t n) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return n ? (uint32_t)((g_rng >> 16) % n) : 0; }
static void seed_case(uint64_t seed, uint64_t number)
{
    uint64_t z = (seed + 1) * 0x9E3779B97F4A7C15ull + number * 0xD1B54A32D192ED03ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; z ^= z >> 31;
    g_rng = z ? z : 1;
}
static void put_number(Bytes& d, size_t at, int width, uint64_t v, bool big)
{
    for (int i = 0; i < width && at + i < d.size(); ++i) d[at + i] = (uint8_t)(v >> (8 * (big ? width - 1 - i : i)));
}
static uint64_t extreme(size_t length)
{
    static const uint64_t v[] = { 0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFF8u, 0xFFFFFFFFu, 0x15555556, 0x40000001,
        0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFFFF0ull };
    return rnd(3) ? v[rnd(sizeof v / sizeof v[0])] : rnd(2) ? rnd((uint32_t)length + 100) : length - rnd(40);
}
static const uint32_t kMostBytes = 2u << 20;               // a damaged copy never grows past this
static void insert_at(Bytes& d, size_t at, const uint8_t* p, size_t n) { const Bytes piece(p, p + n); if (d.size() + n < kMostBytes) d.insert(d.begin() + at, piece.begin(), piece.end()); }
static void damage_once(Bytes& d, size_t from, bool big)
{
    if (d.size() < 4) { d.push_back((uint8_t)rnd(256)); return; }
    const uint32_t len = (uint32_t)d.size(), at = from < len && rnd(5) ? (uint32_t)from + rnd(len - (uint32_t)from) : rnd(len), left = len - at;
    switch (rnd(13)) {
    case 0: d[at] ^= (uint8_t)(1u << rnd(8)); break;
    case 1: d[at] = (uint8_t)rnd(256); break;
    case 2: case 3: put_number(d, at, 4, extreme(len), big); break;
    case 4: put_number(d, at, 2, extreme(len), big); break;
    case 5: put_number(d, at, 8, extreme(len), big); break;
    case 6: { const uint32_t m = rnd(left < 400 ? left : 400); if (m) std::memmove(&d[at], &d[rnd(len - m)], m); break; }
    case 7: if (!rnd(6)) d.resize(at + 1); break;                                                                  // cut
    case 8: { uint32_t m = 1 + rnd(left < 64 ? left : 64); if (m > left) m = left; d.erase(d.begin() + at, d.begin() + at + m); break; }   // taken out
    case 9: { const uint32_t m = rnd(left < 3000 ? left : 3000); if (m) insert_at(d, rnd(len), &d[at], m); break; }   // a piece twice
    case 10: {
        Bytes junk(1 + rnd(300)); const bool zero = rnd(2) != 0;
        for (size_t i = 0; i < junk.size(); ++i) junk[i] = zero ? 0 : (uint8_t)rnd(256);
        insert_at(d, rnd(4) ? at : 0, junk.data(), junk.size());
        break;
    }
    default: std::memset(&d[at], rnd(2) ? 0xFF : 0, rnd(left < 16 ? left : 16)); break;
    }
}
static void damage(Bytes& d, size_t from, bool big) { const int hits = 1 + (int)rnd(rnd(4) ? 3 : 40); for (int h = 0; h < hits; ++h) damage_once(d, from, big); }

