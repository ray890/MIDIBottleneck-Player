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
/* part_gain.c - WP-06-4 (blueprint 6.5): the part gain and the master-volume SysEx stage helpers.
 * The gain of a part is one Q15 number (32768 = 1.0, never more) for mixer_set_gain(). It is the product
 * of the square-law values of level (panel), volume (controller 7) and expression (controller 11).
 * Nothing here references any aout_ function (6.5 point 1; tools/check_knob_writer.py enforces it).
 * The square-law curve is a design choice that gate G-06-2 may change (it measures stock V16). */
#include "parts.h"
#include "../mixer/mixer.h"

/* PART_GAIN_SQ[v] = round((v/127)^2 * 32768); [0] = 0, [100] = 20316, [127] = 32768. Filled once at
 * start-up by integer arithmetic (v*v*32768 <= 528,515,072 fits 32 bits; +8064 is the rounding term). */
uint32_t PART_GAIN_SQ[128];

void part_gain_init(void)    /* ctx: INIT */
{
    uint32_t v;
    for (v = 0u; v < 128u; v++) PART_GAIN_SQ[v] = (v * v * 32768u + 8064u) / 16129u;
}

/* The three values may be any byte; above 127 counts as 127. The result never exceeds 32768. */
FMX_RAMCODE uint32_t part_gain_q15(uint32_t level, uint32_t vol, uint32_t expr)    /* ctx: AUDIO */
{
    uint32_t g;
    if (level > 127u) level = 127u;
    if (vol > 127u) vol = 127u;
    if (expr > 127u) expr = 127u;
    g = (PART_GAIN_SQ[level] * PART_GAIN_SQ[vol]) >> 15;   /* 32-bit products: at most 2^30 */
    g = (g * PART_GAIN_SQ[expr]) >> 15;
    return g;
}

/* Recomputed only when level, vol or expr changes (the callers are the controller 7 and 11 rows and the
 * reset actions). */
FMX_RAMCODE void part_gain_apply(const part_t *p, uint8_t idx)    /* ctx: AUDIO */
{
    mixer_set_gain(idx, (uint16_t)part_gain_q15(p->level, p->vol, p->expr));
}
