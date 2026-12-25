/* SPDX-License-Identifier: Apache-2.0 AND GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fm_kernel.c - port of M-VAVE's dx7core.c (firmware/third_party/mvave_dx7/apache/,
 * Apache-2.0, Copyright 2012, 2013 Google Inc., modified for FM1 by M-VAVE, 2026), WP-04-6.
 * The inlined sine kern_sin() is a copy of fm_sin() (fm_math.c, from M-VAVE's mk_sin in
 * dx7math.c, GPL-3.0-only with the linking exception); hence the two licences above.
 *
 * Changes from the original, none of which changes a sample (blueprint 4.3, 4.4, 4.8):
 *   - the sine is inlined into the five loops (speed tier 1): no call per sample;
 *   - the sine reads two pre-combined tables and sets the sign without a branch
 *     (speed-up S1, 2026-11-25, handover/s1.md);
 *   - the single-operator loops compute four samples per round (speed-up S2, 2026-11-25,
 *     handover/s2.md);
 *   - fixed-width types; the phase arithmetic wraps in unsigned arithmetic, as the original;
 *   - the onset argument (blueprint 4.2 FM_COMPAT_ONSET, 4.3 fm_voice_render step 3):
 *     0 gives the original exactly;
 *   - fm_carrier_mask[] added (the output-bus-0 operators of each algorithm).
 * No 64-bit arithmetic here (rule R7): every product is 32-bit.
 * Proven against the original by tests/unit/fm_engine/test_fm_kernel.c. */
#include "fm_kernel.h"
#include "fm_math.h"
#include "fm_sin.h"

enum {
    K_OUT_BUS_ADD = 1 << 2,
#ifndef FMX_RUNTIME_RATE
    K_N = FM_KERNEL_SAMPLES,
#endif
};
/* kLevelThresh (100 units unless FMX_LOSSY_QUIET_DB or the DEVICE TEST row PERF QUIET): quieter than this is skipped */
#define K_LEVEL_THRESH (FM_ENV_MAX - FMX_QUIET_RT)
#ifdef FMX_RUNTIME_RATE
/* the portable package's quantum, set per block; the four-sample loops below then end at K_N4 and a
   one-sample tail loop does the remaining K_N % 4 samples (none in the fixed-rate builds) */
#define K_N FM_KERNEL_SAMPLES
#define K_N4 (K_N & ~3)
#else
#define K_N4 K_N
#endif

FMX_RAMDATA const uint8_t fm_algorithms[32][FM_KERNEL_OPS] = {
    { 0xc1, 0x11, 0x11, 0x14, 0x01, 0x14 }, /* 1 */
    { 0x01, 0x11, 0x11, 0x14, 0xc1, 0x14 }, /* 2 */
    { 0xc1, 0x11, 0x14, 0x01, 0x11, 0x14 }, /* 3 */
    { 0x41, 0x11, 0x94, 0x01, 0x11, 0x14 }, /* 4 */
    { 0xc1, 0x14, 0x01, 0x14, 0x01, 0x14 }, /* 5 */
    { 0x41, 0x94, 0x01, 0x14, 0x01, 0x14 }, /* 6 */
    { 0xc1, 0x11, 0x05, 0x14, 0x01, 0x14 }, /* 7 */
    { 0x01, 0x11, 0xc5, 0x14, 0x01, 0x14 }, /* 8 */
    { 0x01, 0x11, 0x05, 0x14, 0xc1, 0x14 }, /* 9 */
    { 0x01, 0x05, 0x14, 0xc1, 0x11, 0x14 }, /* 10 */
    { 0xc1, 0x05, 0x14, 0x01, 0x11, 0x14 }, /* 11 */
    { 0x01, 0x05, 0x05, 0x14, 0xc1, 0x14 }, /* 12 */
    { 0xc1, 0x05, 0x05, 0x14, 0x01, 0x14 }, /* 13 */
    { 0xc1, 0x05, 0x11, 0x14, 0x01, 0x14 }, /* 14 */
    { 0x01, 0x05, 0x11, 0x14, 0xc1, 0x14 }, /* 15 */
    { 0xc1, 0x11, 0x02, 0x25, 0x05, 0x14 }, /* 16 */
    { 0x01, 0x11, 0x02, 0x25, 0xc5, 0x14 }, /* 17 */
    { 0x01, 0x11, 0x11, 0xc5, 0x05, 0x14 }, /* 18 */
    { 0xc1, 0x14, 0x14, 0x01, 0x11, 0x14 }, /* 19 */
    { 0x01, 0x05, 0x14, 0xc1, 0x14, 0x14 }, /* 20 */
    { 0x01, 0x14, 0x14, 0xc1, 0x14, 0x14 }, /* 21 */
    { 0xc1, 0x14, 0x14, 0x14, 0x01, 0x14 }, /* 22 */
    { 0xc1, 0x14, 0x14, 0x01, 0x14, 0x04 }, /* 23 */
    { 0xc1, 0x14, 0x14, 0x14, 0x04, 0x04 }, /* 24 */
    { 0xc1, 0x14, 0x14, 0x04, 0x04, 0x04 }, /* 25 */
    { 0xc1, 0x05, 0x14, 0x01, 0x14, 0x04 }, /* 26 */
    { 0x01, 0x05, 0x14, 0xc1, 0x14, 0x04 }, /* 27 */
    { 0x04, 0xc1, 0x11, 0x14, 0x01, 0x14 }, /* 28 */
    { 0xc1, 0x14, 0x01, 0x14, 0x04, 0x04 }, /* 29 */
    { 0x04, 0xc1, 0x11, 0x14, 0x04, 0x04 }, /* 30 */
    { 0xc1, 0x14, 0x04, 0x04, 0x04, 0x04 }, /* 31 */
    { 0xc4, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* 32 */
};

/* bit n = operator n has output bus 0 in fm_algorithms (checked by the unit test) */
FMX_RAMDATA const uint8_t fm_carrier_mask[32] = {
    0x28, 0x28, 0x24, 0x24, 0x2A, 0x2A, 0x28, 0x28,   /* 1-8 */
    0x28, 0x24, 0x24, 0x28, 0x28, 0x28, 0x28, 0x20,   /* 9-16 */
    0x20, 0x20, 0x26, 0x34, 0x36, 0x2E, 0x36, 0x3E,   /* 17-24 */
    0x3E, 0x34, 0x34, 0x29, 0x3A, 0x39, 0x3E, 0x3F,   /* 25-32 */
};

/* = fm_sin (fm_math.c) = mk_sin, inlined, every result bit for bit. gain is used modulo
   2^16, as the original's unsigned short parameter.
   Speed-up S1 (handover/s1.md): the quarter-wave fold, the sign bit and the + 4096 are
   pre-combined into fm_sin_logfold_tab and fm_sin_expoff_tab (made by the generator from
   the two original tables, checked exhaustively by test_fm_math.c), and the sign is
   applied without a branch: for a whole number r, -(r + 1) = ~r, so
   -(r + 1) * 8192 = (r ^ 0xFFFFFFFF) << 13 (unsigned, no undefined shift).
   The original form stays as ref_kernel_64 in tests/unit/fm_engine/test_fm_kernel_s1.c.
   Every helper below carries FMX_RAMCODE like its callers: JieLi clang 4.0.1 does not
   inline a function placed in another section (measured 2026-11-21: without it each
   helper stayed a separate .text function and the loops called kern_sin per sample). */
/* The body now lives in fm_sin.h (fm_sin_step), shared with the hybrid kernels. */
#define kern_sin fm_sin_step

FMX_RAMCODE static inline int32_t padd(int32_t phase, int32_t delta)
{
    return (int32_t)((uint32_t)phase + (uint32_t)delta);
}

FMX_RAMCODE static inline int32_t padvance(int32_t phase, int32_t freq)
{
    return (int32_t)((uint32_t)phase + (uint32_t)freq * (uint32_t)K_N);
}

FMX_RAMCODE static inline int32_t dgain_of(int32_t g1, int32_t g2)
{
    return FMX_QDIV(g2 - g1 + (K_N >> 1));
}

/* The attenuation an operator starts its quantum at. gaincur 0 is the "first quantum"
   sentinel: stock fades in from silence; onset starts a carrier at its target and a
   modulator 4,096 (4 octaves, 24 dB) above it. */
FMX_RAMCODE static inline int32_t start_gain(int32_t gaincur, int32_t gain2, uint32_t onset,
                                 uint32_t carrier)
{
    if (gaincur != 0) return gaincur;
    if (!onset) return FM_ENV_MAX - 1;
    if (carrier) return gain2;
    return gain2 + 4096 < FM_ENV_MAX - 1 ? gain2 + 4096 : FM_ENV_MAX - 1;
}

/* algorithm 4 (index 3) with feedback: op 0 -> 1 -> 2 with the loop around all three */
FMX_RAMCODE static void kern_fb4(int32_t *out, fm_op_t *p, int32_t g0cur, int32_t g0dst,
                                 int32_t *fb_buf, int32_t shift, uint32_t onset, uint32_t cmask)
{
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    int32_t ph0 = p[0].phase, ph1 = p[1].phase, ph2 = p[2].phase;
    int32_t g2_1 = FM_ENV_MAX - (p[1].gaindst >> 14);
    int32_t g2_2 = FM_ENV_MAX - (p[2].gaindst >> 14);
    int32_t g1_1 = start_gain(p[1].gaincur, g2_1, onset, cmask & 2u);
    int32_t g1_2 = start_gain(p[2].gaincur, g2_2, onset, cmask & 4u);
    p[1].gaindst = g2_1;
    p[2].gaindst = g2_2;
    int32_t ga = g0cur, gb = g1_1, gc = g1_2;
    int32_t da = dgain_of(g0cur, g0dst), db = dgain_of(g1_1, g2_1), dc = dgain_of(g1_2, g2_2);
    int32_t f0 = p[0].freq, f1 = p[1].freq, f2 = p[2].freq;
    for (int i = 0; i < K_N; i++) {
        int32_t scaled_fb = (y0 + y) >> (shift + 1);
        ga += da;
        y0 = y;
        y = kern_sin(padd(ph0, scaled_fb), ga);
        ph0 = padd(ph0, f0);
        gb += db;
        y = kern_sin(padd(ph1, y), gb);
        ph1 = padd(ph1, f1);
        gc += dc;
        y = kern_sin(padd(ph2, y), gc);
        ph2 = padd(ph2, f2);
        out[i] = y;
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

/* algorithm 6 (index 5) with feedback: op 0 -> 1 with the loop around both */
FMX_RAMCODE static void kern_fb6(int32_t *out, fm_op_t *p, int32_t g0cur, int32_t g0dst,
                                 int32_t *fb_buf, int32_t shift, uint32_t onset, uint32_t cmask)
{
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    int32_t ph0 = p[0].phase, ph1 = p[1].phase;
    int32_t g2_1 = FM_ENV_MAX - (p[1].gaindst >> 14);
    int32_t g1_1 = start_gain(p[1].gaincur, g2_1, onset, cmask & 2u);
    p[1].gaindst = g2_1;
    int32_t ga = g0cur, gb = g1_1;
    int32_t da = dgain_of(g0cur, g0dst), db = dgain_of(g1_1, g2_1);
    int32_t f0 = p[0].freq, f1 = p[1].freq;
    for (int i = 0; i < K_N; i++) {
        int32_t scaled_fb = (y0 + y) >> (shift + 1);
        ga += da;
        y0 = y;
        y = kern_sin(padd(ph0, scaled_fb), ga);
        ph0 = padd(ph0, f0);
        gb += db;
        y = kern_sin(padd(ph1, y), gb);
        ph1 = padd(ph1, f1);
        out[i] = y;
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

/* Speed-up S2 (handover/s2.md): the three single-operator loops below compute four samples
   per round (K_N = 64 is a multiple of 4, so there is no leftover). Each sample is the
   original loop body unchanged, in the same order; only the loop test runs once per four
   samples. Proven by test_fm_kernel_s1.c (bit for bit against the pre-S1 kernel). The
   two-operator feedback loops (kern_fb4, kern_fb6; algorithms 4 and 6 only) stay as they
   were. */
/* no _Static_assert (check_rules R1): a negative array size fails to compile */
#ifndef FMX_RUNTIME_RATE
typedef char fm_kernel_s2_quantum_check_t[(FM_KERNEL_SAMPLES & 3) == 0 ? 1 : -1];
#endif

/* Each line inside the loops below is the original one-sample loop body, word for word.
   (A version that prepared four gains and phases ahead measured slower on the PC, and
   local step macros upset check_rules R1; handover/s2.md.) */

/* modulated operator (= compute_64) */
FMX_RAMCODE static void kern_mod(int32_t *out, const int32_t *in, int32_t phase, int32_t freq,
                                 int32_t g, int32_t gdst, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    if (add) {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; out[i] += kern_sin(padd(phase, in[i]), g); phase = padd(phase, freq);
            g += d; out[i + 1] += kern_sin(padd(phase, in[i + 1]), g); phase = padd(phase, freq);
            g += d; out[i + 2] += kern_sin(padd(phase, in[i + 2]), g); phase = padd(phase, freq);
            g += d; out[i + 3] += kern_sin(padd(phase, in[i + 3]), g); phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; out[i] += kern_sin(padd(phase, in[i]), g); phase = padd(phase, freq); }
#endif
    } else {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; out[i] = kern_sin(padd(phase, in[i]), g); phase = padd(phase, freq);
            g += d; out[i + 1] = kern_sin(padd(phase, in[i + 1]), g); phase = padd(phase, freq);
            g += d; out[i + 2] = kern_sin(padd(phase, in[i + 2]), g); phase = padd(phase, freq);
            g += d; out[i + 3] = kern_sin(padd(phase, in[i + 3]), g); phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; out[i] = kern_sin(padd(phase, in[i]), g); phase = padd(phase, freq); }
#endif
    }
}

/* operator without modulation input (= compute_pure_64) */
FMX_RAMCODE static void kern_pure(int32_t *out, int32_t phase, int32_t freq,
                                  int32_t g, int32_t gdst, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    if (add) {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; out[i] += kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 1] += kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 2] += kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 3] += kern_sin(phase, g); phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; out[i] += kern_sin(phase, g); phase = padd(phase, freq); }
#endif
    } else {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; out[i] = kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 1] = kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 2] = kern_sin(phase, g); phase = padd(phase, freq);
            g += d; out[i + 3] = kern_sin(phase, g); phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; out[i] = kern_sin(phase, g); phase = padd(phase, freq); }
#endif
    }
}

/* operator with self-feedback (= compute_fb_64); sh = shift + 1 is computed once */
FMX_RAMCODE static void kern_fb(int32_t *out, int32_t phase, int32_t freq, int32_t g,
                                int32_t gdst, int32_t *fb_buf, int32_t shift, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    int32_t sh = shift + 1, t;
    if (add) {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i] += y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 1] += y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 2] += y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 3] += y; phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i] += y; phase = padd(phase, freq); }
#endif
    } else {
        for (int i = 0; i < K_N4; i += 4) {
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i] = y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 1] = y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 2] = y; phase = padd(phase, freq);
            g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i + 3] = y; phase = padd(phase, freq);
        }
#ifdef FMX_RUNTIME_RATE
        for (int i = K_N4; i < K_N; i++) { g += d; t = (y0 + y) >> sh; y0 = y; y = kern_sin(padd(phase, t), g); out[i] = y; phase = padd(phase, freq); }
#endif
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

FMX_RAMCODE void fm_kernel_64(int32_t *out, int32_t *bus, fm_op_t *op, int32_t algorithm,
                              int32_t *fb_buf, int32_t fb_shift, uint32_t onset) /* ctx: AUDIO */
{
    uint8_t has[3] = {0, 0, 0};          /* has_contents: out, bus 1, bus 2 */
    uint32_t fb_on = fb_shift < 16;
    int32_t chain_shift = fb_shift + 2 < 16 ? fb_shift + 2 : 16;
    algorithm &= 31;
    const uint8_t *alg = fm_algorithms[algorithm];
    uint32_t cmask = onset ? fm_carrier_mask[algorithm] : 0u;
    FM_SIN_PREPARE();

    for (int n = 0; n < FM_KERNEL_OPS; n++) {
        uint32_t flags = alg[n];
        if (n == 0 && fb_on && (algorithm == 3 || algorithm == 5))
            flags = 0xc4;
        uint32_t add = (flags & K_OUT_BUS_ADD) != 0;
        fm_op_t *p = &op[n];
        uint32_t inbus = (flags >> 4) & 3u;
        uint32_t outbus = flags & 3u;
        int32_t *outptr = outbus == 0 ? out : bus + (outbus - 1) * K_N;
        int32_t gain2 = FM_ENV_MAX - (p->gaindst >> 14);
        int32_t gain1 = start_gain(p->gaincur, gain2, onset, (cmask >> n) & 1u);
        p->gaindst = gain2;
        if (gain1 <= K_LEVEL_THRESH || gain2 <= K_LEVEL_THRESH) {
            if (!has[outbus]) add = 0;
            if (inbus == 0 || !has[inbus]) {
                if ((flags & 0xc0u) == 0xc0u && fb_on) {
                    if (algorithm == 3) {
                        kern_fb4(outptr, op, gain1, gain2, fb_buf, chain_shift, onset, cmask);
                        op[1].phase = padvance(op[1].phase, op[1].freq);
                        op[2].phase = padvance(op[2].phase, op[2].freq);
                        n += 2;
                    } else if (algorithm == 5) {
                        kern_fb6(outptr, op, gain1, gain2, fb_buf, chain_shift, onset, cmask);
                        op[1].phase = padvance(op[1].phase, op[1].freq);
                        n += 1;
                    } else {
                        kern_fb(outptr, p->phase, p->freq, gain1, gain2, fb_buf,
                                algorithm == 31 ? chain_shift : fb_shift, add);
                    }
                } else {
                    kern_pure(outptr, p->phase, p->freq, gain1, gain2, add);
                }
            } else {
                kern_mod(outptr, bus + (inbus - 1) * K_N, p->phase, p->freq, gain1, gain2, add);
            }
            has[outbus] = 1;
            FMX_OPCOUNT_ADD(K_N);
        } else if (!add) {
            has[outbus] = 0;
        }
        p->phase = padvance(p->phase, p->freq);
    }

    if (!has[0])
        for (int i = 0; i < K_N; i++) out[i] = 0;
}
