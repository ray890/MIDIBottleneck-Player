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
/* eq_math.c - power-of-ten table lookup and coefficient normaliser (WP-12-1, blueprint 12.2).
 * Every 64-bit multiply goes through qmath.h (rule R7); no 64-bit type is used here. */
#include "eq.h"
#include "../core/qmath.h"
/* WP-12-5: the whole file is RAM code now (eq_bq_normalise is called from AUDIO by spk_recalc), so its calls
   to the q_mul_* helpers are direct RAM-to-RAM calls, not far calls: FMX_FAR is plain in this file. */
#undef FMX_FAR
#define FMX_FAR(fn) (fn)

/* 10^(e/800) in Q24. e = 80*m + k, m = -40..+15, k = 0..79:
   result = EQ_POW_DEC[m + 40] (Q24) * EQ_POW_FRAC[k] (Q30) >> 30.
   Accuracy: within 2^-22 relative plus 2 LSB of Q24 (the Q24 grid itself limits small
   results; the table form of the blueprint cannot do better). */
FMX_RAMCODE uint32_t eq_pow10_800_q24(int32_t e) /* ctx: ANY */
{
    uint32_t t;
    if (e < -3200) e = -3200;
    if (e > 1200) e = 1200;
    t = (uint32_t)(e + 3200);                        /* 0..4400 = 80 * (m + 40) + k */
    return (uint32_t)q_mul_q30(EQ_POW_DEC[t / 80u], EQ_POW_FRAC[t % 80u]);
}

static FMX_RAMCODE uint32_t eqm_mag(int32_t v) { return (v < 0) ? 0u - (uint32_t)v : (uint32_t)v; }

/* Divide the six raw cookbook values by a0 (see blueprint 12.2).
   a0 = 2^p * 2^-24 * x with x in [1, 2) (p = index of a0's top bit). r = 1/x in Q30 from one
   32-bit division and two Newton steps. Then coefficient = raw * r * 2^(24 - p) * 2^-54 shifted
   to Q28 (b) or Q30 (a): shifts p + 2 and p. A first pass with one more shift bit (a value
   range one bit wider) proves that every result is in range before the final pass. */
FMX_RAMCODE int eq_bq_normalise(const int32_t raw_q24[6], eq_bq_coef_t *out) /* ctx: ANY */
{
    int32_t a0 = raw_q24[3], r, a0n, t;
    uint32_t u, e;
    unsigned p;
    int32_t b0, b1, b2, a1, a2;

    if (a0 <= 0) return 0;
    u = (uint32_t)a0;
    p = 0;
    while ((u >> p) > 1u) p++;                       /* 0..30 */

    /* exact range test of |b| < 8*a0, |a1| < 2*a0, |a2| < a0 (without overflow) */
    if (a0 < (1 << 28) && eqm_mag(raw_q24[0]) >= (u << 3)) return 0;
    if (a0 < (1 << 28) && eqm_mag(raw_q24[1]) >= (u << 3)) return 0;
    if (a0 < (1 << 28) && eqm_mag(raw_q24[2]) >= (u << 3)) return 0;
    if (a0 < (1 << 30) && eqm_mag(raw_q24[4]) >= (u << 1)) return 0;
    if (eqm_mag(raw_q24[5]) >= u) return 0;

    a0n = (int32_t)(u << (30u - p));                 /* x in Q30, 2^30 .. 2^31 - 1 */
    r = (int32_t)((0xFFFFFFFFu / ((uint32_t)a0n >> 15)) << 13);  /* 1/x, Q30, 15 bits good */
    t = FMX_FAR(q_mul_q30)(a0n, r);                           /* about 1.0 */
    e = 0x80000000u - (uint32_t)t;                   /* 2 - x*r */
    r = FMX_FAR(q_mul_q30)(r, (int32_t)e);
    t = FMX_FAR(q_mul_q30)(a0n, r);
    e = 0x80000000u - (uint32_t)t;
    r = FMX_FAR(q_mul_q30)(r, (int32_t)e);

    /* pass 1, one bit wider: Q27 for b (limit 8 = 2^30), Q29 for a (limit 2 = 2^30, 1 = 2^29) */
    b0 = FMX_FAR(q_mul_shr)(raw_q24[0], r, p + 3u);
    b1 = FMX_FAR(q_mul_shr)(raw_q24[1], r, p + 3u);
    b2 = FMX_FAR(q_mul_shr)(raw_q24[2], r, p + 3u);
    a1 = FMX_FAR(q_mul_shr)(raw_q24[4], r, p + 1u);
    a2 = FMX_FAR(q_mul_shr)(raw_q24[5], r, p + 1u);
    if (b0 <= -(1 << 30) || b0 >= (1 << 30)) return 0;
    if (b1 <= -(1 << 30) || b1 >= (1 << 30)) return 0;
    if (b2 <= -(1 << 30) || b2 >= (1 << 30)) return 0;
    if (a1 <= -(1 << 30) || a1 >= (1 << 30)) return 0;
    if (a2 <= -(1 << 29) || a2 >= (1 << 29)) return 0;

    /* pass 2: full precision, cannot wrap now */
    out->b0 = FMX_FAR(q_mul_shr)(raw_q24[0], r, p + 2u);
    out->b1 = FMX_FAR(q_mul_shr)(raw_q24[1], r, p + 2u);
    out->b2 = FMX_FAR(q_mul_shr)(raw_q24[2], r, p + 2u);
    out->a1 = FMX_FAR(q_mul_shr)(raw_q24[4], r, p);
    out->a2 = FMX_FAR(q_mul_shr)(raw_q24[5], r, p);
    return 1;
}
