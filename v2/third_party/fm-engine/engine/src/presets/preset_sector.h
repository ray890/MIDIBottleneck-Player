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
/* preset_sector.h - internal: sector envelope and bank sector codec (blueprint 5.5). WP-05-3.
 * All functions work on a 4,096-byte image in RAM; none touches flash. */
#ifndef PRESET_SECTOR_H
#define PRESET_SECTOR_H
#include <stdint.h>
#include "preset_syx.h"   /* PRESET_ERR_* codes, pack7/unpack7 */

enum { PSEC_SIZE = 4096, PSEC_VERSION = 1,
       PSEC_OFF_MAGIC = 0, PSEC_OFF_VERSION = 4, PSEC_OFF_KIND = 6, PSEC_OFF_TARGET = 7,
       PSEC_OFF_SEQ = 8, PSEC_OFF_AUX = 12, PSEC_OFF_BODY = 16, PSEC_OFF_CRC = 4092 };
enum { PSEC_KIND_BANK = 1, PSEC_KIND_PERF = 2, PSEC_KIND_FAV = 3, PSEC_KIND_SESSION = 4 };
enum { PBANK_OFF_NAME = 16, PBANK_OFF_MASK = 32, PBANK_OFF_EXT = 64, PBANK_OFF_VOICE = 448,
       PBANK_OFF_ZERO = 4032, PBANK_VOICES = 32, PBANK_PACKED = 112, PBANK_EXT_LEN = 12 };

/* Fresh sealed-ready image: magic, version 1, kind, target, seq, aux 0, zero body.
 * Kind 1 gets a name of 16 spaces and opmask 0x3F for every voice. Not yet sealed. */
void psec_init(uint8_t s[4096], uint8_t kind, uint8_t target, uint32_t seq);   /* ctx: ANY (pure) */
/* Writes the CRC-32 of bytes 0..4091 into bytes 4092..4095 (little-endian). */
void psec_seal(uint8_t s[4096]);                                               /* ctx: ANY (pure) */
/* PRESET_OK; PRESET_ERR_EMPTY (all 0xFF); PRESET_ERR_CORRUPT (magic, kind or CRC);
 * PRESET_ERR_FORMAT (version above 1; checked before the CRC, so such a sector is never
 * called corrupt). kind 0 accepts any of 1..4 (used by restore when the kind is unknown). */
int  preset_sector_check(const uint8_t s[4096], uint8_t kind);                 /* ctx: ANY (pure) */

/* Bank sector (kind 1). They change the image only; the caller seals it afterwards. */
void pbank_put(uint8_t s[4096], uint8_t i, const uint8_t vmem[128], uint8_t opmask); /* ctx: ANY (pure). i >= 32 ignored */
int  pbank_get(const uint8_t s[4096], uint8_t i, uint8_t vmem[128], uint8_t *opmask); /* ctx: ANY (pure). opmask may be NULL */
void pbank_del(uint8_t s[4096], uint8_t i);                                    /* ctx: ANY (pure). clears bit, zeroes the voice's data */

/* Step 9 piece E: the extended-sound block lives in the voice's 12-byte extension area (PBANK_OFF_EXT), which
 * every sector written so far holds as zeros. The first PBANK_XP_LEN bytes of the 16-byte block are stored
 * (version, 6 wave shapes, noise filter; the 8 reserved bytes are always 0 and are not stored). All zero = plain
 * DX7, so an old sector reads as plain and a plain sound writes the same bytes as before: no format version bump.
 * pbank_put does NOT touch these bytes (rename keeps them); callers write them with pbank_xput. */
enum { PBANK_XP_LEN = 8 };
void pbank_xput(uint8_t s[4096], uint8_t i, const uint8_t ext[PBANK_XP_LEN]);   /* ctx: ANY (pure). ext NULL = zeros. i >= 32 ignored */
void pbank_xget(const uint8_t s[4096], uint8_t i, uint8_t ext[PBANK_XP_LEN]);   /* ctx: ANY (pure). i >= 32 gives zeros */
#endif
