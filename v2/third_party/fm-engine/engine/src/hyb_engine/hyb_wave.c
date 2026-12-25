/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_wave.c - one quantum of one hybrid-voice operator in any of the 9 wave shapes
 * (engine plan Part D step 2; laws in hyb_wave.h). The shape is chosen once per quantum:
 * each case calls the inlined loop with a constant shape, so the compiler builds one loop
 * per shape with no per-sample choice. Not yet called by the firmware (step 4's kernel
 * will use the same inlined helpers). No 64-bit arithmetic, no division, no library call. */
#include "hyb_wave.h"

FMX_RAMCODE static inline uint32_t wave_loop(int32_t *out, const int32_t *mod, uint32_t phase,
                                             uint32_t freq, int32_t g, int32_t dg,
                                             const uint32_t shape)
{
    for (int i = 0; i < HYB_WAVE_SAMPLES; i++) {
        g += dg;
        out[i] = hyb_wave_sample((int32_t)(phase + (uint32_t)mod[i]), g, shape);
        phase += freq;
    }
    return phase;
}

FMX_RAMCODE static inline void noise_loop(int32_t *out, int32_t g, int32_t dg, uint32_t *seed)
{
    uint32_t s = *seed;
    for (int i = 0; i < HYB_WAVE_SAMPLES; i++) {
        g += dg;
        out[i] = hyb_noise_sample(&s, g);
    }
    *seed = s;
}

FMX_RAMCODE uint32_t hyb_wave_64(int32_t *out, const int32_t *mod, uint32_t phase, uint32_t freq,
                                 int32_t gain1, int32_t gain2, uint32_t shape,
                                 uint32_t *seed) /* ctx: AUDIO */
{
    int32_t dg = FMX_QDIV(gain2 - gain1 + (HYB_WAVE_SAMPLES >> 1));
    switch (shape) {
    default:              /* unknown shapes play as sine: no zero-fill loop, which the
                             compiler may turn into a memset call (not allowed in RAM code) */
    case HYB_WAVE_SINE:   return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_SINE);
    case HYB_WAVE_HALF:   return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_HALF);
    case HYB_WAVE_ABS:    return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_ABS);
    case HYB_WAVE_PULSE:  return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_PULSE);
    case HYB_WAVE_ALT:    return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_ALT);
    case HYB_WAVE_CAMEL:  return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_CAMEL);
    case HYB_WAVE_SQUARE: return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_SQUARE);
    case HYB_WAVE_LOGSAW: return wave_loop(out, mod, phase, freq, gain1, dg, HYB_WAVE_LOGSAW);
    case HYB_WAVE_NOISE:
        noise_loop(out, gain1, dg, seed);
        return phase + freq * (uint32_t)HYB_WAVE_SAMPLES;
    }
}
