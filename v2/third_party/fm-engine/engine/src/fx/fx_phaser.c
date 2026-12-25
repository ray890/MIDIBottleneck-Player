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
/* fx_phaser.c - the insert phaser (blueprint 11.4.3, WP-11-9). Own code.
 *
 * Per channel 4 first-order all-pass stages, y = a (x - y_prev) + x_prev, the last output times
 * FEEDBACK (0 .. 0.9) added to the first input, out = in + MIX (wet - in). A triangle LFO picks the
 * position in FX_AP_A once per quantum; `a` is ramped linearly per sample. The right LFO runs a
 * quarter cycle behind the left. RATE 0.05 .. 8 Hz (table FX_PH_INC).
 * DEPTH 0 .. 127 is a sweep of +- 0 .. 3 octaves around 800 Hz (interpretation of the blueprint's
 * "0 ... 3 octaves around 800 Hz": at the top the sweep covers the whole table, 100 Hz .. 6.4 kHz).
 * Audio-path code: FMX_RAMCODE, no 64-bit types, no libc. 6 multiplications per channel. */
#include "fx.h"
#include "fx_eff.h"
#include "fx_tables.h"
#include "../core/qmath.h"

#define SILENT 256
#define CENTER_Q8 8064              /* 800 Hz = octave 3 of 6 = table position 31.5, Q8 */
#define IN_LIM (1 << 27)            /* 8.0: the 4-stage chain gain is at most about 5.2 (28.6 with feedback), so stages stay below 2^30 */

typedef struct { int32_t x[4], y[4], fb, a; } ph_ch_t;
static ph_ch_t s_pl, s_pr;
static uint32_t s_phase;
static uint8_t s_snap;

static FMX_RAMCODE int32_t tri15(uint32_t p) /* ctx: AUDIO. triangle, Q15, -32767..32767 */
{
    int32_t q = (int32_t)(p >> 16);
    if (q >= 32768) q = 65535 - q;
    return q * 2 - 32767;
}

/* all-pass coefficient for LFO phase p and DEPTH amplitude amp_q8 (table positions, Q8) */
static FMX_RAMCODE int32_t coef_at(uint32_t p, int32_t amp_q8) /* ctx: AUDIO */
{
    int32_t pos = CENTER_Q8 + Q_DSP_MUL_Q15(amp_q8, tri15(p)), i, fr;
    if (pos < 0) pos = 0;
    i = pos >> 8; fr = (pos & 255) << 7;                  /* fraction, Q15 */
    if (i >= 63) return FX_AP_A[63];
    return FX_AP_A[i] + Q_DSP_MUL_Q15(FX_AP_A[i + 1] - FX_AP_A[i], fr);
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_phaser_clear(void)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) { s_pl.x[i] = 0; s_pl.y[i] = 0; s_pr.x[i] = 0; s_pr.y[i] = 0; }
    s_pl.fb = 0; s_pr.fb = 0; s_phase = 0; s_snap = 1;
}

/* ctx: AUDIO */
FMX_RAMCODE int fx_phaser_tail_low(void)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        int32_t a = s_pl.y[i], b = s_pr.y[i], c = s_pl.x[i], d = s_pr.x[i];
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        if (c < 0) c = -c;
        if (d < 0) d = -d;
        if (a >= SILENT || b >= SILENT || c >= SILENT || d >= SILENT) return 0;
    }
    return 1;
}

static FMX_RAMCODE int32_t ph_sample(int32_t in, ph_ch_t *c, int32_t a, int32_t fbq, int32_t mixq) /* ctx: AUDIO */
{
    int32_t x = in + Q_DSP_MUL_Q15U(c->fb, fbq), y = 0, wet;   /* fbq 0..29,491, mixq 0..32,768: the same value */
    uint32_t s;
    if (x > IN_LIM) x = IN_LIM; else if (x < -IN_LIM) x = -IN_LIM;
    for (s = 0; s < 4u; s++) {
        y = Q_DSP_MUL_Q30(a, x - c->y[s]) + c->x[s];
        c->x[s] = x; c->y[s] = y;
        x = y;
    }
    c->fb = y; wet = y;
    return in + Q_DSP_MUL_Q15U(wet - in, mixq);
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_phaser_run(int32_t *l, int32_t *r)
{
    int32_t rate = fx_get_param(FX_PHASER, 1), depth = fx_get_param(FX_PHASER, 2);
    int32_t fbq = (fx_get_param(FX_PHASER, 3) * 29491) / 127, mixq = (fx_get_param(FX_PHASER, 4) * 32768) / 127;
    int32_t amp = (depth * CENTER_Q8) / 127;
    uint32_t pend = s_phase + FX_PH_INC[rate], i;
    int32_t al_end = coef_at(pend, amp), ar_end = coef_at(pend - 0x40000000u, amp), stl, str;
    if (s_snap) { s_pl.a = coef_at(s_phase, amp); s_pr.a = coef_at(s_phase - 0x40000000u, amp); s_snap = 0; }
    stl = (al_end - s_pl.a) / (int32_t)FM_QUANTUM_FRAMES; str = (ar_end - s_pr.a) / (int32_t)FM_QUANTUM_FRAMES;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        s_pl.a += stl; s_pr.a += str;
        l[i] = ph_sample(l[i], &s_pl, s_pl.a, fbq, mixq);
        r[i] = ph_sample(r[i], &s_pr, s_pr.a, fbq, mixq);
    }
    s_pl.a = al_end; s_pr.a = ar_end; s_phase = pend;
}
