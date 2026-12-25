/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fm_math.h - the engine's five mathematics functions and its tables (WP-04-3, blueprint
 * section 4.3 and 4.4). Derived from M-VAVE's dx7math.c and fixed.c
 * (firmware/third_party/mvave_dx7/gpl/), same licence. Every function returns exactly the
 * bits of its original; the 64-bit products of the originals go through core/qmath (R7).
 *
 * The tables live in fm_tables_gen.c, written on the PC by tools/gen_fm_tables.c from the
 * unedited originals, for 44,100 Hz and 64-sample quanta only. Do not edit that file.
 */
#ifndef FM_MATH_H
#define FM_MATH_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "fmx_config.h"

/* Design A (default): the two sine tables are 16-bit, as in the original. Design B
   (FMX_FM_WIDE_TABLES = 1, gate G-02-1): 32-bit entries, the same values, so that the
   operator kernel never reads 16-bit memory. The samples are identical either way. */
/* Adopted for the MIDI Player in December 2026 (the wide tables): the PC profile
   uses Design B, measured in Trial 20 at 9-19 % faster with identical checksums on the Pentium and 486. Not for a
   plain 386 target (-march=i386: __i386__ without __i486__), where it was never built or timed (delegated, 4 Dec);
   the FM-1 keeps Design A (its memory is not measured for it). A -DFMX_FM_WIDE_TABLES=0/1 still wins. */
#ifndef FMX_FM_WIDE_TABLES
#if defined(FMSYNTH_PC_PROFILE) && FMSYNTH_PC_PROFILE && !(defined(__i386__) && !defined(__i486__))
#define FMX_FM_WIDE_TABLES 1
#else
#define FMX_FM_WIDE_TABLES 0
#endif
#endif
#if FMX_FM_WIDE_TABLES
typedef uint32_t fm_sin_tab_t;
#else
typedef uint16_t fm_sin_tab_t;
#endif

/* Unit steps for 64-sample quanta at 44,100 Hz (the same for 32-sample quanta at 22,050 Hz:
   the unit is proportional to quantum / rate). The generator computes both from the
   originals (dx7lfo_reset, dx7pitchenv_init) for each rate and fm_tables_gen.c refuses to
   compile if they differ from these values. */
#define FM_LFO_UNIT   36557
#define FM_PENV_UNIT  1143
#ifdef FMX_RUNTIME_RATE
#define FM_TABLE_RATE_HZ g_fmx_rate_hz   /* portable package: the rate chosen at start-up */
#else
#define FM_TABLE_RATE_HZ FMX_RATE_HZ     /* fmx_config.h: the built rate */
#endif

#define FM_FREQ_LUT_N 1025
extern const fm_sin_tab_t fm_sin_exp_tab[1024];   /* = dx7_sin_exp_table */
extern const fm_sin_tab_t fm_sin_log_tab[1024];   /* = dx7_sin_log_table */
/* Speed-up S1 (fm_kernel.c kern_sin only), made by the generator from the two above:
   logfold[phi] (phi = phase bits 12..23) = log_tab[phi & 0x3ff, mirrored when bit 10 is
   set] | (bit 11 << 4): the folded log value with the sign bit;
   expoff[i] = 4096 + exp_tab[i ^ 0x3ff]. Checked exhaustively by test_fm_math.c. */
extern const fm_sin_tab_t fm_sin_logfold_tab[4096];
extern const fm_sin_tab_t fm_sin_expoff_tab[1024];
extern const int32_t  fm_sin_q24_tab[257];        /* = sin_q24_tab */
extern const uint32_t fm_log2_q24_tab[257];       /* = log2_q24_tab */
#ifdef FMX_RUNTIME_RATE
extern int32_t        fm_freq_lut[FM_FREQ_LUT_N]; /* freq_lut_acquire(rate) values, halved when g_fm_freq_adj = 1
                                                     (port/fmx_rate.c, at start-up) */
#else
extern const int32_t  fm_freq_lut[FM_FREQ_LUT_N]; /* = freq_lut_acquire(44100) values */
#endif

/* = mk_sin. phase: 32-bit phase (top 12 bits used); gain: attenuation, used modulo 2^16. */
FMX_RAMCODE int32_t fm_sin(int32_t phase, uint32_t gain);            /* ctx: ANY */
/* = freqlut_qx at 44,100 Hz. logfreq: 1 << 24 per octave. Returns the phase increment. */
FMX_RAMCODE int32_t fm_freq(int32_t logfreq);                        /* ctx: ANY */
/* = fm_exp2_fixed of fixed.c: 2^x, x signed Q24, result with 'fraction' fractional bits. */
FMX_RAMCODE uint32_t fm_exp2_fixed(int32_t x, uint32_t fraction);    /* ctx: ANY */
/* = k_sin_q24: sine of x (1 << 24 per turn), Q24. */
FMX_RAMCODE int32_t fm_lfo_sin(int32_t x);                           /* ctx: ANY */
/* = k_log2_q24: log2(x), Q24 (x of 0 or 1 gives log2(1) - 24 octaves, as the original). */
FMX_RAMCODE int32_t fm_log2(uint32_t x);                             /* ctx: ANY */

#endif /* FM_MATH_H */
