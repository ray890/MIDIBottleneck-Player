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
/* eq.h - the parametric EQ (section 12). */
#ifndef EQ_H
#define EQ_H
#include "../core/fmx_types.h"
#include "../control/control.h"
#include <stdint.h>

/* ---- WP-12-1: biquad types and constants of blueprint 12.2 ---- */
typedef struct { int32_t b0, b1, b2;      /* Q28 (1.0 = 1<<28), range -8..+8        */
                 int32_t a1, a2; }        /* Q30 (1.0 = 1<<30), |a1| < 2, |a2| < 1  */
        eq_bq_coef_t;                     /* 20 bytes; a0 is normalised to 1        */
typedef struct { int32_t x1, x2, y1, y2;    /* same format as the signal              */
                 uint32_t ef; }             /* error feedback: the carried fraction of one
                                               LSB, 0..65535 (units of 2^-16); only
                                               eq_bq_run_ef() uses it (O-12-15)      */
        eq_bq_state_t;                      /* 20 bytes                               */
typedef struct { eq_bq_coef_t cur, tgt; int32_t step[5]; uint32_t left; } eq_bq_ramp_t;

#define EQ_SAT          ((1 << 27) - 1)   /* internal clamp: 8 x full scale of a Q24 signal */
#define EQ_RAMP_QUANTA  8u                /* coefficient ramp: 8 x 64 samples = 11.6 ms      */
#define EQ_FREQ_COUNT   241u              /* frequency grid f(i) = 20 * 2^(i/24) Hz          */

/* Tables written by tools/gen_eq_tables.py into eq_tables.c. */
extern const int32_t EQ_POW_FRAC[80];     /* 10^(k/800), k = 0..79, Q30 */
extern const int32_t EQ_POW_DEC[56];      /* 10^(m/10), m = -40..+15, Q24 */
extern const int32_t EQ_FREQ_TAB[241][2]; /* {cos w0, sin w0}, Q30, w0 = 2*pi*f(i)/44100 */

/* eq_math.c. Both are ctx: ANY. */
uint32_t eq_pow10_800_q24(int32_t e);     /* ctx: ANY. 10^(e/800) in Q24; e clamped to -3200..+1200 */
/* raw = b0 b1 b2 a0 a1 a2 in Q24, a0 > 0. 1 = ok; 0 (out untouched) if a0 <= 0 or any
   |b| >= 8, |a1| >= 2, |a2| >= 1 after division by a0. */
int eq_bq_normalise(const int32_t raw_q24[6], eq_bq_coef_t *out);  /* ctx: ANY */
/* ---- WP-12-2: the biquad kernel and the coefficient ramp (eq_bq.c, blueprint 12.2) ---- */
extern const eq_bq_coef_t EQ_BQ_IDENTITY; /* b0 = 1<<28, the rest 0 */

/* Field-by-field copy for RAM code: a whole-struct assignment compiles to a memcpy call,
   and memcpy is flash code that the sound path may not call. A macro, because the device
   compiler does not always inline a static inline function (it then lands in flash). */
#define eq_coef_copy(d, s) do { eq_bq_coef_t *eqd_ = (d); const eq_bq_coef_t *eqs_ = (s); \
    eqd_->b0 = eqs_->b0; eqd_->b1 = eqs_->b1; eqd_->b2 = eqs_->b2; \
    eqd_->a1 = eqs_->a1; eqd_->a2 = eqs_->a2; } while (0)
/* In place. Precondition: every input |x| <= EQ_SAT. Output clamped to +-EQ_SAT. */
void eq_bq_run(const eq_bq_coef_t *c, eq_bq_state_t *s, int32_t *buf, uint32_t n); /* ctx: AUDIO, in place */
/* O-12-15: the same filter with first-order error feedback ("fraction saving"): the part of
   the sum below one LSB is carried to the next sample instead of dropped, which moves the
   truncation noise away from low frequencies. Same precondition and clamp. Use it for bands
   whose centre (or corner) frequency is below EQ_BQ_EF_BELOW_HZ; the choice may change from
   block to block on the same state. */
#define EQ_BQ_EF_BELOW_HZ 200u
void eq_bq_run_ef(const eq_bq_coef_t *c, eq_bq_state_t *s, int32_t *buf, uint32_t n); /* ctx: AUDIO, in place */
/* Before the first eq_bq_ramp_set(), the caller sets cur (= tgt) and left = 0. */
void eq_bq_ramp_set(eq_bq_ramp_t *r, const eq_bq_coef_t *target);                  /* ctx: AUDIO */
void eq_bq_ramp_tick(eq_bq_ramp_t *r);                                             /* ctx: AUDIO, once per quantum */

/* ---- WP-12-3: coefficient calculator (eq_coef.c, MAIN) ---- */
enum { EQ_T_OFF = 0, EQ_T_PEAK = 1, EQ_T_LOSHELF = 2, EQ_T_HISHELF = 3, EQ_T_HPF = 4, EQ_T_LPF = 5, EQ_T_NOTCH = 6 };
int      eq_coef_calc(uint8_t type, uint32_t freq_index, int16_t gain_cb, uint16_t q_x100, eq_bq_coef_t *out); /* ctx: MAIN. 1 = ok */
uint32_t eq_freq_snap(uint32_t freq_hz);      /* ctx: MAIN. nearest table index 0..240 */
uint32_t eq_freq_hz(uint32_t index);          /* ctx: MAIN */

/* ---- WP-12-4: the eq component ---- */
#define EQ_BANDS_MAX 8u
#define EQ_BANDS     4u                       /* usable bands until gate G-12-1 (WP-12-11) fixes it; bands >= EQ_BANDS are refused */
typedef struct { uint8_t type; uint32_t freq_hz; int16_t gain_cb; uint16_t q_x100; } eq_band_t;
/* CTL_EQ_BAND: part = band 0..7 (0xFF = master); id 0..4 = stage b0 b1 b2 a1 a2, 5 = commit
   (value bit0 = active, bit1 = low band: use the error-feedback kernel), 6 = master switch. */
enum { EQ_CMD_COMMIT = 5, EQ_CMD_MASTER = 6 };
#define EQ_COMMIT_ACTIVE 1
#define EQ_COMMIT_LOW    2

void eq_init(void);                           /* ctx: INIT. Off by default (user leaning, PH) */
void eq_process(int32_t *l, int32_t *r, uint32_t n);   /* ctx: AUDIO. n = one quantum (64) */
void eq_process_copy(int32_t *l, int32_t *r, uint32_t n);   /* ctx: AUDIO. the same filters, own state, after eq_process (computer copy, B25) */
void eq_ctl_apply(const ctl_cmd_t *c); /* ctx: AUDIO. CTL_EQ_BAND handler */
int  eq_set_band(uint8_t band, uint8_t type, uint32_t freq_hz, int16_t gain_cb, uint16_t q_x100);  /* ctx: MAIN. 1 = sent, 0 = queue full (band marked dirty) */
int  eq_set_master(uint8_t on);               /* ctx: MAIN. 1 = sent, 0 = queue full (retry) */
void eq_get_band(uint8_t band, eq_band_t *out);/* ctx: MAIN */
uint8_t eq_active_bands(void);                /* ctx: MAIN. bands that change the sound (counted from the MAIN table) */
void eq_task(void);                           /* ctx: MAIN. resends dirty bands */
void eq_reset(void);                          /* ctx: MAIN. first-use layout (12.3.1) */
int  eq_settings_hook(uint16_t id, uint8_t part, int32_t value);  /* ctx: MAIN. SET_G_EQ apply hook: 0 = done, 1 = retry */
#ifdef EQ_TEST_HOOK
extern uint32_t g_eq_test_runs;               /* filter kernel calls, counted for the host tests */
#endif
#endif
