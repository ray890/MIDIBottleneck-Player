// (Trial 20): the master-volume ramp of SonivoxSynth::apply_gain in whole numbers, for the Windows 9x builds.
// A 386 without a maths chip emulates every floating-point instruction (hundreds of cycles each); the float ramp does about six per
// sample, which such a PC cannot afford. It only runs with the output limiter OFF and a volume other than 100 % (the limiter is on by
// default; with it on Sonivox applies the volume in whole numbers already). Result: within 1 of the float ramp on every sample
// (rounding of the last bit; measured by tests/sv_int_gain_test.cpp), an inaudible difference of at most -90 dB.
#pragma once
#include <cstddef>
#include <cstdint>

// from_q16 / to_q16: the gains at the start and end of the ramp in 1/65536 (65536 = 100 %, at least 0). Frame k (0-based) uses
// from + (to - from) * (k + 1) / frames, as the float ramp does, kept exact with a remainder instead of a division per frame.
inline void sv_int_gain_ramp(int16_t* out, size_t frames, size_t channels, int32_t from_q16, int32_t to_q16)
{
    if (frames == 0) return;
    const int64_t d = static_cast<int64_t>(to_q16) - from_q16;
    const int64_t n = static_cast<int64_t>(frames);
    int64_t q = d / n, r = d % n;   // r has the sign of d
    if (r < 0) { q -= 1; r += n; }  // floor division: d = q * n + r, 0 <= r < n
    int64_t g = from_q16, acc = 0;
    for (size_t f = 0; f < frames; ++f) {
        g += q; acc += r;
        if (acc >= n) { g += 1; acc -= n; }
        for (size_t c = 0; c < channels; ++c) {
            const int32_t s = out[f * channels + c];
            const int64_t m = static_cast<int64_t>(s < 0 ? -s : s) * g;   // rounded half away from zero, as the float version
            int64_t v = (m + 0x8000) >> 16;
            if (s < 0) v = -v;
            out[f * channels + c] = static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        }
    }
}
