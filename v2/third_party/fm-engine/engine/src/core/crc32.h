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
/* crc32.h - CRC-32 (zlib: reflected 0xEDB88320, init 0xFFFFFFFF, final inversion). WP-05-1. */
#ifndef CRC32_H
#define CRC32_H
#include <stdint.h>
/* crc32_update(0, p, n) is the CRC of a whole buffer; to continue, pass the previous
 * result as `crc` (same convention as zlib's crc32()). "123456789" gives 0xCBF43926. */
uint32_t crc32_update(uint32_t crc, const void *p, uint32_t n); /* ctx: ANY (pure) */
#endif
