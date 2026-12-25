/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_kernel.c - one 64-sample quantum of one hybrid voice (engine plan Part D step 4; laws
 * and number formats in hyb_kernel.h). Operator at a time, in the connection's processing
 * order: each computed operator writes its own 64-sample buffer in the scratch (the first
 * heard carrier writes the output directly); a modulated operator reads its source's buffer,
 * or an input buffer when it has two sources or a depth shift. The wave shape is chosen once
 * per quantum: each dispatcher calls an inlined loop with a constant shape, so there is no
 * per-sample choice (25 loops: plain, modulated and feedback, x 8 shapes; a modulated sine
 * with a depth shift of 2; plus noise). A sine runs the DX7 kernel's cheaper sine (hk_sin,
 * the same values; 12-01: about a third less kernel time on the PC for sine voices), and a
 * sine with one source of shift 2 (every Sonivox record) applies the shift in its own loop
 * instead of a separate pass (12-01: about 5 % less). Same output bit for bit.
 * Not yet called by the firmware (step 5's voice will call it). No 64-bit arithmetic, no
 * division, no library call, no struct copy. */
#include "hyb_kernel.h"
#include "../fm_engine/fm_sin.h"

#ifdef FMX_RUNTIME_RATE
#define K_N HYB_KERNEL_SAMPLES             /* the portable package's quantum, set per block */
#define K_N4 (K_N & ~3)                    /* the four-sample rounds end here; a one-sample tail
                                              loop does the remaining K_N % 4 samples */
#else
enum { K_N = HYB_KERNEL_SAMPLES };
#define K_N4 K_N
typedef char hyb_kernel_unroll_quantum_check_t[(HYB_KERNEL_SAMPLES & 3) == 0 ? 1 : -1];
#endif

/* Connection table (hyb_kernel.h). order: 2 bits per step; 0xE4 = 1, 2, 3, 4;
   0x4E = 3, 4, 1, 2 (Sonivox's processing order). src / carriers: bit n = operator n + 1. */
FMX_RAMDATA const hyb_conn_t hyb_conn[HYB_CONN_COUNT] = {
    { 0xE4, { 0x0, 0x0, 0x0, 0x0 }, 0xF },   /* 0: all additive */
    { 0xE4, { 0x0, 0x1, 0x0, 0x0 }, 0xE },   /* 1: 1>2; 3, 4 additive */
    { 0xE4, { 0x0, 0x1, 0x0, 0x4 }, 0xA },   /* 2: 1>2, 3>4 */
    { 0x4E, { 0x8, 0x1, 0x0, 0x0 }, 0x6 },   /* 3: 4>1>2; 3 additive */
    { 0x4E, { 0x8, 0x1, 0x0, 0x4 }, 0x2 },   /* 4: 3>4>1>2 */
    { 0x4E, { 0x0, 0x9, 0x0, 0x4 }, 0x2 },   /* 5: 3>4, 4>2, 1>2 */
    { 0xE4, { 0x0, 0x1, 0x2, 0x4 }, 0x8 },   /* 6: 1>2>3>4 (OPL3 FM-FM) */
    { 0xE4, { 0x0, 0x0, 0x0, 0x4 }, 0xB },   /* 7: 3>4; 1, 2 additive */
    { 0xE4, { 0x0, 0x0, 0x2, 0x4 }, 0x9 },   /* 8: 1 + 2>3>4 (OPL3 AM-FM) */
    { 0xE4, { 0x0, 0x0, 0x2, 0x0 }, 0xD },   /* 9: 1 + 2>3 + 4 (OPL3 AM-AM) */
};

/* ---- per-sample loops, inlined with a constant shape ---- */

/* The sine shape through the DX7 kernel's cheaper form (a copy of fm_kernel.c's kern_sin:
   pre-combined log-and-sign table, pre-offset exp table, branch-free sign); the same value as
   hyb_wave_sample(phase, gain, HYB_WAVE_SINE) for every phase and gain (both tables are
   checked exhaustively against the originals by test_fm_math.c). */
#define hk_sin fm_sin_step                /* the shared sine step, fm_sin.h */

/* The wave step and the loops are always inlined into their (out-of-line) dispatchers: with
   four samples per round GCC's size limits otherwise turned them into calls per sample
   (12-02, PC: +42 % instructions for DMXOPL). */
#if defined(__GNUC__) || defined(__clang__)
#define HK_INLINE __attribute__((always_inline))
#else
#define HK_INLINE
#endif

FMX_RAMCODE static inline HK_INLINE int32_t hk_wave(int32_t phase, int32_t gain, const uint32_t shape)
{
    return shape == HYB_WAVE_SINE ? hk_sin(phase, gain) : hyb_wave_sample(phase, gain, shape);
}

/* The modulated and feedback loops run four samples per round (as the DX7 kernel's S2,
   11-25); each line is the earlier one-sample loop body, in the same order, so the output is
   the same bit for bit (12-02; the loop test and index step run once per four samples; PC
   instruction counts DMXOPL -7 %, Sonivox -3 %). The one-sample tail loops exist only in the
   portable package, whose quantum need not be a multiple of 4. The plain loop stays one
   sample per round: unrolled it saved 0.2 % at most, for about 2 KB more code. */
FMX_RAMCODE static inline HK_INLINE uint32_t loop_pure(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                             int32_t dg, const uint32_t shape)
{
    for (int i = 0; i < K_N; i++) { g += dg; o[i] = hk_wave((int32_t)ph, g, shape); ph += f; }
    return ph;
}

/* m[i] << ls is the modulation input; ls is a constant (0, or 2: a Sonivox source's depth
   shift, applied here with no separate pass over the buffer) */
FMX_RAMCODE static inline HK_INLINE uint32_t loop_mod(int32_t *o, const int32_t *m, uint32_t ph, uint32_t f,
                                            int32_t g, int32_t dg, const uint32_t ls,
                                            const uint32_t shape)
{
    for (int i = 0; i < K_N4; i += 4) {
        g += dg; o[i] = hk_wave((int32_t)(ph + ((uint32_t)m[i] << ls)), g, shape); ph += f;
        g += dg; o[i + 1] = hk_wave((int32_t)(ph + ((uint32_t)m[i + 1] << ls)), g, shape); ph += f;
        g += dg; o[i + 2] = hk_wave((int32_t)(ph + ((uint32_t)m[i + 2] << ls)), g, shape); ph += f;
        g += dg; o[i + 3] = hk_wave((int32_t)(ph + ((uint32_t)m[i + 3] << ls)), g, shape); ph += f;
    }
#ifdef FMX_RUNTIME_RATE
    for (int i = K_N4; i < K_N; i++) {
        g += dg; o[i] = hk_wave((int32_t)(ph + ((uint32_t)m[i] << ls)), g, shape); ph += f;
    }
#endif
    return ph;
}

/* h[0], h[1]: the two previous outputs >> 5; m0 = 0 gives the one-sample form */
FMX_RAMCODE static inline HK_INLINE uint32_t loop_fb(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                           int32_t dg, int32_t *h, int32_t m0, int32_t m1,
                                           uint32_t sh, const uint32_t shape)
{
    int32_t h0 = h[0], h1 = h[1], y;
    for (int i = 0; i < K_N4; i += 4) {
        g += dg; y = hk_wave((int32_t)(ph + (uint32_t)((h0 * m0 + h1 * m1) >> sh)), g, shape);
        h0 = h1; h1 = y >> 5; o[i] = y; ph += f;
        g += dg; y = hk_wave((int32_t)(ph + (uint32_t)((h0 * m0 + h1 * m1) >> sh)), g, shape);
        h0 = h1; h1 = y >> 5; o[i + 1] = y; ph += f;
        g += dg; y = hk_wave((int32_t)(ph + (uint32_t)((h0 * m0 + h1 * m1) >> sh)), g, shape);
        h0 = h1; h1 = y >> 5; o[i + 2] = y; ph += f;
        g += dg; y = hk_wave((int32_t)(ph + (uint32_t)((h0 * m0 + h1 * m1) >> sh)), g, shape);
        h0 = h1; h1 = y >> 5; o[i + 3] = y; ph += f;
    }
#ifdef FMX_RUNTIME_RATE
    for (int i = K_N4; i < K_N; i++) {
        g += dg; y = hk_wave((int32_t)(ph + (uint32_t)((h0 * m0 + h1 * m1) >> sh)), g, shape);
        h0 = h1; h1 = y >> 5; o[i] = y; ph += f;
    }
#endif
    h[0] = h0;
    h[1] = h1;
    return ph;
}

/* ---- dispatchers: one constant-shape loop per case (unknown shapes were mapped to 0) ----
   Each dispatcher, and the loops of shapes 1..7 in three more, is an out-of-line function
   (one call per operator per quantum), so each loop family gets its own register allocation
   (12-02, Valgrind instruction counts on the PC: with all 25 loops inlined in one function,
   GCC reloaded a table address inside the sine loops after the shapes 1..7 speed-up, +4.5 %
   for Sonivox; out of line, +0.4 %, the call cost; only the feedback dispatcher out of
   line, +2.8 %). Shapes 1..7 only reach the *_shaped functions; their "default" (never
   taken) plays the logarithmic saw. Same output bit for bit. */
#if defined(__GNUC__) || defined(__clang__)
#define HK_OUTLINE __attribute__((noinline))
#else
#define HK_OUTLINE FMX_NOINLINE
#endif

FMX_RAMCODE HK_OUTLINE static uint32_t op_pure_shaped(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                                      int32_t dg, uint32_t shape)
{
    switch (shape) {
    case HYB_WAVE_HALF:   return loop_pure(o, ph, f, g, dg, HYB_WAVE_HALF);
    case HYB_WAVE_ABS:    return loop_pure(o, ph, f, g, dg, HYB_WAVE_ABS);
    case HYB_WAVE_PULSE:  return loop_pure(o, ph, f, g, dg, HYB_WAVE_PULSE);
    case HYB_WAVE_ALT:    return loop_pure(o, ph, f, g, dg, HYB_WAVE_ALT);
    case HYB_WAVE_CAMEL:  return loop_pure(o, ph, f, g, dg, HYB_WAVE_CAMEL);
    case HYB_WAVE_SQUARE: return loop_pure(o, ph, f, g, dg, HYB_WAVE_SQUARE);
    default:
    case HYB_WAVE_LOGSAW: return loop_pure(o, ph, f, g, dg, HYB_WAVE_LOGSAW);
    }
}

FMX_RAMCODE HK_OUTLINE static uint32_t op_pure(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                               int32_t dg, uint32_t shape)
{
    if (shape - 1u < 7u) return op_pure_shaped(o, ph, f, g, dg, shape);
    return loop_pure(o, ph, f, g, dg, HYB_WAVE_SINE);
}

FMX_RAMCODE HK_OUTLINE static uint32_t op_mod_shaped(int32_t *o, const int32_t *m, uint32_t ph,
                                                     uint32_t f, int32_t g, int32_t dg,
                                                     uint32_t shape)
{
    switch (shape) {
    case HYB_WAVE_HALF:   return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_HALF);
    case HYB_WAVE_ABS:    return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_ABS);
    case HYB_WAVE_PULSE:  return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_PULSE);
    case HYB_WAVE_ALT:    return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_ALT);
    case HYB_WAVE_CAMEL:  return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_CAMEL);
    case HYB_WAVE_SQUARE: return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_SQUARE);
    default:
    case HYB_WAVE_LOGSAW: return loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_LOGSAW);
    }
}

/* ls: 0, or 2 for a sine (any other depth shift was applied by mod_input) */
FMX_RAMCODE HK_OUTLINE static uint32_t op_mod(int32_t *o, const int32_t *m, uint32_t ls, uint32_t ph,
                                              uint32_t f, int32_t g, int32_t dg, uint32_t shape)
{
    if (shape - 1u < 7u) return op_mod_shaped(o, m, ph, f, g, dg, shape);
    return ls ? loop_mod(o, m, ph, f, g, dg, 2u, HYB_WAVE_SINE)
              : loop_mod(o, m, ph, f, g, dg, 0u, HYB_WAVE_SINE);
}

FMX_RAMCODE HK_OUTLINE static uint32_t op_fb_shaped(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                                    int32_t dg, int32_t *h, int32_t m0, int32_t m1,
                                                    uint32_t sh, uint32_t shape)
{
    switch (shape) {
    case HYB_WAVE_HALF:   return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_HALF);
    case HYB_WAVE_ABS:    return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_ABS);
    case HYB_WAVE_PULSE:  return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_PULSE);
    case HYB_WAVE_ALT:    return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_ALT);
    case HYB_WAVE_CAMEL:  return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_CAMEL);
    case HYB_WAVE_SQUARE: return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_SQUARE);
    default:
    case HYB_WAVE_LOGSAW: return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_LOGSAW);
    }
}

FMX_RAMCODE HK_OUTLINE static uint32_t op_fb(int32_t *o, uint32_t ph, uint32_t f, int32_t g,
                                             int32_t dg, int32_t *h, int32_t m0, int32_t m1,
                                             uint32_t sh, uint32_t shape)
{
    if (shape - 1u < 7u) return op_fb_shaped(o, ph, f, g, dg, h, m0, m1, sh, shape);
    return loop_fb(o, ph, f, g, dg, h, m0, m1, sh, HYB_WAVE_SINE);
}

/* Noise: white from hyb_noise_sample (seed in p->fb[0]), then the one-pole low-pass
   y += ((x - y) >> 8) * k (state in p->fb[1]); k = 0: white, the state untouched. */
FMX_RAMCODE static void op_noise(int32_t *o, hyb_op_t *p, int32_t g, int32_t dg)
{
    uint32_t s = (uint32_t)p->fb[0];
    int32_t k = p->fb_mul;
    if (k == 0) {
        for (int i = 0; i < K_N; i++) {
            g += dg;
            o[i] = hyb_noise_sample(&s, g);
        }
    } else {
        int32_t y = p->fb[1];
        for (int i = 0; i < K_N; i++) {
            g += dg;
            int32_t x = hyb_noise_sample(&s, g);
            y += ((x - y) >> 8) * k;
            o[i] = y;
        }
        p->fb[1] = y;
    }
    p->fb[0] = (int32_t)s;
}

/* The modulation input of an operator: its single source's buffer when that source's depth
   shift is 0, or 2 with sine2 set (a sine operator: *ls = that shift, applied in the operator
   loop; every Sonivox source has shift 2), else the shifted sum of its sources in the input
   buffer inb (*ls = 0). */
FMX_RAMCODE static const int32_t *mod_input(int32_t *scratch, const hyb_op_t *op, uint32_t src,
                                            int32_t *inb, uint32_t sine2, uint32_t *ls)
{
    uint32_t first = 1;
    *ls = 0;
    for (uint32_t s = 0; s < HYB_KERNEL_OPS; s++) {
        if (!((src >> s) & 1u)) continue;
        const int32_t *b = scratch + s * K_N;
        int32_t sh = op[s].mod_shift;
        if (first && src == (1u << s) && (sh == 0 || (sine2 && sh == 2))) {
            *ls = (uint32_t)sh;
            return b;
        }
        if (sh >= 0) {
            uint32_t l = (uint32_t)sh & 7u;
            if (first) for (int i = 0; i < K_N; i++) inb[i] = (int32_t)((uint32_t)b[i] << l);
            else for (int i = 0; i < K_N; i++)
                inb[i] = (int32_t)((uint32_t)inb[i] + ((uint32_t)b[i] << l));
        } else {
            uint32_t r = (uint32_t)(-sh) & 15u;
            if (first) for (int i = 0; i < K_N; i++) inb[i] = b[i] >> r;
            else for (int i = 0; i < K_N; i++)
                inb[i] = (int32_t)((uint32_t)inb[i] + (uint32_t)(b[i] >> r));
        }
        first = 0;
    }
    return inb;
}

FMX_RAMCODE uint32_t hyb_kernel_64(int32_t *out, int32_t *scratch, hyb_op_t *op,
                                   uint32_t nops, uint32_t conn) /* ctx: AUDIO */
{
    FM_SIN_PREPARE();
    if (conn >= HYB_CONN_COUNT) conn = 0;
    if (nops > HYB_KERNEL_OPS) nops = HYB_KERNEL_OPS;
    const hyb_conn_t *c = &hyb_conn[conn];
    int32_t *inb = scratch + HYB_KERNEL_OPS * K_N;
    uint32_t order = c->order, carriers = c->carriers;
    uint32_t has = 0, heard = 0, computed = 0;

    for (int k = 0; k < HYB_KERNEL_OPS; k++, order >>= 2) {
        uint32_t n = order & 3u;
        if (n >= nops) continue;
        hyb_op_t *p = &op[n];
        int32_t g1 = p->gain1, g2 = p->gain2;
        if (g1 > HYB_SILENT && g2 > HYB_SILENT) {      /* silent: no output, phase moves on */
            p->phase += p->freq * (uint32_t)K_N;
            continue;
        }
        computed++;
        uint32_t carrier = (carriers >> n) & 1u;
        int32_t *o = (carrier && !heard) ? out : scratch + n * K_N;
        int32_t dg = FMX_QDIV(g2 - g1 + (K_N >> 1));
        uint32_t shape = p->wave;
        uint32_t src = c->src[n];
        if (shape == HYB_WAVE_NOISE) {
            op_noise(o, p, g1, dg);
            p->phase += p->freq * (uint32_t)K_N;
        } else {
            if (shape > HYB_WAVE_NOISE) shape = HYB_WAVE_SINE;
            uint32_t live = src & has;                     /* sources computed this quantum */
            if (live) {
                uint32_t ls;
                const int32_t *m = mod_input(scratch, op, live, inb, shape == HYB_WAVE_SINE, &ls);
                p->phase = op_mod(o, m, ls, p->phase, p->freq, g1, dg, shape);
            } else if (src == 0 && p->fb_mul != 0) {
                int32_t m1 = p->fb_mul;
                int32_t m0 = (p->fb_cfg & HYB_FB_ONE) ? 0 : m1;
                p->phase = op_fb(o, p->phase, p->freq, g1, dg, p->fb, m0, m1,
                                 p->fb_cfg & 15u, shape);
            } else {
                p->phase = op_pure(o, p->phase, p->freq, g1, dg, shape);
            }
        }
        has |= 1u << n;
        if (carrier) {
            if (heard)
                for (int i = 0; i < K_N; i++) out[i] += o[i];
            heard = 1;
        }
    }

    if (!heard)                    /* the same zero fill as fm_kernel_64's */
        for (int i = 0; i < K_N; i++) out[i] = 0;
    FMX_OPCOUNT_ADD(computed * (uint32_t)K_N);
    return computed;
}
