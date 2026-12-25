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
/* fx.h - master effects and the limiter (section 11). WP-11-2: the framework (parameter table,
 * clamping, on/off cross-fade, sleep logic, processing order, tail reset, performance block).
 * The effects themselves are pass-through stubs until WP-11-3...11-8. */
#ifndef FX_H
#define FX_H
#include "../core/fmx_types.h"
#include "../mixer/mixer.h"

enum { FX_DIST = 0, FX_FILTER = 1, FX_PHASER = 2, FX_CHORUS = 3,
       FX_DELAY = 4, FX_REVERB = 5, FX_LIMITER = 6, FX_MASTER = 7, FX_COUNT = 8 };
#define FX_PARAMS_MAX 8
#define FX_PERF_BYTES 96u
#define FX_CLEAR_WORDS_PER_QUANTUM 2048u   /* tail reset and switch-on clearing budget (11.4.9) */
#define FX_DLY_LEN 11264u                  /* delay line, 11.4.5 */
#define FX_REV_WORDS 916u                  /* four reverb combs, 11.4.6 */
#define FX_REV1_WORDS 2150u                /* reverb type 1 (WP-11-12, only with -DFMX_REVERB1): four combs 1,832 + four all-passes 318 */

/* master limiter (11.4.8) */
#define FX_LIM_CEIL 7919358            /* -0.5 dBFS in Q23 */
/* TEMPORARY (project decision of 11-24): the bus the limiter works
   on is Q24 (review-dsp finding 1), so FX_LIM_CEIL holds it at -6.5 dBFS. fx_limiter_set_scale(1) uses
   this Q24 ceiling instead (-0.5 dBFS of the bus). Default 0 = the old Q23 value, nothing changes. */
#define FX_LIM_CEIL_Q24 15838716       /* -0.5 dBFS in Q24 */
#ifdef FMX_RUNTIME_RATE
#define FX_LIM_HOLD g_fmx_lim_hold                /* portable package: 23.2 ms at the chosen rate */
#define FX_LIM_REL_DIV ((int32_t)g_fmx_lim_rel)   /* release time constant 92.8 ms (4,096 at 44,100 Hz) */
#else
#define FX_LIM_HOLD (1024u / FMX_RATE_DIV)       /* samples: 23.2 ms at either rate */
#define FX_LIM_REL_SHIFT (12u - (FMX_RATE_DIV - 1u))   /* release time constant 4,096 samples (2,048 at 22,050 Hz): 92.8 ms */
#endif

int     fx_init(void);                                        /* ctx: INIT  0 = ok */
void    fx_process(mix_bus_t *bus);                              /* ctx: AUDIO step 5b, 64 samples */
void    fx_limiter(int32_t *l, int32_t *r, uint32_t n);          /* ctx: AUDIO step 5d (WP-11-3) */
void    fx_set_param(uint8_t fx, uint8_t param, int32_t value);  /* ctx: AUDIO. out-of-range values clamped */
int32_t fx_get_param(uint8_t fx, uint8_t param);                 /* ctx: ANY */
void    fx_reset_tails(void);                                    /* ctx: AUDIO */
void    fx_set_bypass(uint8_t on);                               /* ctx: AUDIO. R112 EFFECTS BYPASS: 1 = the six effects fade off, settings kept */
void    fx_perf_save(uint8_t out[96]);                           /* ctx: MAIN */
void    fx_perf_load(const uint8_t in[96]);                      /* ctx: MAIN. fx_perf.c: through set_put() */
/* The effects' delay-line memory lent whole to the USB drive mode (blueprint 3.3.2 / 14.12, O-14-7, C-03-10). ONLY
 * while no sound code runs (app.c's quiet flag: the render returns before fx_process). *len = the bytes lent. */
void   *fx_borrow_begin(uint32_t *len);                          /* ctx: MAIN. sound off */
void    fx_borrow_end(void);                                     /* ctx: MAIN. sound still off: the line zeroed, the delay empty as after fx_init */

/* fx_master.c (WP-11-3) */
void    fx_master_init(void);                                    /* ctx: INIT. DC blocker and limiter to rest */
void    fx_dc_block(int32_t *l, int32_t *r, uint32_t n);         /* ctx: AUDIO. 11.4.7, in place */
void    fx_dc_reset(void);                                       /* ctx: AUDIO */
void    fx_limiter_copy(int32_t *l, int32_t *r, uint32_t n);     /* ctx: AUDIO. the same limiter on the USB copy, own state (N40) */
void    fx_limiter_copy_reset(void);                             /* ctx: AUDIO */
/* local change: gain_q16 (65,536 = none) is multiplied in after the copy: above it the copy's ceiling is lower by as much */
void    fx_limiter_copy_volume(uint32_t gain_q16);               /* ctx: AUDIO */
int     fx_limiter_copy_acted(void);                             /* ctx: AUDIO. since the last call: 1 = turned the sound down, 0 = did not, -1 = it is off */
int32_t fx_limiter_gain(void);                                   /* ctx: ANY. current gain of fx_limiter (not of the copy's), Q30 */
void    fx_limiter_set_scale(int32_t q24);                       /* ctx: AUDIO. TEMPORARY (A2): 1 = Q24 ceiling, 0 = old */
void    fx_limiter_set_ceil(int32_t c, int32_t r52);             /* ctx: AUDIO. T11 CEILING OFFSET: ceiling c <= FX_LIM_CEIL_Q24, r52 = 2^52 / c */
int32_t fx_limiter_ceil(void);                                  /* ctx: ANY. the ceiling in use (tests) */

/* Test and diagnostic access (framework stage only; the real effects replace the stubs). */
uint32_t fx_calls(uint8_t fx);                 /* ctx: ANY. times the effect body was run since fx_init() */
uint32_t fx_cleared_last(void);                /* ctx: ANY. words of line cleared in the last fx_process() */
void     fx_test_force_tail(uint8_t fx, uint8_t on);  /* ctx: ANY. stub effect reports a sounding tail (tests) */
#endif
