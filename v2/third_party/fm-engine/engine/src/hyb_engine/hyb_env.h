/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_env.h - the hybrid voice's operator envelopes (engine plan, handover/engine-hybrid-plan.md,
 * Part D step 3). Two laws, chosen per operator by the patch record's env_kind
 * (tools/hybconv/HYBRID_PATCH.md):
 *   OPL ADSR  (env_kind 0, DMXOPL): attack, decay to the sustain level, then hold (sustained
 *             operator) or go on at the release rate (percussive operator); key-off releases.
 *             Key-scale rate (KSR), key-scale level (KSL) and total level (TL) included.
 *   Sonivox   (env_kind 1): the EAS FM envelope (tools/gmconv/EAS_FM_FORMAT.md section 3):
 *             linear attack, exponential decay to sustain, exponential release, one-shot
 *             regions release at the sustain level; rate key scaling, level key scaling and
 *             velocity included.
 *
 * Output: once per 64-sample quantum, the attenuation for the END of the quantum in the wave
 * module's gain units (hyb_wave.h): 1,024 per halving (6.02 dB), 0 = loudest,
 * HYB_ENV_SILENT (16,384) = silent. The kernel ramps linearly from the previous quantum's
 * value, as the DX7 kernel does. The output includes the static level of the note
 * (OPL: TL + KSL; Sonivox: velocity + level key scaling) but not Sonivox's operator output
 * gain (applied after feedback is taken, see hyb_son_out_att) nor tremolo (step 5).
 *
 * Own code, written from the laws; the Sonivox tables it needs are the law's numbers, taken
 * from eas_fmtables.c (Apache-2.0, third_party/sonivox_fm/LICENSE) and stated in hyb_env.c.
 * RAM code rules: 32-bit arithmetic only (fm_log2's q_mul_q24 is the one 64-bit product),
 * no division by a variable, no library call, tables static FMX_RAMDATA const. */
#ifndef HYB_ENV_H
#define HYB_ENV_H

#include <stdint.h>
#include "fmx_attrs.h"

#define HYB_ENV_SILENT 16384            /* 16 halvings: the wave module outputs exactly 0 */

enum { HYB_ENV_OPL = 0, HYB_ENV_SONIVOX = 1 };                         /* env_kind */
enum { HYB_EG_ATTACK = 0, HYB_EG_DECAY = 1, HYB_EG_SUSTAIN = 2, HYB_EG_RELEASE = 3,
       HYB_EG_OFF = 4 };                                               /* stage */

/* Operator record byte offsets (HYBRID_PATCH.md, 10-byte operator). */
enum { HYB_OP_WAVE = 0, HYB_OP_FLAGS = 1, HYB_OP_AD = 4, HYB_OP_SUS = 5, HYB_OP_RV = 6,
       HYB_OP_KS = 7, HYB_OP_LEVEL = 8, HYB_OP_MULT = 9 };
#define HYB_OPF_SUSTAINED 0x01u
#define HYB_OPF_KSR       0x02u
#define HYB_OPF_LINVEL    0x10u

typedef struct {
    int32_t lvl;        /* OPL: attenuation << 16. Sonivox: linear gain 0..32767 */
    int32_t rate_a;     /* OPL: attack factor (/65536 per quantum). Sonivox: attack step/frame */
    int32_t rate_d;     /* OPL: decay step/quantum (<< 16). Sonivox: decay factor/frame (/32768) */
    int32_t rate_r;     /* release, the same units as rate_d */
    int32_t sus;        /* sustain level, the same units as lvl in the decay stage */
    int32_t base;       /* static attenuation of the note (units of the output) */
    int32_t prev, cur;  /* Sonivox: output at the last two frame ends (interpolated) */
    uint8_t kind, stage, hold, q;   /* hold: OPL sustained / Sonivox not one-shot;
                                       q: Sonivox quantum within the frame 0..3 */
} hyb_env_t;

/* OPL pitch register for a MIDI note: (block << 10) | F-number, 49,716 Hz chip clock, A4 =
   440 Hz, the block chosen so the F-number is 512..1023 [convention of this port; DMX's own
   table may choose differently: to check]. Notes above the chip's range give block 7, 1023. */
FMX_RAMCODE uint32_t hyb_opl_key(uint32_t note);                       /* ctx: ANY */

/* Start an OPL operator envelope. op: the 10-byte operator record; key: hyb_opl_key(). */
FMX_RAMCODE void hyb_env_start_opl(hyb_env_t *e, const uint8_t *op, uint32_t key); /* ctx: AUDIO */

/* Start a Sonivox operator envelope. op: the operator record; note, vel: 0..127;
   one_shot: the patch header's one-shot flag (key-off is then ignored). */
FMX_RAMCODE void hyb_env_start_son(hyb_env_t *e, const uint8_t *op, uint32_t note,
                                   uint32_t vel, uint32_t one_shot);   /* ctx: AUDIO */

/* Advance one quantum; returns the attenuation at its end, 0..HYB_ENV_SILENT. */
FMX_RAMCODE int32_t hyb_env_step(hyb_env_t *e);                        /* ctx: AUDIO */

/* Key-off: release from the present level (ignored for one-shot Sonivox operators). */
FMX_RAMCODE void hyb_env_keyup(hyb_env_t *e);                          /* ctx: AUDIO */

/* 1 once the release has reached silence. */
FMX_RAMCODE static inline uint32_t hyb_env_done(const hyb_env_t *e)
{
    return e->stage == HYB_EG_OFF;
}

/* Sonivox operator output gain as attenuation: 0.7526 dB per step of (gain & 0xFC), 0 at 252. */
FMX_RAMCODE static inline int32_t hyb_son_out_att(uint32_t gain)
{
    return (int32_t)((252u - (gain & 0xFCu)) << 7);
}

#endif /* HYB_ENV_H */
