/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_voice.h - one hybrid voice (engine plan, handover/engine-hybrid-plan.md, Part D step 5):
 * the OPL-style / Sonivox voice type, the same shape as the DX7 voice (fm_engine.h): start,
 * release, fade out, render (core 0 and core 1), level, done, cost. Own code; it calls the
 * step 2-4 modules (hyb_wave, hyb_env, hyb_kernel), hence their licence.
 *
 * Input: one packed hybrid patch record (tools/hybconv/HYBRID_PATCH.md: 16-byte header +
 * nops x 10-byte operator), read only at start; the voice keeps no pointer to it, so a voice
 * may be copied. Output: 64 mono Q24 samples ADDED into out per quantum, the DX7 voice's
 * scale (kernel output >> 4), with the DX7 voice's onset ramp (64 samples, always on) and
 * fade (2 quanta = FM_FADE_QUANTA).
 *
 * Pitch, per operator, in log units (1 << 24 per octave, the DX7 voice's logfreq):
 *   OP2 (DMXOPL): note = the fixed note if the patch has one, else the played note plus the
 *     voice's base-note offset (voice 1 = operators 1-2, voice 2 = operators 3-4); wrapped by
 *     octaves into 0..95; the second voice of a double-voice patch is detuned by
 *     (fine_tune / 2 - 64) / 32 semitone; times the OPL multiplier (0.5, 1..10, 10, 12, 12,
 *     15, 15) [MEMORY: Chocolate Doom's i_oplmusic.c law and the chip's table, to check].
 *   Sonivox: note x 100 + tuning cents (monotone operator: 6000 + tuning, the key ignored).
 *   Plus the part's bend and master tune (fm_ctrl_t.pitchbase), the mod-wheel vibrato from
 *   the part's LFO (the DX7 voice's wheel law with sensitivity 10: fm_ctrl_t.pitch_mod x
 *   lfo_val; on every operator for OP2, on vibrato-enabled operators for Sonivox), and:
 *   OP2 operators with the VIB flag: the chip-wide OPL vibrato (hyb_lfo_t, 6.07 Hz triangle,
 *   +-7 cents [MEMORY], +-14 cents for a bank with the deep-vibrato flag); Sonivox operators without the no-vibrato flag: the voice's own LFO
 *   (region rate, delay, depth fmScaleTable[vib] / 2 cents, triangle or square).
 *
 * Level, per operator, in attenuation units (1,024 per 6.02 dB): the envelope (hyb_env: TL,
 *   KSL and Sonivox velocity/key scaling inside) plus
 *   OP2: carriers only, velocity 2,048 x log2(127 / vel) (40 log10: the General MIDI
 *     recommendation [ESTIMATE, delegated; step 7 balances levels]); AM-flagged operators:
 *     the chip-wide OPL tremolo (3.70 Hz triangle, 0..1 dB [MEMORY], 0..4.8 dB for a bank with the
 *     deep-tremolo flag: the private sound set, bank 4).
 *   Sonivox: the operator output gain (hyb_son_out_att; the feedback amount is raised to
 *     match, so that feedback is taken before that gain as in Sonivox, within 8-bit rounding);
 *     carriers: the region tremolo fmScaleTable[trem] / 2 x LFO >> 12 [ESTIMATE: carriers].
 *
 * Done: after a fade, or when every carrier's envelope has finished (or the carrier is silent
 *   by its static level) - also with the key down (percussive OPL operators, one-shot Sonivox
 *   drums). Not here (step 6/7): voice-pool wiring, stereo pan, sustain pedal, legato/glide,
 *   the part's operator switch and amplitude/EG controllers.
 *
 * RAM code rules: FMX_RAMCODE (static inline helpers), FMX_RAMDATA const tables, 32-bit
 * arithmetic (q_mul_shr is the one 64-bit product), no division by a variable, no library
 * call, no struct copy. */
#ifndef HYB_VOICE_H
#define HYB_VOICE_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "hyb_env.h"
#include "hyb_kernel.h"
#include "../fm_engine/fm_ctrl.h"

#define HYB_QUANTUM      FMX_QINT       /* 64 (32 at 22,050 Hz; variable in FMX_RUNTIME_RATE) */
#define HYB_QUANTUM_MAX  FMX_QINT_MAX
#define HYB_FADE_QUANTA  2         /* = FM_FADE_QUANTA */
#define HYB_REC_HDR      16        /* record header bytes */
#define HYB_REC_OP       10        /* bytes per operator */

/* Record header byte offsets and flags (HYBRID_PATCH.md). */
enum { HYB_H_SOURCE = 0, HYB_H_FLAGS = 1, HYB_H_NOPS = 2, HYB_H_CONN = 3, HYB_H_FB_A = 4,
       HYB_H_FB_B = 5, HYB_H_FIXED = 6, HYB_H_FINE = 7, HYB_H_OFF_A = 8, HYB_H_OFF_B = 10,
       HYB_H_PAN = 12, HYB_H_VIBTREM = 13, HYB_H_LFO = 14, HYB_H_TRIM = 15 };
enum { HYB_SRC_OP2 = 0, HYB_SRC_SONIVOX = 1 };
#define HYB_HF_FIXED      0x01u
#define HYB_HF_DOUBLE     0x02u
#define HYB_HF_ONESHOT    0x04u
#define HYB_HF_SQUARELFO  0x08u
#define HYB_HF_DEEPTREM   0x20u    /* OP2 source: the bank's OPL deep-tremolo chip flag (WOPL) */
#define HYB_HF_DEEPVIB    0x40u    /* OP2 source: the bank's OPL deep-vibrato chip flag (WOPL) */
#define HYB_HF_DMXPITCH   0x80u    /* OP2 source: DMX's pitch law (GENMIDI.op2 banks): DMX note n sounds at the
                                      MIDI-standard pitch of n + 12 (Chocolate Doom frequency_curve: note 69 =
                                      880 Hz). Clear = MIDI-standard pitch (WOPL; Apogee timbres) [REFERENCE] */
#define HYB_OP0_NOISE     0x08u    /* operator byte 0 */
#define HYB_OP0_AM        0x40u
#define HYB_OP0_VIB       0x80u
#define HYB_OPF_MONOTONE  0x04u    /* operator byte 1 */
#define HYB_OPF_NOVIB     0x08u

enum { HYB_RAMP_NONE = 0, HYB_RAMP_IN = 1, HYB_RAMP_OUT = 2, HYB_RAMP_DEAD = 3 }; /* = FM_RAMP_* */

/* The chip-wide OPL LFOs (one for all hybrid voices, as on the chip; free-running). */
typedef struct {
    uint32_t am_phase, vib_phase;
    int32_t  am;      /* tremolo attenuation now, 0..HYB_OPL_AM_DEPTH */
    int32_t  vib;     /* vibrato now, log-pitch units, about +-HYB_OPL_VIB_DEPTH */
    int32_t  am_deep; /* the same tremolo with the chip's deep bit: 0..HYB_OPL_AM_DEEP */
    int32_t  vib_deep;/* the same vibrato with the chip's deep bit: about +-2 x HYB_OPL_VIB_DEPTH */
} hyb_lfo_t;
#define HYB_OPL_AM_DEPTH   170     /* 1 dB in attenuation units (DMX leaves the depth bit 0) */
#define HYB_OPL_AM_DEEP    817     /* 4.8 dB: a bank whose records carry HYB_HF_DEEPTREM [MEMORY: OPL table] */
#define HYB_OPL_VIB_DEPTH  97867   /* 7 cents in log-pitch units (14 cents with HYB_HF_DEEPVIB) */

typedef struct hyb_voice {
    hyb_op_t  op[HYB_KERNEL_OPS];   /* kernel state and inputs; gain2 = this quantum's end */
    hyb_env_t env[HYB_KERNEL_OPS];
    int32_t   lf[HYB_KERNEL_OPS];   /* log pitch before modulation */
    int32_t   att[HYB_KERNEL_OPS];  /* static attenuation added to the envelope */
    int32_t   pm_last[2];           /* modulation the frequencies were computed for */
    uint32_t  ramp;                 /* output gain, Q15, 0..32768 */
    uint32_t  son_phase;            /* Sonivox LFO phase: (son_phase >> 2) is the 16-bit phase */
    int32_t   son_rate;             /* per quantum (= per frame / 4, frames of 4 quanta) */
    int32_t   son_delay;            /* quanta before the Sonivox LFO starts */
    uint8_t   mulh[HYB_KERNEL_OPS]; /* frequency multiplier x 2 */
    uint8_t   source, nops, conn, carriers, vibmask, ammask, son_vib, son_trem;
    uint8_t   son_square, ramp_mode, keydown, first;
    /* OP2 source: son_vib = 1 for the deep OPL vibrato, son_trem = 1 for the deep OPL tremolo (record flags
       HYB_HF_DEEPVIB / HYB_HF_DEEPTREM; both 0 for DMXOPL); Sonivox: the region depths. */
} hyb_voice_t;
/* Size check: a compile error unless 328 bytes (the DX7 voice is 428). */
typedef char hyb_voice_size_check_t[(sizeof(hyb_voice_t) == 328) ? 1 : -1];

FMX_RAMCODE void    hyb_lfo_init(hyb_lfo_t *l);                         /* ctx: AUDIO */
/* Once per quantum, before the hybrid voices render. */
FMX_RAMCODE void    hyb_lfo_tick(hyb_lfo_t *l);                         /* ctx: AUDIO */

/* Returns 0 and changes nothing for a record it cannot play (source, nops 1..4, connection
   code); else starts the note (vel 1..127; 0 plays as 1) and returns 1. */
FMX_RAMCODE uint8_t hyb_voice_start(hyb_voice_t *v, const uint8_t *rec, uint8_t note,
                                    uint8_t vel);                       /* ctx: AUDIO */
FMX_RAMCODE void    hyb_voice_release(hyb_voice_t *v);                  /* ctx: AUDIO */
FMX_RAMCODE void    hyb_voice_fade_out(hyb_voice_t *v);                 /* ctx: AUDIO */
/* Adds 64 mono Q24 samples into out (not saturating). Core 0 / core 1 work areas. */
FMX_RAMCODE void    hyb_voice_render(hyb_voice_t *v, const fm_ctrl_t *c, const hyb_lfo_t *l,
                                     int32_t *out);                     /* ctx: AUDIO */
FMX_RAMCODE void    hyb_voice_render_c1(hyb_voice_t *v, const fm_ctrl_t *c, const hyb_lfo_t *l,
                                        int32_t *out);                  /* ctx: CORE1 */
/* 16,383 on the first quantum, else the loudest carrier, 1,024 units per 6.02 dB. */
FMX_RAMCODE uint32_t hyb_voice_level(const hyb_voice_t *v);             /* ctx: ANY */
/* 1 = finished (see above). */
FMX_RAMCODE uint8_t hyb_voice_done(const hyb_voice_t *v);               /* ctx: ANY */
/* Operators computed per sample at most (1..4), the DX7 voice's unit. */
FMX_RAMCODE uint8_t hyb_voice_cost(const hyb_voice_t *v);               /* ctx: ANY */

/* DMX's own tuning (R208, 6 Dec 2026): records flagged HYB_HF_DMXPITCH (the DMXOPL and Freedoom sets) sound at the
   slightly flat, unevenly spaced pitch of DMX's rounded-down F-numbers, so double voices beat at Doom's rate. Our
   own formula (hyb_voice.c); 0 = exact equal temperament, as before. Other banks are never affected. */
#ifndef HYB_DMX_TUNING
#define HYB_DMX_TUNING 1
#endif
/* The pitch correction for DMX frequency index fi (64 + 32 x DMX note + fine), log-pitch units (2^24 per octave),
   0 or negative (at most about 5.6 cents flat). */
FMX_RAMCODE int32_t hyb_dmx_tune_lf(int32_t fi);                       /* ctx: ANY */

#endif /* HYB_VOICE_H */
