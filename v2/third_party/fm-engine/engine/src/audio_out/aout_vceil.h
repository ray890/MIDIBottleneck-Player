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
/* aout_vceil.h - VOLUME CEILING (user R186-R192, 3-4 Dec 2026; research/37 Part B; handover/volume-ceiling-1204.md).
 * One broadband stage before the volume knob and before the speaker correction, so that after the correction and the
 * knob the loudest possible sound at each frequency is the eq viewer's yellow line ("protects the listener").
 *   Speaker (left channel only, the one the speaker plays): limit = the amplifier ceiling SPK_CLIP_PT (2 x SPK_CLIP_PT
 *     on the Q24 bus before the knob); EQ GAIN OFFSET does not move it unless the DEVICE TEST row says so.
 *   Headphones and the USB copy: a flat boundary at full level (the master limiter's FX_LIM_CEIL_Q24, both channels).
 * Modes: OFF (nothing; Colour2 still shows where it would have acted), LIMIT (default: the speaker ceiling's
 * look-ahead gain law, spk_vlim_step), SATURATE (quadratic soft knee at 2x oversampling, then a clamp at the limit;
 * quiet sound passes bit for bit, delayed by VC_SAT_DELAY samples). Audio-path code: FMX_RAMCODE (rule R8). */
#ifndef AOUT_VCEIL_H
#define AOUT_VCEIL_H
#include "../core/fmx_types.h"
#include "../spk_bass/spk_bass.h"   /* the saturator itself (vc_sat_t, vc_cfg_make, vc_sat_step): spk_blim.c, shared
                                       with SPEAKER LIMITER's SATURATE modes (R193) */

#define VC_OFF 0u
#define VC_LIMIT 1u
#define VC_SAT 2u
#define VC_FLAG_C2 1u             /* the quantum's colour flags: VOLUME CEILING reached (or would have been, OFF) */
#define VC_FLAG_C3 2u             /* sound over SPEAKER LIMITER's level, or a final speaker sample above SPK_CLIP_PT */

void    aout_vceil_init(void);                                        /* ctx: INIT */
void    aout_vceil_set(uint8_t mode, uint8_t final_on);              /* ctx: AUDIO. SET_AUDIO_LIMITER and FINAL LIMITER */
void    aout_vceil_cfg(uint16_t id, int32_t v);                       /* ctx: AUDIO. the DEVICE TEST rows (offset switch, knee) */
#define VC_FLAG_MOVED 0x80u       /* aout_vceil_flat's result only: the flat limit changed in this quantum (T11) */
#define VC_OFS_N  37u             /* CEILING OFFSET: index 0..36 = -12 to +6 dB in 0.5 dB steps (aout_vceil_cfg id 2) */
#define VC_OFS_0  24u             /* 0 dB */
int32_t aout_vceil_flat_limit(int32_t *r52);                          /* ctx: AUDIO. the flat limit in use; *r52 = 2^52 / it, for fx_limiter_set_ceil */
uint8_t aout_vceil_mode(void);                                       /* ctx: AUDIO */
int32_t aout_vceil_spk_limit(void);                                   /* ctx: AUDIO. the speaker limit in use, Q24 bus before the knob */
/* Stage A, both channels, the flat boundary at full level: fx_limiter for LIMIT, the saturator for SATURATE. The USB
   copy taps the signal after it, or, when it is taken earlier (before the equalizer, or with USB IN PATH on), gets the
   same boundary with its own state: aout_vceil_copy for SATURATE, fx_limiter_copy for LIMIT (N40).
   aout_vceil_flat returns VC_FLAG_C2 if the boundary was reached in this quantum. */
uint8_t aout_vceil_flat(int32_t *l, int32_t *r, uint32_t n);          /* ctx: AUDIO */
void    aout_vceil_copy(int32_t *l, int32_t *r, uint32_t n);          /* ctx: AUDIO */
void    aout_vceil_copy_reset(void);                                  /* ctx: AUDIO. the copy starts to use its own stage */
/* Stage B, speaker only (left channel, in place), the amplifier ceiling. Returns VC_FLAG_C2 likewise. */
uint8_t aout_vceil_spk(int32_t *l, uint32_t n);                       /* ctx: AUDIO */
/* The colour ring beside the scope ring: one 2-bit flag per quantum (VC_FLAG_C2 / VC_FLAG_C3; C3 wins on screen). */
void    aout_vceil_flag_tap(uint8_t flags);                           /* ctx: AUDIO. once per quantum, with aout_scope_tap */
uint32_t aout_vceil_flags_read(uint8_t *out, uint32_t nq);            /* ctx: MAIN. the newest nq quantum flags, oldest first */
#endif
