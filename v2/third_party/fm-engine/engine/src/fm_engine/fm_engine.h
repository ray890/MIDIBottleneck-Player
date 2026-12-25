/* SPDX-License-Identifier: Apache-2.0 */
/* fm_engine.h - one FM voice, the public interface of section 4 (WP-04-7, blueprint 4.3).
 * The voice is a port of M-VAVE's dx7note.c (firmware/third_party/mvave_dx7/apache/),
 * Apache-2.0, Copyright 2012, 2013 Google Inc., 2016-2025 Pascal Gauthier, modified for
 * FM1 by M-VAVE, 2026; this port 2026. In stock mode (every FM_COMPAT_* bit set,
 * FM_CTRL_F_COARSE clear) it gives the same samples as the original (4.7 tier 1,
 * tests/unit/fm_engine/test_voice.c). No pointers inside a voice: it can be copied. */
#ifndef FM_ENGINE_H
#define FM_ENGINE_H

#include <stdint.h>
#include "../core/fmx_attrs.h"
#include "../core/fmx_config.h"   /* FMX_QUANTUM_LOG2, FM_RAMP_IN_STEP, FM_RAMP_OUT_STEP */
#include "fm_patch.h"   /* fm_patch_t, fm_patch_unpack/clamp/pack/note_ok (WP-04-8) */
#include "fm_env.h"     /* fm_env_t, fm_penv_t (WP-04-5) */
#include "fm_ctrl.h"    /* fm_ctrl_t, fm_modin_t, FM_COMPAT_*, and fm_lfo_t (WP-04-9) */

#define FM_QUANTUM      FMX_QINT       /* 64 at 44,100 Hz, 32 at 22,050 Hz (fmx_config.h) */
#define FM_FADE_QUANTA  2      /* section 9 asserts VPOOL_FADE_QUANTA == FM_FADE_QUANTA */

/* One operator's kernel state (= t_dx7op_params). gaincur: attenuation at the start of the
   quantum (0 = first quantum); gaindst: the raw envelope level going into fm_kernel_64,
   the attenuation ENV_MAX - (level >> 14) coming out; freq: phase step; phase. */
#ifndef FM_OP_T_DEFINED
#define FM_OP_T_DEFINED
typedef struct { int32_t gaincur, gaindst, freq, phase; } fm_op_t;            /* 16 bytes */
#endif

enum { FM_RAMP_NONE = 0, FM_RAMP_IN = 1, FM_RAMP_OUT = 2, FM_RAMP_DEAD = 3 };

typedef struct fm_voice {
    fm_env_t  env[6];  fm_op_t op[6];  int32_t basepitch[6], freq_pitch[2];
    uint8_t   ampmodsens[6], fixed_ops, freq_valid;
    fm_penv_t pitchenv;  int32_t fb_buf[2];
    int32_t   fb_shift, algorithm, pitchmoddepth, pitchmodsens, ampmoddepth, glide_offset, glide_step;
    /* 416 bytes up to here: the fields of t_dx7note, same order. Added: */
    uint32_t  ramp;       /* output gain, Q15, 0..32768 */
    uint8_t   ramp_mode;  /* FM_RAMP_* */
    uint8_t   opmask, carriers, keydown, compat, first, qcount;
    uint8_t   own_lfo;    /* 0 (fm_voice_start) = the part's LFO; 1 = the voice pool runs this voice's own LFO
                             (a GM drum voice, vp_dx_start; 1 Dec 2026). The engine itself never reads it. */
} fm_voice_t;
/* Size check (blueprint 4.3): the array size is -1, a compile error, unless 428 bytes. */
typedef char fm_voice_size_check_t[(sizeof(fm_voice_t) == 428) ? 1 : -1];

/* Returns -1 unless rate_hz is FMX_RATE_HZ (the built rate: 44,100 on the device); clears the work areas
   and sets the global compatibility word to FM_COMPAT_DEFAULT. */
int      fm_init(uint32_t rate_hz);                                       /* ctx: INIT */
/* Returns 0 and changes nothing if fm_patch_note_ok fails; else starts the note, 1. */
FMX_RAMCODE uint8_t fm_voice_start(fm_voice_t *v, const fm_patch_t *p, const fm_ctrl_t *c,
                                   uint8_t note, uint8_t vel);           /* ctx: AUDIO */
FMX_RAMCODE void     fm_voice_release(fm_voice_t *v);                    /* ctx: AUDIO */
FMX_RAMCODE void     fm_voice_fade_out(fm_voice_t *v);                   /* ctx: AUDIO */
/* Adds 64 mono Q24 samples into out (not saturating). Core 0 / core 1 work areas. */
FMX_RAMCODE void     fm_voice_render(fm_voice_t *v, const fm_ctrl_t *c, int32_t *out);    /* ctx: AUDIO */
FMX_RAMCODE void     fm_voice_render_c1(fm_voice_t *v, const fm_ctrl_t *c, int32_t *out); /* ctx: CORE1 */
/* 16,383 on the first quantum, else the loudest carrier, 1,024 units per 6.02 dB. */
FMX_RAMCODE uint32_t fm_voice_level(const fm_voice_t *v);                /* ctx: ANY */
/* 1 = finished: dead after a fade, or released with every carrier envelope at its end. */
FMX_RAMCODE uint8_t  fm_voice_done(const fm_voice_t *v);                 /* ctx: ANY */
/* Mono mode (section 6): copy gains and phases, and the envelopes if with_env. */
FMX_RAMCODE void     fm_voice_legato(fm_voice_t *dst, const fm_voice_t *src, uint8_t with_env); /* ctx: AUDIO */
FMX_RAMCODE void     fm_voice_set_glide(fm_voice_t *v, int32_t start_offset, int32_t step);    /* ctx: AUDIO */
/* Number of operators switched on in the patch's mask (1..6), for the governor. */
FMX_RAMCODE uint8_t  fm_voice_cost(const fm_voice_t *v);                 /* ctx: ANY */

#endif /* FM_ENGINE_H */
