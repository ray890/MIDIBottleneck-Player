/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_kernel6.h - the six-operator kernel with per-operator wave shapes, for the extended
 * DX7 voice (engine step 9, piece B, handover/step9-plan.md; name PROVISIONAL). Own code; its
 * sine is a copy of kern_sin (fm_kernel.c), itself a copy of fm_sin (fm_math.c, from M-VAVE's
 * mk_sin in dx7math.c, GPL-3.0-only with the linking exception), hence the licence above.
 *
 * Same call and number formats as the DX7 kernel fm_kernel_64 (fm_kernel.h): fm_op_t
 * operators (op[0] is processed first, = the DX7's operator 6), the DX7 algorithm table,
 * the same bus scratch (FM_KERNEL_BUS_WORDS words), the two-sample DX7 feedback at the DX7
 * modulation depth, the onset rule, the silent-operator skip (both ends of the ramp above
 * FM_ENV_MAX - 100) and the zero fill. One addition: each operator's wave shape, from
 * hyb_wave.h (0 sine ... 7 log saw, 8 noise; above 8 plays as sine).
 *
 * Exactness: with every shape 0 (sine) the output, the bus, the operators and the feedback
 * samples equal fm_kernel_64's bit for bit (tests/unit/hyb_engine/test_hyb_kernel6.c).
 *
 * Routing: no table of its own. The kernel reads fm_kernel.c's fm_algorithms and
 * fm_carrier_mask, so the routing cannot drift from the DX7's. The feedback loop is derived
 * from the same bytes: it starts at the operator with "feedback in" (bit 6) and ends at the
 * first operator from there on with "feedback out" (bit 7). In algorithms 4 and 6 the loop
 * runs over three and two operators (op 0 -> 1 -> 2, op 0 -> 1); everywhere else it is one
 * operator's self-feedback. A loop of more than one operator, and algorithm 32, use the
 * feedback shift + 2 (capped at 16), as fm_kernel_64 does.
 *
 * Shapes in feedback: the fed-back value is the shaped output, as for the sine. In a loop
 * of several operators every operator uses its own shape.
 *
 * Noise (shape 8, never offered yet: step 9 question 2): white noise from hyb_noise_sample;
 * the voice has one generator (seed in hyb_k6_shape_t), which noise operators draw from in
 * processing order. A noise operator ignores modulation and feedback input (the feedback
 * samples are then left as they are, except inside a loop, where the loop's last output is
 * stored as always); its phase still advances. No low-pass here (open until question 2).
 *
 * RAM code rules: FMX_RAMCODE static inline helpers, no table of its own, 32-bit arithmetic
 * only, no division, no library calls, no struct copies. */
#ifndef HYB_KERNEL6_H
#define HYB_KERNEL6_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "hyb_wave.h"
#include "../fm_engine/fm_kernel.h"

#define HYB_K6_OPS FM_KERNEL_OPS

/* Per-voice shape data. wave[n] belongs to op[n] (op[0] = the DX7's operator 6). */
typedef struct {
    uint8_t  wave[HYB_K6_OPS];   /* hyb_wave.h shape 0..8; above 8 plays as sine */
    uint8_t  pad[2];
    uint32_t seed;               /* state: noise generator (any value) */
} hyb_k6_shape_t;                /* 12 bytes */

typedef char hyb_k6_shape_size_check_t[(sizeof(hyb_k6_shape_t) == 12) ? 1 : -1];

/* One 64-sample quantum of one six-operator voice: the arguments of fm_kernel_64 plus the
 * shapes. Returns the number of operators computed (not silent): x 64 = operator-samples. */
FMX_RAMCODE uint32_t hyb_kernel6_64(int32_t *out, int32_t *bus, fm_op_t *op, int32_t algorithm,
                                    int32_t *fb_buf, int32_t fb_shift, uint32_t onset,
                                    hyb_k6_shape_t *shape); /* ctx: AUDIO */

#endif /* HYB_KERNEL6_H */
