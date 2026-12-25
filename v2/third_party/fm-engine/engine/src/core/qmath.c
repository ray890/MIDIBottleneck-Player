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
/* qmath.c - the only file where AUDIO, CORE1 or PUMP code may write a 64-bit
 * multiplication (rule R7, blueprint section 2.6). See qmath.h for the contract.
 *
 * Normally compiled on its own (FMX_MUL64_OUTLINE = 1). With FMX_MUL64_OUTLINE = 0
 * (bench firmware P0-C only) qmath.h includes this file with QMATH_INLINE_IMPL set, and
 * the same bodies become static inline functions in each user. */
#ifndef QMATH_INLINE_IMPL
#include "qmath.h"
#include "fmx_lossy.h"
#include "fmx_opsteps.h"
/* PERF QUIET (4 Dec 2026, fmx_lossy.h): the run-time quiet-operator threshold. Kept here, not in an engine file,
   because every engine and every engine test links qmath.c; it is data, not a 64-bit multiplication. */
uint16_t g_fmx_quiet_units = FMX_QUIET_UNITS;
uint8_t g_fmx_op_limit = 0u;                     /* OPERATOR LIMIT (5 Dec, fmx_lossy.h): 0 = off */
fmx_ops_t g_fmx_ops = { 0u, 0u, 0xFFFFFFFFu, 0u, 0u, 0u };   /* simpler notes under load (fmx_opsteps.h): never, until the governor asks */
#endif

#if defined(QMATH_INLINE_IMPL) || FMX_MUL64_OUTLINE

#ifdef QMATH_INLINE_IMPL
#define QMATH_FN static inline
#else
#define QMATH_FN FMX_NOINLINE FMX_RAMCODE
#endif

/* Arithmetic shift of a signed 64-bit value. GCC and clang shift signed values
   arithmetically; this is checked by the unit test on the host. */
QMATH_FN int32_t q_mul_shr(int32_t a, int32_t b, uint32_t shift)
{
    int64_t p = (int64_t)a * (int64_t)b;
    return (int32_t)(uint32_t)(uint64_t)(p >> (shift & 63u));
}

QMATH_FN int32_t q_mul_q31(int32_t a, int32_t b)
{
    return (int32_t)(uint32_t)(uint64_t)(((int64_t)a * (int64_t)b) >> 31);
}

QMATH_FN int32_t q_mul_q30(int32_t a, int32_t b)
{
    return (int32_t)(uint32_t)(uint64_t)(((int64_t)a * (int64_t)b) >> 30);
}

/* O-12-15: the product's bits 14..29 as well (the low 32 bits of the two's-complement
   product are the same however the shift is written). */
QMATH_FN int32_t q_mul_q30_fr(int32_t a, int32_t b, uint32_t *fr)
{
    int64_t p = (int64_t)a * (int64_t)b;
    *fr = ((uint32_t)(uint64_t)p >> 14) & 0xFFFFu;
    return (int32_t)(uint32_t)(uint64_t)(p >> 30);
}

QMATH_FN int32_t q_mul_q24(int32_t a, int32_t b)
{
    return (int32_t)(uint32_t)(uint64_t)(((int64_t)a * (int64_t)b) >> 24);
}

QMATH_FN int32_t q_mul_q23(int32_t a, int32_t b)
{
    return (int32_t)(uint32_t)(uint64_t)(((int64_t)a * (int64_t)b) >> 23);
}

/* WP-04-3. The unsigned factor is widened by value (zero-extended), so a >= 2^31 stays
   positive; |a * b| < 2^63, so the signed product never overflows. */
QMATH_FN int32_t q_mulu_shr(uint32_t a, int32_t b, uint32_t shift)
{
    int64_t p = (int64_t)(uint64_t)a * (int64_t)b;
    return (int32_t)(uint32_t)(uint64_t)(p >> (shift & 63u));
}

#undef QMATH_FN
#endif
