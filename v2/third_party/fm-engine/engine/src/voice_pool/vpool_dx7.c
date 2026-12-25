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
/* vpool_dx7.c - WP-09-7: DX7-mode allocation (section 9.8). Own code.
 * A part with VP_PF_DX7 has 16 slots. A note-on takes the first slot, from dx_next in rising order, that is
 * empty or whose voice is not VS_HELD (releasing and pedal-held voices count as free, as on the instrument).
 * A 17th held note is ignored. The same key twice takes two slots. A note-off releases the lowest slot.
 * Taking a non-held slot uses the steal fade (2.9 ms) instead of an instant restart: the one deliberate
 * difference from the instrument [DESIGN]. */
#include "voice_pool.h"
#include "vpool_vtype.h"                 /* hybrid step 6: fade by voice type */
#include "../telemetry/telemetry.h"
#include "../gm/gm_hooks.h"              /* step 9 piece D: GM_DRUM_PART, GM_ON() for the type rule */
#ifndef FMX_COUNT
#define FMX_COUNT(what) ((void)0)        /* the PC package's statistics hook (port/fmx_port.h); none on the FM-1 */
#endif

uint8_t fm_voice_start(struct fm_voice *v, const fm_patch_t *p, const struct fm_ctrl *c, uint8_t note, uint8_t vel);  /* ctx: AUDIO */

FMX_RAMCODE void vpool_set_part_dx7(uint8_t part, uint8_t on)    /* ctx: AUDIO; RAM code: part_dx7.c set_mode (RAM) calls it */
{
    if (part >= PART_MAX) return;
    if (on) g_vpool.part_flags[part] |= VP_PF_DX7;
    else    g_vpool.part_flags[part] = (uint8_t)(g_vpool.part_flags[part] & (uint8_t)~VP_PF_DX7);
    g_vpool.dx_next[part] = 0u;
}

FMX_RAMCODE int vp_dx7_note_on(uint8_t part, uint8_t note, uint8_t vel, const fm_patch_t *patch)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t by_slot[16];
    uint32_t blocked = 0u;
    vp_idx_t v, victim;
    uint8_t i, s = VP_NONE8;
    /* step 9 piece D: the same type rule as vpool_note_on() (the GM drum part plays its DX7 drum patches) */
    const uint8_t xt = (uint8_t)((GM_DRUM(part) || !vp_part_xdx(part)) ? VP_T_DX7 : VP_T_XDX);
    for (i = 0u; i < 16u; i++) by_slot[i] = VP_NONE;
    for (v = 0u; v < VP_HI(); v++) {                    /* bigpool: slots from hiwat up are free */
        const vp_meta_t *m = &p->meta[v];
        if (m->state == VS_FREE) continue;
        if (m->part == part && m->dx_slot < 16u) {
            by_slot[m->dx_slot] = v;
            if (m->state == VS_HELD || (m->state == VS_FADING && m->pend_part != VP_NONE8))
                blocked |= (uint32_t)1u << m->dx_slot;
        }
        if (m->state == VS_FADING && m->pend_part == part && m->pend_slot < 16u)
            blocked |= (uint32_t)1u << m->pend_slot;     /* a slot is taken while a note waits for it */
    }
    for (i = 0u; i < 16u; i++) {
        uint8_t c = (uint8_t)((p->dx_next[part] + i) & 15u);
        if (!(blocked & ((uint32_t)1u << c))) { s = c; break; }
    }
    if (s == VP_NONE8) {                                /* the 17th note */
        tele_count(TELE_VOICE_DX7_IGNORED, 1u);
        return -2;
    }
    p->dx_next[part] = (uint8_t)((s + 1u) & 15u);
    victim = by_slot[s];
    if (victim != VP_NONE) {                             /* releasing or pedal-held voice: fade it, start there */
        vp_meta_t *m = &p->meta[victim];
        if (m->state != VS_FADING) {
            m->state = VS_FADING;
            vp_mark(victim);
            m->fade_left = (uint8_t)VPOOL_FADE_QUANTA;
            vp_v_fade_out(victim);
        }
        p->pend_type[victim] = xt;
        p->pend_rec[victim] = (const uint8_t *)0;
        m->pend_part = part;
        m->pend_note = note;
        m->pend_vel = (uint8_t)(vel & 0x7Fu);
        m->pend_slot = s;
        p->pend_patch[victim] = patch;
        p->part_pend[part]++;
        tele_count(TELE_VOICE_REUSED, 1u);
        FMX_COUNT(VOICE_REUSED);                         /* PC package statistics only; nothing on the FM-1 */
        return -1;
    }
    if (p->active >= p->cap_now && !vp_nosteal_room()) {   /* empty slot but the pool is full: section 9.4 order */
        int r = vp_steal(part, note, vel, patch);
        if (r == -1 && p->last_victim != VP_NONE) {
            p->meta[p->last_victim].pend_slot = s;
            p->pend_type[p->last_victim] = xt;
        }
        return r;
    }
    v = vp_alloc();
    if (v == VP_NONE) return -2;
    vp_link(part, v);
    p->meta[v].note = note;
    p->meta[v].vel = vel;
    p->meta[v].dx_slot = s;
    p->meta[v].pend_part = VP_NONE8;
    p->meta[v].pend_slot = VP_NONE8;
    p->meta[v].age = ++p->note_counter;
    p->vtype[v] = xt;
    {   /* a GM drum sounds at its drum's own pitch, as in vpool_note_on() and the pending start (vpool_steal.c) */
        uint8_t pnote = note;
        if (GM_DRUM(part)) {
            const gm_drum_t *d = gm_drum_info(note);
            if (d != 0) pnote = d->play_note;
        }
        if (!((xt == (uint8_t)VP_T_DX7) ? vp_dx_start(v, part, patch, pnote, vel)
                                        : vp_xv_start(v, part, patch, pnote, vel))) {
            vp_unlink(v);
            vp_free(v);
            tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
            return -2;
        }
    }
    tele_count(TELE_VOICE_STARTED, 1u);
    return (int)v;
}

/* Note-off in DX7 mode: the matching VS_HELD voice with the lowest slot (9.8 rule 6). */
FMX_RAMCODE void vp_dx7_note_off(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, best = VP_NONE;
    for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) {
        const vp_meta_t *m = &p->meta[v];
        if (m->note == note && m->state == VS_HELD && (best == VP_NONE || m->dx_slot < p->meta[best].dx_slot)) best = v;
    }
    if (best != VP_NONE) {
        if (p->part_flags[part] & VP_PF_PEDAL) {
            p->meta[best].state = VS_SUSTAINED;
            p->part_held[part]--;
        } else {
            vp_begin_release(best);
        }
        return;
    }
    if (p->part_pend[part] != 0u) (void)vp_pend_note_off(part, note);
}
