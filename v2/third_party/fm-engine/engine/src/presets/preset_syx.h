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
/* preset_syx.h - internal: DX7 SysEx codec and 7-bit packing (blueprint 5.3, 5.5). WP-05-1. */
#ifndef PRESET_SYX_H
#define PRESET_SYX_H
#include <stdint.h>
#include "../core/crc32.h"

/* Same values as 5.6. The guard lets presets.h define the same enum later: it must
 * also define PRESET_ERR_CODES_DEFINED (or include this header). */
#ifndef PRESET_ERR_CODES_DEFINED
#define PRESET_ERR_CODES_DEFINED
enum { PRESET_OK = 0, PRESET_ERR_EMPTY = -1, PRESET_ERR_RANGE = -2, PRESET_ERR_READONLY = -3,
       PRESET_ERR_BUSY = -4, PRESET_ERR_CORRUPT = -5, PRESET_ERR_FORMAT = -6,
       PRESET_ERR_CHECKSUM = -7, PRESET_ERR_FULL = -8, PRESET_ERR_POWER = -9,
       PRESET_ERR_AREA_DAMAGED = -10 };   /* a performance save was refused: it would clear the other performances of a damaged area */
#endif

enum { SYX_VOICE = 1, SYX_BANK = 2, SYX_PARAM = 3, SYX_REQUEST = 4 };
enum { SYX_VOICE_LEN = 163, SYX_BANK_LEN = 4104, SYX_PARAM_LEN = 7, SYX_REQUEST_LEN = 5 };

typedef struct {
    uint8_t  type;      /* SYX_VOICE, SYX_BANK, SYX_PARAM, SYX_REQUEST */
    uint8_t  ch;        /* 0..15 */
    uint8_t  group;     /* parameter change: (gg >> 2) & 31 */
    uint16_t param;     /* parameter change: ((gg & 3) << 7) | pp (0..511); request: ff (0 or 9) */
    uint8_t  value;     /* parameter change: vv */
    const uint8_t *data;/* voice: 155 bytes; bank: 4096 bytes; else NULL (points into msg) */
} syx_info_t;

uint8_t  syx_checksum(const uint8_t *data, uint32_t n);          /* ctx: ANY (pure). (-sum) & 0x7F */
/* 0 = PRESET_OK, PRESET_ERR_FORMAT (length, header, F7, a data byte >= 0x80) or
 * PRESET_ERR_CHECKSUM (structure fine, checksum wrong; `out` is still filled). */
int      syx_parse(const uint8_t *msg, uint32_t len, syx_info_t *out);                  /* ctx: ANY (pure) */
uint32_t syx_build_voice(uint8_t ch, const uint8_t edit155[155], uint8_t out[163]);    /* ctx: ANY (pure) */
uint32_t syx_build_bank(uint8_t ch, const uint8_t vmem[32][128], uint8_t out[4104]);   /* ctx: ANY (pure) */
void     pack7(const uint8_t v[128], uint8_t out[112]);                                /* ctx: ANY (pure) */
void     unpack7(const uint8_t in[112], uint8_t v[128]);                               /* ctx: ANY (pure) */
#endif
