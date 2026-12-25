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
/* fmx_rate.c - the portable package's sample rate chosen at start-up (build switch FMX_RUNTIME_RATE; never in
 * the FM-1 firmware). Own code, GPL-3.0-only.
 *
 * fmx_rate_set(rate) works out every per-sample value the firmware keeps as a constant or a stored table for
 * its fixed 44,100 Hz: the pitch table (fm_freq_lut, the integer formula of dx7math.c freq_lut_acquire), the
 * filter, phaser and distortion-tone tables (fxgen.py's formulas), the chorus delays, limiter times and the test
 * tone. At 44,100 and 22,050 Hz the formulas use fxgen.py's true rates (44,117.647 and 22,058.824 Hz), so every
 * value equals the stored tables of the fixed-rate builds (checked by test/test_rate.c tables).
 * fmx_rate_block() sets the next block's quantum: the quantum keeps 1.451 ms, so it holds 64 x rate / 44,100
 * frames on average; the whole frames are spread evenly (Bresenham), both quanta of a block alike. */
#include <stdint.h>
#include "core/fmx_config.h"
#include "fm_engine/fm_math.h"
#include "fx/fx_tables.h"
#include "fmx_rate.h"

uint32_t g_fmx_rate_hz = 44100u, g_fmx_q = 64u, g_fmx_ramp_in = 512u, g_fmx_ramp_out = 256u;
uint32_t g_fmx_tone_step = 42852281u, g_fmx_lim_hold = 1024u, g_fmx_lim_rel = 4096u;
int32_t  g_fmx_ch_center = 28914483, g_fmx_ch_depth = 4240, g_fm_freq_adj = 0;
int32_t  fm_freq_lut[FM_FREQ_LUT_N];
int32_t  FX_SVF_G[128], FX_AP_A[64], FX_DIST_TONE[128];

static uint64_t s_blocks;  /* blocks rendered since start-up */

/* ---- integer arithmetic only (no floating-point unit needed: 386 and 486SX, R127) ----
   Unsigned fixed point with 60 fraction bits ("Q60", values below 16), products and quotients through a
   128-bit intermediate. About 18 decimal digits: finer than the double formulas they replace (fxgen.py's),
   so at 44,100 and 22,050 Hz every value equals the stored tables (test/test_tables.c) and elsewhere the
   double formulas within 1 unit (test/test_rate_int.c). */
#define Q60_ONE   ((uint64_t)1 << 60)
#define Q60_PI    3622009729038561421ull      /* pi x 2^60 */
#define Q60_LN2   799144290325165979ull       /* ln 2 x 2^60 */
#define Q60_P49   564931537257355018ull       /* 0.49 x 2^60 */
typedef struct { uint64_t hi, lo; } fmx_u128;
static fmx_u128 mul128(uint64_t a, uint64_t b)
{
    const uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
    const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    fmx_u128 r;
    r.lo = (mid << 32) | (uint32_t)p00;
    r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    return r;
}
static uint64_t div128(fmx_u128 n, uint64_t d)  /* n / d, the quotient must fit 64 bits (n.hi < d) */
{
    uint64_t q = 0u, rem = n.hi;
    int i;
    for (i = 63; i >= 0; i--) {
        const uint64_t top = rem >> 63;
        rem = (rem << 1) | ((n.lo >> i) & 1u);
        q <<= 1;
        if (top || rem >= d) { rem -= d; q |= 1u; }
    }
    return q;
}
static uint64_t qmul(uint64_t a, uint64_t b) { const fmx_u128 p = mul128(a, b); return (p.hi << 4) | (p.lo >> 60); }
static uint64_t qdiv(uint64_t a, uint64_t b)    /* a / b, both Q60, quotient below 16 */
{
    fmx_u128 n; n.hi = a >> 4; n.lo = a << 60;
    return div128(n, b);
}
static uint64_t qfrac(uint64_t num, uint64_t den)   /* num / den as Q60 (num / den below 16) */
{
    fmx_u128 n; n.hi = num >> 4; n.lo = num << 60;
    return div128(n, den);
}
static uint64_t qexp(uint64_t x)                 /* e^x for 0 <= x < 1, Q60 (Taylor series) */
{
    uint64_t sum = Q60_ONE, term = Q60_ONE;
    uint32_t k;
    for (k = 1u; k < 40u && term; k++) { term = qmul(term, x) / k; sum += term; }
    return sum;
}
/* 2^(num / den) = 2^n x m, m in [1, 2) as Q60 */
static uint64_t qexp2(uint64_t num, uint64_t den, uint32_t *n)
{
    *n = (uint32_t)(num / den);
    return qexp(qmul(qfrac(num % den, den), Q60_LN2));
}
/* sin and cos of pi x ratio, for 0 <= ratio < 1/2 (Q60), Taylor series (all terms positive, summed apart) */
static void qsincos_pi(uint64_t ratio, uint64_t *s, uint64_t *c)
{
    const uint64_t t = qmul(ratio, Q60_PI);
    uint64_t sp = 0u, sn = 0u, cp = 0u, cn = 0u, term = t;   /* term = t^k / k! */
    uint32_t k;
    for (k = 1u; k < 60u && term; k++) {
        if (k & 1u) { if ((k & 3u) == 1u) sp += term; else sn += term; }
        else        { if ((k & 3u) == 0u) cp += term; else cn += term; }
        term = qmul(term, t) / (k + 1u);
    }
    *s = sp - sn; *c = Q60_ONE + cp - cn;
}
/* round(tan(pi x ratio) x 2^24) for 0 <= ratio < 1/2 (Q60) */
static int64_t qtan_q24(uint64_t ratio)
{
    uint64_t s, c;
    fmx_u128 n;
    qsincos_pi(ratio, &s, &c);
    n.hi = s >> 40; n.lo = s << 24;                  /* (s x 2^24 + c / 2) / c */
    n.lo += c / 2u; if (n.lo < c / 2u) n.hi++;
    return (int64_t)div128(n, c);
}
static int32_t q30_round(uint64_t mag, int neg)  /* Q60 magnitude -> Q30, rounded to nearest */
{
    const int64_t v = (int64_t)((mag + ((uint64_t)1 << 29)) >> 30);
    return (int32_t)(neg ? -v : v);
}
/* frequency / sample rate as Q60: base x 2^(num / den) Hz over fs_milli thousandths of a Hz */
static uint64_t qratio(uint32_t base, uint64_t num, uint64_t den, uint64_t fs_milli)
{
    uint32_t n;
    const uint64_t m = qexp2(num, den, &n);
    return div128(mul128(m, ((uint64_t)base * 1000u) << n), fs_milli);
}

/* the tables for rate r (no engine state): also used by test_rate.c to compare with the stored tables */
void fmx_rate_tables(uint32_t r, int32_t *lut, int32_t *adj, int32_t *svf_g, int32_t *ap_a, int32_t *dtone)
{
    /* fxgen.py's rates: 44,117.647 and 22,058.824 Hz stand for 44,100 and 22,050 Hz (thousandths of a Hz) */
    const uint64_t fs = r == 44100u ? 44117647u : r == 22050u ? 22058824u : (uint64_t)r * 1000u;
    const int64_t g127 = qtan_q24(qratio(40u, 88u * 127u, 1270u, 44117647u));   /* fxgen svf_g[127] */
    int i, a = 0;
    for (i = 0; i < FM_FREQ_LUT_N; i++)
        if ((((uint64_t)fm_exp2_fixed(i * (1 << 14), 30) << 14) + r / 2u) / r > (uint64_t)INT32_MAX) a = 1;
    for (i = 0; i < FM_FREQ_LUT_N; i++) {
        uint64_t m = (uint64_t)fm_exp2_fixed(i * (1 << 14), 30) << 14;
        uint64_t d = (uint64_t)r << a;           /* a = 1: the value for twice the rate, fm_freq shifts one less */
        lut[i] = (int32_t)((m + d / 2u) / d);
    }
    *adj = a;
    for (i = 0; i < 128; i++) {
        /* filter: f = 40 x 2^(8.8 i / 127) Hz, g = tan(pi f / fs) in Q24, at most g127 (and g127 from 0.49 fs on) */
        const uint64_t rf = qratio(40u, 88u * (uint64_t)i, 1270u, fs);
        const int64_t g = rf < Q60_P49 ? qtan_q24(rf) : g127;
        /* distortion tone: fc = 400 x 2^(5.64 i / 127) Hz, 1 - e^(-2 pi fc / fs) in Q30 */
        const uint64_t y = 2u * qmul(qratio(400u, 564u * (uint64_t)i, 12700u, fs), Q60_PI);   /* below 16 from 8,000 Hz */
        const uint32_t k = (uint32_t)(y / Q60_LN2);     /* y = k ln 2 + rest: e^-y = 2^-k / e^rest */
        const uint64_t e = qdiv(Q60_ONE, qexp(y - (uint64_t)k * Q60_LN2)) >> k;
        svf_g[i] = (int32_t)(g < g127 ? g : g127);
        dtone[i] = q30_round(Q60_ONE - e, 0);
    }
    for (i = 0; i < 64; i++) {
        /* phaser: f = 100 x 64^(i / 63) Hz, t = tan(pi f / fs), a = (t - 1) / (t + 1) in Q30. f at most 0.49 fs:
           below 12,800 Hz the top entries would otherwise pass half the rate (t < 0, |a| > 1: an unstable
           all-pass; the double formula overflowed there). No change at 22,050 Hz and above. */
        uint64_t rp = qratio(100u, 2u * (uint64_t)i, 21u, fs), s, c;
        if (rp > Q60_P49) rp = Q60_P49;
        qsincos_pi(rp, &s, &c);                          /* (t - 1) / (t + 1) = (s - c) / (s + c) */
        ap_a[i] = s >= c ? q30_round(qdiv(s - c, s + c), 0) : q30_round(qdiv(c - s, s + c), 1);
    }
}

int fmx_rate_set(uint32_t r)
{
    if (r < FMX_RATE_MIN_HZ || r > FMX_RATE_MAX_HZ) return -1;
    g_fmx_rate_hz = r;
    fmx_rate_tables(r, fm_freq_lut, &g_fm_freq_adj, FX_SVF_G, FX_AP_A, FX_DIST_TONE);
    g_fmx_tone_step = (uint32_t)(((uint64_t)42852281u * 44100u + r / 2u) / r);   /* = 42852281 x 2 at 22,050 */
    g_fmx_lim_hold = (1024u * r + 22050u) / 44100u;
    g_fmx_lim_rel = (4096u * r + 22050u) / 44100u;
    g_fmx_ch_center = (int32_t)((uint64_t)28914483u * r / 44100u);
    g_fmx_ch_depth = (int32_t)((uint64_t)4240u * r / 44100u);
    s_blocks = 0;
    (void)fmx_rate_block();   /* block 0's quantum for the start-up code; the first block computes it again */
    s_blocks = 0;
    return 0;
}

/* the frame count of a coming block without changing anything: ahead = 0 is the block fmx_rate_block() computes
   next, 1 the one after (the same formula; FM Core drop 2, fmsynth_block_frames()) */
uint32_t fmx_rate_peek(uint32_t ahead)
{
    uint64_t n = s_blocks + ahead, k = 64u * (uint64_t)g_fmx_rate_hz;
    return 2u * (uint32_t)((n + 1u) * k / 44100u - n * k / 44100u);
}

uint32_t fmx_rate_block(void)
{
    uint64_t n = s_blocks++, k = 64u * (uint64_t)g_fmx_rate_hz;
    g_fmx_q = (uint32_t)((n + 1u) * k / 44100u - n * k / 44100u);
    g_fmx_ramp_in = (32768u + g_fmx_q - 1u) / g_fmx_q;
    g_fmx_ramp_out = (16384u + g_fmx_q - 1u) / g_fmx_q;
    return 2u * g_fmx_q;
}
