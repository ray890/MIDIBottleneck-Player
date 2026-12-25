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
/* part_event.c - WP-06-2: dispatch and the note path (blueprint 6.3 steps, 6.4 rows 8n, 9n,
 * controllers 64, 120, 123-127). Runs in AUDIO; the event drain calls part_handle_event().
 *
 * Hooks left for later packages (each marked HOOK below):
 *   WP-06-3  controllers other than 64/120/123-127, Cn is WP-06-6, Dn, En, CC121, RPN
 *   WP-06-6/7 deferral while PART_F_PENDING
 *   WP-06-8  mono mode (6.8)       WP-06-9 DX7 velocity levels, GM drum (10.5)
 *   WP-07-4  keys' ownership rule (7.5)
 */
#include "parts.h"
#include "../voice_pool/voice_pool.h"
#include "../event_queue/event_queue.h"
#include "../telemetry/telemetry.h"
#include "../gm/gm_hooks.h"

#include "part_keys.h"                /* WP-07-3: keys_part is g_pk.part (7.4, R-07-d); default 0 (O-07-4) */
#define PART_KEYS_PART keys_part

void part_set_keys_part(uint8_t part)    /* ctx: AUDIO. a bare setter; the settings path uses pk_set_part() */
{
    if (part < PART_MAX) PART_KEYS_PART = part;
}

FMX_RAMCODE part_t *part_mut(uint8_t idx)    /* ctx: AUDIO */
{
    return (part_t *)part_get(idx);
}

/* Section 6.3: release the part's notes before a change that could strand one. */
static FMX_RAMCODE void release_held(part_t *p, uint8_t idx)    /* ctx: AUDIO */
{
    vpool_sustain(idx, 0u);
    vpool_all_off(idx, VPOOL_OFF_NOTES);
    p->pedal = 0u;
    p->mono_n = 0u;
    if (idx == keys_part) pk_clear();
}

FMX_RAMCODE void part_set_transpose(uint8_t idx, int32_t value)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    int32_t v;
    if (p == (part_t *)0) return;
    v = (value < -24) ? -24 : (value > 24) ? 24 : value;
    if (p->transpose != (int8_t)v) {
        release_held(p, idx);
        p->transpose = (int8_t)v;
    }
}

FMX_RAMCODE void part_panic(void)    /* ctx: AUDIO. RAM code: part_dx7_block_tick() calls it */
{
    uint32_t i;
    pk_panic();                                   /* WP-07-3: both ownership maps empty, local pedal flag down */
    part_defer_drop((uint8_t)PART_NONE);          /* WP-06-6: every held-back note */
    for (i = 0u; i < PART_MAX; i++) {
        part_t *p = part_mut((uint8_t)i);
        vpool_all_off((uint8_t)i, VPOOL_OFF_SOUND);
        vpool_sustain((uint8_t)i, 0u);
        p->pedal = 0u;
        p->mono_n = 0u;
    }
}

/* WP-06-6: while the part's patch loads, its note events are held back (part_patch.c). */
static FMX_RAMCODE int part_defer(uint8_t idx, const midi_ev_t *ev)    /* ctx: AUDIO */
{
    return part_defer_note(idx, ev);
}

/* Per-part General MIDI (plan 1206, rows 1-3): a GM part with the drum flag plays the drum kit. */
#define PART_GM_DRUM(p)  (PART_GM(p) && ((p)->flags & PART_F_DRUM) != 0u)

static FMX_RAMCODE void note_off(part_t *p, uint8_t idx, uint8_t note, uint8_t own)    /* ctx: AUDIO */
{
    int32_t n;
    n = (int32_t)note + (int32_t)p->transpose;
    if (n < 0 || n > 127) return;
    if (PART_GM_DRUM(p)) { if (gm_drum_off != 0) gm_drum_off(idx, (uint8_t)n); return; }   /* WP-10-8: a drum note ends itself (10.5.1); queue 5: DMXOPL drums at the note-off */
    if (idx == keys_part && !pk_off_allowed((uint8_t)n, own)) return;   /* WP-07-4: ownership rule (7.5) */
    part_act_end(idx);                           /* channel monitor: one byte store */
    if ((p->flags & PART_F_MONO) != 0u) { part_mono_note_off(p, idx, (uint8_t)n); return; }   /* WP-06-7 */
    vpool_note_off(idx, (uint8_t)n);
}

static FMX_RAMCODE void note_on(part_t *p, uint8_t idx, uint8_t note, uint8_t vel, uint8_t own)    /* ctx: AUDIO */
{
    int32_t n;
    if (p->flags & PART_F_MUTE) return;         /* WP-06-3: a muted part starts no voice */
    n = (int32_t)note + (int32_t)p->transpose;
    if (n < 0 || n > 127) return;
    vel = part_dx7_vel(p, vel);                 /* WP-06-8: level 2 velocity steps */
    part_act_start(idx, vel);                   /* channel monitor: loudest started note (a drum hit ends itself: below) */
    if (PART_GM_DRUM(p)) {   /* WP-10-8: drum part, 10.5.1; idea B4: any drum part; per part */
        part_act_end(idx);
        if (gm_drum_hit != 0) gm_drum_hit(idx, (uint8_t)n, vel); else gm_drum_note_on((uint8_t)n, vel);
        return;
    }
    if ((p->flags & PART_F_MONO) != 0u) {      /* WP-06-7: a mono key is always accepted */
        part_mono_note_on(p, idx, (uint8_t)n, vel);
        if (idx == keys_part) pk_on_started((uint8_t)n, own);
        return;
    }
    part_note_start(idx);                      /* the part's fm_lfo_keydown() (parts.c) */
    if (vpool_note_on(idx, (uint8_t)n, vel) != -2 && idx == keys_part) pk_on_started((uint8_t)n, own);   /* a refused note (-2) sets no bit */
}

/* Section 6.4's normal action of controllers 120 and 123-125 on one part (pk_ext_all_off() case 1, 2, 3). */
FMX_RAMCODE void part_off_normal(part_t *p, uint8_t idx, uint8_t cc)    /* ctx: AUDIO */
{
    part_defer_drop(idx);                        /* WP-06-6: drop the part's held-back notes */
    part_act_end(idx);
    if (cc == 120u) {
        vpool_all_off(idx, VPOOL_OFF_SOUND);
        if (p->pedal) vpool_sustain(idx, 1u);
    } else {
        vpool_all_off(idx, VPOOL_OFF_NOTES);
    }
    if (gm_pend_purge != 0) gm_pend_purge(idx);  /* bugs-1212: a drum part's waiting drum releases are void now (RAM code) */
    p->mono_n = 0u;
}

static FMX_RAMCODE void controller(part_t *p, uint8_t idx, uint8_t cc, uint8_t val, uint8_t own)    /* ctx: AUDIO */
{
    if (part_dx7_cc_blocked(p, cc)) {            /* WP-06-8: strict controllers */
        tele_count(TELE_PART_CC_IGNORED, 1u);
        return;
    }
    switch (cc) {
    case 64u: {   /* sustain: state follows value >= 64; the pool is told every time (idempotent) */
        if (PART_GM_DRUM(p)) break;   /* WP-10-8: no pedal on a GM drum part */
        if (idx == keys_part && own == (uint8_t)PART_OWN_LOCAL) g_pk.pedal_local = (uint8_t)(val >= 64u);
        p->pedal = (uint8_t)(val >= 64u);
        vpool_sustain(idx, p->pedal);
        break;
    }
    case 120u: case 123u: case 124u: case 125u:   /* all sound off; all notes off (7.5) */
        if (idx == keys_part) {
            if (own == (uint8_t)PART_OWN_LOCAL) pk_release_owner((uint8_t)PART_OWN_LOCAL);   /* the keys' own panic */
            else pk_ext_all_off(cc);
            break;
        }
        part_off_normal(p, idx, cc);
        break;
    case 126u: case 127u:
        part_defer_drop(idx);                    /* WP-06-6: drop the part's held-back notes */
        vpool_all_off(idx, VPOOL_OFF_NOTES);
        p->mono_n = 0u;
        if (idx == keys_part) pk_clear();        /* a mode change releases every note of the part (6.3) */
        if (cc == 126u) p->flags |= PART_F_MONO;
        else if (cc == 127u) p->flags = (uint8_t)(p->flags & ~PART_F_MONO);
        break;
    default:
        part_cc(p, idx, cc, val);               /* WP-06-3, part_cc.c */
        break;
    }
}

/* Idea 4: 1 = the song's event is for a locked item of the part (PART_LOCK_* in parts.h); counted as ignored. */
static FMX_RAMCODE int locked(const part_t *p, const midi_ev_t *ev)    /* ctx: AUDIO */
{
    uint8_t st = (uint8_t)(ev->status & 0xF0u), cc = ev->data1, bit = 0u;
    if (st == 0xC0u) {
        if ((p->lock & (uint8_t)PART_LOCK_SOUND) == 0u) return 0;
        tele_count(TELE_PART_EV_IGNORED, 1u);
        return 1;
    }
    if (st != 0xB0u) return 0;
    if (cc == 0u || cc == 32u) bit = (uint8_t)PART_LOCK_SOUND;
    else if (cc == 7u) bit = (uint8_t)PART_LOCK_VOLUME;
    else if (cc == 10u) bit = (uint8_t)PART_LOCK_PAN;
    else if (cc == 6u && p->rpn_msb == 0u && p->rpn_lsb == 0u) bit = (uint8_t)PART_LOCK_BEND;
    if ((p->lock & bit) == 0u) return 0;
    tele_count(TELE_PART_CC_IGNORED, 1u);
    return 1;
}

FMX_RAMCODE void part_apply(uint8_t idx, const midi_ev_t *ev, uint8_t own)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    if (p == (part_t *)0) return;
    if (p->lock != 0u && own == (uint8_t)PART_OWN_EXT && locked(p, ev)) return;   /* idea 4: nothing when no lock is on */
    switch (ev->status & 0xF0u) {
    case 0x90u:
        if (part_defer(idx, ev)) break;   /* note-on and velocity-0 release alike */
        if (ev->data2 != 0u) {
            note_on(p, idx, ev->data1, ev->data2, own);
            break;
        }
        note_off(p, idx, ev->data1, own);   /* velocity 0 is a release */
        break;
    case 0x80u:
        if (part_defer(idx, ev)) break;
        note_off(p, idx, ev->data1, own);
        break;
    case 0xA0u:
        tele_count(TELE_PART_EV_IGNORED, 1u);
        break;
    case 0xB0u:
        controller(p, idx, ev->data1, ev->data2, own);
        break;
    case 0xD0u:
        part_pressure(p, ev->data1);
        break;
    case 0xE0u:
        part_bend(p, ev->data1, ev->data2);
        break;
    case 0xC0u:   /* program change (6.4 Cn row, 6.7): PART_F_RX_PC is checked there */
        part_program_change(idx, part_dx7_prog(p, ev->data1));   /* WP-06-8: strict controllers mask to 0..63 */
        break;
    default:
        break;
    }
}

FMX_RAMCODE void part_handle_event(const midi_ev_t *ev)    /* ctx: AUDIO */
{
    uint8_t ch, first;
    uint32_t rest, i;
    if ((ev->src & EV_SRC_MASK) == (uint8_t)SRC_LOCAL) {
        uint8_t t = pk_follow();                 /* the first part on the selected channel; none: the keys are silent */
        if (t != (uint8_t)PART_NONE) part_apply(t, ev, PART_OWN_LOCAL);
        return;
    }
    ch = (uint8_t)(ev->status & 0x0Fu);
    first = part_ch_first(ch);
    if (first == (uint8_t)PART_NONE) {
        tele_count(TELE_PART_EV_NO_PART, 1u);
        return;
    }
    part_apply(first, ev, PART_OWN_EXT);
    rest = part_ch_mask(ch) & ~((uint32_t)1u << first);
    for (i = (uint32_t)first + 1u; rest != 0u && i < PART_MAX; i++) {
        if (rest & ((uint32_t)1u << i)) {
            rest &= ~((uint32_t)1u << i);
            part_apply((uint8_t)i, ev, PART_OWN_EXT);
        }
    }
}
