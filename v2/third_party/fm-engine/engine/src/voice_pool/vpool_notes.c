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
/* vpool_notes.c - WP-09-2: note-on, note-off and sustain, normal mode (section 9.3).
 * WP-09-3: a note-on at the cap steals (vpool_steal.c); pending notes are cancelled by a repeated key
 * or their note-off. */
#include "voice_pool.h"
#include "vpool_vtype.h"                 /* hybrid step 6: fade/release/done by voice type */
#include "../telemetry/telemetry.h"
#include "../gm/gm_hooks.h"

/* Engine calls with the return types of blueprint 4.3 (fm_engine.h still declares fm_voice_start as
 * void and fm_voice_done as int; this file does not include it, so the two do not clash). */
uint8_t fm_voice_start(struct fm_voice *v, const fm_patch_t *p, const struct fm_ctrl *c, uint8_t note, uint8_t vel);  /* ctx: AUDIO */

FMX_RAMCODE vp_cnt_t vpool_active(void)    /* ctx: ANY. RAM code: the governor calls it; flash callers use FMX_FAR */
{
    return g_vpool.active;
}

FMX_RAMCODE uint32_t vpool_active_units(void)    /* ctx: AUDIO. RAM code: the governor calls it */
{
    uint32_t sum = 0u;
    vp_idx_t v;
    for (v = 0u; v < VP_HI(); v++)                  /* bigpool: slots from hiwat up are free */
        if (g_vpool.meta[v].state != VS_FREE) sum += vp_units(v);
    return sum;
}

/* The voices that are gone after this block (fading, no note waiting for them), and their cost units. */
FMX_RAMCODE uint32_t vpool_ending(uint32_t *units)    /* ctx: AUDIO. RAM code: the governor calls it */
{
    uint32_t n = 0u;
    vp_idx_t v;
    for (v = 0u; v < VP_HI(); v++) {
        const vp_meta_t *m = &g_vpool.meta[v];
        if (m->state == VS_FADING && m->pend_part == VP_NONE8) { n++; *units += vp_units(v); }
    }
    return n;
}

vp_cnt_t vpool_part_count(uint8_t part)   /* ctx: ANY */
{
    return (part < PART_MAX) ? g_vpool.part_count[part] : 0u;
}

/* HELD or SUSTAINED voice -> RELEASING, keeping part_held in step. */
FMX_RAMCODE void vp_begin_release(vp_idx_t v)    /* ctx: AUDIO */
{
    vp_meta_t *m = &g_vpool.meta[v];
    if (m->state == VS_HELD) g_vpool.part_held[m->part]--;
    m->state = VS_RELEASING;
    vp_mark(v);
    vp_v_release(v);
}

FMX_RAMCODE int vpool_note_on(uint8_t part, uint8_t note, uint8_t vel)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    const fm_patch_t *patch;
    vp_idx_t v;
    uint8_t pnote = note;                            /* the pitch handed to the engine (a GM drum sounds at its own pitch) */
    uint8_t xdx = (uint8_t)VP_T_DX7;                  /* step 9 piece D: the voice type this note takes */
    if (part >= PART_MAX || note > 127u) return -2;
    if (vel == 0u) { vpool_note_off(part, note); return -2; }   /* velocity 0 is a note-off (callers normally convert it already) */
    {   /* hybrid step 7: a part on a native bank (or GM mode on one) plays a hybrid record; also the legato fall-back */
        const uint8_t *rec = GM_HYB_REC(part, note);
        if (rec != (const uint8_t *)0) return vpool_note_on_hyb(part, note, vel, rec);
    }
    patch = vp_part_patch(part);
    if (GM_DRUM(part)) {                              /* WP-10-8: a drum part plays the note's own drum patch (idea B4: any) */
        const gm_drum_t *d = gm_drum_info(note);
        if (d == 0) return -2;
        patch = gm_drum_patch(note);
        pnote = d->play_note;
    } else if (vp_part_xdx(part)) {                   /* step 9 piece D: a part whose store is not plain DX7 */
        xdx = (uint8_t)VP_T_XDX;
    }
    if (!fm_patch_note_ok(patch, pnote)) return -2;   /* out of range: no voice taken, none stolen */
    if (p->part_flags[part] & VP_PF_DX7) return vp_dx7_note_on(part, note, vel, patch);   /* 9.8, vpool_dx7.c (reads the type itself) */
    /* one key never holds two voices: release the older one, or cancel the key's pending note, first */
    for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) {
        if (p->meta[v].note == note &&
            (p->meta[v].state == VS_HELD || p->meta[v].state == VS_SUSTAINED)) {
            vp_begin_release(v);
            break;
        }
    }
    if (p->part_pend[part] != 0u) (void)vp_pend_cancel(part, note);
    if (p->active >= p->cap_now && !vp_nosteal_room()) {   /* section 9.4; stealing off frees soundless slots first */
        int r = vp_steal(part, note, vel, patch);
        if (r == -1 && xdx != (uint8_t)VP_T_DX7) p->pend_type[p->last_victim] = xdx;
        return r;
    }
    v = vp_alloc();
    if (v == VP_NONE) return -2;
    vp_link(part, v);
    p->meta[v].note = note;
    p->meta[v].vel = vel;
    p->meta[v].dx_slot = VP_NONE8;
    p->meta[v].pend_part = VP_NONE8;
    p->meta[v].pend_slot = VP_NONE8;
    p->meta[v].age = ++p->note_counter;
    p->vtype[v] = xdx;
    if (!((xdx == (uint8_t)VP_T_DX7) ? vp_dx_start(v, part, patch, pnote, vel)
                                     : vp_xv_start(v, part, patch, pnote, vel))) {
        vp_unlink(v);
        vp_free(v);
        tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
        return -2;
    }
    tele_count(TELE_VOICE_STARTED, 1u);
    return (int)v;
}

/* Hybrid step 7: the pan offset of a new hybrid voice. Only the General MIDI drum part, while GM mode plays the
 * native Sonivox bank and the stereo drum setting is on (gm_hyb.c), takes the record's pan byte (offset 12,
 * signed, -40..+40 in the data); every other voice gets 0 and is mixed with the part as before.
 * Lives here (not vpool_render.c) because every test that links vpool_steal.c also links this file. */
FMX_RAMCODE int8_t vp_hyb_pan(uint8_t part, const uint8_t *rec)    /* ctx: AUDIO */
{
    if (rec == (const uint8_t *)0 || !GM_HYB_DRUM_PAN(part)) return 0;
    return (int8_t)rec[12];
}

/* Hybrid step 6: the same rules as the normal-mode note-on above (one key one voice, pending cancel,
 * cap and steal), with a hybrid voice. The steal takes any victim, DX7 or hybrid (one pool). */
FMX_RAMCODE int vpool_note_on_hyb(uint8_t part, uint8_t note, uint8_t vel, const uint8_t *rec)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (part >= PART_MAX || note > 127u || rec == (const uint8_t *)0) return -2;
    if (vel == 0u) { vpool_note_off(part, note); return -2; }
    for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) {
        if (p->meta[v].note == note &&
            (p->meta[v].state == VS_HELD || p->meta[v].state == VS_SUSTAINED)) {
            vp_begin_release(v);
            break;
        }
    }
    if (p->part_pend[part] != 0u) (void)vp_pend_cancel(part, note);
    if (p->active >= p->cap_now && !vp_nosteal_room()) {
        int r = vp_steal(part, note, vel, (const fm_patch_t *)0);
        if (r == -1) {
            p->pend_type[p->last_victim] = (uint8_t)VP_T_HYB;
            p->pend_rec[p->last_victim] = rec;
        }
        return r;
    }
    v = vp_alloc();
    if (v == VP_NONE) return -2;
    vp_link(part, v);
    p->meta[v].note = note;
    p->meta[v].vel = vel;
    p->meta[v].dx_slot = VP_NONE8;
    p->meta[v].pend_part = VP_NONE8;
    p->meta[v].pend_slot = VP_NONE8;
    p->meta[v].age = ++p->note_counter;
    p->vtype[v] = (uint8_t)VP_T_HYB;
    if (!hyb_voice_start(vp_hyb(v), rec, note, vel)) {
        vp_unlink(v);
        vp_free(v);
        tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
        return -2;
    }
    p->hpan[v] = vp_hyb_pan(part, rec);
    tele_count(TELE_VOICE_STARTED, 1u);
    return (int)v;
}

FMX_RAMCODE void vpool_note_off(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (part >= PART_MAX) return;
    if (p->part_flags[part] & VP_PF_DX7) { vp_dx7_note_off(part, note); return; }   /* 9.8: lowest slot first */
    for (v = p->part_tail[part]; v != VP_NONE; v = p->meta[v].prev) {
        vp_meta_t *m = &p->meta[v];
        if (m->note == note && m->state == VS_HELD) {
            if (p->part_flags[part] & VP_PF_PEDAL) {
                m->state = VS_SUSTAINED;
                p->part_held[part]--;
            } else {
                vp_begin_release(v);
            }
            return;
        }
    }
    /* no match: a pending note of this key, if any (section 9.4) */
    if (p->part_pend[part] != 0u) (void)vp_pend_note_off(part, note);
}

FMX_RAMCODE void vpool_choke(uint8_t part, uint8_t note)    /* ctx: AUDIO. WP-10-8 */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, next;
    if (part >= PART_MAX) return;
    for (v = p->part_head[part]; v != VP_NONE; v = next) {
        next = p->meta[v].next;
        if (p->meta[v].note != note) continue;
        if (p->meta[v].state == VS_HELD || p->meta[v].state == VS_SUSTAINED || p->meta[v].state == VS_RELEASING) {
            if (p->meta[v].state == VS_HELD) p->part_held[part]--;
            p->meta[v].state = VS_FADING;
            vp_mark(v);
            p->meta[v].fade_left = (uint8_t)VPOOL_FADE_QUANTA;
            vp_v_fade_out(v);
        }
    }
    if (p->part_pend[part] != 0u) (void)vp_pend_cancel(part, note);
}

FMX_RAMCODE void vpool_sustain(uint8_t part, uint8_t down)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (part >= PART_MAX) return;
    if (down) { p->part_flags[part] |= VP_PF_PEDAL; return; }
    p->part_flags[part] = (uint8_t)(p->part_flags[part] & (uint8_t)~VP_PF_PEDAL);
    for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next)
        if (p->meta[v].state == VS_SUSTAINED) vp_begin_release(v);
}

FMX_RAMCODE void vpool_reap_done(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
#if VP_MAPS
    if (p->maps_on) {                                 /* wide64: maps off = the plain search below */
        uint32_t w, nw = VP_BMN();
        /* msg-speed: only the releasing voices (bm_rel), in rising slot order as before; freeing v changes only v's bit */
        for (w = 0u; w < nw; w++) {
            uint32_t bits = p->bm_rel[w];
            while (bits != 0u) {
                const vp_idx_t v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                bits &= bits - 1u;
                if (p->meta[v].state == VS_RELEASING && vp_v_done(v)) {
                    vp_unlink(v);
                    vp_free(v);
                }
            }
        }
    } else
#endif
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {              /* bigpool: a free may lower hiwat; only free slots are skipped */
            if (p->meta[v].state == VS_RELEASING && vp_v_done(v)) {
                vp_unlink(v);
                vp_free(v);
            }
        }
    }
}
