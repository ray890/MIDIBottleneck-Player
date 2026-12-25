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
/* part_dx7.c - WP-06-8: the DX7 behaviour mode switches (blueprint 6.9, a PROPOSAL; only built in
 * because the user's decision is pending, the settings default to 0 = off). Runs in AUDIO.
 *
 * Three settings arrive through part_set_global(): SET_PART_DX7_MODE (0 off, 1 core, 2 core plus
 * coarse steps), SET_PART_DX7_STRICT_OVF and SET_PART_DX7_STRICT_CC. The two strict settings act
 * only while the mode is 1 or 2.
 *
 * Hooks into other files (each one a call from a place that already exists):
 *   part_event.c  note_on:  vel = part_dx7_vel(p, vel);  controller(): part_dx7_cc_blocked();
 *                 program change: part_dx7_prog()
 *   part_cc.c     part_bend(): the first data byte is dropped while PART_F_COARSE is set
 *   part_patch.c  part_block_tick(): part_dx7_block_tick()
 *   parts.c       part_set_global(): part_dx7_set()
 *
 * Choices the blueprint leaves open:
 *  - The mode is applied to all 16 part slots, active or not, so a part that becomes active later
 *    already has the right flags.
 *  - There is no evq_flush() (section 8 does not have one): the external queue is emptied with
 *    evq_pop(), at most 512 pops, so a busy PUMP can never hold the audio block.
 *  - Per-part General MIDI (plan 1206): the mode is the user's global value; a part that plays a GM
 *    bank (PART_GM) is exempt: its DX7 and COARSE flags stay clear, and the strict controller tests
 *    look at the part's own PART_F_DX7 flag. part_dx7_sync() applies the mode to a part that leaves GM.
 */
#include "parts.h"
#include "part_keys.h"
#include "../settings/settings.h"
#include "../voice_pool/voice_pool.h"
#include "../event_queue/event_queue.h"
#include "../telemetry/telemetry.h"
#include "../gm/gm_hooks.h"

#define PART_DX7_BUF_EVENTS 126u   /* a DX7 holds 380 bytes, about 126 three-byte messages (6.9) */

static uint8_t s_mode;         /* 0..2 */
static uint8_t s_strict_ovf;   /* 0/1 */
static uint8_t s_strict_cc;    /* 0/1 */

/* 6.3: release the part's notes before a change that could strand one. */
static FMX_RAMCODE void release_part(part_t *p, uint8_t idx)    /* ctx: AUDIO */
{
    vpool_sustain(idx, 0u);
    vpool_all_off(idx, VPOOL_OFF_NOTES);
    p->pedal = 0u;
    p->mono_n = 0u;
    if (idx == keys_part) pk_clear();          /* the keys' ownership maps go with the released notes */
}

/* Per-part General MIDI (plan 1206 row 7): a GM part is exempt from the mode (its flags stay clear). Any other
 * part follows s_mode. Notes are released first (6.3) when the part's flags would change. */
static FMX_RAMCODE void apply_part(uint8_t idx)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    uint8_t want = 0u;
    if (p == (part_t *)0) return;
    if (!PART_GM(p) && s_mode != 0u) want = (uint8_t)(PART_F_DX7 | (s_mode == 2u ? PART_F_COARSE : 0u));
    if ((uint8_t)(p->flags & (PART_F_DX7 | PART_F_COARSE)) == want) return;
    release_part(p, idx);
    vpool_set_part_dx7(idx, (uint8_t)(want != 0u));
    p->flags = (uint8_t)((p->flags & ~(uint8_t)(PART_F_DX7 | PART_F_COARSE)) | want);
}

/* Called by part_gm_class() (part_patch.c) when a part leaves General MIDI: the user's global mode applies again. */
FMX_RAMCODE void part_dx7_sync(uint8_t idx)    /* ctx: AUDIO */
{
    apply_part(idx);
}

static FMX_RAMCODE void set_mode(uint8_t mode)    /* ctx: AUDIO */
{
    uint32_t i;
    if (mode == s_mode) return;
    s_mode = mode;
    for (i = 0u; i < PART_MAX; i++) apply_part((uint8_t)i);
}

FMX_RAMCODE void part_dx7_set(uint16_t id, int32_t value)    /* ctx: AUDIO */
{
    if (id == (uint16_t)SET_PART_DX7_MODE)
        set_mode((uint8_t)((value < 0) ? 0 : (value > 2) ? 2 : value));   /* the user's value stays; GM parts are exempt per part (apply_part) */
    else if (id == (uint16_t)SET_PART_DX7_STRICT_OVF)
        s_strict_ovf = (uint8_t)(value != 0);
    else if (id == (uint16_t)SET_PART_DX7_STRICT_CC)
        s_strict_cc = (uint8_t)(value != 0);
}

/* Level 2 velocity: 32 steps, 1..3 -> 3, 127 stays 127. Other levels and velocity 0 pass unchanged. */
FMX_RAMCODE uint8_t part_dx7_vel(const part_t *p, uint8_t vel)    /* ctx: AUDIO */
{
    if ((p->flags & PART_F_COARSE) == 0u || vel == 0u) return vel;
    return (uint8_t)((vel & 0x7Cu) | 3u);
}

/* Strict controllers: 1 when the controller is ignored (the caller counts it). Obeyed: 1, 2, 4, 5, 6,
 * 7, 64, 65, 123, 126, 127, plus 120 so that a host's panic always works [DESIGN]. */
FMX_RAMCODE int part_dx7_cc_blocked(const part_t *p, uint8_t cc)    /* ctx: AUDIO */
{
    if ((p->flags & PART_F_DX7) == 0u || s_strict_cc == 0u) return 0;   /* per part: GM parts never carry PART_F_DX7 */
    switch (cc) {
    case 1u: case 2u: case 4u: case 5u: case 6u: case 7u:
    case 64u: case 65u: case 120u: case 123u: case 126u: case 127u:
        return 0;
    default:
        return 1;
    }
}

/* Strict controllers: program change is masked to 0..63. */
FMX_RAMCODE uint8_t part_dx7_prog(const part_t *p, uint8_t prog)    /* ctx: AUDIO */
{
    return (uint8_t)(((p->flags & PART_F_DX7) != 0u && s_strict_cc != 0u) ? (prog & 0x3Fu) : prog);
}

/* Strict overflow, once per block: the external half of CTL_PANIC (8.10) and part_panic(). The local
 * queue is kept. */
FMX_RAMCODE void part_dx7_block_tick(void)    /* ctx: AUDIO */
{
    midi_ev_t ev;
    uint32_t n;
    if (s_mode == 0u || s_strict_ovf == 0u) return;
    if (evq_count(&g_evq_ext) < PART_DX7_BUF_EVENTS) return;
    vpool_all_off(0xFFu, VPOOL_OFF_SOUND);
    for (n = 0u; n < 512u; n++)
        if (evq_pop(&g_evq_ext, &ev) != 0) break;
    tele_count(TELE_EVQ_FLUSHED, n);
    part_panic();
    tele_count(TELE_PART_DX7_OVERFLOW, 1u);
}
