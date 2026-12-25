/* SPDX-License-Identifier: Apache-2.0 */
/* fm_kernel.h - the six-operator kernel (WP-04-6, blueprint section 4.3 and 4.8 tier 1).
 * Port of M-VAVE's dx7core.c (firmware/third_party/mvave_dx7/apache/), Apache-2.0,
 * Copyright 2012, 2013 Google Inc., modified for FM1 by M-VAVE, 2026; this port 2026.
 *
 * fm_op_t (layout of the original t_dx7op_params: gaincur, gaindst, freq, phase) is
 * defined in fm_engine.h (WP-04-7).
 *   gaincur: attenuation at the start of this quantum (0 = "first quantum" sentinel);
 *   gaindst: on entry the raw envelope level (Q24-ish, as dx7env gives it); on return the
 *            attenuation it maps to, ENV_MAX - (level >> 14). The caller copies it to
 *            gaincur before the next quantum (dx7note.c line 205);
 *   freq:    phase increment per sample; phase: 32-bit wrapping phase. */
#ifndef FM_KERNEL_H
#define FM_KERNEL_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "fm_engine.h"

#define FM_KERNEL_OPS     6
#define FM_KERNEL_SAMPLES FMX_QINT      /* one quantum: 64 (32 at 22,050 Hz; variable in FMX_RUNTIME_RATE) */
#define FM_KERNEL_SAMPLES_MAX FMX_QINT_MAX   /* array sizes */
#define FM_KERNEL_BUS_WORDS (2 * FM_KERNEL_SAMPLES_MAX)   /* size of the bus scratch */
#define FM_ENV_MAX        (1 << 14)      /* attenuation of silence */

/* The algorithm table, one flag byte per operator, array order = processing order
   (= dx7core.c algorithms[32][6]). Bits: 0-1 output bus (0 = out), 2 add, 4-5 input bus,
   6 feedback in, 7 feedback out. */
extern const uint8_t fm_algorithms[32][FM_KERNEL_OPS];
/* Bit n set: operator n writes output bus 0 in the table (a carrier). */
extern const uint8_t fm_carrier_mask[32];

/* One 64-sample quantum of one voice (= dx7core_compute_64, plus onset).
 *   out:  64 samples, written (not added);  bus: FM_KERNEL_BUS_WORDS words of scratch;
 *   op:   6 operators, phase and gaindst updated; algorithm: 0..31 (masked);
 *   fb_buf: the two feedback samples, updated; fb_shift: 16 = feedback off;
 *   onset: 0 = stock. 1 = an operator whose gaincur is 0 starts at its target if it is a
 *   carrier (fm_carrier_mask), else at min(target + 4096, ENV_MAX - 1), instead of
 *   ENV_MAX - 1 (blueprint 4.3, fm_voice_render step 3). */
FMX_RAMCODE void fm_kernel_64(int32_t *out, int32_t *bus, fm_op_t *op, int32_t algorithm,
                              int32_t *fb_buf, int32_t fb_shift, uint32_t onset); /* ctx: AUDIO */

#endif /* FM_KERNEL_H */
