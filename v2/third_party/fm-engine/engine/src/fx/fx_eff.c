/* FM engine package: the FM synthesis engine of the FM-1 custom firmware, for PC players.
 * Copyright (C) 2026 Ray890
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, version 3 of the License.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along with this program (the file COPYING).
 * If not, see <https://www.gnu.org/licenses/>. Third-party parts: THIRD-PARTY-LICENSES.md. */
/* fx_eff.c - chorus (11.4.4), delay (11.4.5) and reverb (11.4.6) bodies. Own code.
 *
 * All three are audio-path code (FMX_RAMCODE), no 64-bit types, no libc, no per-sample division.
 * Their big buffers are FMX_POOL (zeroed at boot; the framework's clear_lines() clears the delay
 * and reverb lines before switch-on, ins_clear() clears the chorus line).
 * Starting settings are plain and meant to be judged by ear (see the settings rows, names PH).
 *
 * RAM: chorus 4,096 bytes, delay 45,056, reverb 3,664, state about 150 bytes.
 * Estimated cost (ESTIMATE, nothing measured yet): chorus 4 multiplications + 36 other cycles per
 * stereo sample; delay 0.5 + 22; reverb 2 + 24 (blueprint 11.6). */
#include "fx.h"
#include "fx_eff.h"
#include "../core/qmath.h"
#include "../core/fmx_mem.h"
#include "../core/fmx_attrs.h"

#define Q FM_QUANTUM_FRAMES         /* 64u (32u at 22,050 Hz) */
#define SILENT 256
/* The delay and the reverb run at a slow rate of 8 slow samples per quantum (5,514.7 Hz at either
   sample rate), each the average of SUB = Q / 8 input samples. */
#ifdef FMX_RUNTIME_RATE
/* Portable package, any rate: slow sample k takes the input samples floor(k q / 8) .. floor((k + 1) q / 8) - 1
   (n = q / 8 on average, not always a whole number). With n a power of two (44,100 and 22,050 Hz) the sums
   and steps are the shifts of the fixed builds, bit for bit; otherwise each sample is divided by n. */
static FMX_RAMCODE uint32_t sub_log2(uint32_t n) /* ctx: AUDIO. log2 n when n is a power of two, else 32 */
{
    uint32_t s = 0;
    if (n & (n - 1u)) return 32u;
    while ((1u << s) < n) s++;
    return s;
}
static FMX_RAMCODE int32_t sub_in(const int32_t *in, uint32_t n) /* ctx: AUDIO. average of n inputs */
{
    int32_t acc = 0;
    uint32_t j, sh = sub_log2(n);
    if (sh < 32u) { for (j = 0; j < n; j++) acc += in[j] >> sh; }
    else { for (j = 0; j < n; j++) acc += in[j] / (int32_t)n; }
    return acc;
}
static FMX_RAMCODE void sub_out(int32_t *out, uint32_t n, int32_t prev, int32_t o) /* ctx: AUDIO. ramp prev -> o */
{
    uint32_t j, sh = sub_log2(n);
    int32_t st = sh < 32u ? (o - prev) >> sh : (o - prev) / (int32_t)n;
    for (j = 0; j < n; j++) out[j] = prev + st * (int32_t)(j + 1u);
}
#define SUB_B(k) (((k) * Q) >> 3)   /* first input sample of slow sample k */
#define CH_CENTER_Q16 g_fmx_ch_center   /* 10 ms, Q16 samples (fmx_rate.c) */
#define CH_DEPTH_Q4   g_fmx_ch_depth    /* 6 ms, Q4 samples */
#else
#define SUB (Q / 8u)                /* 8 (4 at 22,050 Hz) */
#define SUB_LOG2 (FMX_QUANTUM_LOG2 - 3)

/* ---------------------------------------------------------------- chorus */
#define CH_CENTER_Q16 (28914483 / (int32_t)FMX_RATE_DIV)   /* 10 ms = 441.2 samples (220.6 at 22,050 Hz), Q16 */
#define CH_DEPTH_Q4   (4240 / (int32_t)FMX_RATE_DIV)       /* 6 ms = 264.7 samples (132.4), Q4 */
#endif
#define CH_PH_PER_MHZ 6231          /* LFO phase step per quantum per milli-hertz: 2^32 x 64 / 44117.647 / 1000 */

static FMX_POOL int32_t s_ch_line[FX_CHORUS_LEN];
static uint32_t s_ch_w, s_ch_phase, s_ch_quiet;
static int32_t  s_ch_d1, s_ch_d2;
static uint8_t  s_ch_snap;

/* triangle, Q15, -32767..32767 */
static FMX_RAMCODE int32_t tri_q15(uint32_t p) /* ctx: AUDIO */
{
    int32_t q = (int32_t)(p >> 16);
    if (q >= 32768) q = 65535 - q;
    return q * 2 - 32767;
}

static FMX_RAMCODE int32_t ch_delay(uint32_t phase, int32_t dq4) /* ctx: AUDIO. tap delay, Q16 samples */
{
    return CH_CENTER_Q16 + ((dq4 * tri_q15(phase)) >> 3);
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_chorus_clear(void)
{
    fmx_zero_ram(s_ch_line, sizeof s_ch_line);
    s_ch_w = 0; s_ch_snap = 1; s_ch_quiet = 16u;
}

/* ctx: AUDIO */
FMX_RAMCODE int fx_chorus_tail_low(void) { return s_ch_quiet >= 16u; }

/* one tap, linear interpolation. pos = write index - delay, Q16 */
static FMX_RAMCODE int32_t ch_tap(uint32_t w, int32_t d_q16) /* ctx: AUDIO */
{
    uint32_t pos = (w << 16) + (FX_CHORUS_LEN << 16) - (uint32_t)d_q16;
    uint32_t i0 = (pos >> 16) & (FX_CHORUS_LEN - 1u);
    int32_t  fr = (int32_t)((pos & 0xFFFFu) >> 1);
    int32_t  x0 = s_ch_line[i0], x1 = s_ch_line[(i0 + 1u) & (FX_CHORUS_LEN - 1u)];
    return x0 + Q_DSP_MUL_Q15U(x1 - x0, fr);   /* fr 0..32767: the same value (qmath.h, 2 Dec, lossless) */
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_chorus_run(int32_t *l, int32_t *r)
{
    int32_t rate = fx_get_param(FX_CHORUS, 1), depth = fx_get_param(FX_CHORUS, 2), mixv = fx_get_param(FX_CHORUS, 3);
    int32_t mixq = (mixv * 32768) / 127;
    int32_t dq4 = (depth * CH_DEPTH_Q4) / 127;             /* DEPTH 0..6 ms = 0..264.7 samples, Q4 */
    uint32_t inc = (uint32_t)((100 + (rate * 5900) / 127)) * CH_PH_PER_MHZ;   /* 0.1 .. 6 Hz */
    uint32_t pend = s_ch_phase + inc;
    int32_t e1 = ch_delay(pend, dq4), e2 = ch_delay(pend - 0x40000000u, dq4);
    int32_t st1, st2, peak = 0;
    uint32_t i, w = s_ch_w;
    if (s_ch_snap) { s_ch_d1 = ch_delay(s_ch_phase, dq4); s_ch_d2 = ch_delay(s_ch_phase - 0x40000000u, dq4); s_ch_snap = 0; }
    st1 = FMX_QDIV(e1 - s_ch_d1); st2 = FMX_QDIV(e2 - s_ch_d2);
    for (i = 0; i < Q; i++) {
        int32_t m = (l[i] >> 1) + (r[i] >> 1), t1, t2, a = l[i] < 0 ? -l[i] : l[i], b = r[i] < 0 ? -r[i] : r[i];
        if (a > peak) peak = a;
        if (b > peak) peak = b;
        s_ch_line[w] = m;
        s_ch_d1 += st1; s_ch_d2 += st2;
        t1 = ch_tap(w, s_ch_d1); t2 = ch_tap(w, s_ch_d2);
        l[i] += Q_DSP_MUL_Q15U(t1, mixq);         /* mixq 0..32768 (parameters are clamped 0..127): the same value */
        r[i] += Q_DSP_MUL_Q15U(t2, mixq);
        w = (w + 1u) & (FX_CHORUS_LEN - 1u);
    }
    s_ch_w = w; s_ch_phase = pend; s_ch_d1 = e1; s_ch_d2 = e2;
    if (peak < SILENT) { if (s_ch_quiet < 1000000u) s_ch_quiet++; } else s_ch_quiet = 0;
}

/* ---------------------------------------------------------------- damping coefficient */
/* DAMP 0..127 -> one-pole coefficient Q15 from 1.0 (no damping) down to 0.25 */
static FMX_RAMCODE int32_t damp_coef(int32_t v) /* ctx: AUDIO */
{
    return 32768 - (v * 24576) / 127;
}

static FMX_RAMCODE int32_t clamp_to(int32_t x, int32_t lim) /* ctx: AUDIO */
{
    return x > lim ? lim : (x < -lim ? -lim : x);
}

/* ---------------------------------------------------------------- delay */
static FMX_POOL int32_t s_dl_line[FX_DLY_LEN];
static uint32_t s_dl_w, s_dl_since;
static int32_t  s_dl_lp, s_dl_dist, s_dl_prev;
static uint8_t  s_dl_snap;

/* ctx: AUDIO */
FMX_RAMCODE void fx_delay_clear(uint32_t pos, uint32_t n)
{
    if (pos >= FX_DLY_LEN) return;
    if (n > FX_DLY_LEN - pos) n = FX_DLY_LEN - pos;
    fmx_zero_ram(&s_dl_line[pos], n * 4u);
    if (pos == 0) { s_dl_w = 0; s_dl_lp = 0; s_dl_prev = 0; s_dl_snap = 1; s_dl_since = 0xFFFFFu; }
}

/* ctx: MAIN. flash code. Lends the delay line (45,056 bytes) while no sound code runs (fx.h); the caller checks *len */
void *fx_borrow_begin(uint32_t *len)
{
    *len = (uint32_t)sizeof s_dl_line;
    return s_dl_line;
}

/* ctx: MAIN. flash code, sound still off: zeroes the lent line and resets the delay's state (as fx_init does) */
void fx_borrow_end(void)
{
    FMX_FAR(fx_delay_clear)(0u, FX_DLY_LEN);
}

/* ctx: AUDIO. no write of 2^8 or more for longer than the read distance: nothing sounds any more */
FMX_RAMCODE int fx_delay_tail_low(void) { return s_dl_since > (uint32_t)(s_dl_dist >> 16) + 32u; }

/* ctx: AUDIO */
FMX_RAMCODE void fx_delay_run(const int32_t *in, int32_t *out)
{
    int32_t tv = fx_get_param(FX_DELAY, 1), fbq = (fx_get_param(FX_DELAY, 2) * 31130) / 127;
    int32_t retq = (fx_get_param(FX_DELAY, 3) * 32768) / 100, dc = damp_coef(fx_get_param(FX_DELAY, 4));
    int32_t ms = 30 + (tv * 2010) / 127;
    int32_t target = ms * 361412;                          /* slow samples (5.5147 per ms), Q16 */
    uint32_t k, j, w = s_dl_w;
    if (s_dl_snap) { s_dl_dist = target; s_dl_snap = 0; }
    for (k = 0; k < 8u; k++) {
        int32_t acc = 0, diff, o, rd, x0, x1, wr, ad;
        uint32_t pos, i0;
#ifdef FMX_RUNTIME_RATE
        uint32_t b = SUB_B(k), n = SUB_B(k + 1u) - b;
        (void)j;
        acc = sub_in(in + b, n);
#else
        for (j = 0; j < SUB; j++) acc += in[k * SUB + j] >> SUB_LOG2;
#endif
        diff = target - s_dl_dist;                       /* glide: at most 1 slow sample per slow sample */
        if (diff > 65536) diff = 65536; else if (diff < -65536) diff = -65536;
        s_dl_dist += diff;
        pos = (w << 16) + (FX_DLY_LEN << 16) - (uint32_t)s_dl_dist;
        i0 = pos >> 16;
        if (i0 >= FX_DLY_LEN) i0 -= FX_DLY_LEN;
        x0 = s_dl_line[i0];
        x1 = s_dl_line[i0 + 1u >= FX_DLY_LEN ? 0u : i0 + 1u];
        /* 2 Dec 2026 (lossless): every gain here is 0..2^15 (fraction < 2^15; dc 8,192..32,768; fbq 0..31,130;
           retq 0..32,768, parameters clamped 0..127), so Q_DSP_MUL_Q15U is the same value (qmath.h).
           R203 (6 Dec 2026): retq is now value x 32,768 / 100, 0..41,615 (unity at 100, x1.27 at 127); q_mul_q15_u
           stays exact there (it is a split multiply) and rd is at most 2^30, so rd x 1.27 stays below 2^31 */
        rd = x0 + Q_DSP_MUL_Q15U(x1 - x0, (int32_t)((pos & 0xFFFFu) >> 1));
        s_dl_lp += Q_DSP_MUL_Q15U(rd - s_dl_lp, dc);
        wr = clamp_to(acc + Q_DSP_MUL_Q15U(s_dl_lp, fbq), 1 << 30);
        s_dl_line[w] = wr;
        ad = wr < 0 ? -wr : wr;
        if (ad >= SILENT) s_dl_since = 0; else if (s_dl_since < 0xFFFFFFu) s_dl_since++;
        w = (w + 1u >= FX_DLY_LEN) ? 0u : w + 1u;
        o = Q_DSP_MUL_Q15U(rd, retq);
#ifdef FMX_RUNTIME_RATE
        sub_out(out + b, n, s_dl_prev, o);
#else
        for (j = 0; j < SUB; j++) out[k * SUB + j] = s_dl_prev + (((o - s_dl_prev) >> SUB_LOG2) * (int32_t)(j + 1u));
#endif
        s_dl_prev = o;
    }
    s_dl_w = w;
}

/* ---------------------------------------------------------------- reverb */
#define RV_N 4u
#define RV_TOTAL FX_REV_WORDS
/* 32-bit (rule R7 point 3: the audio path reads no 16-bit arrays); same values as before */
static FMX_RAMDATA const uint32_t RV_LEN[RV_N] = { 149, 211, 263, 293 };
static FMX_RAMDATA const uint32_t RV_OFS[RV_N] = { 0, 149, 360, 623 };
#define RV_LIM (1 << 28)

static FMX_POOL int32_t s_rv_buf[RV_TOTAL];
static uint32_t s_rv_idx[RV_N];
static int32_t  s_rv_lp[RV_N], s_rv_in1, s_rv_in2, s_rv_pl, s_rv_pr;
static int32_t  s_rv_g[RV_N];
static int32_t  s_rv_gtime = -1;
static uint32_t s_rv_since;

/* 2^-x for x >= 0 in Q16, result Q30 */
static FMX_RAMCODE int32_t exp2neg_q16(int32_t x) /* ctx: AUDIO */
{
    int32_t n = x >> 16, u30, r;
    if (n >= 30) return 0;
    u30 = (int32_t)(((uint32_t)(x & 0xFFFF) * 45426u) >> 16) << 14;      /* (frac x ln 2), Q30 */
    r = (1 << 30) - u30 / 6;
    r = (1 << 30) - Q_DSP_MUL_Q30(u30 / 5, r);
    r = (1 << 30) - Q_DSP_MUL_Q30(u30 / 4, r);
    r = (1 << 30) - Q_DSP_MUL_Q30(u30 / 3, r);
    r = (1 << 30) - Q_DSP_MUL_Q30(u30 / 2, r);
    r = (1 << 30) - Q_DSP_MUL_Q30(u30, r);
    return r >> n;
}

/* comb feedback for TIME v: g_i = 10^(-3 L_i 8 / (fs T)), T = 0.3 s x 27^(v/127); computed as 2^-x_i with
   x_i = L_i x 0.0060237 x 2^(-0.03744 v) */
static FMX_RAMCODE void rv_set_gains(int32_t v) /* ctx: AUDIO */
{
    uint32_t i;
    int32_t s30 = exp2neg_q16(v * 2454);
    for (i = 0; i < RV_N; i++) s_rv_g[i] = exp2neg_q16(Q_DSP_MUL_Q30((int32_t)RV_LEN[i] * 395, s30));
    s_rv_gtime = v;
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_reverb_clear(uint32_t pos, uint32_t n)
{
    if (pos >= RV_TOTAL) return;
    if (n > RV_TOTAL - pos) n = RV_TOTAL - pos;
    fmx_zero_ram(&s_rv_buf[pos], n * 4u);
    if (pos == 0) {
        uint32_t i;
        for (i = 0; i < RV_N; i++) { s_rv_idx[i] = 0; s_rv_lp[i] = 0; }
        s_rv_in1 = 0; s_rv_in2 = 0; s_rv_pl = 0; s_rv_pr = 0; s_rv_since = 0xFFFFFu; s_rv_gtime = -1;
    }
}

/* ctx: AUDIO */
FMX_RAMCODE int fx_reverb_tail_low(void) { return s_rv_since > 320u; }

/* ctx: AUDIO */
FMX_RAMCODE void fx_reverb_run(const int32_t *in, int32_t *ol, int32_t *orr)
{
    int32_t tv = fx_get_param(FX_REVERB, 1), retq = (fx_get_param(FX_REVERB, 2) * 32768) / 100;   /* R203 (6 Dec 2026): 100 = unity, 127 = x1.27 (+2.1 dB); Q15, max 41,615 */
    int32_t dc = damp_coef(fx_get_param(FX_REVERB, 3));
    uint32_t k, j, c;
    if (tv != s_rv_gtime) rv_set_gains(tv);
    for (k = 0; k < 8u; k++) {
        int32_t acc = 0, y[RV_N], a, b, lo, ro;
        int loud = 0;
#ifdef FMX_RUNTIME_RATE
        uint32_t sb = SUB_B(k), n = SUB_B(k + 1u) - sb;
        acc = sub_in(in + sb, n);
#else
        for (j = 0; j < SUB; j++) acc += in[k * SUB + j] >> SUB_LOG2;
#endif
        s_rv_in1 += (acc - s_rv_in1) >> 1;                 /* 2-pole low-pass at the slow rate */
        s_rv_in2 += (s_rv_in1 - s_rv_in2) >> 1;
        acc = s_rv_in2 >> 2;                               /* headroom for the four combs */
        for (c = 0; c < RV_N; c++) {
            uint32_t at = (uint32_t)RV_OFS[c] + s_rv_idx[c];
            int32_t v = s_rv_buf[at], wr;
            s_rv_lp[c] += Q_DSP_MUL_Q15U(v - s_rv_lp[c], dc);   /* dc, retq 0..2^15: the same value (2 Dec) */
            wr = clamp_to(acc + Q_DSP_MUL_Q30(s_rv_g[c], s_rv_lp[c]), RV_LIM);
            s_rv_buf[at] = wr;
            if (wr >= SILENT || wr <= -SILENT) loud = 1;
            y[c] = v;
            s_rv_idx[c]++;
            if (s_rv_idx[c] >= RV_LEN[c]) s_rv_idx[c] = 0;
        }
        if (loud) s_rv_since = 0; else if (s_rv_since < 0xFFFFFFu) s_rv_since++;
        a = y[0] + y[2]; b = y[1] + y[3];
        lo = Q_DSP_MUL_Q15U(a + (b >> 1), retq);
        ro = Q_DSP_MUL_Q15U(b + (a >> 1), retq);
#ifdef FMX_RUNTIME_RATE
        (void)j;
        sub_out(ol + sb, n, s_rv_pl, lo);
        sub_out(orr + sb, n, s_rv_pr, ro);
#else
        for (j = 0; j < SUB; j++) {
            ol[k * SUB + j]  = s_rv_pl + (((lo - s_rv_pl) >> SUB_LOG2) * (int32_t)(j + 1u));
            orr[k * SUB + j] = s_rv_pr + (((ro - s_rv_pr) >> SUB_LOG2) * (int32_t)(j + 1u));
        }
#endif
        s_rv_pl = lo; s_rv_pr = ro;
    }
}
