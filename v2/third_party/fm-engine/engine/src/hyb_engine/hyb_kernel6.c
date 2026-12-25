/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_kernel6.c - one 64-sample quantum of one six-operator voice with per-operator wave
 * shapes (engine step 9, piece B; laws and formats in hyb_kernel6.h; name PROVISIONAL).
 *
 * The control part is fm_kernel_64's (fm_kernel.c), step for step: the same processing
 * order, bus bookkeeping (has[]), silent skip, onset start gains, feedback forms and phase
 * advance. Only the per-sample wave differs: a sine operator runs a copy of fm_kernel.c's own
 * loops with a copy of kern_sin (so an all-sine voice is bit for bit the DX7 kernel and as
 * fast); another shape runs a loop inlined with that constant shape (hyb_wave_sample), so
 * there is no per-sample choice (21 loops: plain, modulated and feedback, x 7 shapes; plus
 * noise). A non-sine loop adds or writes through a mask (add: all ones, write: zero), so it
 * needs one loop instead of two. The multi-operator feedback loop (algorithms 4 and 6) runs
 * all its operators per sample with a per-sample shape choice, unless all are sines.
 * The routing is read from fm_kernel.c's fm_algorithms (no table here).
 * Not yet called by the firmware (piece C's voice will call it). No 64-bit arithmetic, no
 * division, no library call, no struct copy. */
#include "hyb_kernel6.h"
#include "../fm_engine/fm_sin.h"

enum {
    K_OUT_BUS_ADD = 1 << 2,
#ifndef FMX_RUNTIME_RATE
    K_N = FM_KERNEL_SAMPLES,
#endif
};
#define K_LEVEL_THRESH (FM_ENV_MAX - FMX_QUIET_RT)   /* as fm_kernel.c: quieter than this is skipped (PERF QUIET) */
#ifdef FMX_RUNTIME_RATE
#define K_N FM_KERNEL_SAMPLES             /* the portable package's quantum, set per block */
#endif

/* ---- copies of fm_kernel.c's helpers (same bits; see the comments there) ---- */

#define k6_sin fm_sin_step                /* the shared sine step, fm_sin.h */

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

FMX_RAMCODE static inline int32_t start_gain(int32_t gaincur, int32_t gain2, uint32_t onset,
                                             uint32_t carrier)
{
    if (gaincur != 0) return gaincur;
    if (!onset) return FM_ENV_MAX - 1;
    if (carrier) return gain2;
    return gain2 + 4096 < FM_ENV_MAX - 1 ? gain2 + 4096 : FM_ENV_MAX - 1;
}

/* shape byte -> 0..8 (above 8 plays as sine, as hyb_wave_64) */
FMX_RAMCODE static inline uint32_t k6_shape(uint32_t w)
{
    return w > HYB_WAVE_NOISE ? HYB_WAVE_SINE : w;
}

/* out (add mask am: all ones = add, 0 = write) */
FMX_RAMCODE static inline int32_t k6_acc(int32_t o, int32_t v, uint32_t am)
{
    return (int32_t)(((uint32_t)o & am) + (uint32_t)v);
}

/* ---- sine loops: fm_kernel.c's kern_mod, kern_pure, kern_fb with the same sine ---- */

FMX_RAMCODE static void sin_mod(int32_t *out, const int32_t *in, int32_t phase, int32_t freq,
                                int32_t g, int32_t gdst, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    if (add) {
        for (int i = 0; i < K_N; i++) {
            g += d;
            out[i] += k6_sin(padd(phase, in[i]), g);
            phase = padd(phase, freq);
        }
    } else {
        for (int i = 0; i < K_N; i++) {
            g += d;
            out[i] = k6_sin(padd(phase, in[i]), g);
            phase = padd(phase, freq);
        }
    }
}

FMX_RAMCODE static void sin_pure(int32_t *out, int32_t phase, int32_t freq,
                                 int32_t g, int32_t gdst, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    if (add) {
        for (int i = 0; i < K_N; i++) {
            g += d;
            out[i] += k6_sin(phase, g);
            phase = padd(phase, freq);
        }
    } else {
        for (int i = 0; i < K_N; i++) {
            g += d;
            out[i] = k6_sin(phase, g);
            phase = padd(phase, freq);
        }
    }
}

FMX_RAMCODE static void sin_fb(int32_t *out, int32_t phase, int32_t freq, int32_t g,
                               int32_t gdst, int32_t *fb_buf, int32_t shift, uint32_t add)
{
    int32_t d = dgain_of(g, gdst);
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    if (add) {
        for (int i = 0; i < K_N; i++) {
            g += d;
            int32_t scaled_fb = (y0 + y) >> (shift + 1);
            y0 = y;
            y = k6_sin(padd(phase, scaled_fb), g);
            out[i] += y;
            phase = padd(phase, freq);
        }
    } else {
        for (int i = 0; i < K_N; i++) {
            g += d;
            int32_t scaled_fb = (y0 + y) >> (shift + 1);
            y0 = y;
            y = k6_sin(padd(phase, scaled_fb), g);
            out[i] = y;
            phase = padd(phase, freq);
        }
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

/* ---- other shapes: loops inlined with a constant shape ---- */

FMX_RAMCODE static inline void loop_pure(int32_t *o, int32_t ph, int32_t f, int32_t g,
                                         int32_t d, uint32_t am, const uint32_t shape)
{
    for (int i = 0; i < K_N; i++) {
        g += d;
        o[i] = k6_acc(o[i], hyb_wave_sample(ph, g, shape), am);
        ph = padd(ph, f);
    }
}

FMX_RAMCODE static inline void loop_mod(int32_t *o, const int32_t *in, int32_t ph, int32_t f,
                                        int32_t g, int32_t d, uint32_t am, const uint32_t shape)
{
    for (int i = 0; i < K_N; i++) {
        g += d;
        o[i] = k6_acc(o[i], hyb_wave_sample(padd(ph, in[i]), g, shape), am);
        ph = padd(ph, f);
    }
}

FMX_RAMCODE static inline void loop_fb(int32_t *o, int32_t ph, int32_t f, int32_t g, int32_t d,
                                       int32_t *fb_buf, int32_t shift, uint32_t am,
                                       const uint32_t shape)
{
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    for (int i = 0; i < K_N; i++) {
        g += d;
        int32_t scaled_fb = (y0 + y) >> (shift + 1);
        y0 = y;
        y = hyb_wave_sample(padd(ph, scaled_fb), g, shape);
        o[i] = k6_acc(o[i], y, am);
        ph = padd(ph, f);
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

FMX_RAMCODE static void op_noise(int32_t *o, int32_t g, int32_t d, uint32_t am, uint32_t *seed)
{
    uint32_t s = *seed;
    for (int i = 0; i < K_N; i++) {
        g += d;
        o[i] = k6_acc(o[i], hyb_noise_sample(&s, g), am);
    }
    *seed = s;
}

/* shapes 1..7 (the sine and noise are handled by the caller) */
FMX_RAMCODE static void op_pure(int32_t *o, int32_t ph, int32_t f, int32_t g, int32_t gdst,
                                uint32_t am, uint32_t shape)
{
    int32_t d = dgain_of(g, gdst);
    switch (shape) {
    default:
    case HYB_WAVE_HALF:   loop_pure(o, ph, f, g, d, am, HYB_WAVE_HALF); break;
    case HYB_WAVE_ABS:    loop_pure(o, ph, f, g, d, am, HYB_WAVE_ABS); break;
    case HYB_WAVE_PULSE:  loop_pure(o, ph, f, g, d, am, HYB_WAVE_PULSE); break;
    case HYB_WAVE_ALT:    loop_pure(o, ph, f, g, d, am, HYB_WAVE_ALT); break;
    case HYB_WAVE_CAMEL:  loop_pure(o, ph, f, g, d, am, HYB_WAVE_CAMEL); break;
    case HYB_WAVE_SQUARE: loop_pure(o, ph, f, g, d, am, HYB_WAVE_SQUARE); break;
    case HYB_WAVE_LOGSAW: loop_pure(o, ph, f, g, d, am, HYB_WAVE_LOGSAW); break;
    }
}

FMX_RAMCODE static void op_mod(int32_t *o, const int32_t *in, int32_t ph, int32_t f, int32_t g,
                               int32_t gdst, uint32_t am, uint32_t shape)
{
    int32_t d = dgain_of(g, gdst);
    switch (shape) {
    default:
    case HYB_WAVE_HALF:   loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_HALF); break;
    case HYB_WAVE_ABS:    loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_ABS); break;
    case HYB_WAVE_PULSE:  loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_PULSE); break;
    case HYB_WAVE_ALT:    loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_ALT); break;
    case HYB_WAVE_CAMEL:  loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_CAMEL); break;
    case HYB_WAVE_SQUARE: loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_SQUARE); break;
    case HYB_WAVE_LOGSAW: loop_mod(o, in, ph, f, g, d, am, HYB_WAVE_LOGSAW); break;
    }
}

FMX_RAMCODE static void op_fb(int32_t *o, int32_t ph, int32_t f, int32_t g, int32_t gdst,
                              int32_t *fb_buf, int32_t shift, uint32_t am, uint32_t shape)
{
    int32_t d = dgain_of(g, gdst);
    switch (shape) {
    default:
    case HYB_WAVE_HALF:   loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_HALF); break;
    case HYB_WAVE_ABS:    loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_ABS); break;
    case HYB_WAVE_PULSE:  loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_PULSE); break;
    case HYB_WAVE_ALT:    loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_ALT); break;
    case HYB_WAVE_CAMEL:  loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_CAMEL); break;
    case HYB_WAVE_SQUARE: loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_SQUARE); break;
    case HYB_WAVE_LOGSAW: loop_fb(o, ph, f, g, d, fb_buf, shift, am, HYB_WAVE_LOGSAW); break;
    }
}

/* one sample of any shape 0..8 (the multi-operator feedback loop only) */
FMX_RAMCODE static inline int32_t k6_any(int32_t ph, int32_t g, uint32_t shape, uint32_t *seed)
{
    if (shape == HYB_WAVE_SINE) return k6_sin(ph, g);
    if (shape == HYB_WAVE_NOISE) return hyb_noise_sample(seed, g);
    return hyb_wave_sample(ph, g, shape);
}

/* The feedback loop over nl operators p[0] -> p[1] -> ... -> p[nl - 1], the last output fed
   back to p[0] (= kern_fb4 for nl = 3, kern_fb6 for nl = 2, which it reproduces for sines).
   out is written. cm: carrier bits from p[0] on. Phases are not stored (the caller advances
   them, as fm_kernel_64). */
FMX_RAMCODE static void k6_loop(int32_t *out, fm_op_t *p, uint32_t nl, int32_t g0cur,
                                int32_t g0dst, int32_t *fb_buf, int32_t shift, uint32_t onset,
                                uint32_t cm, const uint8_t *wv, uint32_t *seed)
{
    int32_t ph[HYB_K6_OPS], f[HYB_K6_OPS], g[HYB_K6_OPS], d[HYB_K6_OPS];
    uint32_t w[HYB_K6_OPS], allsine = 1;
    for (uint32_t k = 0; k < nl; k++) {
        int32_t g1 = g0cur, g2 = g0dst;
        if (k > 0) {
            g2 = FM_ENV_MAX - (p[k].gaindst >> 14);
            g1 = start_gain(p[k].gaincur, g2, onset, (cm >> k) & 1u);
            p[k].gaindst = g2;
        }
        ph[k] = p[k].phase; f[k] = p[k].freq; g[k] = g1; d[k] = dgain_of(g1, g2);
        w[k] = k6_shape(wv[k]);
        if (w[k] != HYB_WAVE_SINE) allsine = 0;
    }
    int32_t y0 = fb_buf[0], y = fb_buf[1];
    if (allsine) {
        for (int i = 0; i < K_N; i++) {
            int32_t scaled_fb = (y0 + y) >> (shift + 1);
            g[0] += d[0];
            y0 = y;
            y = k6_sin(padd(ph[0], scaled_fb), g[0]);
            ph[0] = padd(ph[0], f[0]);
            for (uint32_t k = 1; k < nl; k++) {
                g[k] += d[k];
                y = k6_sin(padd(ph[k], y), g[k]);
                ph[k] = padd(ph[k], f[k]);
            }
            out[i] = y;
        }
    } else {
        for (int i = 0; i < K_N; i++) {
            int32_t scaled_fb = (y0 + y) >> (shift + 1);
            g[0] += d[0];
            y0 = y;
            y = k6_any(padd(ph[0], scaled_fb), g[0], w[0], seed);
            ph[0] = padd(ph[0], f[0]);
            for (uint32_t k = 1; k < nl; k++) {
                g[k] += d[k];
                y = k6_any(padd(ph[k], y), g[k], w[k], seed);
                ph[k] = padd(ph[k], f[k]);
            }
            out[i] = y;
        }
    }
    fb_buf[0] = y0;
    fb_buf[1] = y;
}

FMX_RAMCODE uint32_t hyb_kernel6_64(int32_t *out, int32_t *bus, fm_op_t *op, int32_t algorithm,
                                    int32_t *fb_buf, int32_t fb_shift, uint32_t onset,
                                    hyb_k6_shape_t *shape) /* ctx: AUDIO */
{
    uint8_t has[3] = {0, 0, 0};          /* has_contents: out, bus 1, bus 2 */
    uint32_t fb_on = fb_shift < 16;
    int32_t chain_shift = fb_shift + 2 < 16 ? fb_shift + 2 : 16;
    algorithm &= 31;
    const uint8_t *alg = fm_algorithms[algorithm];
    uint32_t cmask = onset ? fm_carrier_mask[algorithm] : 0u;
    const uint8_t *wv = shape->wave;
    uint32_t seed = shape->seed, computed = 0;
    FM_SIN_PREPARE();

    for (int n = 0; n < FM_KERNEL_OPS; n++) {
        uint32_t flags = alg[n];
        int last = n;
        /* a feedback loop over several operators: from "feedback in" (bit 6) to the first
           "feedback out" (bit 7); the first operator then takes the last one's output bus and
           add flag (fm_kernel_64's flags 0xc4 for algorithms 4 and 6) */
        if (fb_on && (flags & 0xc0u) == 0x40u) {
            int j = n + 1;
            while (j < FM_KERNEL_OPS - 1 && !(alg[j] & 0x80u)) j++;
            if (alg[j] & 0x80u) {
                last = j;
                flags = 0xc0u | (alg[j] & 0x07u);
            }
        }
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
            uint32_t am = 0u - add;
            uint32_t w = k6_shape(wv[n]);
            computed++;
            if (inbus == 0 || !has[inbus]) {
                if ((flags & 0xc0u) == 0xc0u && fb_on) {
                    if (last > n) {
                        k6_loop(outptr, p, (uint32_t)(last - n + 1), gain1, gain2, fb_buf,
                                chain_shift, onset, cmask >> n, &wv[n], &seed);
                        for (int k = n + 1; k <= last; k++)
                            op[k].phase = padvance(op[k].phase, op[k].freq);
                        computed += (uint32_t)(last - n);
                        n = last;
                    } else {
                        int32_t sh = algorithm == 31 ? chain_shift : fb_shift;
                        if (w == HYB_WAVE_SINE)
                            sin_fb(outptr, p->phase, p->freq, gain1, gain2, fb_buf, sh, add);
                        else if (w == HYB_WAVE_NOISE)
                            op_noise(outptr, gain1, dgain_of(gain1, gain2), am, &seed);
                        else
                            op_fb(outptr, p->phase, p->freq, gain1, gain2, fb_buf, sh, am, w);
                    }
                } else if (w == HYB_WAVE_SINE) {
                    sin_pure(outptr, p->phase, p->freq, gain1, gain2, add);
                } else if (w == HYB_WAVE_NOISE) {
                    op_noise(outptr, gain1, dgain_of(gain1, gain2), am, &seed);
                } else {
                    op_pure(outptr, p->phase, p->freq, gain1, gain2, am, w);
                }
            } else {
                const int32_t *in = bus + (inbus - 1) * K_N;
                if (w == HYB_WAVE_SINE)
                    sin_mod(outptr, in, p->phase, p->freq, gain1, gain2, add);
                else if (w == HYB_WAVE_NOISE)
                    op_noise(outptr, gain1, dgain_of(gain1, gain2), am, &seed);
                else
                    op_mod(outptr, in, p->phase, p->freq, gain1, gain2, am, w);
            }
            has[outbus] = 1;
        } else if (!add) {
            has[outbus] = 0;
        }
        p->phase = padvance(p->phase, p->freq);
    }
    shape->seed = seed;

    if (!has[0])
        for (int i = 0; i < K_N; i++) out[i] = 0;
    FMX_OPCOUNT_ADD(computed * (uint32_t)K_N);
    return computed;
}
