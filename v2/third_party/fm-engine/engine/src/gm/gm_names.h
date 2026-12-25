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
/* gm_names.h - the standard General MIDI Level 1 names (instruments and percussion keys), in flash. Own code.
 * Flash data and flash code only; no RAM, no state. The strings are the names of the GM specification. */
#ifndef GM_NAMES_H
#define GM_NAMES_H
#include "../core/fmx_types.h"

#define GM_NAMES_PROGRAMS   128u
#define GM_NAMES_DRUM_LO    35u
#define GM_NAMES_DRUM_HI    81u
#define GM_NAMES_DRUM_COUNT 47u        /* notes 35..81 */
#define GM_NAMES_MAX_LEN    28u        /* longest name; the screen is 30 characters wide */

const char *gm_program_name(uint8_t program);   /* ctx: MAIN. program & 0x7F: "Acoustic Grand Piano" .. "Gunshot" */
const char *gm_drum_name(uint8_t note);         /* ctx: MAIN. notes 35..81: "Acoustic Bass Drum" .. "Open Triangle"; "" outside */
#define GM_NAMES_KIT_LEN    24u        /* longest kit text; out needs GM_NAMES_KIT_LEN + 1 bytes */
/* ctx: MAIN. Idea B4: the name of the drum kit a song picked with bank select (msb, lsb) and program: GS and
 * GM2 sets ("Room Set (GS)", "Analog Set (GM2)", "Standard Set (GM)" for bank 0 program 1), XG kits ("Rock Kit
 * (XG)", "SFX Kit 1 (XG)"); any other choice "Drum Kit <program 1..128>". */
void gm_kit_name(uint8_t msb, uint8_t lsb, uint8_t prog, char *out);
#endif
