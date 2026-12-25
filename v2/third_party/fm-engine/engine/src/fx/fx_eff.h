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
/* fx_eff.h - the chorus, delay and reverb bodies called by the framework in fx.c (section 11.4.4-11.4.6).
 * Internal to src/fx/. Every function runs in the audio path (FMX_RAMCODE). */
#ifndef FX_EFF_H
#define FX_EFF_H
#include "../core/fmx_types.h"

#ifdef FMX_RUNTIME_RATE
#define FX_CHORUS_LEN 2048u     /* portable package: 16 ms is 1,536 samples at 96,000 Hz */
#else
#define FX_CHORUS_LEN 1024u
#endif

/* chorus (insert 4): l/r in place, 64 samples. Output = dry + mix x tap. */
void    fx_chorus_clear(void);                                /* ctx: AUDIO */
void    fx_chorus_run(int32_t *l, int32_t *r);                /* ctx: AUDIO. parameters from fx_get_param(FX_CHORUS, ..) */
int     fx_chorus_tail_low(void);                             /* ctx: AUDIO. 1 = nothing sounds any more */

/* distortion (insert 1, fx_dist.c), filter (insert 2, fx_filter.c), phaser (insert 3, fx_phaser.c): l/r in place, 64 samples */
void    fx_dist_clear(void);                                  /* ctx: AUDIO */
void    fx_dist_run(int32_t *l, int32_t *r);                  /* ctx: AUDIO */
int     fx_dist_tail_low(void);                               /* ctx: AUDIO */
void    fx_filter_clear(void);                                /* ctx: AUDIO */
void    fx_filter_run(int32_t *l, int32_t *r);                /* ctx: AUDIO */
int     fx_filter_tail_low(void);                             /* ctx: AUDIO */
int32_t fx_recip_q30(int32_t d_q24);                          /* ctx: AUDIO. 1/d, d Q24 in [1, 63], result Q30, error <= 2^-20 */
void    fx_phaser_clear(void);                                /* ctx: AUDIO */
void    fx_phaser_run(int32_t *l, int32_t *r);                /* ctx: AUDIO */
int     fx_phaser_tail_low(void);                             /* ctx: AUDIO */

/* delay (send): 64 send samples in, 64 return samples out (mono, same value to both channels) */
void    fx_delay_clear(uint32_t pos, uint32_t n);             /* ctx: AUDIO. zero line words [pos, pos+n) */
void    fx_delay_run(const int32_t *in, int32_t *out);        /* ctx: AUDIO */
int     fx_delay_tail_low(void);                              /* ctx: AUDIO */

/* reverb (send): stereo return */
void    fx_reverb_clear(uint32_t pos, uint32_t n);            /* ctx: AUDIO. zero comb words [pos, pos+n) */
void    fx_reverb_run(const int32_t *in, int32_t *ol, int32_t *orr);   /* ctx: AUDIO */
int     fx_reverb_tail_low(void);                             /* ctx: AUDIO */
/* reverb type 1 (fx_reverb1.c, WP-11-12): compiled only with -DFMX_REVERB1; same shape as type 0 */
#ifdef FMX_REVERB1
void    fx_reverb1_clear(uint32_t pos, uint32_t n);           /* ctx: AUDIO. zero words [pos, pos+n) of FX_REV1_WORDS */
void    fx_reverb1_run(const int32_t *in, int32_t *ol, int32_t *orr);  /* ctx: AUDIO */
int     fx_reverb1_tail_low(void);                            /* ctx: AUDIO */
#endif
#endif
