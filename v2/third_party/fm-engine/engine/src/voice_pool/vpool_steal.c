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
/* vpool_steal.c - WP-09-3: the voice cap, stealing with a fade and the pending start (section 9.4).
 * Own code. A stolen voice fades for VPOOL_FADE_QUANTA quanta, still counted against the cap, while the
 * new note waits in its pend_* fields; at the first quantum boundary after the fade it starts there. */
#include "voice_pool.h"
#include "vpool_vtype.h"             /* hybrid step 6: level/fade/done by voice type */
#include "../telemetry/telemetry.h"
#include "../core/fmx_opsteps.h"
#include "../governor/governor.h"   /* GOV_MIN_VOICES, GOV_SILENT_LEVEL */
#include "../gm/gm_hooks.h"          /* GM_ON(), gm_drum_info() (weak) */
#ifndef FMX_COUNT
#define FMX_COUNT(what) ((void)0)    /* the PC package's statistics hook (port/fmx_port.h); none on the FM-1 */
#endif

/* "Silent" for the steal count (REUSED versus STOLEN). fm_voice_level() is the loudest carrier's envelope
 * in 1/1024 octave units (one octave = 6.02 dB, so one unit is about 0.0059 dB); a full-scale operator
 * (output level 99) reads about 15360 (derived from the envelope tables, not measured). 60 dB is 9.97
 * octaves = 10209 units, so 15360 - 10209 = 5151; 5150 is used. A voice at or below it is inaudible. */
#define VPOOL_SILENT_LEVEL 5150u

/* Engine calls with the return types of blueprint 4.3 (same convention as vpool_notes.c). */
uint8_t  fm_voice_start(struct fm_voice *v, const fm_patch_t *p, const struct fm_ctrl *c, uint8_t note, uint8_t vel);  /* ctx: AUDIO */

/* R112 test switch STEAL VOICES (PROVISIONAL name): 1 = steal (the normal behaviour, the safe position). AUDIO only;
   not cleared by vpool_init(): the settings row delivers it (its default needs no delivery, so the zero state is "on"). */
static uint8_t s_no_steal;

FMX_RAMCODE void vpool_set_steal(uint8_t on)    /* ctx: AUDIO. RAM code: the CTL_SETTING handler calls it */
{
    s_no_steal = on ? 0u : 1u;
    vp_nf_reset();                   /* msg-speed 2: the memo is kept only while stealing is off */
#if VP_MAPS
    g_vpool.maps_ns = s_no_steal;    /* wide64: the pool's copy (vp_maps_pick, vpool_lists.c) */
    vp_maps_pick();
#endif
}

/* STEAL VOICES off, a note-on at the cap (fix, 11-30): before the note is refused, the slots that
 * hold no sound are given back. That is a releasing voice, or a fading one with no note waiting and its fade
 * done, that started after the last render pass began (age > heard_age: it never made a sample, as when a
 * short note's note-on and note-off come between two quanta), that the engine reports finished, or whose
 * loudest carrier is at or below VPOOL_SILENT_LEVEL (inaudible, 60 dB down). Only the render's reaper freed
 * them before, and only once finished, so a dense burst filled the pool with notes that never sounded and
 * every later note of the burst was refused (silence from second 4 of a dense song). Freeing them cuts
 * nothing heard. Lowest slot first, only until the pool is below the cap. 1 = a note may start now.
 * Stealing on: 0 at once, so that path and its output are unchanged. */

#if VP_NF   /* msg-speed 3: the memo only in the wide PC pool and the *_nfv tests (voice_pool.h); else the plain search below */
/* F(v): slot v is freeable by vp_nosteal_room(). Pure (only reads). Its inputs: meta[v].state, .pend_part,
 * .fade_left, .age, the pool's heard_age, and the slot's voice (vtype[v]; fm_voice_level/done read only the
 * voice's envelope and start fields; the hybrid ones likewise). */
static FMX_RAMCODE int vp_nf_freeable(const vpool_t *p, vp_idx_t v)    /* ctx: AUDIO */
{
    const vp_meta_t *m = &p->meta[v];
    if (m->state == VS_RELEASING ||
        (m->state == VS_FADING && m->pend_part == VP_NONE8 && m->fade_left == 0u))
        return ((int32_t)(m->age - p->heard_age) > 0 || vp_v_done(v) || vp_v_level(v) <= VPOOL_SILENT_LEVEL) ? 1 : 0;
    return 0;
}

#ifdef VP_NF_CHECK
/* Host tests only (the *_nfv test builds): each use of the memo first checks its claim against a search of every
 * slot; g_vp_nf_bad counts slots that were freeable but not listed (must stay 0), g_vp_nf_used the uses. */
uint32_t g_vp_nf_bad, g_vp_nf_used;
static FMX_RAMCODE void vp_nf_check(const vpool_t *p)    /* ctx: AUDIO */
{
    vp_idx_t v;
    uint32_t i;
    g_vp_nf_used++;
    for (v = 0u; v < VP_HI(); v++) {
        int listed = 0;
        for (i = 0u; i < p->nf_n; i++) if (p->nf_list[i] == v) listed = 1;
        if (!listed && vp_nf_freeable(p, v)) g_vp_nf_bad++;
    }
}
#endif

/* msg-speed 2 (1 Dec 2026): the memo nf_ok / nf_list (voice_pool.h). Same output, proof:
 * (1) The search frees the slots with F true in rising slot order until active < cap_now. Freeing v changes only
 *     v's inputs of F (v becomes VS_FREE: F false) and lowers hiwat only past free slots, so F of every other slot
 *     is fixed during the call: the result is "the freeable slots in rising order, until below the cap".
 * (2) Invariant I: nf_ok = 1 means every slot not in nf_list has F false. Set when a call has examined every slot
 *     (each examined slot that was not freed has F false; a freed one is free) or every listed slot.
 * (3) I is kept, because every write of an input of F either lists the slot (vp_nf_touch) or drops the memo
 *     (vp_nf_reset): meta[].state only with vp_mark() right after (every site; vp_link and vp_free included);
 *     pend_part going to none on a fading voice only in vp_pend_drop and vp_off_pend_drop (listed); fade_left
 *     falls only in vpool_fade_step (reset) and is otherwise set together with a state write; age, vtype and a
 *     voice start only right after vp_link (listed) or, in the legato, on a VS_HELD voice (F false whatever they
 *     are; it is listed when it leaves VS_HELD); a voice's level or done state changes only in rendering
 *     (vpool_render_quantum: reset at its heard_age write and in vpool_fade_step after the render, also where the
 *     host tests' stub engine ticks) or with its release / fade-out (next to a state write: listed); heard_age only
 *     in vpool_render_quantum (reset). vpool_init clears the memo; slot growth / shrink and the steal switch reset it.
 * (4) So with nf_ok = 1, the freeable slots are among the listed ones, and visiting only those in rising order
 *     frees the same slots in the same order and returns the same value, with the same counts (tele_count). */
FMX_RAMCODE int vp_nosteal_room(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (!s_no_steal) return 0;
    if (p->nf_ok) {                  /* only the listed slots can be freeable: visit those, rising, each once */
        vp_idx_t d[VP_NF_MAX];
        uint32_t n = p->nf_n, i, j;
#ifdef VP_NF_CHECK
        vp_nf_check(p);
#endif
        for (i = 0u; i < n; i++) {   /* insertion sort, at most VP_NF_MAX entries */
            const vp_idx_t x = p->nf_list[i];
            for (j = i; j > 0u && d[j - 1u] > x; j--) d[j] = d[j - 1u];
            d[j] = x;
        }
        p->nf_n = 0u;                /* frees below list their (now free) slots here; dropped again after the loop */
        for (i = 0u; i < n && p->active >= p->cap_now; i++) {
            v = d[i];
            if ((i > 0u && v == d[i - 1u]) || v >= VP_HI()) continue;   /* a repeat, or a free slot above hiwat */
            if (vp_nf_freeable(p, v)) {
                vp_unlink(v);
                vp_free(v);
                tele_count(TELE_VOICE_REUSED, 1u);
            }
        }
        p->nf_n = 0u;
        for (; i < n; i++) vp_nf_touch(d[i]);   /* stopped below the cap: the slots not yet visited stay listed */
        return (p->active < p->cap_now) ? 1 : 0;
    }
    /* msg-speed (1 Dec 2026): a plain search of every slot in every build. With stealing off most voices are
     * releasing, so the bit maps (VP_MAPS) save nothing here and measured 3-10 % slower at 1,024 voices. */
    for (v = 0u; v < VP_HI() && p->active >= p->cap_now; v++) {
        if (vp_nf_freeable(p, v)) {
            vp_unlink(v);
            vp_free(v);
            tele_count(TELE_VOICE_REUSED, 1u);
        }
    }
    if (v >= VP_HI()) { p->nf_ok = 1u; p->nf_n = 0u; }   /* every slot examined: none left freeable (I holds) */
    return (p->active < p->cap_now) ? 1 : 0;
}
#else
FMX_RAMCODE int vp_nosteal_room(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v;
    if (!s_no_steal) return 0;
    /* msg-speed (1 Dec 2026): a plain search of every slot in every build. With stealing off most voices are
     * releasing, so the bit maps (VP_MAPS) save nothing here and measured 3-10 % slower at 1,024 voices. */
    for (v = 0u; v < VP_HI() && p->active >= p->cap_now; v++) {
        const vp_meta_t *m = &p->meta[v];
        if (m->state == VS_RELEASING ||
            (m->state == VS_FADING && m->pend_part == VP_NONE8 && m->fade_left == 0u)) {
            if ((int32_t)(m->age - p->heard_age) > 0 || vp_v_done(v) || vp_v_level(v) <= VPOOL_SILENT_LEVEL) {
                vp_unlink(v);
                vp_free(v);
                tele_count(TELE_VOICE_REUSED, 1u);
            }
        }
    }
    return (p->active < p->cap_now) ? 1 : 0;
}
#endif

FMX_RAMCODE void vpool_set_cap(vp_cnt_t n)    /* ctx: AUDIO. RAM code: the CTL_SETTING handler calls it */
{
    if (n < 1u) n = 1u;
#if VP_WIDE
    g_vpool.want = n;                                 /* the port reserves this size between renders (vpool_reserve) */
    if (n > VP_SLOTS && VP_SLOTS >= 1u) n = (vp_cnt_t)VP_SLOTS;   /* until then: the slots there are */
#else
    if (n > VOICE_MAX) n = (vp_cnt_t)VOICE_MAX;
#endif
    g_vpool.cap_user = n;
    g_vpool.cap_now = (n < g_vpool.gov_cap) ? n : g_vpool.gov_cap;   /* min(cap_user, governor's cap) */
#if VP_MAPS
    vp_maps_pick();
#endif
}

FMX_RAMCODE void vpool_set_gov_cap(vp_cnt_t n)    /* ctx: AUDIO */
{
    if (n < 1u) n = 1u;
    if (n > VOICE_MAX) n = (vp_cnt_t)VOICE_MAX;
    g_vpool.gov_cap = n;
    g_vpool.cap_now = (n < g_vpool.cap_user) ? n : g_vpool.cap_user;
}

/* T17 (24 Dec 2026): a General MIDI drum hit is let go at once, so all of its sound is a "tail" and tails go first.
 * The level by which tails are compared: a drum's counts 12 dB louder, and one still above -48 dB is not taken for
 * a tail at all while a quieter melodic voice can go (vp_steal, vp_shed_core). Other parts: the level itself. */
#define VP_DRUM_BIAS 2048u
FMX_RAMCODE uint32_t vp_tail_level(vp_idx_t v)    /* ctx: AUDIO */
{
    return vp_v_level(v) + (GM_DRUM(g_vpool.meta[v].part) ? VP_DRUM_BIAS : 0u);
}
FMX_RAMCODE uint8_t vp_loud_drum(vp_idx_t v)    /* ctx: AUDIO */
{
    return (uint8_t)(GM_DRUM(g_vpool.meta[v].part) && vp_v_level(v) > GOV_SILENT_LEVEL);
}

FMX_RAMCODE void vpool_set_on_time(uint8_t on)    /* ctx: AUDIO */
{
#if VP_ONTIME
    g_vpool.ot_on = (uint8_t)(on ? (g_vpool.ot_on ? g_vpool.ot_on : 2u) : 0u);
#else
    (void)on;
#endif
}

/* The best victim for the governor among voices in `state`: quietest first for VS_RELEASING, oldest first
 * for the others (an unprotected part before a protected one). VP_NONE when there is none. */
static FMX_RAMCODE vp_idx_t shed_pick(uint8_t state)    /* ctx: AUDIO */
{
    vp_idx_t v, best = VP_NONE;
    uint8_t best_prot = 1u;
    uint32_t best_level = 0u;
    for (v = 0u; v < VP_HI(); v++) {
        const vp_meta_t *m = &g_vpool.meta[v];
        if (m->state != state) continue;
        if (state == VS_RELEASING) {
            uint32_t lv = vp_tail_level(v);
            if (best == VP_NONE || lv < best_level || (lv == best_level && m->age < g_vpool.meta[best].age)) {
                best = v; best_level = lv;
            }
        } else {
            uint8_t prot = (uint8_t)((g_vpool.part_flags[m->part] & VP_PF_PROTECT) ? 1u : 0u);
            if (best == VP_NONE || prot < best_prot || (prot == best_prot && m->age < g_vpool.meta[best].age)) {
                best = v; best_prot = prot;
            }
        }
    }
    return best;
}

/* "Shedding happened in this block" for spk_defer() (9.2, O-12-8). The governor runs at step 4, before
 * vpool_block_begin(), so gov_block_plan() clears the flag at its start (vpool_shed_clear). */
static uint8_t s_shed_flag;

FMX_RAMCODE void vpool_shed_clear(void) { s_shed_flag = 0u; }          /* ctx: AUDIO */
FMX_RAMCODE uint8_t vpool_shed_happened(void) { return s_shed_flag; }  /* ctx: AUDIO */

/* Load governor, 9.7. Quiet releasing tails go first and are freed at once (not rendered this block);
 * a louder voice gets the normal fade. Counted in TELE_VOICE_STOLEN.
 * The GOV_MIN_VOICES floor counts only voices that will still sound: a voice already fading out (an
 * earlier shed or a steal victim) is gone within VPOOL_FADE_QUANTA quanta, unless a new note waits on it
 * (bug B5, review-engine E-5: counting fading voices let the governor cut below the floor). */
/* Hybrid step 6: one loop for both limits, n voices and `units` cost units (vp_units() of each voice
 * before it goes); whichever is reached first stops it. */
static FMX_RAMCODE int vp_shed_core(vp_cnt_t n, uint32_t units, uint8_t allow_held, uint32_t *freed)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_cnt_t left = 0u;                       /* voices that still sound after this call's sheds */
    uint32_t got = 0u;                        /* units freed so far */
    int done = 0;
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {
            const vp_meta_t *m = &p->meta[v];
            if (m->state == VS_FREE) continue;
            if (m->state == VS_FADING && m->pend_part == VP_NONE8) continue;
            left++;
        }
    }
    while ((vp_cnt_t)done < n && got < units && left > GOV_MIN_VOICES) {
        vp_idx_t v = shed_pick(VS_RELEASING);
        if (v != VP_NONE && vp_loud_drum(v)) {        /* only loud drum hits are left among the tails */
            vp_idx_t h;
            if (!allow_held) break;
            h = shed_pick(VS_SUSTAINED);
            if (h == VP_NONE) h = shed_pick(VS_HELD);
            if (h != VP_NONE && !(p->part_flags[p->meta[h].part] & VP_PF_PROTECT) && vp_v_level(h) < vp_tail_level(v)) v = h;
        }
        if (v == VP_NONE && allow_held) {
            v = shed_pick(VS_SUSTAINED);
            if (v == VP_NONE) v = shed_pick(VS_HELD);
        }
        if (v == VP_NONE) break;
        got += vp_units(v);
        if (p->meta[v].state == VS_RELEASING && vp_v_level(v) < GOV_SILENT_LEVEL) {
            vp_unlink(v);
            vp_free(v);
        } else {
            vp_meta_t *m = &p->meta[v];
            if (m->state == VS_HELD) p->part_held[m->part]--;
            m->state = VS_FADING;
            vp_mark(v);
            m->fade_left = (uint8_t)VPOOL_FADE_QUANTA;
            vp_v_fade_out(v);
        }
        tele_count(TELE_VOICE_STOLEN, 1u);
        FMX_COUNT(VOICE_SHED);       /* PC package statistics only; nothing on the FM-1 */
        left--;
        done++;
    }
    if (done > 0) s_shed_flag = 1u;
    *freed = got;
    return done;
}

FMX_RAMCODE int vpool_shed(vp_cnt_t n, uint8_t allow_held)    /* ctx: AUDIO */
{
    uint32_t freed;
    return vp_shed_core(n, 0xFFFFFFFFu, allow_held, &freed);
}

FMX_RAMCODE int vpool_shed_units(uint32_t units, uint8_t allow_held, uint32_t *freed)    /* ctx: AUDIO */
{
    return vp_shed_core((vp_cnt_t)VOICE_MAX, units, allow_held, freed);
}

FMX_RAMCODE void vpool_set_part_protect(uint8_t part, uint8_t on)    /* ctx: AUDIO (part_keys.c, RAM code, calls it) */
{
    if (part >= PART_MAX) return;
    if (on) g_vpool.part_flags[part] |= VP_PF_PROTECT;
    else    g_vpool.part_flags[part] = (uint8_t)(g_vpool.part_flags[part] & (uint8_t)~VP_PF_PROTECT);
}

FMX_RAMCODE int vp_steal(uint8_t part, uint8_t note, uint8_t vel, const fm_patch_t *patch)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, fad = VP_NONE, same = VP_NONE, rel = VP_NONE, hold = VP_NONE, victim;
    uint8_t silent;
    uint8_t hold_prot = 1u;          /* protection of the current order-3 candidate */
    uint32_t rel_level = 0u, same_level = 0u;
    if (s_no_steal) {                /* R112 STEAL VOICES off: the new note is not played; nothing is cut off */
        tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
        return -2;
    }
    /* one pass, best candidate of each order. Order 1 wins outright, so the pass stops at the first
     * fading voice with nothing waiting (MIDIBottleneck speed idea 1, 11-30): the later voices could only
     * change rel/same/hold, which are not used then (victim == hold is false either way: hold is never a
     * fading voice), and vp_v_level() only reads. Research 28 has the proof. */
#if VP_MAPS
    /* msg-speed (1 Dec 2026): the same pass split by state with the bit maps, each part in rising slot order, so
     * every candidate is the one the single pass found: order 1 first (the lowest fading voice with nothing
     * waiting; the pass stopped there); else every releasing voice (orders 1b and 2, the same comparisons in the
     * same order); the held and sustained voices (order 3) only when no releasing voice exists, since otherwise
     * hold is not the victim (victim == hold was false either way: hold is never releasing). */
    if (p->maps_on) {
        uint32_t w, nw = VP_BMN();
        for (w = 0u; w < nw && fad == VP_NONE; w++) {
            uint32_t bits = p->bm_fade[w];
            while (bits != 0u) {
                v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                bits &= bits - 1u;
                if (p->meta[v].pend_part == VP_NONE8) { fad = v; break; }   /* order 1: the first found */
            }
        }
        for (w = 0u; w < nw && fad == VP_NONE; w++) {
            uint32_t bits = p->bm_rel[w];
            while (bits != 0u) {
                const vp_meta_t *m;
                uint32_t lv;
                v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                bits &= bits - 1u;
                m = &p->meta[v];
                lv = vp_tail_level(v);                                       /* order 2: quietest, then oldest */
                if (rel == VP_NONE || lv < rel_level || (lv == rel_level && m->age < p->meta[rel].age)) {
                    rel = v; rel_level = lv;
                }
                /* order 1b (project decision of 2026-11-22): the same key's own ringing tail, quietest first, so a
                 * re-pressed key replaces its own note at the same pitch instead of cutting another key's */
                if (m->part == part && m->note == note && (same == VP_NONE || lv < same_level)) {
                    same = v; same_level = lv;
                }
            }
        }
        if (fad == VP_NONE && rel == VP_NONE) {
            for (v = 0u; v < VP_HI(); v++) {          /* bigpool: slots from hiwat up are free */
                const vp_meta_t *m = &p->meta[v];
                if (m->state == VS_HELD || m->state == VS_SUSTAINED) {
                    uint8_t prot = (uint8_t)((p->part_flags[m->part] & VP_PF_PROTECT) ? 1u : 0u);   /* order 3 */
                    if (hold == VP_NONE || prot < hold_prot || (prot == hold_prot && m->age < p->meta[hold].age)) {
                        hold = v; hold_prot = prot;
                    }
                }
            }
        }
    } else                           /* wide64: maps off (stealing on, VP_MAPS_MIN voices or fewer): the plain pass */
#endif
    for (v = 0u; v < VP_HI(); v++) {                  /* bigpool: slots from hiwat up are free */
        const vp_meta_t *m = &p->meta[v];
        if (m->state == VS_FADING) {
            if (m->pend_part == VP_NONE8) { fad = v; break; }                /* order 1: the first found */
        } else if (m->state == VS_RELEASING) {
            uint32_t lv = vp_tail_level(v);                                  /* order 2: quietest, then oldest */
            if (rel == VP_NONE || lv < rel_level || (lv == rel_level && m->age < p->meta[rel].age)) {
                rel = v; rel_level = lv;
            }
            /* order 1b (project decision of 2026-11-22): the same key's own ringing tail, quietest first, so a
             * re-pressed key replaces its own note at the same pitch instead of cutting another key's */
            if (m->part == part && m->note == note && (same == VP_NONE || lv < same_level)) {
                same = v; same_level = lv;
            }
        } else if (m->state == VS_HELD || m->state == VS_SUSTAINED) {
            uint8_t prot = (uint8_t)((p->part_flags[m->part] & VP_PF_PROTECT) ? 1u : 0u);   /* order 3 */
            if (hold == VP_NONE || prot < hold_prot || (prot == hold_prot && m->age < p->meta[hold].age)) {
                hold = v; hold_prot = prot;
            }
        }
    }
    /* T17: only loud drum hits are left among the tails: a quieter held or pedal-held note goes instead. (Not in the wide
     * PC pool's map pass above, which looks for no held note while a tail exists: there the drum still goes.) */
    if (fad == VP_NONE && same == VP_NONE && rel != VP_NONE && hold != VP_NONE && !hold_prot && vp_loud_drum(rel) &&
        vp_v_level(hold) < rel_level) rel = hold;
    victim =(fad != VP_NONE) ? fad : (same != VP_NONE) ? same : (rel != VP_NONE) ? rel : hold;
    if (victim == VP_NONE) {         /* every voice is fading with a note already waiting */
        tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
        return -2;
    }
    /* One check per steal: a victim whose loudest carrier is at or below VPOOL_SILENT_LEVEL was already
     * silent (its six envelopes had not all ended yet), so taking it over cuts nothing off. */
    silent = (uint8_t)(vp_v_level(victim) <= VPOOL_SILENT_LEVEL);
    {
        vp_meta_t *m = &p->meta[victim];
        if (m->state != VS_FADING) {
            if (m->state == VS_HELD) p->part_held[m->part]--;
            m->state = VS_FADING;
            vp_mark(victim);
            m->fade_left = (uint8_t)VPOOL_FADE_QUANTA;
            vp_v_fade_out(victim);
        }
        p->pend_type[victim] = (uint8_t)VP_T_DX7;   /* vpool_note_on_hyb() sets VP_T_HYB, an extended part's note-on VP_T_XDX, after the call */
        p->pend_rec[victim] = (const uint8_t *)0;
        m->pend_part = part;
        m->pend_note = note;
        m->pend_vel = (uint8_t)(vel & 0x7Fu);
        m->pend_slot = VP_NONE8;
        p->last_victim = victim;     /* vpool_dx7.c sets pend_slot on it */
        p->pend_patch[victim] = patch;
        p->part_pend[part]++;
    }
    if (silent) {
        tele_count(TELE_VOICE_REUSED, 1u);
        FMX_COUNT(VOICE_REUSED);     /* PC package statistics only; nothing on the FM-1 */
    } else {
        tele_count(TELE_VOICE_STOLEN, 1u);
        FMX_COUNT(VOICE_STOLEN);
        if (victim == hold) tele_count(TELE_VOICE_STOLEN_HELD, 1u);
    }
    return -1;
}

/* drop the pending note held by fading voice v; the voice goes on fading and is freed after it */
static FMX_RAMCODE void vp_pend_drop(vp_idx_t v)    /* ctx: AUDIO */
{
    vp_meta_t *m = &g_vpool.meta[v];
    g_vpool.part_pend[m->pend_part]--;
    m->pend_part = VP_NONE8;
    vp_nf_touch(v);                  /* msg-speed 2: a fading voice with nothing waiting may be freeable now */
    g_vpool.pend_patch[v] = (const fm_patch_t *)0;
    g_vpool.pend_rec[v] = (const uint8_t *)0;
}

FMX_RAMCODE uint8_t vp_pend_cancel(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
#if VP_MAPS
    if (g_vpool.maps_on) {                            /* wide64: maps off = the plain search below */
        uint32_t w, nw = VP_BMN();
        for (w = 0u; w < nw; w++) {                   /* msg-speed: only the fading voices, rising slot order */
            uint32_t bits = g_vpool.bm_fade[w];
            while (bits != 0u) {
                const vp_idx_t v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                const vp_meta_t *m = &g_vpool.meta[v];
                bits &= bits - 1u;
                if (m->state == VS_FADING && m->pend_part == part && m->pend_note == note) {
                    vp_pend_drop(v);
                    return 1u;
                }
            }
        }
    } else
#endif
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {
            const vp_meta_t *m = &g_vpool.meta[v];
            if (m->state == VS_FADING && m->pend_part == part && m->pend_note == note) {
                vp_pend_drop(v);
                return 1u;
            }
        }
    }
    return 0u;
}

FMX_RAMCODE uint8_t vp_pend_note_off(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
#if VP_MAPS
    if (g_vpool.maps_on) {                            /* wide64: maps off = the plain search below */
        uint32_t w, nw = VP_BMN();
        for (w = 0u; w < nw; w++) {                   /* msg-speed: only the fading voices, rising slot order */
            uint32_t bits = g_vpool.bm_fade[w];
            while (bits != 0u) {
                const vp_idx_t v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                vp_meta_t *m = &g_vpool.meta[v];
                bits &= bits - 1u;
                if (m->state == VS_FADING && m->pend_part == part && m->pend_note == note &&
                    (m->pend_vel & VP_PEND_SUSTAIN) == 0u) {
                    if (g_vpool.part_flags[part] & VP_PF_PEDAL) m->pend_vel |= VP_PEND_SUSTAIN;   /* still starts, sustained */
                    else vp_pend_drop(v);
                    return 1u;
                }
            }
        }
    } else
#endif
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {
            vp_meta_t *m = &g_vpool.meta[v];
            if (m->state == VS_FADING && m->pend_part == part && m->pend_note == note &&
                (m->pend_vel & VP_PEND_SUSTAIN) == 0u) {
                if (g_vpool.part_flags[part] & VP_PF_PEDAL) m->pend_vel |= VP_PEND_SUSTAIN;   /* still starts, sustained */
                else vp_pend_drop(v);
                return 1u;
            }
        }
    }
    return 0u;
}

/* start the pending note of fading voice v (its fade has ended) */
static FMX_RAMCODE void vp_pend_start(vp_idx_t v)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_meta_t *m = &p->meta[v];
    uint8_t part = m->pend_part, note = m->pend_note;
    uint8_t vel = (uint8_t)(m->pend_vel & 0x7Fu);
    uint8_t sus = (uint8_t)(m->pend_vel & VP_PEND_SUSTAIN);
    uint8_t slot = m->pend_slot;     /* DX7 mode: the slot the note takes (9.8); VP_NONE otherwise */
    const fm_patch_t *patch = p->pend_patch[v];
    const uint8_t *rec = p->pend_rec[v];          /* hybrid step 6: the pending note's own type */
    uint8_t ptype = p->pend_type[v];
    fmx_ops_gone(vp_units(v));       /* the block's plan counted the voice that faded; the note comes instead of it, not on top */
    vp_pend_drop(v);
    vp_unlink(v);                    /* off the old note's part list (FADING: part_held untouched) */
    vp_link(part, v);                /* newest voice of the pending part, VS_HELD; active unchanged overall */
    m->note = note;
    m->vel = vel;
    m->fade_left = 0u;
    m->dx_slot = slot;
    m->pend_slot = VP_NONE8;
    m->age = ++p->note_counter;
    p->vtype[v] = ptype;
    if (ptype == VP_T_HYB) {
        if (!hyb_voice_start(vp_hyb(v), rec, note, vel)) {
            vp_unlink(v);
            vp_free(v);
            tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
            return;
        }
        p->hpan[v] = vp_hyb_pan(part, rec);
    } else {
        uint8_t pnote = note;       /* WP-10-8: a GM drum sounds at its own pitch, as in vpool_note_on() */
        if (GM_DRUM(part)) {
            const gm_drum_t *d = gm_drum_info(note);
            if (d != 0) pnote = d->play_note;
        }
        /* step 9 piece D: an extended note (VP_T_XDX, set by its note-on) starts its type here, shapes read now */
        if (!((ptype == (uint8_t)VP_T_DX7) ? vp_dx_start(v, part, patch, pnote, vel)
                                           : vp_xv_start(v, part, patch, pnote, vel))) {
            vp_unlink(v);
            vp_free(v);
            tele_count(TELE_VOICE_NOTE_REFUSED, 1u);
            return;
        }
    }
    tele_count(TELE_VOICE_STARTED, 1u);
    if (sus) {                       /* its note-off came while it waited, with the pedal down */
        if (p->part_flags[part] & VP_PF_PEDAL) { m->state = VS_SUSTAINED; p->part_held[part]--; }
        else vp_begin_release(v);    /* the pedal came up meanwhile: release now */
    }
}

FMX_RAMCODE void vpool_start_pending(void)    /* ctx: AUDIO */
{
#if VP_MAPS
    if (g_vpool.maps_on) {                            /* wide64: maps off = the plain search below */
        uint32_t w, nw = VP_BMN();
        /* msg-speed: only the fading voices (bm_fade), rising slot order; a start changes only v's bits (v itself
         * may become held, releasing or free), and a failed start lowers hiwat only past free slots */
        for (w = 0u; w < nw; w++) {
            uint32_t bits = g_vpool.bm_fade[w];
            while (bits != 0u) {
                const vp_idx_t v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                const vp_meta_t *m = &g_vpool.meta[v];
                bits &= bits - 1u;
                if (m->state == VS_FADING && m->fade_left == 0u && m->pend_part != VP_NONE8) vp_pend_start(v);
            }
        }
    } else
#endif
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {              /* bigpool: a failed start frees v and may lower hiwat, but only past free slots, so none in use is skipped */
            const vp_meta_t *m = &g_vpool.meta[v];
            if (m->state == VS_FADING && m->fade_left == 0u && m->pend_part != VP_NONE8) vp_pend_start(v);
        }
    }
}

FMX_RAMCODE void vpool_fade_step(void)    /* ctx: AUDIO */
{
    vp_nf_reset();                   /* msg-speed 2: after a render (levels, done states) and fade_left falls */
#if VP_MAPS
    if (g_vpool.maps_on) {                            /* wide64: maps off = the plain search below */
        uint32_t w, nw = VP_BMN();
        for (w = 0u; w < nw; w++) {                   /* msg-speed: only the fading voices, rising slot order */
            uint32_t bits = g_vpool.bm_fade[w];
            while (bits != 0u) {
                const vp_idx_t v = (vp_idx_t)((w << 5) + vp_bit0(bits));
                vp_meta_t *m = &g_vpool.meta[v];
                bits &= bits - 1u;
                if (m->state != VS_FADING) continue;
                if (m->fade_left > 0u) m->fade_left--;
                /* freed only when the engine reports the voice silent, not on the counter alone (9.5 step 4) */
                if (m->fade_left == 0u && m->pend_part == VP_NONE8 && vp_v_done(v)) {
                    vp_unlink(v);
                    vp_free(v);
                }
            }
        }
    } else
#endif
    {
        vp_idx_t v;
        for (v = 0u; v < VP_HI(); v++) {
            vp_meta_t *m = &g_vpool.meta[v];
            if (m->state != VS_FADING) continue;
            if (m->fade_left > 0u) m->fade_left--;
            /* freed only when the engine reports the voice silent, not on the counter alone (9.5 step 4) */
            if (m->fade_left == 0u && m->pend_part == VP_NONE8 && vp_v_done(v)) {
                vp_unlink(v);
                vp_free(v);
            }
        }
    }
}
