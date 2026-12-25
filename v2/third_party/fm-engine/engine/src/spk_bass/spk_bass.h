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
/* spk_bass.h - the bass filter, bass limiter and speaker ceiling of the speaker path (section 11.5B).
 * All of it is optional and independent of the speaker correction curve (FR-SPK-2): none of it
 * changes, limits or replaces the curve, and the curve never depends on it. */
#ifndef SPK_BASS_H
#define SPK_BASS_H
#include "../core/fmx_types.h"

/* The amplifier's clipping point, a level after the knob, in Q23 (full scale = 8,388,608).
   PLACEHOLDER -12 dBFS [ESTIMATE] for bench tests only: gate G-11-9 measures the real value and
   the limiter is not built into a release until then. One constant, used by both stages. */
#define SPK_CLIP_PT 2107123
#define BL_THRESH   SPK_CLIP_PT
/* 2^51 / SPK_CLIP_PT: turns a small excess into a gain-reduction fraction. Recompute together
   with SPK_CLIP_PT (a unit test checks the relation). */
#define SPK_CLIP_RECIP_Q30 1068660829
#define BL_FC_HZ    500                 /* [DESIGN] split frequency of the bass limiter */
#define BL_A_Q30    73830169            /* 1 - exp(-2 pi BL_FC / 44,100), Q30 */
#define BL_FLOOR_Q30 135176087          /* -18 dB (10^(-18/20)), Q30: the low band is never cut more */
/* Build 33 (R174): the experimental rows 0x070C..0x0713 (DEVICE TEST, never saved), values are indices.
   Defaults = research/32 option (a): steep 500 Hz split, look-ahead 3 ms, hold 23 ms, release 90 ms. */
#define BL_NATT 19u                     /* attack 0.1..1.0 ms in 0.1, 2..10 ms in 1 */
#define BL_NREL 50u                     /* release 10..500 ms in 10 */
#define BL_NLA  11u                     /* look-ahead 0..5 ms in 0.5 */
#define BL_NOFS 19u                     /* bass threshold offset -6..+3 dB in 0.5 */
#define BL_DEF_SPLIT 16                 /* 500 Hz (100..200 in 10, 250..1000 in 50) */
#define BL_DEF_LA    6                  /* 3.0 ms = 132 samples */
#define SPK_BLIM_DELAY 266u             /* 3 Dec: the speaker path's delay at the default look-ahead, the same in every
                                           SPEAKER LIMITER mode, OFF included: 2 x 132 + 2 samples (6.03 ms). Tests use it */
#define BL_DEF_ATT   9                  /* 1.0 ms (used only at look-ahead 0) */
#define BL_DEF_HOLD_MS 23               /* 1,014 samples */
#define BL_DEF_REL   8                  /* 90 ms */
#define BL_DEF_OFS   12                 /* 0 dB */

void spk_bass_init(void);                     /* ctx: INIT */
void spk_bass_reset(void);                    /* ctx: AUDIO. clears all states (called from spk_bass_init and on headphones) */
void spk_bass_resume(void);                   /* ctx: AUDIO. the speaker is in use again: apply the remembered request */
/* Control side: a request that the audio side picks up at the next quantum boundary. freq_hz is
   snapped to 200, 250, 300, 350 or 400. */
void spk_bass_set(uint8_t on, uint16_t freq_hz, uint8_t slope24);   /* ctx: MAIN */
void spk_bass_run(int32_t *m, uint32_t n);    /* ctx: AUDIO. the one speaker channel, in place */
/* SET_SPK_BASS_FILTER/FREQ/SLOPE/LIMIT (0x0704..0x0707) and SET_SPK_CEILING (0x0708), applied on the audio side. */
void spk_bass_setting(uint16_t id, int32_t v);   /* ctx: AUDIO */

void spk_blim_reset(void);                    /* ctx: AUDIO. states cleared; the on/off choices stay */
void spk_blim_set(uint8_t on);               /* ctx: AUDIO. the bass limiter only (0x0707) */
void spk_blim_defaults(void);                 /* ctx: INIT/AUDIO. the experimental rows back to option (a); states cleared */
void spk_blim_cfg(uint16_t id, int32_t v);    /* ctx: AUDIO. rows 0x070C..0x0713 (build 33 DEVICE TEST) */
#define SPK_CEIL_OFF 0u
#define SPK_CEIL_LIMIT 1u
#define SPK_CEIL_SAT 2u               /* R193: the saturator at SPK_CLIP_PT instead of the ceiling's limiter */
void spk_ceil_set(uint8_t mode);             /* ctx: AUDIO. the speaker ceiling only (0x0708, R118): SPK_CEIL_* */
void spk_ceil_knee(uint8_t knee);            /* ctx: AUDIO. SATURATION KNEE index (aout_vceil_cfg), 0..VC_NKNEE-1 */
void spk_blim_run(int32_t *m, uint32_t n);    /* ctx: AUDIO. after the correction curve (R118) */
void spk_ceil_run(int32_t *m, uint32_t n);    /* ctx: AUDIO. last on the speaker path, after the knob */
int32_t spk_vlim_step(int32_t x, int32_t t, uint8_t ok, int32_t *gp);   /* ctx: AUDIO. VOLUME CEILING LIMIT (aout_vceil.c) */
void spk_vlim_reset(void);                    /* ctx: AUDIO */
uint8_t spk_lim_over(void);                   /* ctx: AUDIO. 1 when the last run met sound over SPEAKER LIMITER's level (Colour3) */
uint8_t spk_blim_active(void);                /* ctx: AUDIO. 1 while the bass limiter's gain is below 1.0 (the meter's BASS mark); reads only */

/* The saturator (research/37 section 4; R190/R192 VOLUME CEILING SATURATE, R193 SPEAKER LIMITER SATURATE): quadratic
   soft knee at 2x oversampling, residual form (quiet sound passes bit for bit, delayed VC_SAT_DELAY samples), then
   a clamp at the limit. Code in spk_blim.c (every image and test that links aout_vceil.c links spk_blim.c too). */
#define VC_SAT_DELAY 23u          /* the saturator's delay in samples (the two halfband filters) */
#define VC_NKNEE 4u               /* SATURATION KNEE: -12 / -9 / -6 / -3 dB below the limit */
#define VC_DEF_KNEE 2u            /* -6 dB: research/37 section 4's default (pending listening) */
typedef struct {                  /* one channel of the saturator */
    int32_t  x[32], ra[32], rb[32];   /* input, and the knee's residual f(u) - u at the two oversampled phases */
    uint32_t k, qx, qr;           /* step counter; quiet run lengths of the input and of the residual (fast path) */
} vc_sat_t;
typedef struct {                  /* a saturator's limit and knee, worked out when they change */
    int32_t t, kn, kb, w, rw;     /* limit, knee start, input level below which the interpolation stays under kn, width, 2^(22+sh)/(2w) */
    uint32_t sh;
} vc_cfg_t;
void    vc_cfg_make(vc_cfg_t *c, int32_t t, uint32_t knee);          /* ctx: AUDIO (not per sample) */
void    vc_sat_reset(vc_sat_t *s);                                    /* ctx: AUDIO */
int32_t vc_sat_step(vc_sat_t *s, int32_t x, const vc_cfg_t *c);       /* ctx: AUDIO. one sample in, one out (delayed) */
uint32_t vc_pow2_div(uint32_t e, uint32_t d);                         /* ctx: ANY. floor(2^e / d), result below 2^31 */
#ifdef SPK_BASS_TEST_HOOK
extern uint32_t g_spk_bass_test_runs;         /* filter kernel calls, counted for the host tests */
#endif
#endif
