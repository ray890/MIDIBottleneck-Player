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
/* midi_in_serial.c - serial byte parser with running status (blueprint 8.4, WP-08-5). */
#include "midi_in.h"
#include "../event_queue/event_queue.h"
#include "../telemetry/telemetry.h"

/* sizeof check without _Static_assert (check_rules R1): a negative array size fails to compile. */
typedef char midi_ser_size_check_t[(sizeof(midi_ser_t) == 8u) ? 1 : -1];

/* ctx: INIT */
void midi_ser_init(midi_ser_t *s, uint8_t ev_src, uint8_t ring_src)
{
    s->status = 0;
    s->need = 0;
    s->have = 0;
    s->d1 = 0;
    s->in_sysex = 0;
    s->ev_src = ev_src;
    s->ring_src = ring_src;
    s->pad = 0;
}

/* ctx: PUMP */
int midi_ser_byte(midi_ser_t *s, uint8_t b, midi_ev_t *out)
{
    if (b >= 0xF8u) {                      /* real-time: changes nothing */
        return 0;
    }
    if (b >= 0x80u) {
        /* Every status byte seen inside SysEx goes to the ring: the ring ends the message there
           and marks it damaged, unless the byte is F7 (a clean end). F0 starts a message. */
        if (s->in_sysex || b == 0xF0u) {
            (void)midi_in_sysex_write(s->ring_src, b, 0);
        }
        s->have = 0;
        if (b < 0xF0u) {
            s->in_sysex = 0;
            s->status = b;
            s->need = (uint8_t)(((b & 0xF0u) == 0xC0u || (b & 0xF0u) == 0xD0u) ? 1u : 2u);
        } else if (b == 0xF0u) {
            s->in_sysex = 1;
            s->status = 0;
        } else if (b == 0xF7u) {
            s->in_sysex = 0;               /* running status was already cleared by F0 */
        } else {                           /* F1..F6: system common cancels running status */
            s->in_sysex = 0;
            s->status = 0;
            /* E2: one ignored message; its data bytes (F1, F3: one; F2: two) belong to it, not counted invalid */
            tele_count(TELE_MIDI_RX_SYSCOMMON, 1);
            s->need = (uint8_t)((b == 0xF2u) ? 2u : (b == 0xF1u || b == 0xF3u) ? 1u : 0u);
            return 0;
        }
        /* F0, or F7 with no running status: no system-common data owed. Only when status is 0: a stray F7 outside
           SysEx keeps running status (8.4), and with it the channel message's own need (fuzz_midi found a program
           change turned into a 2-byte message when this cleared need unconditionally). */
        if (s->status == 0u) s->need = 0u;
        return 0;
    }
    /* data byte */
    if (s->in_sysex) {
        (void)midi_in_sysex_write(s->ring_src, b, 0);
        return 0;
    }
    if (s->status == 0u && s->need != 0u) {   /* a data byte of the system-common message just ignored */
        s->need--;
        return 0;
    }
    if (s->status == 0u) {
        tele_count(TELE_MIDI_RX_INVALID, 1);
        return 0;
    }
    if (s->have == 0u) {
        if (s->need == 1u) {
            out->status = s->status;
            out->data1 = b;
            out->data2 = 0;
            out->src = s->ev_src;
            return 1;
        }
        s->d1 = b;
        s->have = 1;
        return 0;
    }
    out->status = s->status;
    out->data1 = s->d1;
    out->data2 = b;
    out->src = s->ev_src;
    s->have = 0;
    return 1;
}
