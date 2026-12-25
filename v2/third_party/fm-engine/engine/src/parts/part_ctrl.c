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
/* part_ctrl.c - WP-06-3: the only file under parts/ that touches fm_ctrl_t, fm_lfo_t and fm_modin_t
 * (blueprint 6.4, "Pushing to ctrl"). Everything else changes part_t fields and calls
 * part_ctrl_push(). Runs in AUDIO (init in INIT). */
#include "parts.h"

/* Section 4's stock controller defaults, then bend_up = bend_dn = 2 (6.4); the LFO wave follows the patch. */
void part_ctrl_init(part_t *p)    /* ctx: INIT */
{
    FMX_FAR(fm_ctrl_init)(&p->ctrl,&p->lfo, &p->modin);
    p->ctrl.bend_up = 2u;
    p->ctrl.bend_dn = 2u;
    FMX_FAR(fm_lfo_set)(&p->lfo, p->patch);
}

/* Once per quantum for an active part (called by part_quantum_tick in parts.c). */
FMX_RAMCODE void part_ctrl_tick(part_t *p)    /* ctx: AUDIO */
{
    fm_ctrl_tick(&p->ctrl, &p->lfo);
}

/* A note of the part starts: the LFO restarts its delay and, with key sync, its phase. */
FMX_RAMCODE void part_note_start(uint8_t idx)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    if (p != (part_t *)0) fm_lfo_keydown(&p->lfo);
}

/* Copy every controller-related field of the part into its control block and recompute the
 * modulation sums. Called after any change of bend, bend range, tune, mod, breath, foot,
 * aftertouch or the coarse flag, so fm_ctrl_mod() always follows a changed value. */
FMX_RAMCODE void part_ctrl_push(part_t *p)    /* ctx: AUDIO */
{
    uint32_t bend = p->bend;
    uint8_t  range = p->bend_range;
    if (bend > 16383u) bend = 16383u;
    if (range > 24u) range = 24u;              /* fm_ctrl_tick needs a range <= 24 (4.5) */
    p->ctrl.pitchbend  = (int32_t)bend;
    p->ctrl.bend_up    = range;
    p->ctrl.bend_dn    = range;
    p->ctrl.mastertune = (int32_t)p->tune_cents * 13981;
    p->modin.value[FM_SRC_WHEEL]  = p->mod;
    p->modin.value[FM_SRC_BREATH] = p->breath;
    p->modin.value[FM_SRC_FOOT]   = p->foot;
    p->modin.value[FM_SRC_AT]     = p->at;
    if (p->flags & PART_F_COARSE) p->ctrl.flags |= FM_CTRL_F_COARSE;
    else p->ctrl.flags = (uint8_t)(p->ctrl.flags & ~FM_CTRL_F_COARSE);
    fm_ctrl_mod(&p->ctrl, &p->modin);
}
