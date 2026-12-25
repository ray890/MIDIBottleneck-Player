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
/* fx_filter.c - the insert filter (blueprint 11.4.2, WP-11-6) and fx_recip_q30(). Own code.
 *
 * 2-pole state-variable filter, trapezoidal form. TYPE 0 = low-pass, 1 = band-pass, 2 = high-pass.
 * Coefficients a1..a3 (Q30) are recomputed in AUDIO once per quantum when CUTOFF or RESONANCE
 * moved, from FX_SVF_G / FX_SVF_K. The cutoff index moves at most 2 table steps per quantum
 * (full sweep 93 ms); the resonance index at most 4. The input is clamped to +-4.0 (2^26).
 * Safety beyond the blueprint (DESIGN): v1, v2 and the states are clamped to +-2^29 (32.0), so a
 * 32-bit sum can never wrap, whatever the resonance.
 * Audio-path code: FMX_RAMCODE, no 64-bit types, no libc. 4 multiplications per channel (5 high-pass). */
#include "fx.h"
#include "fx_eff.h"
#include "fx_tables.h"
#include "../core/qmath.h"

#define SILENT 256
#define IN_LIM (1 << 26)
#define ST_LIM (1 << 29)
#define ONE24 (1 << 24)
#define ONE30 (1 << 30)

/* ctx: AUDIO. 1 / d in Q30 for d in Q24, 1.0 <= d <= 63.9 (below 1.0 the answer is clamped to 1.0).
   One 32-bit division gives 12 bits, one Newton step r + r (1 - d r) takes it to better than 2^-20. */
FMX_RAMCODE int32_t fx_recip_q30(int32_t d_q24)
{
    int32_t dq, r, t;
    if (d_q24 < ONE24) return ONE30;
    if (d_q24 > (63 << 24)) d_q24 = 63 << 24;
    dq = d_q24 >> 10;                                          /* Q14, 2^14 .. 2^20 */
    r = (int32_t)(0x40000000u / (uint32_t)dq) << 14;           /* 1/d: Q16 estimate shifted to Q30 */
    t = Q_DSP_MUL_Q24(d_q24, r);                               /* d r, Q30, about 1.0 */
    return r + Q_DSP_MUL_Q30(r, ONE30 - t);
}

static int32_t s_ic1_l, s_ic2_l, s_ic1_r, s_ic2_r;
static int32_t s_ci, s_ri;                  /* current cutoff and resonance table indices */
static int32_t s_a1, s_a2, s_a3, s_k;
static int32_t s_have;                      /* coefficients valid for (s_ci, s_ri) */
static uint8_t s_snap;

static FMX_RAMCODE int32_t step_to(int32_t cur, int32_t tgt, int32_t max) /* ctx: AUDIO */
{
    if (tgt > cur + max) return cur + max;
    if (tgt < cur - max) return cur - max;
    return tgt;
}

static FMX_RAMCODE void coefs(void) /* ctx: AUDIO */
{
    int32_t g = FX_SVF_G[s_ci], k = FX_SVF_K[s_ri];
    int32_t den = ONE24 + Q_DSP_MUL_Q24(g, g + k);
    s_a1 = fx_recip_q30(den);
    s_a2 = Q_DSP_MUL_Q24(g, s_a1);
    s_a3 = Q_DSP_MUL_Q24(g, s_a2);
    s_k = k;
    s_have = 1;
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_filter_clear(void)
{
    s_ic1_l = 0; s_ic2_l = 0; s_ic1_r = 0; s_ic2_r = 0; s_snap = 1; s_have = 0;
}

static FMX_RAMCODE int32_t lim_st(int32_t x) /* ctx: AUDIO */
{
    return x > ST_LIM ? ST_LIM : (x < -ST_LIM ? -ST_LIM : x);
}

static FMX_RAMCODE int32_t svf_sample(int32_t x, int32_t type, int32_t *ic1p, int32_t *ic2p) /* ctx: AUDIO */
{
    int32_t in = x > IN_LIM ? IN_LIM : (x < -IN_LIM ? -IN_LIM : x);
    int32_t ic1 = *ic1p, ic2 = *ic2p, v3 = in - ic2, v1, v2, out;
    v1 = lim_st(Q_DSP_MUL_Q30(s_a1, ic1) + Q_DSP_MUL_Q30(s_a2, v3));
    v2 = lim_st(ic2 + Q_DSP_MUL_Q30(s_a2, ic1) + Q_DSP_MUL_Q30(s_a3, v3));
    *ic1p = lim_st(2 * v1 - ic1);
    *ic2p = lim_st(2 * v2 - ic2);
    if (type == 0) out = v2;
    else if (type == 1) out = v1;
    else out = in - Q_DSP_MUL_Q24(s_k, v1) - v2;
    return out;
}

/* ctx: AUDIO */
FMX_RAMCODE int fx_filter_tail_low(void)
{
    int32_t a = s_ic1_l, b = s_ic2_l, c = s_ic1_r, d = s_ic2_r;
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    if (c < 0) c = -c;
    if (d < 0) d = -d;
    return a < SILENT && b < SILENT && c < SILENT && d < SILENT;
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_filter_run(int32_t *l, int32_t *r)
{
    int32_t type = fx_get_param(FX_FILTER, 1), ct = fx_get_param(FX_FILTER, 2), rt = fx_get_param(FX_FILTER, 3);
    uint32_t i;
    if (s_snap) { s_ci = ct; s_ri = rt; s_snap = 0; coefs(); }
    else {
        int32_t nc = step_to(s_ci, ct, 2), nr = step_to(s_ri, rt, 4);
        if (nc != s_ci || nr != s_ri || !s_have) { s_ci = nc; s_ri = nr; coefs(); }
    }
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        l[i] = svf_sample(l[i], type, &s_ic1_l, &s_ic2_l);
        r[i] = svf_sample(r[i], type, &s_ic1_r, &s_ic2_r);
    }
}
