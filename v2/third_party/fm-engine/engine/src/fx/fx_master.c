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
/* fx_master.c - master DC blocker (11.4.7) and master limiter (11.4.8); WP-11-3. Own code.
 *
 * DC blocker: y = x - x_prev + y_prev - leak(y_prev), per channel, where leak is y_prev / 2048
 * rounded away from zero, so the state decays to exactly 0 on silence. No multiply.
 * The pole is 1 - 2^-11, so the corner is fs / (2 pi 2048) = 3.43 Hz at the nominal 44,100 Hz.
 * At 22,050 Hz (FMX_RATE_HZ, the portable package only) the leak step runs twice per sample (dc_decay).
 *
 * Limiter: linked stereo, one gain g (Q30, 2^30 = 1.0), ceiling FX_LIM_CEIL_Q24 (-0.5 dBFS of the Q24 bus,
 *   permanent since build 36; fx_limiter_set_scale(0) restores the old Q23 value for tests; "ceil" below
 *   means the one in use).
 *   attack : when |x| * g would pass the ceiling, g falls by the fraction (|x| g - ceil) / ceil,
 *            at most 25 % (g -= g >> 2), and the hold counter restarts at FX_LIM_HOLD;
 *   hold   : g is kept for FX_LIM_HOLD samples after the last attack;
 *   release: g += (2^30 - g) >> FX_LIM_REL_SHIFT; the last small distance is closed in one step,
 *            so g reaches exactly 2^30 again and the signal then passes bit for bit.
 * The output is clamped to +-FX_LIM_CEIL, so the ceiling holds even for the few samples
 * (very large peaks, falling 25 % per sample) before the gain has caught up.
 * The reduction by (|x| g - ceil) / ceil never leaves the product above the ceiling afterwards
 * (e (2c - e) <= c^2), so a small overshoot costs only a small gain step: no flutter on a
 * steady tone just above the ceiling.
 * Audio-path code: FMX_RAMCODE (rule R8). No 64-bit types (rule R7). */
#include "fx.h"
#include "../core/qmath.h"

#define G_ONE (1 << 30)
/* 2^30 / FX_LIM_CEIL / 128, in Q30: turns an excess d (Q23 units, d < ceil/4) into the
   gain reduction fraction d / ceil in Q30, via (d << 7). */
#define LIM_RECIP_Q30 1137364829
#define LIM_RECIP_Q30_Q24 568682414    /* the same for FX_LIM_CEIL_Q24: 2^53 / 15838716, rounded */

static int32_t  s_dc_xp[2], s_dc_yp[2];
#ifdef FMX_RUNTIME_RATE
static uint32_t s_dc_acc;   /* portable package: leak steps owed, in units of 1 / (44,100 x rate) s */
#endif
/* one limiter's state; two paths run the same rule (lim_run): the output (fx_limiter) and the USB copy
   (fx_limiter_copy, N40). hold is 0 whenever g is G_ONE: an attack always lowers g, the release waits for hold 0. */
typedef struct { int32_t g; uint32_t hold; } lim_t;
static lim_t s_lim = { G_ONE, 0u }, s_lim_cp = { G_ONE, 0u };
/* local change: the copy's ceiling while a volume above 100 % follows it (0 = the common one, s_lim_ceil), its reciprocal
   and the shift that keeps the reciprocal within 31 bits; and "turned the sound down since it was asked" */
static int32_t  s_cp_ceil, s_cp_recip;
static uint32_t s_cp_shift, s_cp_vol = 65536u;
static uint8_t  s_cp_acted;
/* TEMPORARY (A2 compare switch, project decision of 11-24): the ceiling and its reciprocal in use. Not reset by
   fx_master_init(): the settings row delivers the value at start and on every change. */
/* Build 36 (project decision of 3 Dec): the corrected Q24 ceiling (-0.5 dBFS of the bus) is the permanent default. */
static int32_t  s_lim_ceil = FX_LIM_CEIL_Q24, s_lim_recip = LIM_RECIP_Q30_Q24;
static uint32_t s_lim_sh = 7u;     /* the excess's shift that goes with s_lim_recip: 7, or 8 with fx_limiter_set_ceil() */

/* ctx: INIT */
void fx_master_init(void)
{
    FMX_FAR(fx_dc_reset)();     /* flash (INIT) calling RAM code */
    s_lim.g = G_ONE; s_lim.hold = 0u;
    FMX_FAR(fx_limiter_copy_reset)();
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_dc_reset(void)
{
    s_dc_xp[0] = s_dc_xp[1] = s_dc_yp[0] = s_dc_yp[1] = 0;
#ifdef FMX_RUNTIME_RATE
    s_dc_acc = 0;
#endif
}

/* ctx: AUDIO. The leak term y_prev / 2048, rounded away from zero (so the state itself decays
   toward zero and reaches exactly 0 on silence; O-11-10). No multiply, no branch. */
static FMX_RAMCODE int32_t dc_leak(int32_t y)
{
    return (y + (~(y >> 31) & 2047)) >> 11;
}

/* ctx: AUDIO. y_prev after the leak of one sample period: y - leak(y) at 44,100 Hz. At 22,050 Hz the
   44,100 Hz step is taken twice (port step W1): the same 3.43 Hz corner AND the same rounding. (A single
   step with y / 1024 has the right corner, but the rounding away from zero adds about half a unit of decay
   per step, so per second it adds half as much as at 44,100 Hz: the DC tail after a note, below -60 dBFS,
   then fell visibly slower; measured by test_rate, flute release to -40 dB 116 -> 124 ms.) */
#ifdef FMX_RUNTIME_RATE
/* ctx: AUDIO. Portable package, any rate: the 44,100 Hz leak step is taken 44,100 / rate times per sample on
   average (whole steps, spread evenly), so the corner stays 3.43 Hz with the same rounding: once per sample at
   44,100 Hz, twice at 22,050 Hz (as the fixed builds), sometimes not at all above 44,100 Hz. */
FMX_RAMCODE void fx_dc_block(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t x, y, yl = s_dc_yp[0], yr = s_dc_yp[1];
        s_dc_acc += 44100u;
        while (s_dc_acc >= g_fmx_rate_hz) {
            s_dc_acc -= g_fmx_rate_hz;
            yl -= dc_leak(yl); yr -= dc_leak(yr);
        }
        x = l[i]; y = x - s_dc_xp[0] + yl;
        s_dc_xp[0] = x; s_dc_yp[0] = y; l[i] = y;
        x = r[i]; y = x - s_dc_xp[1] + yr;
        s_dc_xp[1] = x; s_dc_yp[1] = y; r[i] = y;
    }
}
#else
static FMX_RAMCODE int32_t dc_decay(int32_t y)
{
    y -= dc_leak(y);
#if FMX_RATE_DIV == 2
    y -= dc_leak(y);
#endif
    return y;
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_dc_block(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t x = l[i], y = x - s_dc_xp[0] + dc_decay(s_dc_yp[0]);
        s_dc_xp[0] = x; s_dc_yp[0] = y; l[i] = y;
        x = r[i]; y = x - s_dc_xp[1] + dc_decay(s_dc_yp[1]);
        s_dc_xp[1] = x; s_dc_yp[1] = y; r[i] = y;
    }
}
#endif

/* ctx: ANY. RAM code: the meter's LIMIT flag reads it from the audio path every quantum (E1). */
FMX_RAMCODE int32_t fx_limiter_gain(void) { return s_lim.g; }

/* ctx: ANY */
int32_t fx_limiter_ceil(void) { return s_lim_ceil; }

/* ctx: AUDIO. TEMPORARY (project decision of 11-24, A2): 1 = the ceiling in the bus's own Q24 scale (-0.5 dBFS at the
   output, about 6 dB louder than now), 0 = the old Q23 value (-6.5 dBFS). The gain state is kept. */
FMX_RAMCODE void fx_limiter_set_scale(int32_t q24)
{
    s_lim_ceil  = q24 ? FX_LIM_CEIL_Q24 : FX_LIM_CEIL;
    s_lim_recip = q24 ? LIM_RECIP_Q30_Q24 : LIM_RECIP_Q30;
    s_lim_sh = 7u;
}

/* ctx: AUDIO. T11 (CEILING OFFSET): a lower ceiling c, 2^21 < c < FX_LIM_CEIL_Q24, and r52 = 2^52 / c (fits 31 bits; 2^53 / c
   would not). At FX_LIM_CEIL_Q24 the constants themselves, so the sound is bit-identical. The gain state is kept. */
FMX_RAMCODE void fx_limiter_set_ceil(int32_t c, int32_t r52)
{
    if (c >= FX_LIM_CEIL_Q24) { fx_limiter_set_scale(1); return; }
    s_lim_ceil = c; s_lim_recip = r52; s_lim_sh = 8u;
}

static FMX_RAMCODE int32_t lim_abs(int32_t x) /* ctx: AUDIO. |x|, INT32_MIN taken as INT32_MAX */
{
    if (x < 0) x = (x == INT32_MIN) ? INT32_MAX : -x;
    return x;
}

static FMX_RAMCODE int32_t lim_clamp(int32_t x, int32_t c) /* ctx: AUDIO */
{
    if (x > c) return c;
    if (x < -c) return -c;
    return x;
}

/* ctx: AUDIO. The limiter rule on one path's state. FX_LIMITER parameter 0 = 1 bypasses (VOLUME CEILING not at LIMIT,
   or FINAL LIMITER off); default 0 = limiter active. Out of line: two callers, one copy in fast memory. */
static FMX_NOINLINE FMX_RAMCODE void lim_run(lim_t *s, int32_t *l, int32_t *r, uint32_t n, int32_t lc, int32_t recip, uint32_t sh)
{
    uint32_t i;
    int32_t g = s->g;
    uint32_t hold = s->hold;
    if (fx_get_param(FX_LIMITER, 0)) {   /* skipped (test builds; R112 FINAL LIMITER off): rest at 1.0, so the meter's LIMIT goes out */
        s->g = G_ONE; s->hold = 0u;
        return;
    }
    for (i = 0; i < n; i++) {
        int32_t a = lim_abs(l[i]), b = lim_abs(r[i]);
        int32_t p = a > b ? a : b;
        int32_t ex = Q_DSP_MUL_Q30(p, g);
        if (ex > lc) {
            int32_t d = ex - lc, step;
            if (d >= (lc >> 2)) step = g >> 2;
            else step = Q_DSP_MUL_Q30(g, Q_DSP_MUL_Q30(d << sh, recip));   /* d << 7 < 32 lc < 2^31, d << 8 < 64 lc < 2^30 */
            if (step < 1) step = 1;
            g -= step;
            if (g < 1) g = 1;
            hold = FX_LIM_HOLD;
        } else if (hold > 0) {
            hold--;
        } else if (g < G_ONE) {
            int32_t dist = G_ONE - g;
#ifdef FMX_RUNTIME_RATE
            /* portable package, any rate: dist > 0, so the division equals the shift below at
               44,100 and 22,050 Hz */
            if (dist < FX_LIM_REL_DIV) g = G_ONE;
            else g += dist / FX_LIM_REL_DIV;
#else
            if (dist < (1 << FX_LIM_REL_SHIFT)) g = G_ONE;
            else g += dist >> FX_LIM_REL_SHIFT;
#endif
        }
        if (g == G_ONE) {
            l[i] = lim_clamp(l[i], lc); r[i] = lim_clamp(r[i], lc);
        } else {
            l[i] = lim_clamp(Q_DSP_MUL_Q30(l[i], g), lc);
            r[i] = lim_clamp(Q_DSP_MUL_Q30(r[i], g), lc);
        }
    }
    s->g = g;
    s->hold = hold;
}

/* ctx: AUDIO. The output path (item 2 of the output stage) */
FMX_RAMCODE void fx_limiter(int32_t *l, int32_t *r, uint32_t n) { lim_run(&s_lim, l, r, n, s_lim_ceil, s_lim_recip, s_lim_sh); }

/* ctx: AUDIO. The USB copy's own limiter (N40): the same rule, its own gain and hold. At gain 1.0 with no sample above
   the ceiling lim_run would change neither the sound nor the state, so a scan of the quantum is enough. */
FMX_RAMCODE void fx_limiter_copy(int32_t *l, int32_t *r, uint32_t n)
{
    const int32_t lc = s_cp_ceil ? s_cp_ceil : s_lim_ceil;
    if (s_lim_cp.g == G_ONE) {
        uint32_t i;
        for (i = 0; i < n; i++)
            if (lim_abs(l[i]) > lc || lim_abs(r[i]) > lc) break;
        if (i == n) return;
    }
    s_cp_acted = (uint8_t)(fx_get_param(FX_LIMITER, 0) == 0);
    lim_run(&s_lim_cp, l, r, n, lc, s_cp_ceil ? s_cp_recip : s_lim_recip, s_cp_ceil ? 7u + s_cp_shift : s_lim_sh);
}

/* ctx: AUDIO. The copy's limiter to rest (the copy starts to use it: no gain left over from earlier) */
FMX_RAMCODE void fx_limiter_copy_reset(void) { s_lim_cp.g = G_ONE; s_lim_cp.hold = 0u; s_cp_acted = 0u; }

/* local change, (fx.h) */
FMX_RAMCODE void fx_limiter_copy_volume(uint32_t gain_q16)
{
    uint32_t c;
    if (gain_q16 < 65536u) gain_q16 = 65536u;
    if (gain_q16 == s_cp_vol) return;
    s_cp_vol = gain_q16;
    if (gain_q16 == 65536u) { s_cp_ceil = 0; return; }
    c = (uint32_t)(((uint64_t)FX_LIM_CEIL_Q24 << 16) / gain_q16);
    s_cp_ceil = (int32_t)c;
    for (s_cp_shift = 0u; (c << s_cp_shift) < (1u << 23); ) s_cp_shift++;
    c <<= s_cp_shift;
    s_cp_recip = (int32_t)((((uint64_t)1 << 53) + c / 2u) / c);
}
FMX_RAMCODE int fx_limiter_copy_acted(void)
{
    const int a = fx_get_param(FX_LIMITER, 0) ? -1 : (int)s_cp_acted;
    s_cp_acted = 0u;
    return a;
}
