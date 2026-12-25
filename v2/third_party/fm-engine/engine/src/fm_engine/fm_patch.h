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
/* fm_patch.h - WP-04-8 interface (own code). The fm_patch_t typedef is the
 * one in blueprint 4.3; if the core headers define it too, remove it here. */
#ifndef FM_PATCH_H
#define FM_PATCH_H
#include <stdint.h>
#ifndef FM_PATCH_T_DEFINED
#define FM_PATCH_T_DEFINED
typedef struct { uint8_t b[156]; } fm_patch_t;
#endif
uint8_t fm_patch_unpack(const uint8_t vmem[128], fm_patch_t *p); /* ctx: ANY (pure) */
uint8_t fm_patch_clamp(fm_patch_t *p);                            /* ctx: ANY (pure) */
void    fm_patch_pack(const fm_patch_t *p, uint8_t vmem[128]);    /* ctx: ANY (pure) */
uint8_t fm_patch_note_ok(const fm_patch_t *p, uint8_t note);      /* ctx: ANY (pure) */
#endif
