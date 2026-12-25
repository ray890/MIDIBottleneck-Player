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
/* part_keys.c - WP-07-3/4/5: the keys' part and who owns which note on it (blueprint 7.4, 7.5). Own code.
 * Runs in AUDIO, called only by parts (part_event.c, parts.c, part_cc.c, set_wire.c). Notes are indexed
 * after the part's transpose, the number voice_pool sees. */
#include "part_keys.h"
#include "../voice_pool/voice_pool.h"
#include "../telemetry/telemetry.h"

part_keys_t g_pk;

#ifdef PK_CALL_COUNT
uint32_t g_pk_calls;
#define PK_CALL() (g_pk_calls++)
#else
#define PK_CALL() ((void)0)
#endif

void pk_init(void)    /* ctx: INIT */
{
    uint32_t i;
    for (i = 0u; i < 4u; i++) { g_pk.own_local[i] = 0u; g_pk.own_ext[i] = 0u; }
    g_pk.part = 0u;
    g_pk.protect = 0u;
    g_pk.pedal_local = 0u;
    g_pk.sel_ch = 0u;
    g_pk.none = 0u;
}

FMX_RAMCODE void pk_clear(void)    /* ctx: AUDIO */
{
    uint32_t i;
    for (i = 0u; i < 4u; i++) { g_pk.own_local[i] = 0u; g_pk.own_ext[i] = 0u; }
}

FMX_RAMCODE void pk_panic(void)    /* ctx: AUDIO */
{
    pk_clear();
    g_pk.pedal_local = 0u;
}

static FMX_RAMCODE uint32_t *map_of(uint8_t owner)    /* ctx: AUDIO */
{
    return (owner == (uint8_t)PART_OWN_LOCAL) ? g_pk.own_local : g_pk.own_ext;
}

FMX_RAMCODE void pk_on_started(uint8_t note, uint8_t owner)    /* ctx: AUDIO */
{
    PK_CALL();
    if (note > 127u) return;
    map_of(owner)[note >> 5] |= (uint32_t)1u << (note & 31u);
}

FMX_RAMCODE int pk_off_allowed(uint8_t note, uint8_t owner)    /* ctx: AUDIO */
{
    uint32_t *mine, *other, bit;
    uint32_t w;
    uint8_t  m, o;
    const part_t *p;
    PK_CALL();
    if (note > 127u) return 1;
    mine  = map_of(owner);
    other = map_of((owner == (uint8_t)PART_OWN_LOCAL) ? (uint8_t)PART_OWN_EXT : (uint8_t)PART_OWN_LOCAL);
    w = (uint32_t)(note >> 5);
    bit = (uint32_t)1u << (note & 31u);
    m = (uint8_t)((mine[w] & bit) != 0u);
    o = (uint8_t)((other[w] & bit) != 0u);
    mine[w] &= ~bit;
    if (owner == (uint8_t)PART_OWN_LOCAL && !m) return 0;           /* step 2: a release with no recorded press */
    p = part_get(g_pk.part);
    if ((p->flags & PART_F_DX7) != 0u && (p->flags & PART_F_MONO) == 0u) return 1;   /* step 3: two voices exist */
    if (o) { tele_count(TELE_PART_SHARED_KEEP, 1u); return 0; }     /* step 4 */
    return 1;
}

/* the part's normal note-off action for a transposed note n */
static FMX_RAMCODE void note_off_action(uint8_t n)    /* ctx: AUDIO */
{
    part_t *p = part_mut(g_pk.part);
    if ((p->flags & PART_F_MONO) != 0u) part_mono_note_off(p, g_pk.part, n);
    else vpool_note_off(g_pk.part, n);
}

FMX_RAMCODE void pk_release_owner(uint8_t owner)    /* ctx: AUDIO */
{
    uint32_t snap[4];
    uint32_t i, b;
    uint32_t *map = map_of(owner);
    PK_CALL();
    for (i = 0u; i < 4u; i++) snap[i] = map[i];   /* pk_off_allowed() clears bits as it goes */
    for (i = 0u; i < 4u; i++) {
        if (snap[i] == 0u) continue;
        for (b = 0u; b < 32u; b++) {
            if ((snap[i] & ((uint32_t)1u << b)) == 0u) continue;
            if (pk_off_allowed((uint8_t)((i << 5) | b), owner)) note_off_action((uint8_t)((i << 5) | b));
        }
    }
}

FMX_RAMCODE void pk_ext_all_off(uint8_t cc)    /* ctx: AUDIO. cc is 120 or 123..125; the keys' part only */
{
    part_t *p = part_mut(g_pk.part);
    uint8_t idx = g_pk.part;
    uint32_t i;
    PK_CALL();
    /* case 1: the keys hold nothing */
    if ((g_pk.own_local[0] | g_pk.own_local[1] | g_pk.own_local[2] | g_pk.own_local[3]) == 0u) {
        part_off_normal(p, idx, cc);
        for (i = 0u; i < 4u; i++) g_pk.own_ext[i] = 0u;
        return;
    }
    /* case 2: mono, or waiting for a patch: the whole part goes, the keys' notes too */
    if ((p->flags & (PART_F_MONO | PART_F_PENDING)) != 0u) {
        part_off_normal(p, idx, cc);
        pk_clear();
        tele_count(TELE_KEYS_LOCAL_CUT, 1u);
        return;
    }
#if PART_KEYS_KEEP
    /* case 5: one pass that spares the keys' voices */
    vpool_all_off_keep(idx, (uint8_t)((cc == 120u) ? VPOOL_OFF_SOUND : VPOOL_OFF_NOTES), g_pk.own_local);
    if ((p->flags & PART_F_DX7) != 0u) {         /* two voices on a key both owners hold: one must go */
        for (i = 0u; i < 128u; i++) {
            uint32_t bit = (uint32_t)1u << (i & 31u);
            if ((g_pk.own_local[i >> 5] & bit) != 0u && (g_pk.own_ext[i >> 5] & bit) != 0u) vpool_note_off(idx, (uint8_t)i);
        }
    }
    for (i = 0u; i < 4u; i++) g_pk.own_ext[i] = 0u;
    if (cc == 120u && p->pedal) vpool_sustain(idx, 1u);
#else
    if (cc == 120u) {                            /* case 3 */
        part_off_normal(p, idx, cc);
        pk_clear();
        tele_count(TELE_KEYS_LOCAL_CUT, 1u);
        return;
    }
    pk_release_owner((uint8_t)PART_OWN_EXT);     /* case 4 */
#endif
}

FMX_RAMCODE void pk_set_protect(uint8_t on)    /* ctx: AUDIO */
{
    g_pk.protect = (uint8_t)(on != 0u);
    vpool_set_part_protect(g_pk.part, g_pk.protect);
}

FMX_RAMCODE uint8_t pk_follow(void)    /* ctx: AUDIO. channel monitor step 2: the keys follow the first part on the selected channel */
{
    uint8_t t = part_ch_first(g_pk.sel_ch);
    if (t == (uint8_t)PART_NONE) {
        if (!g_pk.none) {                        /* held keys end; the keys are silent */
            pk_release_owner((uint8_t)PART_OWN_LOCAL);
            if (g_pk.pedal_local) {              /* the keys' pedal goes up too, as in pk_set_part(): its pedal-up would never arrive */
                part_t *p = part_mut(g_pk.part);
                p->pedal = 0u;
                vpool_sustain(g_pk.part, 0u);
                g_pk.pedal_local = 0u;
            }
            g_pk.none = 1u;
        }
        return (uint8_t)PART_NONE;
    }
    g_pk.none = 0u;
    if (t != g_pk.part) pk_set_part(t);
    return t;
}

FMX_RAMCODE void pk_select_channel(uint8_t ch)    /* ctx: AUDIO */
{
    if (ch > 15u) return;
    g_pk.sel_ch = ch;
    (void)pk_follow();
}

FMX_RAMCODE void pk_set_part(uint8_t v)    /* ctx: AUDIO. 7.4 steps 1-4 */
{
    uint8_t old = g_pk.part;
    if (v == old || v >= PART_MAX) return;
    pk_release_owner((uint8_t)PART_OWN_LOCAL);
    if (g_pk.pedal_local) {
        part_t *p = part_mut(old);
        p->pedal = 0u;
        vpool_sustain(old, 0u);
        g_pk.pedal_local = 0u;
    }
    pk_clear();
    vpool_set_part_protect(old, 0u);
    g_pk.part = v;
    vpool_set_part_protect(v, g_pk.protect);
}
