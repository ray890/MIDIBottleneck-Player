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
/* spk_corr.h - speaker correction (section 12). */
#ifndef SPK_CORR_H
#define SPK_CORR_H
#include "../core/fmx_types.h"
#include "../control/control.h"
#include "../eq/eq.h"
void spk_init(void);                          /* ctx: INIT */
void spk_process(int32_t *l, int32_t *r, uint32_t n);          /* ctx: AUDIO */
void spk_set_mode(uint8_t mode);              /* ctx: AUDIO */
void spk_set_strength(uint8_t pct);           /* ctx: AUDIO */
void spk_set_test_strength(uint8_t pct);      /* ctx: AUDIO. SPK CORR TEST's strength, 0..100 % (default and after spk_init: 100) */
uint32_t spk_on_knob(uint32_t att);           /* ctx: AUDIO. att = the knob's attenuation (cB); returns the cB of it the correction absorbs now (automatic mode only, R168) */
uint32_t spk_loud_at(uint32_t ceil_cb);       /* ctx: AUDIO. the installed curve's loudness drop (cB) at a ceiling (loud_cb interpolated, rounded down); 0 without a curve */
uint32_t spk_loud_inv(uint32_t want_cb);      /* ctx: AUDIO. the lowest ceiling whose drop is >= want_cb; dmax if 100 % is not enough; 0 for 0 or no curve */
void spk_setting(uint16_t id, int32_t v);     /* ctx: AUDIO. SET_SPK_MODE/STRENGTH/OUTPUT (0x0700..0x0702) */
void spk_set_output(uint8_t speaker);         /* ctx: AUDIO */
uint8_t spk_corr_active(void);                /* ctx: AUDIO. 1 = the correction curve acts on the speaker (a mode on, not headphones) */
void spk_corr_copy(int32_t *l, int32_t *r, uint32_t n);        /* ctx: AUDIO. the curve only, on the computer copy (USB AUDIO = 2, R102); own state */
#ifdef SPK_CORR_TEST_HOOK
extern int32_t g_spk_corr_test_q15;           /* host tests: a flat Q15 cut standing in for the curve */
#endif
uint8_t spk_on_speaker(void);                 /* ctx: AUDIO. 1 = the speaker plays (not headphones) */
int32_t spk_gain_ofs_q15(void);               /* ctx: AUDIO. EQ GAIN OFFSET as a Q15 gain (32768 = 0 dB) */
void spk_defer(uint8_t on);                  /* ctx: AUDIO. 1 = voices were shed in this block: the ceiling holds (called once per block by aout_render_block) */
uint8_t spk_defer_state(void);                /* ctx: AUDIO. what spk_defer() last set (tests) */
void spk_ctl_apply(const ctl_cmd_t *c);       /* ctx: AUDIO. CTL_SPK handler (registered by spk_init) */
/* WP-12-7 */
void spk_task(void);                          /* ctx: MAIN. jack debounce; posts CTL_SPK id 2 */
void spk_task_reset(void);                    /* ctx: MAIN */
int  spk_post_setting(uint16_t id, int32_t value);   /* ctx: MAIN. SET_SPK_MODE/STRENGTH/OUTPUT changed: one CTL_SPK command; 0 queued, -1 full */
/* Section 12.4.2 curve record and the three MAIN-side functions section 15 needs (requests, O-15-5): the
   record is exactly the blueprint's; the functions are weak-stubbed in src/bridge/bridge_stubs.c (they refuse). */
#define SPK_FILTERS_MAX   24u
#define SPK_LOUD_POINTS   33u
#define SPK_SETS           8u
#define SPK_DEPTH_MAX_CB 800u
enum { SPK_T_PEAK = 1, SPK_T_LOSHELF = 2, SPK_T_HISHELF = 3 };
uint8_t  spk_curve_installed_filters(void);               /* ctx: MAIN. slots in use */
typedef struct { uint32_t type, depth_cb; int32_t cosw0_q30, alpha_q28; } spk_filter_t;   /* 16 bytes */
typedef struct { uint32_t magic, n_filters, dmax_cb, n_sets; spk_filter_t f[SPK_SETS][SPK_FILTERS_MAX];
                 uint32_t loud_cb[SPK_LOUD_POINTS]; uint32_t crc32; } spk_curve_t;          /* 16 + 8 x 384 + 132 + 4 = 3,224 bytes */
/* WP-12-5. spk_recalc: one slot's cut (depth_cb, 0.1 dB) to biquad coefficients, from cos(w0) Q30 and alpha Q28; 1 = ok, 0 = refused
   (bad type, depth above SPK_RECALC_DEPTH_MAX, or the integer maths refused the shape): out is then untouched.
   Depth 0 gives the identity. ctx: AUDIO (RAM code). Bit-exact with tools/spkfit/spkfit_fixed.py (vectors_recalc.txt). */
#define SPK_RECALC_DEPTH_MAX SPK_DEPTH_MAX_CB  /* the format's full 80 dB per slot (1/A is held in Q24). A peak whose alpha/A
                                                  reaches 6.0 is computed on a fraction scaled by 2^-m) */
int  spk_recalc(uint32_t type, uint32_t depth_cb, int32_t cosw0_q30, int32_t alpha_q28, eq_bq_coef_t *out);   /* ctx: AUDIO */
/* The slot's values at a ceiling (12.4.3): set interpolation, integer only. out->type is set 1's. ctx: AUDIO */
void spk_interp(const spk_curve_t *c, uint32_t slot, uint32_t ceil_cb, spk_filter_t *out);   /* ctx: AUDIO */
/* Installs a record (already checked with spk_curve_check) as the working curve; states and ramps cleared, ceiling 0. 0 = ok. */
int  spk_curve_install(const spk_curve_t *c);          /* ctx: INIT (tests); AUDIO later for a committed staged curve */
uint32_t spk_curve_ceiling(void);                      /* ctx: AUDIO. the sounding ceiling in 0.1 dB (tests, status) */
int      spk_curve_send(const spk_curve_t *c);          /* ctx: MAIN. 0 = accepted for sending, else refused */
uint32_t spk_status(void);                                /* ctx: MAIN. (ceiling << 16) | absorbed, in 0.1 dB */
/* 1 = the filter's integer coefficients never rise above +0.000994 dB from 0 Hz to Nyquist (exact) and its poles are inside
   the unit circle; 0 = not. Used by spk_curve_check (-4); public for the tests and the Python twin's vectors. */
int      spk_coef_cut_only(const eq_bq_coef_t *q);        /* ctx: ANY (flash) */
int      spk_curve_check(const void *sec, uint32_t n);    /* ctx: ANY. 0 = a valid curve record, else -1 (form, CRC), -2 (a shelf that overshoots 0 dB, S > 1), -3 (f0 within one step of 0 Hz or Nyquist),
                                                                       -4 (some slot at some ceiling would rise above 0 dB: exact check of its coefficients, about n_filters x dmax shapes) */
/* The pass mark (project decision of 30 Nov, "when the exact cut-only check runs"): 8 bytes right after the record in the
   stored sector (STOR_USER sector 5, offsets 3,224..3,231), { SPK_MARK_MAGIC, CRC-32 of (record crc32, SPK_MARK_VER) }.
   spk_curve_check accepts any content there. Raise SPK_MARK_VER whenever the exact check changes: every old mark then
   fails and the curve is checked again at switch-on. */
#define SPK_MARK_BYTES   8u
#define SPK_MARK_MAGIC   0x4B524D50u            /* "PMRK" */
#define SPK_MARK_VER     1u
int      spk_curve_accept(void *sec, uint32_t n);        /* ctx: MAIN. an upload of the stored sector: spk_curve_check in full; on 0 writes the pass mark into sec (n >= 3,232) */
int      spk_curve_check_stored(const void *sec, uint32_t n);   /* ctx: ANY. a stored sector: as spk_curve_check, but a valid pass mark skips -4 */
uint32_t spk_cut_only_runs(void);                        /* ctx: ANY (tests). how often the exact check (-4) ran */
#endif
