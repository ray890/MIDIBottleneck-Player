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
/* hyb_banks_apogee.h - declarations for hyb_banks_apogee.c, the Apogee Sound System General MIDI bank (bank 6) as
 * hybrid patch records: GPL-2.0-or-later, used under version 3 (THIRD_PARTY.md, third_party/apogee_opl). The .c file
 * is an unchanged copy from the MIDI Player project; the record format is that of hyb_banks.h. Own code. */
#ifndef HYB_BANKS_APOGEE_H
#define HYB_BANKS_APOGEE_H
#include "hyb_banks.h"

#define HYB_APG_BYTES  6264u
extern const uint8_t  g_hyb_apg_data[6264];
extern const uint16_t g_hyb_apg_prog[128];
extern const uint16_t g_hyb_apg_drum[47];     /* notes 35..81; note 35 is HYB_REC_NONE */
#endif
