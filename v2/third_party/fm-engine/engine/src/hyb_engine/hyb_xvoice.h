/* SPDX-License-Identifier: Apache-2.0 */
/* hyb_xvoice.h - the extended DX7 voice: a DX7 voice whose six operators may use the OPL3
 * wave shapes (engine step 9, piece C, handover/step9-plan.md). PROVISIONAL NAME: "hyb_xvoice"
 * is a working name until the user chooses (plan question 1).
 *
 * The voice embeds an fm_voice_t and starts it with the unchanged fm_voice_start, so the
 * envelopes, pitch envelope, keyboard and velocity scaling, LFO, glide, legato, release, fade
 * and "done" rule are the DX7's own. Its render repeats fm_voice_render's per-quantum control
 * steps (pitch, glide, amplitude modulation, frequencies, envelope levels, output ramp) and
 * calls hyb_kernel6_64 (the shape kernel) instead of fm_kernel_64. That control part is a copy
 * of fm_voice.c's voice_render (decided by delegation, 25 Nov 2026: no DX7 file changes), which
 * is a port of M-VAVE's dx7note.c, Apache-2.0, Copyright 2012, 2013 Google Inc., 2016-2025
 * Pascal Gauthier, modified for FM1 by M-VAVE, 2026; this port 2026. Hence the licence above.
 *
 * Exactness: with every shape sine, the samples equal fm_voice_render's bit for bit
 * (tests/unit/hyb_engine/test_hyb_xvoice.c), so a "plain" sound could even play here unheard.
 *
 * Operator order of the shapes (fixed here, piece C): shape[n] belongs to the n-th operator
 * block of fm_patch_t (bytes n*21 .. n*21+20), which is the voice's op[n], the kernel's op[n]
 * and the DX7's operator 6 - n; that is, shape[0] = DX7 operator 6 ... shape[5] = DX7
 * operator 1, the same order as the DX7 voice data and as bit n of the operator on/off byte
 * (b[155]). hyb_xpatch_t.shape[] and hyb_xpart_shape(part, op) use this order unchanged.
 *
 * RAM code rules: no libc calls, no struct copies, no division by a variable, 64-bit products
 * only through core/qmath. Work areas: one per core (kernel output, bus, amplitude-modulation
 * cache), like fm_voice.c's, 800 bytes each. */
#ifndef HYB_XVOICE_H
#define HYB_XVOICE_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "../fm_engine/fm_engine.h"
#include "hyb_kernel6.h"

typedef struct hyb_xvoice {
    fm_voice_t     fm;      /* the DX7 voice: every field as fm_voice_start leaves it */
    hyb_k6_shape_t shape;   /* wave shape per operator (fm_patch_t block order) + noise state */
} hyb_xvoice_t;
/* Size check: the array size is -1, a compile error, unless 440 bytes (428 + 12). */
typedef char hyb_xvoice_size_check_t[(sizeof(hyb_xvoice_t) == 440) ? 1 : -1];

/* Starts the note exactly as fm_voice_start does, then takes the six shape bytes
   (shape[n] = fm_patch_t operator block n, see above; 0..7 OPL3 shapes, 8 noise, above 8
   plays as sine; NULL = all sine). Returns 0 and changes nothing if fm_patch_note_ok fails;
   else 1. The noise generator starts from a fixed value mixed with the note. */
FMX_RAMCODE uint8_t  hyb_xvoice_start(hyb_xvoice_t *v, const fm_patch_t *p, const uint8_t *shape,
                                      const fm_ctrl_t *c, uint8_t note, uint8_t vel);    /* ctx: AUDIO */
FMX_RAMCODE void     hyb_xvoice_release(hyb_xvoice_t *v);                                /* ctx: AUDIO */
FMX_RAMCODE void     hyb_xvoice_fade_out(hyb_xvoice_t *v);                               /* ctx: AUDIO */
/* Adds 64 mono Q24 samples into out (not saturating), as fm_voice_render. Core 0 / core 1
   work areas. */
FMX_RAMCODE void     hyb_xvoice_render(hyb_xvoice_t *v, const fm_ctrl_t *c, int32_t *out);    /* ctx: AUDIO */
FMX_RAMCODE void     hyb_xvoice_render_c1(hyb_xvoice_t *v, const fm_ctrl_t *c, int32_t *out); /* ctx: CORE1 */
/* = fm_voice_level / fm_voice_done of the embedded voice. */
FMX_RAMCODE uint32_t hyb_xvoice_level(const hyb_xvoice_t *v);                            /* ctx: ANY */
FMX_RAMCODE uint8_t  hyb_xvoice_done(const hyb_xvoice_t *v);                             /* ctx: ANY */
/* Mono mode: = fm_voice_legato of the embedded voices (gains and phases, envelopes if
   with_env); the shapes and the noise state of dst stay dst's. */
FMX_RAMCODE void     hyb_xvoice_legato(hyb_xvoice_t *dst, const hyb_xvoice_t *src, uint8_t with_env); /* ctx: AUDIO */
FMX_RAMCODE void     hyb_xvoice_set_glide(hyb_xvoice_t *v, int32_t start_offset, int32_t step);       /* ctx: AUDIO */
/* Number of operators switched on in the patch's mask (1..6), = fm_voice_cost. Non-sine
   shapes cost up to about 1.36 times a sine operator on the PC (step9-b.md); the governor's
   weighting is piece D's (the device measures it in step 8). */
FMX_RAMCODE uint8_t  hyb_xvoice_cost(const hyb_xvoice_t *v);                             /* ctx: ANY */

#endif /* HYB_XVOICE_H */
