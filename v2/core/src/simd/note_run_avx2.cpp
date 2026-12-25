// AVX2 note-run kernels (see note_run.h). This file alone is compiled with /arch:AVX2 (MSVC) or -mavx2 (GCC/Clang)
// and only in the 64-bit x86 builds; nothing here may be called unless avx2_supported().
// WARNING: this file is the only one compiled with AVX2. It must not emit any inline function, template
// instantiation or default member initialiser that other files also use (for example from note_run.h's structs with
// default member values): the linker keeps one copy of such code and may keep this AVX2 one, which then runs on CPUs
// without AVX2. Use only file-local functions (anonymous namespace) and memcpy as an intrinsic.
#include "note_run.h"

#include <cstring>
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace midibn::simd {
namespace {

inline uint32_t lowest_set(uint32_t x)   // x != 0
{
#if defined(_MSC_VER)
    unsigned long i;
    _BitScanForward(&i, x);
    return static_cast<uint32_t>(i);
#else
    return static_cast<uint32_t>(__builtin_ctz(x));
#endif
}

inline uint32_t high_bits(const uint8_t* p)
{
    return static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p))));
}

// An event begins at most 25 bytes into a 32-byte block, so its 7 bytes at most (4 + 1 + 2) lie inside the block.
constexpr uint32_t kLastStart = 32 - 7;

// One event of a run at offset `o` of the block `b` (high-bit mask `m`); false when it is not a note event.
// Sets `status`, the data offset `d` and the delta length `dl`.
inline bool note_event(const uint8_t* b, uint32_t m, uint32_t o, uint8_t running, uint8_t& status, uint32_t& d,
    uint32_t& dl)
{
    dl = lowest_set(~(m >> o)) + 1;   // the delta's bytes: up to and including the first byte below 0x80
    if (dl > 4) return false;         // the strict reading refuses (or a longer number): the scalar code decides
    const uint32_t s = o + dl;
    const uint32_t explicitStatus = (m >> s) & 1;
    status = explicitStatus ? b[s] : running;
    if ((status & 0xE0) != 0x80) return false;   // only 8n and 9n (running: also refuses 0 and other statuses)
    d = s + explicitStatus;
    return ((m >> d) & 3) == 0;                  // both data bytes below 0x80
}

} // namespace

size_t scan_note_run_avx2(const uint8_t* p, size_t size, uint8_t& running, int64_t max_events,
    NoteScanTotals& totals, uint8_t* lanes, int64_t* note_lanes)
{
    size_t pos = 0;
    int64_t n = 0, noteOns = 0, newLanes = 0;
    uint8_t run = running;
    bool going = true;
    while (going && n < max_events && size - pos >= 32) {
        const uint8_t* b = p + pos;
        const uint32_t m = high_bits(b);
        uint32_t o = 0;
        while (o <= kLastStart) {
            if (n >= max_events) { going = false; break; }
            uint8_t status;
            uint32_t d, dl;
            if (!note_event(b, m, o, run, status, d, dl)) { going = false; break; }
            const uint32_t on = (status >> 4 == 0x9) & (b[d + 1] != 0);
            noteOns += on;
            if (on) {
                const int channel = status & 0x0F;
                if (!lanes[channel]) { lanes[channel] = 1; ++newLanes; ++note_lanes[channel]; }
            }
            run = status;
            o = d + 2;
            ++n;
        }
        pos += o;
    }
    running = run;
    totals.events += n;
    totals.note_ons += noteOns;
    totals.lanes += newLanes;
    return pos;
}

size_t parse_note_run_avx2(const uint8_t* p, size_t size, uint8_t& running, size_t max_events,
    NoteRunEvent* out, size_t& produced)
{
    size_t pos = 0, n = 0;
    uint8_t run = running;
    bool going = true;
    while (going && n < max_events && size - pos >= 32) {
        const uint8_t* b = p + pos;
        const uint32_t m = high_bits(b);
        uint32_t o = 0;
        while (o <= kLastStart) {
            if (n >= max_events) { going = false; break; }
            uint8_t status;
            uint32_t d, dl;
            if (!note_event(b, m, o, run, status, d, dl)) { going = false; break; }
            // The delta's value without a loop: the four bytes from o, high bits cleared, as one 28-bit number,
            // shifted down by the bytes the delta does not use.
            uint32_t raw;
            std::memcpy(&raw, b + o, 4);
            const uint32_t x = raw & 0x7F7F7F7Fu;
            const uint32_t v4 = ((x & 0x7Fu) << 21) | (((x >> 8) & 0x7Fu) << 14) | (((x >> 16) & 0x7Fu) << 7) | (x >> 24);
            out[n].delta = v4 >> (7 * (4 - dl));
            out[n].packed = static_cast<uint32_t>(status) | (static_cast<uint32_t>(b[d]) << 8) |
                (static_cast<uint32_t>(b[d + 1]) << 16);
            run = status;
            o = d + 2;
            ++n;
        }
        pos += o;
    }
    running = run;
    produced = n;
    return pos;
}

} // namespace midibn::simd
