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
/* part_mono.c - WP-06-7: mono mode (blueprint 6.8). The held keys of a mono part are kept in
 * mono_keys[] (oldest first, at most 16); the part sounds one voice, whose pitch moves from key to key
 * (legato, vpool_legato) or, with PART_MONO_LEGATO 0, restarts the note. Runs in AUDIO. Own code.
 *
 * Two values are provisional and belong to the user (the project decisions):
 *   PART_MONO_LEGATO                 1 = the envelope carries over from key to key (stock behaviour);
 *                                    0 = every key press starts the envelope again. A listening item.
 *   PART_DX7_MONO_UP_PICKS_LOWEST    O-06-8: after releasing the sounding key in DX7 mode, which held key
 *                                    sounds. 1 = last move upward -> the lowest remaining key, downward
 *                                    -> the highest. Not confirmed from the DX7's own code.
 */
#include "parts.h"
#include "../voice_pool/voice_pool.h"

#ifndef PART_MONO_LEGATO
#define PART_MONO_LEGATO 1          /* PROVISIONAL (user's decision pending) */
#endif
#ifndef PART_DX7_MONO_UP_PICKS_LOWEST
#define PART_DX7_MONO_UP_PICKS_LOWEST 1   /* PROVISIONAL (O-06-8) */
#endif

#define MONO_KEYS 16u

/* Remove note n from the list (order kept); returns 1 if it was there. */
static FMX_RAMCODE uint8_t keys_remove(part_t *p, uint8_t n)    /* ctx: AUDIO */
{
    uint8_t i, j;
    for (i = 0u; i < p->mono_n; i++) {
        if (p->mono_keys[i] == n) {
            for (j = i; (uint8_t)(j + 1u) < p->mono_n; j++) p->mono_keys[j] = p->mono_keys[j + 1u];
            p->mono_n--;
            return 1u;
        }
    }
    return 0u;
}

/* Put n at the end (the most recent); when full the oldest entry is dropped. */
static FMX_RAMCODE void keys_push(part_t *p, uint8_t n)    /* ctx: AUDIO */
{
    uint8_t j;
    (void)keys_remove(p, n);
    if (p->mono_n >= MONO_KEYS) {
        for (j = 0u; (uint8_t)(j + 1u) < p->mono_n; j++) p->mono_keys[j] = p->mono_keys[j + 1u];
        p->mono_n = (uint8_t)(MONO_KEYS - 1u);
    }
    p->mono_keys[p->mono_n] = n;
    p->mono_n++;
}

/* The sounding voice moves from `from` to `to` (legato), or, when that is impossible, the old voice is
 * released and the new note starts. */
static FMX_RAMCODE void move_to(part_t *p, uint8_t idx, uint8_t from, uint8_t to, uint8_t vel)    /* ctx: AUDIO */
{
    p->mono_up = (uint8_t)(to > from);
    part_note_start(idx);                                   /* the part's LFO restarts on a key press */
#if PART_MONO_LEGATO
    if (vpool_legato(idx, from, to, vel, 1u) != 0) {
        vpool_note_off(idx, from);                          /* fall-back: release the old voice first */
        (void)vpool_note_on(idx, to, vel);
    }
#else
    vpool_note_off(idx, from);
    (void)vpool_note_on(idx, to, vel);
#endif
    p->mono_cur = to;
    p->mono_vel = vel;
}

FMX_RAMCODE void part_mono_note_on(part_t *p, uint8_t idx, uint8_t n, uint8_t vel)    /* ctx: AUDIO */
{
    uint8_t was_empty = (uint8_t)(p->mono_n == 0u);
    if (was_empty != 0u) {
        if ((p->flags & PART_F_DX7) != 0u) {                /* a DX7 in mono sounds one voice: cut the tails */
            vpool_all_off(idx, VPOOL_OFF_SOUND);
            if (p->pedal != 0u) vpool_sustain(idx, 1u);
        }
        keys_push(p, n);
        part_note_start(idx);
        (void)vpool_note_on(idx, n, vel);
        p->mono_cur = n;
        p->mono_vel = vel;
        return;
    }
    keys_push(p, n);
    move_to(p, idx, p->mono_cur, n, vel);
}

FMX_RAMCODE void part_mono_note_off(part_t *p, uint8_t idx, uint8_t n)    /* ctx: AUDIO */
{
    uint8_t t, i;
    if (keys_remove(p, n) == 0u) {                          /* not in the list: only a stray release */
        vpool_note_off(idx, n);
        return;
    }
    if (n != p->mono_cur) return;                           /* a key that is not sounding: nothing else */
    if (p->mono_n == 0u) {
        vpool_note_off(idx, n);                             /* with the pedal down, held until pedal-up */
        return;
    }
    t = p->mono_keys[p->mono_n - 1u];                       /* last-note priority */
    if ((p->flags & PART_F_DX7) != 0u) {
        t = p->mono_keys[0];
        for (i = 1u; i < p->mono_n; i++) {
#if PART_DX7_MONO_UP_PICKS_LOWEST
            if (p->mono_up != 0u) { if (p->mono_keys[i] < t) t = p->mono_keys[i]; }
            else                  { if (p->mono_keys[i] > t) t = p->mono_keys[i]; }
#else
            if (p->mono_up != 0u) { if (p->mono_keys[i] > t) t = p->mono_keys[i]; }
            else                  { if (p->mono_keys[i] < t) t = p->mono_keys[i]; }
#endif
        }
    }
    move_to(p, idx, n, t, p->mono_vel);
}
