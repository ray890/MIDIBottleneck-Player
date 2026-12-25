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
/* bridge_codec.h - frame, number and 7-in-8 codec of the bridge (section 14.4, 14.6). Pure functions,
   32-bit arithmetic only (rule R7), shared with the host tests and mirrored by tools/fmxbridge/codec.py. */
#ifndef BRIDGE_CODEC_H
#define BRIDGE_CODEC_H
#include "../core/fmx_types.h"

#define BRC_PV_MAX_MIN_FRAME 10u   /* F0 7D M B F M pv kind chk F7 */

/* Number of bytes brc_pack78() writes for n data bytes. */
#define BRC_PACK78_LEN(n) ((uint16_t)((n) + (((n) + 6u) / 7u)))

uint16_t brc_put_u(uint8_t *p, uint32_t v, uint8_t nbytes);  /* ctx: ANY. nbytes 1..5; saturates as MBSY does; returns nbytes (0 when nbytes is not 1..5) */
uint16_t brc_put_s35(uint8_t *p, int32_t v);                 /* ctx: ANY. 5 bytes, two's complement sign-extended to 35 bits */
int      brc_get_u(const uint8_t **p, const uint8_t *end, uint8_t nbytes, uint32_t *v);   /* ctx: ANY. 0 = ok, -1 = short or a byte above 0x7F; *p moves only on success */
int      brc_get_s35(const uint8_t **p, const uint8_t *end, int32_t *v);                  /* ctx: ANY. as brc_get_u */
uint16_t brc_pack78(uint8_t *dst, const uint8_t *src, uint16_t n);                        /* ctx: ANY. returns the bytes written, BRC_PACK78_LEN(n) */
int      brc_unpack78(uint8_t *dst, uint16_t cap, const uint8_t *src, uint16_t n);        /* ctx: ANY. data bytes, or -1 (bad length, byte above 0x7F, or cap too small) */
uint16_t brc_frame(uint8_t *dst, uint16_t cap, const uint8_t *body, uint16_t len);        /* ctx: ANY. body starts at `kind`; 0 = too long or a body byte above 0x7F */
int      brc_parse(const uint8_t *frame, uint16_t len, const uint8_t **body, uint16_t *body_len);   /* ctx: ANY. protocol version (>= 1) on success, -1 = damaged */
#endif
