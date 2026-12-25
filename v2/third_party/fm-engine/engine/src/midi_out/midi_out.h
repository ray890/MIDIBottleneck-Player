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
/* midi_out.h - sending to the computer (section 14). */
#ifndef MIDI_OUT_H
#define MIDI_OUT_H
#include "../core/fmx_types.h"

#define MIDI_OUT_STALL_MS  1000u   /* an open message with no new piece this long is closed with F7 */
#define MIDI_OUT_ROOM_MUL  3u      /* SysEx bytes per unit of hal_midi_out_room(); 3 if it counts 4-byte packets.
                                      Waits for open item O-14-3 (unit of hal_midi_out_room on the device) */

#define MIDI_OUT_E_CLOSED  (-1)    /* midi_out_sysex: the open message was closed with F7 (stalled 1 s, or a write failed part way); start again with F0 */

/* dst is SRC_USB or SRC_BLE; any other value returns 0 / 0 room. */
int      midi_out_sysex(uint8_t dst, const uint8_t *data, uint16_t len);   /* ctx: MAIN. all or nothing: len, or 0 (refused, retry later), or MIDI_OUT_E_CLOSED. A piece starting with F0 opens a message, one ending with F7 closes it. */
uint16_t midi_out_room(uint8_t dst);          /* ctx: MAIN. SysEx bytes that can be accepted now */
int      midi_out_short(uint8_t dst, uint8_t status, uint8_t d1, uint8_t d2);   /* ctx: MAIN. 1 = sent, 0 = refused (message open, no room, bad status) */
uint8_t  midi_out_open(uint8_t dst);          /* ctx: MAIN. 1 while a message is between F0 and F7 */
void     midi_out_task(void);                 /* ctx: MAIN. closes a stalled message (MIDI_OUT_STALL_MS); call every main-loop pass */
void     midi_out_init(void);                 /* ctx: INIT */
#endif
