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
/* midi_in_ble.h - BLE-MIDI notification parser (WP-08-11, stack-independent part). */
#ifndef MIDI_IN_BLE_H
#define MIDI_IN_BLE_H
#include "../core/fmx_types.h"

typedef struct {
    uint8_t ts_seen;   /* the previous byte was a timestamp                         */
    uint8_t status;    /* running status (channel) or pending system common, 0 = none */
    uint8_t need;      /* data bytes the status needs: 1 or 2                       */
    uint8_t have;      /* data bytes collected                                      */
    uint8_t d1;        /* first data byte                                           */
    uint8_t in_sysex;  /* 1 between F0 and F7                                       */
    uint8_t sx_n;      /* SysEx bytes waiting for a full packet (0..2)              */
    uint8_t sx[3];     /* those bytes                                               */
    uint8_t bad;       /* malformed notifications and packets that did not fit (wraps) */
} midi_ble_t;

void     midi_ble_init(midi_ble_t *s);   /* ctx: INIT */
/* ctx: PUMP. One notification (header byte first) in, USB-MIDI packets out (byte 0 = low byte, as midi_in.h).
   Returns the packet count; cap >= len never overflows (each packet uses at least one input byte). Running
   status and an unfinished SysEx carry over to the next notification. The packets belong to src = SRC_BLE:
   push them into the board layer's input so that hal_midi_read() returns them with that source. */
uint16_t midi_ble_parse(midi_ble_t *s, const uint8_t *data, uint16_t len, uint32_t *pkts, uint16_t cap);
#endif
