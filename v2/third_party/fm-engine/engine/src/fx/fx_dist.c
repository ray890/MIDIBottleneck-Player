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
/* fx_dist.c - distortion (insert 1, blueprint 11.4.1, WP-11-7). Own code.
 *
 * Per channel: clamp to +-lim, gain g, soft clip 1.5 u - 0.5 u^3, tone low-pass, level.
 * LEVEL 100 (the default) gives unity small-signal gain at DRIVE 0: the soft clip has slope 1.5,
 * so the level factor is (LEVEL / 100) x (2 / 3) x make-up [DESIGN: a choice of this file; the
 * blueprint only says LEVEL x make-up]. DRIVE moves at most 4 table steps per quantum (no zipper noise).
 * Audio-path code: FMX_RAMCODE, no 64-bit types, no libc. 5 multiplications per channel. */
#include "fx.h"
#include "fx_eff.h"
#include "fx_tables.h"
#include "../core/qmath.h"

#define SILENT 256
#define ONE24 (1 << 24)
#define LV_UNITY 100

static int32_t s_lp_l, s_lp_r;
static int32_t s_drive;                  /* current table index, moves toward the DRIVE parameter */
static uint8_t s_snap;
static int32_t s_lv;                     /* current output level, Q24 (glides to the LEVEL target) */
static uint8_t s_lv_snap = 1;

/* ctx: AUDIO */
FMX_RAMCODE void fx_dist_clear(void)
{
    s_lp_l = 0; s_lp_r = 0; s_snap = 1; s_lv_snap = 1;
}

/* ctx: AUDIO */
FMX_RAMCODE int fx_dist_tail_low(void)
{
    int32_t a = s_lp_l < 0 ? -s_lp_l : s_lp_l, b = s_lp_r < 0 ? -s_lp_r : s_lp_r;
    return a < SILENT && b < SILENT;
}

static FMX_RAMCODE int32_t dist_sample(int32_t in, int32_t g, int32_t lim, int32_t c, int32_t lv, int32_t *lp) /* ctx: AUDIO */
{
    int32_t x = in > lim ? lim : (in < -lim ? -lim : in);
    int32_t u = Q_DSP_MUL_Q24(x, g), y;
    if (u > ONE24) u = ONE24; else if (u < -ONE24) u = -ONE24;
    y = u + ((u - Q_DSP_MUL_Q24(u, Q_DSP_MUL_Q24(u, u))) >> 1);
    *lp += Q_DSP_MUL_Q30(c, y - *lp);
    return Q_DSP_MUL_Q24(*lp, lv);
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_dist_run(int32_t *l, int32_t *r)
{
    int32_t drv = fx_get_param(FX_DIST, 1), tone = fx_get_param(FX_DIST, 2), lvl = fx_get_param(FX_DIST, 3);
    int32_t g, lim, c, lv;
    uint32_t i;
    if (s_snap) { s_drive = drv; s_snap = 0; }
    else if (drv > s_drive + 4) s_drive += 4;
    else if (drv < s_drive - 4) s_drive -= 4;
    else s_drive = drv;
    g = FX_DIST_G[s_drive]; lim = FX_DIST_LIM[s_drive]; c = FX_DIST_TONE[tone];
    lv = Q_DSP_MUL_Q24((int32_t)(((uint32_t)lvl * (2u << 24)) / (3u * LV_UNITY)), FX_DIST_MK[s_drive]);   /* LEVEL/100 x 2/3, Q24 */
    /* R203 (6 Dec 2026): the output level no longer jumps. Each quantum it covers 1/4 of the way to the target
       (about 6 ms time constant, 95 % in about 17 ms) as a straight ramp inside the quantum; the last step
       lands exactly on the target. Cost: 1 add per sample pair and 1 division per quantum. */
    if (s_lv_snap) { s_lv = lv; s_lv_snap = 0; }
    {
        int32_t d = lv - s_lv, nxt, stp, cur = s_lv;
        nxt = (d > -4 && d < 4) ? lv : s_lv + (d >> 2);
        stp = FMX_QDIV(nxt - s_lv);
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            cur += stp;
            l[i] = dist_sample(l[i], g, lim, c, cur, &s_lp_l);
            r[i] = dist_sample(r[i], g, lim, c, cur, &s_lp_r);
        }
        s_lv = nxt;
    }
}
