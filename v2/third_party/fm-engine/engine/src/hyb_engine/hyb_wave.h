/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_wave.h - the hybrid voice's operator wave shapes: the 8 OPL3 waveforms and a noise
 * source (engine plan, handover/engine-hybrid-plan.md, Part D step 2). Own code; the
 * log-sine / exp step is a copy of kern_sin (fm_kernel.c), itself a copy of fm_sin
 * (fm_math.c, from M-VAVE's mk_sin in dx7math.c, GPL-3.0-only with the linking
 * exception), hence the licence above.
 *
 * Number format: exactly the DX7 kernel's (kern_sin / fm_sin):
 *   phase: 32-bit, one turn = 1 << 24 (bits 24..31 ignored; bits 12..23 used);
 *   gain:  attenuation, 1,024 units per halving (6.02 dB); 0 = loudest, FM_ENV_MAX
 *          (16,384) = 16 halvings, used modulo 2^16 as kern_sin (keep it 0..16,384);
 *   out:   about +-2^26 at gain 0; a negative value is -(r + 1) * 8192, as kern_sin.
 * Shape 0 (sine) returns exactly kern_sin's bits (tests/unit/hyb_engine proves it).
 *
 * The shapes are only changes of the log-sine table index, of the sign and an "output
 * off" choice (OPL3 laws, as in the chip and in the Nuked-OPL3 emulator [MEMORY]):
 *   0 sine; 1 half-sine (second half off); 2 absolute sine; 3 quarter "pulse" sine
 *   (rising quarter, then off, twice per turn); 4 alternating sine (a full sine at double
 *   speed in the first half, second half off); 5 camel (absolute of 4); 6 square (full
 *   level, sign by half); 7 logarithmic saw (attenuation rising linearly by 16 halvings
 *   over each half turn; positive half falls from full, negative half rises to full).
 *   8 noise: white, uniform, from a 32-bit linear congruential generator (state in the
 *   caller), peak about +-2^26 at gain 0; the phase is ignored.
 * "Off" is exactly 0 (the chip's output there is 0 too).
 *
 * RAM code rules (ProgressResume "RAM code rules"): the per-sample helpers are
 * FMX_RAMCODE static inline so a kernel loop inlines them (JieLi clang does not inline
 * across sections); only 32-bit arithmetic; no division; tables read are the engine's
 * FMX_RAMDATA const sine tables. */
#ifndef HYB_WAVE_H
#define HYB_WAVE_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "../fm_engine/fm_math.h"

enum {
    HYB_WAVE_SINE = 0, HYB_WAVE_HALF = 1, HYB_WAVE_ABS = 2, HYB_WAVE_PULSE = 3,
    HYB_WAVE_ALT = 4, HYB_WAVE_CAMEL = 5, HYB_WAVE_SQUARE = 6, HYB_WAVE_LOGSAW = 7,
    HYB_WAVE_NOISE = 8,
    HYB_WAVE_COUNT = 9
};
#define HYB_WAVE_SAMPLES FMX_QINT        /* one quantum: 64 (32 at 22,050 Hz; variable in FMX_RUNTIME_RATE) */

/* The exp step of kern_sin: expval = log value | sign bit 15, plus the gain, modulo 2^16.
   Written in fm_sin_step's cheaper form (12-02, lossless): fm_sin_expoff_tab[i] = 4096 +
   fm_sin_exp_tab[i ^ 0x3FF] (proved by test_fm_math.c), and a negative value
   -(r + 1) x 8192 = (r XOR all ones) << 13, so the sign needs no branch. */
FMX_RAMCODE static inline int32_t hyb_exp(uint32_t expval)
{
    expval &= 0xFFFFu;
    uint32_t sign = 0u - (expval >> 15);              /* all ones when negative, else 0 */
    expval &= 0x7FFFu;
    uint32_t result = (uint32_t)fm_sin_expoff_tab[expval & 0x3FFu] >> (expval >> 10);
    return (int32_t)((result ^ sign) << 13);
}

/* One sample of shapes 0..7 (any other shape gives 0; noise is hyb_noise_sample).
   The log values come from fm_sin_logfold_tab, the log-sine pre-folded over the quadrants
   with the sign in bit 15 (test_fm_math.c proves it entry by entry): entry phi = log-sine
   of phi | (phi & 0x800) << 4. An index below 0x800 has no sign bit, which gives the
   unsigned shapes (absolute, camel) and the first quarter (pulse) with no mirroring step.
   The full 12-bit table is read always (never the sound-changing smaller table of
   FMX_LOSSY_SINE_BITS), so these shapes are the same in every build. Before 12-02 the
   shapes folded the phase and set the sign themselves (same values; test_hyb_wave.c
   compares every shape against that earlier form). */
FMX_RAMCODE static inline int32_t hyb_wave_sample(int32_t phase, int32_t gain, uint32_t shape)
{
    uint32_t ph = (uint32_t)phase;
    uint32_t phi = (ph >> 12) & 0xFFFu;
    uint32_t e;                                       /* log value | sign bit 15 */
    switch (shape) {
    case HYB_WAVE_SINE:
        e = (uint32_t)fm_sin_logfold_tab[phi]; break;
    case HYB_WAVE_HALF:
        if (phi & 0x800u) return 0;
        e = (uint32_t)fm_sin_logfold_tab[phi]; break;
    case HYB_WAVE_ABS:
        e = (uint32_t)fm_sin_logfold_tab[phi & 0x7FFu]; break;
    case HYB_WAVE_PULSE:
        if (phi & 0x400u) return 0;
        e = (uint32_t)fm_sin_logfold_tab[phi & 0x3FFu]; break;
    case HYB_WAVE_ALT:                                /* double speed, full resolution */
        if (phi & 0x800u) return 0;
        e = (uint32_t)fm_sin_logfold_tab[(ph >> 11) & 0xFFFu]; break;
    case HYB_WAVE_CAMEL:
        if (phi & 0x800u) return 0;
        e = (uint32_t)fm_sin_logfold_tab[(ph >> 11) & 0x7FFu]; break;
    case HYB_WAVE_SQUARE:
        e = (phi & 0x800u) << 4; break;
    case HYB_WAVE_LOGSAW: {
        uint32_t h = phi & 0x800u;
        uint32_t s = (phi & 0x7FFu) ^ ((0u - (h >> 11)) & 0x7FFu);
        e = (s << 3) | (h << 4);                      /* 2,048 steps x 8 = 16 halvings */
        break;
    }
    default:
        return 0;
    }
    return hyb_exp(e + (uint32_t)gain);
}

/* One noise sample: uniform in about +-2^26 at gain 0, scaled by the attenuation gain
   (same law as the sine: 1,024 units per halving). seed: the generator state, any value. */
FMX_RAMCODE static inline int32_t hyb_noise_sample(uint32_t *seed, int32_t gain)
{
    uint32_t s = *seed * 1664525u + 1013904223u;      /* full period 2^32 */
    *seed = s;
    int32_t r = (int32_t)(s >> 18) - 8192;            /* top 14 bits: -8192 .. 8191 */
    uint32_t g = (uint32_t)gain & 0x7FFFu;
    uint32_t amp = (4096u + (uint32_t)fm_sin_exp_tab[(g & 0x3FFu) ^ 0x3FFu]) >> (g >> 10);
    return r * (int32_t)amp;                          /* |r x amp| < 2^26: 32-bit product */
}

/* One quantum of one operator: out[i] = shape(phase + mod[i]), the phase advancing by freq
   per sample, the attenuation ramping linearly from gain1 towards gain2 as the DX7 kernel
   does (step (gain2 - gain1 + 32) >> 6, added before each sample). mod: 64 modulation
   samples (zeros for none). seed: noise state (used by HYB_WAVE_NOISE only). Returns the
   phase after the quantum. Shapes above 8 play as sine (a zero-fill loop could become a
   memset call, not allowed in RAM code). */
FMX_RAMCODE uint32_t hyb_wave_64(int32_t *out, const int32_t *mod, uint32_t phase, uint32_t freq,
                                 int32_t gain1, int32_t gain2, uint32_t shape,
                                 uint32_t *seed); /* ctx: AUDIO */

#endif /* HYB_WAVE_H */
