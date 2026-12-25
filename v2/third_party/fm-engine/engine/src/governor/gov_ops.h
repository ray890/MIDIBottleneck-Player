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
/* gov_ops.h - simpler new notes under load, part of AUTO VOICE LIMIT: the governor's part, once per block
 * (core/fmx_opsteps.h has the idea and the note start's part; handover/opsteps-1224.md the study behind the numbers).
 * Included by governor.c only. Own code. RAM code, no division by a variable, no 64-bit work: a few comparisons per
 * block. The mark is a share of the block's own length and is compared with the governor's prediction, which comes from
 * measured block times, so no clock speed is assumed. */
#ifndef GOV_OPS_H
#define GOV_OPS_H
#include "../core/fmx_attrs.h"
#include "../core/fmx_config.h"
#include "../core/fmx_opsteps.h"
#include "../telemetry/telemetry.h"

/* PROVISIONAL, from the PC simulator; in percent of the block's length */
#ifndef FMX_OPSTUDY
#define GOV_OPS_BELOW 3u      /* notes start simpler this far below the limit in force: from 94 % (97), or 87 % when that is 90 */
#define gov_ops_stat() ((void)0)
#else
extern uint32_t g_ops_below;
void gov_ops_stat(void);   /* ctx: AUDIO (PC only) */
#define GOV_OPS_BELOW g_ops_below
#endif

/* pred = the predicted block in load-clock ticks, used = the part of it already gone (events, note starts, a late start),
 * per_unit_q8 = ticks per cost unit per block, high_pct = the limit in force (AUTO LIMIT HIGH, at most GOV_ALONE_PCT without
 * KEEP AUDIO BLOCK ON TIME), voices = those sounding. A slow start of one block (an interrupt, the starts of one chord)
 * says nothing about the next notes, so it makes none simpler (the same rule as gov_smooth's, T17). */
static inline FMX_RAMCODE void gov_ops_plan(uint32_t pred, uint32_t used, uint32_t per_unit_q8, uint32_t high_pct, uint32_t voices, uint8_t enabled)    /* ctx: AUDIO */
{
    fmx_ops_t *o = &g_fmx_ops;
    tele_set(TELE_GOV_SIMPLER, o->count);
    if (used > o->last_used) pred -= used - o->last_used;
    o->last_used = used;
    if (voices == 0u) o->thinned = 0u;            /* silence: no simplified voice is left */
    o->load = pred < 0x01000000u ? pred : 0x01000000u;
    o->unit_q8 = per_unit_q8 < FMX_OPS_UNIT_MAX ? per_unit_q8 : FMX_OPS_UNIT_MAX;
    o->first = enabled ? (high_pct - GOV_OPS_BELOW) * (AUDIO_BLOCK_TICKS24 / 100u) : 0xFFFFFFFFu;
    gov_ops_stat();
}
#endif
