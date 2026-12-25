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
/* midi_in_usb.c - unpacking of 4-byte USB-MIDI packets (blueprint 8.4, WP-08-4).
   Byte 0 is the low byte of the uint32_t (see midi_in.h). The cable number is ignored.
   No state, no allocation, 8-bit and 32-bit math only. */
#include "midi_in.h"
#include "../telemetry/telemetry.h"

const uint8_t MIDI_IN_CIN[16] = {
    CINA_INVALID,   /* 0x0 reserved                          */
    CINA_INVALID,   /* 0x1 reserved                          */
    CINA_OTHER,     /* 0x2 2-byte system common              */
    CINA_OTHER,     /* 0x3 3-byte system common              */
    CINA_SX3,       /* 0x4 SysEx start or continue           */
    CINA_SX1_OR_F6, /* 0x5 F6, or SysEx end with 1 byte      */
    CINA_SX2,       /* 0x6 SysEx end with 2 bytes            */
    CINA_SX3_END,   /* 0x7 SysEx end with 3 bytes            */
    CINA_CHANNEL, CINA_CHANNEL, CINA_CHANNEL, CINA_CHANNEL,   /* 0x8-0xB */
    CINA_CHANNEL, CINA_CHANNEL, CINA_CHANNEL,                 /* 0xC-0xE */
    CINA_SINGLE     /* 0xF single byte                       */
};

int midi_in_unpack(uint32_t pkt, uint8_t src, midi_ev_t *out, uint8_t sysex[3], uint8_t *sysex_n)
{
    uint8_t cin = (uint8_t)(pkt & 0x0Fu);
    uint8_t b1 = (uint8_t)(pkt >> 8);
    uint8_t b2 = (uint8_t)(pkt >> 16);
    uint8_t b3 = (uint8_t)(pkt >> 24);

    *sysex_n = 0;
    switch (MIDI_IN_CIN[cin]) {
    case CINA_OTHER:                                  /* system common: received and ignored (E2) */
        tele_count(TELE_MIDI_RX_SYSCOMMON, 1);
        return MIDI_UNPACK_NONE;
    case CINA_SX3:
    case CINA_SX3_END:
        sysex[0] = b1; sysex[1] = b2; sysex[2] = b3; *sysex_n = 3;
        return MIDI_UNPACK_SYSEX;
    case CINA_SX2:
        sysex[0] = b1; sysex[1] = b2; *sysex_n = 2;
        return MIDI_UNPACK_SYSEX;
    case CINA_SX1_OR_F6:
        if (b1 == 0xF7u) { sysex[0] = b1; *sysex_n = 1; return MIDI_UNPACK_SYSEX; }
        /* F6 or anything else: ignored (8.4); counted since E2 so that received = played + dropped + ignored */
        tele_count(b1 == 0xF6u ? TELE_MIDI_RX_SYSCOMMON : TELE_MIDI_RX_INVALID, 1);
        return MIDI_UNPACK_NONE;
    case CINA_CHANNEL:
        if (b1 < 0x80u || (uint8_t)(b1 >> 4) != cin) {
            tele_count(TELE_MIDI_RX_INVALID, 1);
            return MIDI_UNPACK_NONE;
        }
        out->status = b1;
        out->data1 = (uint8_t)(b2 & 0x7Fu);
        out->data2 = (cin == 0xCu || cin == 0xDu) ? 0u : (uint8_t)(b3 & 0x7Fu);
        out->src = src;
        return MIDI_UNPACK_EVENT;
    case CINA_SINGLE:
        if (b1 >= 0xF8u) {
            tele_count(TELE_MIDI_RX_REALTIME, 1);
            return MIDI_UNPACK_NONE;
        }
        sysex[0] = b1; *sysex_n = 1;
        return MIDI_UNPACK_BYTE;
    default:                                          /* CINA_INVALID */
        tele_count(TELE_MIDI_RX_INVALID, 1);
        return MIDI_UNPACK_NONE;
    }
}
