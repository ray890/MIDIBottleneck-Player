/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fm_sin.h - the one inlined sine step shared by the DX7 kernel (fm_kernel.c), the hybrid kernel
 * (hyb_kernel.c) and its DX7-form kernel (hyb_kernel6.c). It was three identical copies.
 *
 * = fm_sin (fm_math.c) = mk_sin, inlined, every result bit for bit. gain is used modulo 2^16, as the
 * original's unsigned short parameter. The quarter-wave fold, the sign bit and the + 4096 are pre-combined
 * into fm_sin_logfold_tab and fm_sin_expoff_tab (made by the generator from the two original tables, checked
 * exhaustively by test_fm_math.c), and the sign is applied without a branch: for a whole number r,
 * -(r + 1) = ~r, so -(r + 1) * 8192 = (r ^ 0xFFFFFFFF) << 13 (unsigned, no undefined shift).
 * The function carries FMX_RAMCODE like its callers: JieLi clang 4.0.1 does not inline a function placed in
 * another section (measured 2026-11-21), and a header-only static inline is compiled into each includer's own
 * section, so RAM code stays RAM code.
 * Exhaustive test: tests/unit/fm_engine/test_fm_sin.c (every phase step and gain against fm_sin()).
 */
#ifndef FM_SIN_H
#define FM_SIN_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "fm_math.h"
#include "../core/fmx_lossy.h"

#if FMX_LOSSY_SINE_BITS < 12
/* sound-changing option (fmx_lossy.h): the smaller log-sine table, filled on the first kernel call */
extern fm_sin_tab_t fm_sin_logfold_small[1u << FMX_LOSSY_SINE_BITS];
extern uint8_t fm_sin_small_ready;
FMX_RAMCODE void fm_sin_small_fill(void); /* ctx: AUDIO */
#define FM_SIN_LOGTAB fm_sin_logfold_small
#define FM_SIN_SHIFT (24 - FMX_LOSSY_SINE_BITS)
#define FM_SIN_MASK ((1u << FMX_LOSSY_SINE_BITS) - 1u)
#define FM_SIN_PREPARE() do { if (!fm_sin_small_ready) fm_sin_small_fill(); } while (0)
#else
#define FM_SIN_LOGTAB fm_sin_logfold_tab
#define FM_SIN_SHIFT 12
#define FM_SIN_MASK 0xFFFu
#define FM_SIN_PREPARE() ((void)0)
#endif

#ifdef FMX_SIN_BIG
/* (PC package only, fmx_port.h): everything after the log lookup depends only on the 16-bit sum e, so
   fm_sin_big_tab[e] holds (result ^ sign) of the form below for every e, filled by fm_sin_big_init (fm_math.c, called
   by fm_init) from the same table with the same steps; |result| < 2^13, so it fits 16 bits. One lookup and a shift
   replace the sign, fold, second lookup and variable shift: the same value bit for bit, fewer instructions per sample. */
extern int16_t fm_sin_big_tab[65536];
void fm_sin_big_init(void);
FMX_RAMCODE static inline int32_t fm_sin_step(int32_t phase, int32_t gain)
{
    uint32_t e = ((uint32_t)FM_SIN_LOGTAB[((uint32_t)phase >> FM_SIN_SHIFT) & FM_SIN_MASK]
                  + (uint32_t)gain) & 0xFFFFu;
    return (int32_t)((uint32_t)(int32_t)fm_sin_big_tab[e] << 13);
}
#else
FMX_RAMCODE static inline int32_t fm_sin_step(int32_t phase, int32_t gain)
{
    uint32_t e = ((uint32_t)FM_SIN_LOGTAB[((uint32_t)phase >> FM_SIN_SHIFT) & FM_SIN_MASK]
                  + (uint32_t)gain) & 0xFFFFu;
    uint32_t sign = 0u - (e >> 15);          /* all ones when negative, else 0 */
    e &= 0x7FFFu;
    uint32_t result = (uint32_t)fm_sin_expoff_tab[e & 0x3FFu] >> (e >> 10);
    return (int32_t)((result ^ sign) << 13);
}
#endif

#endif
