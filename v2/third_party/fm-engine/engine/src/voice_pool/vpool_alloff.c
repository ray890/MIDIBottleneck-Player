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
/* vpool_alloff.c - WP-09-4: all notes off, all sound off and panic in one pass (section 9.6). Own code.
 * One walk of a part's voice list (or of the 32 entries for part 0xFF), never one search per note.
 * Pending notes are cancelled in one scan of the 32 entries, only when the part has one. */
#include "voice_pool/voice_pool.h"
#include "vpool_vtype.h"                           /* hybrid step 6: fade by voice type */

#ifdef VPOOL_VISIT_COUNT
uint32_t g_vpool_visits;                           /* test build only: voices visited by vpool_all_off */
#define VISIT() (g_vpool_visits++)
#else
#define VISIT() ((void)0)
#endif

/* drop the pending note held by fading voice v; the voice goes on fading and is freed after it */
static FMX_RAMCODE void vp_off_pend_drop(vp_idx_t v)    /* ctx: AUDIO */
{
    vp_meta_t *m = &g_vpool.meta[v];
    g_vpool.part_pend[m->pend_part]--;
    m->pend_part = VP_NONE8;
    vp_nf_touch(v);                  /* msg-speed 2: a fading voice with nothing waiting may be freeable now */
    g_vpool.pend_patch[v] = (const fm_patch_t *)0;
}

/* the per-voice effect of 9.6 */
static FMX_RAMCODE void vp_off_voice(vp_idx_t v, uint8_t mode)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_meta_t *m = &p->meta[v];
    VISIT();
    if (mode == VPOOL_OFF_SOUND) {
        if (m->state == VS_FADING) return;         /* already fading: left unchanged */
        if (m->state == VS_HELD) p->part_held[m->part]--;
        m->state = VS_FADING;
        vp_mark(v);
        m->fade_left = (uint8_t)VPOOL_FADE_QUANTA;
        vp_v_fade_out(v);
    } else if (m->state == VS_HELD) {
        if (p->part_flags[m->part] & VP_PF_PEDAL) {   /* pedal down: the note is kept, sustained */
            p->part_held[m->part]--;
            m->state = VS_SUSTAINED;
        } else {
            vp_begin_release(v);
        }
    }
}

/* WP-07-5 (7.5 case 5): one pass over the part's voices that spares the held and pedal-sustained voices
 * whose note the keys hold (bit set in keep[]). Everything else is treated as vpool_all_off() does. */
FMX_RAMCODE void vpool_all_off_keep(uint8_t part, uint8_t mode, const uint32_t keep[4])    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, nx;
    if (mode != VPOOL_OFF_NOTES && mode != VPOOL_OFF_SOUND) return;
    if (part >= PART_MAX) return;
    if (p->part_count[part] != 0u) {
        for (v = p->part_head[part]; v != VP_NONE; v = nx) {
            vp_meta_t *m = &p->meta[v];
            nx = m->next;
            if ((m->state == VS_HELD || m->state == VS_SUSTAINED) && m->note < 128u
                && (keep[m->note >> 5] & ((uint32_t)1u << (m->note & 31u))) != 0u) continue;
            vp_off_voice(v, mode);
        }
    }
    if (p->part_pend[part] != 0u) {
#if VP_MAPS
        if (p->maps_on) {                          /* wide64: maps off = the plain search below */
            uint32_t w, nw = VP_BMN();             /* msg-speed: only the fading voices (bm_fade), rising slot order */
            for (w = 0u; w < nw; w++) {
                uint32_t bits = p->bm_fade[w];
                while (bits != 0u) {
                    v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                    bits &= bits - 1u;
                    if (p->meta[v].state == VS_FADING && p->meta[v].pend_part == part) vp_off_pend_drop(v);
                }
            }
        } else
#endif
        for (v = 0u; v < VP_HI(); v++)
            if (p->meta[v].state == VS_FADING && p->meta[v].pend_part == part) vp_off_pend_drop(v);
    }
    if (mode == VPOOL_OFF_SOUND)
        p->part_flags[part] = (uint8_t)(p->part_flags[part] & (uint8_t)~VP_PF_PEDAL);
}

FMX_RAMCODE void vpool_all_off(uint8_t part, uint8_t mode)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (mode != VPOOL_OFF_NOTES && mode != VPOOL_OFF_SOUND) return;
    if (part == 0xFFu) {                           /* panic: one walk of the entries in use (bigpool: up to hiwat) */
        for (v = 0u; v < VP_HI(); v++) {
            if (p->meta[v].state == VS_FREE) continue;
            if (p->meta[v].state == VS_FADING && p->meta[v].pend_part != VP_NONE8) vp_off_pend_drop(v);
            vp_off_voice(v, mode);
        }
        if (mode == VPOOL_OFF_SOUND) {
            uint8_t i;
            for (i = 0u; i < PART_MAX; i++) p->part_flags[i] = (uint8_t)(p->part_flags[i] & (uint8_t)~VP_PF_PEDAL);
        }
        return;
    }
    if (part >= PART_MAX) return;
    if (p->part_count[part] != 0u) {               /* an empty part costs this one compare (plus the pending test) */
        for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) vp_off_voice(v, mode);
    }
    if (p->part_pend[part] != 0u) {                /* one scan of the entries in use, only for a part with a pending note */
#if VP_MAPS
        if (p->maps_on) {                          /* wide64: maps off = the plain search below */
            uint32_t w, nw = VP_BMN();             /* msg-speed: only the fading voices (bm_fade), rising slot order */
            for (w = 0u; w < nw; w++) {
                uint32_t bits = p->bm_fade[w];
                while (bits != 0u) {
                    v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                    bits &= bits - 1u;
                    if (p->meta[v].state == VS_FADING && p->meta[v].pend_part == part) vp_off_pend_drop(v);
                }
            }
        } else
#endif
        for (v = 0u; v < VP_HI(); v++)
            if (p->meta[v].state == VS_FADING && p->meta[v].pend_part == part) vp_off_pend_drop(v);
    }
    if (mode == VPOOL_OFF_SOUND)
        p->part_flags[part] = (uint8_t)(p->part_flags[part] & (uint8_t)~VP_PF_PEDAL);
}
