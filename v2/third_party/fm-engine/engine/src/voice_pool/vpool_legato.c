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
/* vpool_legato.c - O-06-7: mono legato (sections 6.8 and 9.2). Own code. Needs the real engine
 * (fm_voice_t), so it is a file of its own: pool tests with a stub engine do not link it.
 * Deviation from the blueprint wording: fm_voice_legato(dst, src, with_env) copies FROM src, so the new
 * note (scratch) is the destination and the sounding voice the source; the result is copied back. */
#include "voice_pool.h"
#include "../fm_engine/fm_engine.h"
#include "../hyb_engine/hyb_xvoice.h"   /* step 9 piece D: extended-to-extended legato */
#include "../core/fmx_mem.h"
#include "../core/fmx_opsteps.h"

#define VL_SAMPLE_RATE 44100u
#define VL_BLOCK       64u      /* stock steps the glide once per 64-sample quantum */

FMX_RAMCODE int vpool_legato(uint8_t part, uint8_t from_note, uint8_t to_note, uint8_t vel, uint8_t with_env)    /* ctx: AUDIO */
{
    static fm_voice_t scratch;
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    fm_voice_t *voice;
    const part_t *pt;
    uint8_t want;
    if (part >= PART_MAX) return -1;
    /* Hybrid step 6: legato only between voices of the same type: DX7 to DX7 and (step 9 piece D) extended to
     * extended. A hybrid voice has no legato yet (hyb5 "open"); a mixed pair (the part's type changed while the
     * note was held) is not taken over either (-1: the caller plays note-off + note-on, which may steal it). */
    want = (uint8_t)(vp_part_xdx(part) ? VP_T_XDX : VP_T_DX7);
    for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next)
        if (p->meta[v].state == VS_HELD && p->meta[v].note == from_note && p->vtype[v] == want) break;
    if (v == VP_NONE) return -1;
    /* An extended voice's fm_voice_t is its first member (vp_voice(v) is its address): the legato works on that
     * embedded DX7 voice exactly as for a DX7 voice (= hyb_xvoice_legato); the shapes and the noise state stay
     * the sounding voice's, so the noise generator runs on without a restart. */
    if (want == (uint8_t)VP_T_XDX) { VP_XV_COUNT(); voice = &((hyb_xvoice_t *)vp_xv(v))->fm; }
    else voice = (fm_voice_t *)vp_voice(v);
    /* Simpler notes under load (fmx_opsteps.h): a legato note goes on in a sounding voice, so it takes no step of its
     * own and a voice that began simpler stays so; operators coming or going in mid-note would be heard. */
    {
        const uint32_t load = g_fmx_ops.load, first = g_fmx_ops.first;   /* all that a start with this mark changes; not the
                                                     * whole struct: the compiler would copy it with memcpy, which is in flash */
        uint8_t ok;
        g_fmx_ops.first = 0xFFFFFFFFu;
        ok = fm_voice_start(&scratch, vp_part_patch(part), vp_part_ctrl(part), to_note, vel);
        g_fmx_ops.load = load;
        g_fmx_ops.first = first;
        if (!ok) return -1;
        if (g_fmx_ops.thinned && scratch.algorithm == voice->algorithm) scratch.opmask &= voice->opmask;
    }
    fm_voice_legato(&scratch, voice, with_env);
    scratch.ramp = voice->ramp;                 /* already sounding: no fade-in dip */
    scratch.ramp_mode = voice->ramp_mode;
    scratch.first = voice->first;
    scratch.qcount = voice->qcount;
    scratch.fb_buf[0] = voice->fb_buf[0];
    scratch.fb_buf[1] = voice->fb_buf[1];
    pt = part_get(part);
    if (pt != (const part_t *)0 && pt->porta_on && pt->glide != 0u && from_note != to_note) {
        int32_t delta = ((((int32_t)from_note - (int32_t)to_note) * (1 << 24)) / 12);   /* |x| <= 127: 127 * 2^24 fits 32 bits */
        int32_t mag = (delta < 0) ? -delta : delta;
        int32_t nblk = (int32_t)(((uint32_t)pt->glide * 10u * VL_SAMPLE_RATE) / (1000u * VL_BLOCK));
        int32_t step;
        if (nblk < 1) nblk = 1;
        step = mag / nblk;
        if (step < 1) step = 1;
        fm_voice_set_glide(&scratch, delta, step);      /* constant time, as stock glide_apply() */
    }
    fmx_copy_ram(voice, &scratch, (uint32_t)sizeof scratch);
    p->meta[v].note = to_note;
    p->meta[v].vel = vel;
    p->meta[v].age = ++p->note_counter;
    return 0;
}
