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
/* part_mvol.c - WP-06-5 (blueprint 6.6): the master-volume SysEx stage, MAIN side.
 * Message F0 7F <device> 04 01 <lsb> <msb> F7. Section 14's dispatcher (in MAIN) calls
 * part_sysex_master_volume() when bytes 1, 3 and 4 are 7F 04 01 and the device byte is 7F or the
 * device's own ID. The AUDIO side is in set_wire.c (CTL_SETTING SET_PART_MVOL_GAIN -> aout_set_sysex_gain()).
 * The factor is never saved: part_mvol_reset() puts it back to 1.0 (power-on needs nothing, the
 * output stage starts at 1.0; call it on a change of operating mode, on GM System On and on the
 * panel's "reset MIDI controllers" action). */
#include "parts.h"
#include "../settings/settings.h"

#define PART_MVOL_UNITY 32768u

static uint32_t s_mvol_q15 = PART_MVOL_UNITY;   /* MAIN only; what the screen reads */

/* 14-bit value 0..16383 -> Q15 by the square law of 6.5: v*v is at most 268,369,924 (32-bit). */
uint32_t part_mvol_from_14bit(uint32_t v)    /* ctx: ANY */
{
    if (v >= 16383u) return PART_MVOL_UNITY;
    return (v * v) >> 13;
}

static void mvol_post(uint32_t q15)    /* ctx: MAIN */
{
    ctl_cmd_t c;
    c.op = (uint8_t)CTL_SETTING; c.part = 0xFFu; c.id = (uint16_t)SET_PART_MVOL_GAIN; c.value = (int32_t)q15;
    (void)ctl_post(&c);   /* full queue: dropped; the next message or reset sets it again */
}

void part_sysex_master_volume(uint8_t lsb, uint8_t msb)    /* ctx: MAIN */
{
    uint32_t q15;
    if (set_get((uint16_t)SET_PART_MVOL_SYX) == 0) return;      /* "ignore": nothing posted */
    q15 = part_mvol_from_14bit(((uint32_t)(msb & 0x7Fu) << 7) | (uint32_t)(lsb & 0x7Fu));
    s_mvol_q15 = q15;
    mvol_post(q15);
}

void part_mvol_reset(void)    /* ctx: MAIN */
{
    if (s_mvol_q15 == PART_MVOL_UNITY) return;
    s_mvol_q15 = PART_MVOL_UNITY;
    mvol_post(PART_MVOL_UNITY);
}

/* Called every MAIN pass (part_task). Two documented resets that have no MAIN-side event of their own:
 * the setting MASTER VOL SYX set to IGNORE (a lowered factor must not outlive the switch that says "ignore"),
 * and a change of the DX7 operating mode (6.6: "on a change of operating mode"). GM System On/Off calls
 * part_mvol_reset() itself (gm.c). */
void part_mvol_poll(void)    /* ctx: MAIN */
{
    static int32_t s_mode_seen = -1;
    int32_t mode = set_get((uint16_t)SET_PART_DX7_MODE);
    if (s_mode_seen >= 0 && mode != s_mode_seen) part_mvol_reset();
    s_mode_seen = mode;
    if (s_mvol_q15 != PART_MVOL_UNITY && set_get((uint16_t)SET_PART_MVOL_SYX) == 0) part_mvol_reset();
}

uint32_t part_mvol_q15(void)    /* ctx: MAIN. below 32768 the screen shows a marker (section 13) */
{
    return s_mvol_q15;
}
