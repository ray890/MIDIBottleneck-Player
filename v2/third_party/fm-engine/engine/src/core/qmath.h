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
/* qmath.h - fixed-point multiply helpers, rule R7 (blueprint section 2.6, WP-02-7).
 *
 * The FM-1's processor sometimes corrupts a register when a 32 x 32 -> 64-bit multiply
 * sits in line next to 16-bit (and, more rarely, 32-bit) memory reads. The cure measured
 * by the Felucca project is to keep every such multiply in a separate, never-inlined
 * function. So in AUDIO, CORE1 and PUMP code the only place a 64-bit multiplication may
 * be written is qmath.c; everything else calls these functions.
 *
 * Every function returns (int32_t)(((int64_t)a * b) >> shift): the exact 64-bit product,
 * shifted right arithmetically (rounding towards minus infinity), then truncated to its
 * low 32 bits (two's complement wrap; no saturation).
 *
 * Build settings:
 *   FMX_MUL64_OUTLINE   1 (default, product builds): the helpers are real functions in
 *                       qmath.c, marked FMX_NOINLINE. 0: bench firmware P0-C only, to
 *                       measure their cost; the same bodies are compiled in line.
 *   FMX_DSP_MUL_METHOD  1, 2 or 3 (default 1): the body of the Q_DSP_MUL_* macros for
 *                       per-sample DSP code, chosen by gate G-02-5.
 *                       1 = split 32-bit multiplication of 16-bit halves (exact, no 64-bit
 *                           multiply instruction); 2 = single-precision floating point
 *                           (NOT bit-exact: about 24 significant bits); 3 = the q_mul_*
 *                           helpers (exact, known safe, known slow).
 */
#ifndef QMATH_H
#define QMATH_H

#include <stdint.h>
#include "fmx_attrs.h"

#ifndef FMX_MUL64_OUTLINE
#define FMX_MUL64_OUTLINE 1
#endif
#ifndef FMX_DSP_MUL_METHOD
#define FMX_DSP_MUL_METHOD 1
#endif

#if FMX_MUL64_OUTLINE
FMX_NOINLINE int32_t q_mul_shr(int32_t a, int32_t b, uint32_t shift); /* ctx: ANY. shift 0..63 */
FMX_NOINLINE int32_t q_mul_q31(int32_t a, int32_t b);                 /* ctx: ANY. shift 31 */
FMX_NOINLINE int32_t q_mul_q30(int32_t a, int32_t b);                 /* ctx: ANY. shift 30 */
/* O-12-15: q_mul_q30() and, in *fr, bits 14..29 of the product (see q_split_mul_q30_fr). */
FMX_NOINLINE int32_t q_mul_q30_fr(int32_t a, int32_t b, uint32_t *fr); /* ctx: ANY */
FMX_NOINLINE int32_t q_mul_q24(int32_t a, int32_t b);                 /* ctx: ANY. shift 24 */
FMX_NOINLINE int32_t q_mul_q23(int32_t a, int32_t b);                 /* ctx: ANY. shift 23 */
/* WP-04-3: unsigned first factor. Returns (int32_t)(((int64_t)a * b) >> shift) with a taken
   as 0..2^32-1 (the product always fits int64_t). shift 0..63. */
FMX_NOINLINE int32_t q_mulu_shr(uint32_t a, int32_t b, uint32_t shift); /* ctx: ANY */
#else
/* Measurement build only: the bodies from qmath.c, compiled in line in each user. The
   64-bit text stays in qmath.c, so the source check still sees it in one place. */
#define QMATH_INLINE_IMPL 1
#include "qmath.c"
#undef QMATH_INLINE_IMPL
#endif

/* ---- Method 1: exact product from 16-bit halves, 32-bit multiplies only ----------
   q_split_mul_shr() returns exactly what q_mul_shr() returns, for shift 0..63, without
   any 64-bit type or 64-bit multiply instruction. Four 16 x 16 -> 32 multiplies. */
/* FMX_RAMCODE: JieLi clang 4.0.1 does not inline across sections (WP-04-6), so a helper
 * called from RAM-placed audio code must be in the RAM section too. */
static inline FMX_RAMCODE int32_t q_split_mul_shr(int32_t a, int32_t b, uint32_t shift) /* ctx: ANY */
{
    uint32_t ua = (a < 0) ? 0u - (uint32_t)a : (uint32_t)a;   /* |a|, 0..2^31 */
    uint32_t ub = (b < 0) ? 0u - (uint32_t)b : (uint32_t)b;
    uint32_t al = ua & 0xFFFFu, ah = ua >> 16;
    uint32_t bl = ub & 0xFFFFu, bh = ub >> 16;
    uint32_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint32_t mid = (ll >> 16) + (lh & 0xFFFFu) + (hl & 0xFFFFu);   /* < 3 * 2^16 */
    uint32_t lo = (ll & 0xFFFFu) | (mid << 16);
    uint32_t hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
    if ((a < 0) != (b < 0)) {                     /* negate the 64-bit magnitude */
        lo = ~lo + 1u;
        hi = ~hi + (lo == 0u ? 1u : 0u);
    }
    /* arithmetic shift right of hi:lo, keep the low 32 bits */
    if (shift == 0u)
        return (int32_t)lo;
    if (shift < 32u)
        return (int32_t)((lo >> shift) | (hi << (32u - shift)));
    if (shift == 32u)
        return (int32_t)hi;
    /* shift 33..63: sign-extending shift of hi, done without relying on signed >> */
    {
        uint32_t s = shift - 32u;
        uint32_t r = hi >> s;
        if (hi & 0x80000000u)
            r |= ~(0xFFFFFFFFu >> s);
        return (int32_t)r;
    }
}

/* O-12-15 (EQ low-band error feedback): the same product as q_split_mul_shr(a, b, 30) and,
   in *fr, its 16 top fraction bits: floor((P mod 2^30) / 2^14), 0..65535, where P = a * b
   exactly and "mod" is the non-negative remainder. So P / 2^30 = return + *fr / 2^16 + a
   rest below 2^-16. Four 16 x 16 -> 32 multiplies, no 64-bit type. */
static inline FMX_RAMCODE int32_t q_split_mul_q30_fr(int32_t a, int32_t b, uint32_t *fr) /* ctx: ANY */
{
    uint32_t ua = (a < 0) ? 0u - (uint32_t)a : (uint32_t)a;
    uint32_t ub = (b < 0) ? 0u - (uint32_t)b : (uint32_t)b;
    uint32_t al = ua & 0xFFFFu, ah = ua >> 16;
    uint32_t bl = ub & 0xFFFFu, bh = ub >> 16;
    uint32_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint32_t mid = (ll >> 16) + (lh & 0xFFFFu) + (hl & 0xFFFFu);
    uint32_t lo = (ll & 0xFFFFu) | (mid << 16);
    uint32_t hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
    if ((a < 0) != (b < 0)) {
        lo = ~lo + 1u;
        hi = ~hi + (lo == 0u ? 1u : 0u);
    }
    *fr = (lo >> 14) & 0xFFFFu;   /* bits 14..29 of the two's-complement product */
    return (int32_t)((lo >> 30) | (hi << 2));
}

#if FMX_DSP_MUL_METHOD == 1
#define Q_DSP_MUL_Q30_FR(a, b, fr) q_split_mul_q30_fr((a), (b), (fr))
#define Q_DSP_MUL_Q30(a, b) q_split_mul_shr((a), (b), 30u)
#define Q_DSP_MUL_Q24(a, b) q_split_mul_shr((a), (b), 24u)
#define Q_DSP_MUL_Q15(a, b) q_split_mul_shr((a), (b), 15u)
#elif FMX_DSP_MUL_METHOD == 2
/* Single precision: rounds the product to 24 significant bits, then truncates towards
   zero on conversion. Not bit-exact with methods 1 and 3. */
#define Q_DSP_MUL_FLT(a, b, scale) ((int32_t)((float)(a) * (float)(b) * (scale)))
#define Q_DSP_MUL_Q30(a, b) Q_DSP_MUL_FLT((a), (b), 9.31322574615478515625e-10f) /* 2^-30 */
/* No exact fraction in single precision: *fr = 0, so error feedback has no effect. */
#define Q_DSP_MUL_Q30_FR(a, b, fr) ((*(fr) = 0u), Q_DSP_MUL_Q30((a), (b)))
#define Q_DSP_MUL_Q24(a, b) Q_DSP_MUL_FLT((a), (b), 5.9604644775390625e-8f)      /* 2^-24 */
#define Q_DSP_MUL_Q15(a, b) Q_DSP_MUL_FLT((a), (b), 3.0517578125e-5f)            /* 2^-15 */
#elif FMX_DSP_MUL_METHOD == 3
#define Q_DSP_MUL_Q30(a, b) q_mul_q30((a), (b))
#define Q_DSP_MUL_Q30_FR(a, b, fr) q_mul_q30_fr((a), (b), (fr))
#define Q_DSP_MUL_Q24(a, b) q_mul_q24((a), (b))
#define Q_DSP_MUL_Q15(a, b) q_mul_shr((a), (b), 15u)
#else
#error "FMX_DSP_MUL_METHOD must be 1, 2 or 3"
#endif

/* 2 Dec 2026 (speed-up, lossless; first used in mixer.c that morning, shared here since the second pass):
   q_mul_q15_u(x, g) = floor(x g / 2^15) for a gain 0 <= g <= 2^15 and any int32 x, with two 32-bit
   multiplications instead of the split multiply's four, the sign handling and the 64-bit negate. With
   x = xh 2^15 + xl (xh = floor(x / 2^15), -2^16 <= xh < 2^16, 0 <= xl < 2^15) the product is
   xh g + floor(xl g / 2^15). No overflow: |xh g| <= 2^31 (-2^31 only at xh = -2^16), xl g < 2^30, and the sum is
   the result itself, which lies between 0 and x. xh is x's top 17 bits sign-extended without a signed shift.
   Bit for bit the same as q_split_mul_shr(x, g, 15) and q_mul_shr(x, g, 15) (methods 1 and 3) and, for the same
   g, as Q_DSP_MUL_Q30(x, g << 15) under methods 1 and 3; at g = 2^15 it returns x exactly (handover
   speedup-mixer2-1202.md: exhaustive gain range x 3,014 values per comparison). Q_DSP_MUL_Q15U is it under
   methods 1 and 3 and Q_DSP_MUL_Q15 under method 2 (float), so method 2's output is unchanged too. */
static inline FMX_RAMCODE int32_t q_mul_q15_u(int32_t x, int32_t g) /* ctx: ANY */
{
    uint32_t xl = (uint32_t)x & 0x7FFFu;
    int32_t xh = (int32_t)(((uint32_t)x >> 15) ^ (1u << 16)) - (int32_t)(1u << 16);  /* sign extension of bit 16 (written as shifts: the build's address check reads 0x10000u as a register address) */
    return xh * g + (int32_t)((xl * (uint32_t)g) >> 15);
}

/* floor(x / 2): the same value as q_split_mul_shr(x, 1, 1u) for every int32 x (checked over all 2^32), without
   a multiply and without a signed shift. */
static inline FMX_RAMCODE int32_t q_half_floor(int32_t x) /* ctx: ANY */
{
    return (int32_t)(((uint32_t)x >> 1) ^ 0x40000000u) - 0x40000000;
}

#if FMX_DSP_MUL_METHOD == 2
#define Q_DSP_MUL_Q15U(x, g) Q_DSP_MUL_Q15((x), (g))
#else
#define Q_DSP_MUL_Q15U(x, g) q_mul_q15_u((x), (g))
#endif

#endif /* QMATH_H */
