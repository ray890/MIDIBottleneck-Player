// midibn-fm-limiter-test: the FM synth's limiter (setting 0x0804) on the sound handed out, without a sound card: the same
// rule as the engine's own limiter, sound below the ceiling untouched, loud sound never cut (a Volume above 100 % too), no leftover
// after a new start or another sample rate, and the box switched during a loud chord. "--fail": one wrong expectation on purpose
// (must exit 1). Exit 0 / 1 / 2 (ERROR).
#ifndef FMSYNTH_PC_PROFILE
#define FMSYNTH_PC_PROFILE 1
#endif
#include "fmsynth.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {
void fx_limiter(int32_t* l, int32_t* r, uint32_t n);        // the engine's own for the speaker (fx/fx.h); the package's sound never passes it
void fx_master_init(void);
void fx_limiter_copy(int32_t* l, int32_t* r, uint32_t n);   // the one for the sound handed out
}

typedef std::vector<int32_t> Sound;
static int checks = 0, failed = 0;
static void check(bool ok, const char* what) { ++checks; if (!ok) ++failed; std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); }
static const int32_t kCeil = 7919358;   // -0.5 dB in the 24-bit sound handed out
static const uint32_t kChunk = 441;

static void start(uint32_t rate, int limiter)
{
    if (fmsynth_init(rate) != 0) { std::printf("ERROR: the engine did not start at %u Hz\n", rate); std::exit(2); }
    fmsynth_set(0x0804, -1, limiter);
    if (fmsynth_get(0x0804, -1) != limiter) { std::printf("ERROR: the limiter setting was not taken\n"); std::exit(2); }
}
static void add(Sound& s, int chunks, int percent)
{
    int32_t b[kChunk * 2];
    for (int i = 0; i < chunks; ++i) { fmsynth_render_s32_gain(b, kChunk, 65536u * static_cast<uint32_t>(percent) / 100u); s.insert(s.end(), b, b + kChunk * 2); }
}
static void notes(int channels, int velocity)
{
    if (channels == 0) { fmsynth_event(0xB0, 7, 127, 0); fmsynth_event(0x90, 60, static_cast<uint8_t>(velocity), 0); }   // one note
    for (int c = 0; c < channels; ++c) {
        fmsynth_event(static_cast<uint8_t>(0xB0 | c), 7, 127, 0);
        for (int k = 0; k < 6; ++k) fmsynth_event(static_cast<uint8_t>(0x90 | c), static_cast<uint8_t>(48 + 4 * k + c), static_cast<uint8_t>(velocity), 0);
    }
}
// one fresh start, 100 pieces of 441 frames; the limiter box is set to `then` before piece 50 (-1: left)
static Sound play(uint32_t rate, int limiter, int channels, int velocity, int percent, int then = -1)
{
    Sound s;
    start(rate, limiter);
    notes(channels, velocity);
    add(s, 50, percent);
    if (then >= 0) fmsynth_set(0x0804, -1, then);
    add(s, 50, percent);
    fmsynth_shutdown();
    return s;
}
static int32_t peak(const Sound& s) { int32_t p = 0; for (int32_t v : s) if (std::abs(v) > p) p = std::abs(v); return p; }
static size_t first_difference(const Sound& a, const Sound& b, size_t from) { while (from < a.size() && a[from] == b[from]) ++from; return from; }

int main(int argc, char** argv)
{
    const bool wrong = argc > 1 && !std::strcmp(argv[1], "--fail");
    if (argc > 1 && !wrong) { std::printf("ERROR: unknown argument %s\n", argv[1]); return 2; }

    for (uint32_t rate : { 11025u, 44100u, 96000u }) {   // the rule itself: loud and quiet stretches of noise through both
        start(rate, 1);
        { Sound s; add(s, 2, 100); }
        fx_master_init();
        uint32_t seed = 12345u; bool same = true; long lowered = 0;
        for (int q = 0; q < 20000; ++q) {
            int32_t l[64], r[64], l2[64], r2[64], in[64];
            const int shift = (q / 2500) % 5;   // up to 8 times full scale, then quieter (the last 1.6 s at 96,000 Hz: long enough to come to rest)
            for (int i = 0; i < 64; ++i) {
                seed = seed * 1664525u + 1013904223u; l[i] = l2[i] = in[i] = static_cast<int32_t>(seed) >> (4 + shift);
                seed = seed * 1664525u + 1013904223u; r[i] = r2[i] = static_cast<int32_t>(seed) >> (4 + shift);
            }
            fx_limiter(l, r, 64); fx_limiter_copy(l2, r2, 64);
            same = same && !std::memcmp(l, l2, sizeof l) && !std::memcmp(r, r2, sizeof r);
            if (std::memcmp(l2, in, sizeof in)) ++lowered;
        }
        std::printf("   %u Hz: %ld of 20000 pieces turned down\n", rate, lowered);
        check(lowered > 0 && lowered < 20000, "(both at work and at rest)");
        check(same, "the same rule as the engine's own limiter, sample for sample");
        fmsynth_shutdown();
    }

    for (int percent : { 50, 100, 200 }) {
        const Sound on = play(44100, 1, 0, 40, percent), off = play(44100, 0, 0, 40, percent);
        std::printf("   quiet, Volume %d %%: highest %d of 8388607\n", percent, peak(on));
        check(peak(off) > 0 && peak(off) < kCeil && on == off, "a sound below the ceiling: the same with the box on and off");
    }
    for (int percent : { 100, 150, 200 }) {
        const Sound on = play(44100, 1, 8, 127, percent), off = play(44100, 0, 8, 127, percent);
        std::printf("   loud chord, Volume %d %%: highest %d with the limiter, %d without\n", percent, peak(on), peak(off));
        check(peak(off) >= 8388607, "a loud chord with the box off: cut at full scale");
        check(peak(on) <= kCeil && peak(on) > kCeil / 2, "a loud chord with the box on: never above the ceiling, never cut");
    }
    if (wrong) check(peak(play(44100, 0, 8, 127, 100)) <= kCeil, "--fail: a wrong expectation on purpose");

    for (uint32_t rate : { 44100u, 22050u }) {   // stopped while turning down, then a quiet sound
        const Sound fresh = play(rate, 1, 1, 30, 100);
        start(44100, 1); notes(8, 127); { Sound s; add(s, 10, 200); check(peak(s) > kCeil / 2, "(turning a loud chord down)"); } fmsynth_shutdown();
        check(play(rate, 1, 1, 30, 100) == fresh, rate == 44100u ? "a new start while it was turning down: nothing left over" : "another sample rate while it was turning down: nothing left over");
    }

    const Sound on = play(44100, 1, 8, 127, 100), off = play(44100, 0, 8, 127, 100);
    const size_t at = 50u * kChunk * 2u, late = at + 2u * 256u;   // the setting is taken at one of the next blocks' starts
    const Sound to_off = play(44100, 1, 8, 127, 100, 0), to_on = play(44100, 0, 8, 127, 100, 1);
    size_t f = first_difference(to_off, on, 0);
    check(f >= at && f < late && first_difference(to_off, off, f) == off.size(), "switched off in a loud chord: at once exactly the sound without it");
    f = first_difference(to_on, off, 0);
    bool below = f >= at && f < late;
    for (size_t i = f; i < off.size(); ++i) below = below && std::abs(to_on[i]) <= kCeil && std::abs(to_on[i]) <= std::abs(off[i]) + 1 && (to_on[i] ^ off[i]) >= (std::abs(to_on[i]) <= 1 ? INT32_MIN : 0);
    check(below, "switched on in a loud chord: every sample from there only turned down, never above the ceiling");
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
