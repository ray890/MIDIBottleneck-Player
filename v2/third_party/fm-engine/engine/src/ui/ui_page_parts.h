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
/* ui_page_parts.h - the Parts page (blueprint 13.4 "Part detail": the per-part settings of 6.10 as a
 * setting list with the part number in the title; SELECT: cursor; KNOB 1: value). One part is shown;
 * KNOB 2 chooses which. State and text only; ui_screen.c draws the lines. Flash code, MAIN only; never
 * called from RAM code. Own code. Fixed requirements FR-SPK-0..4: only settings of group 0x02 are
 * listed; no speaker or EQ setting can appear. Values change with set_put_p() / set_put() only
 * (run time, never saved here), as the GLO page does. */
#ifndef UI_PAGE_PARTS_H
#define UI_PAGE_PARTS_H
#include "../core/fmx_types.h"

void    ui_parts_part(int16_t clicks);        /* ctx: MAIN. KNOB 2: choose the shown part, clamped to the active parts */
void    ui_parts_set_part(uint8_t part);      /* ctx: MAIN. show this part (0-based), clamped to the active parts: the page opens on the selected channel's part */
void    ui_parts_row(int16_t clicks);        /* ctx: MAIN. SELECT: move the cursor, clamped */
void    ui_parts_turn(int16_t clicks);        /* ctx: MAIN. KNOB 1: change the value of the cursor row, clamped */
void    ui_parts_section(int16_t clicks);     /* ctx: MAIN. KNOB 3 (R112): cursor to the start of the next (right) or previous (left) section, wrapping */
uint8_t ui_parts_section_index(void);         /* ctx: MAIN. section of the cursor row, 0..2 */
const char *ui_parts_section_name(void);      /* ctx: MAIN. its PROVISIONAL name */
uint8_t ui_parts_index(void);                /* ctx: MAIN. shown part, 0-based */
uint8_t ui_parts_count(void);                 /* ctx: MAIN. active parts (SET_PART_COUNT, 1..16) */
uint8_t ui_parts_rows(void);                  /* ctx: MAIN. rows in the list */
uint8_t ui_parts_top(void);                   /* ctx: MAIN. the first row shown, 0-based (rows above it are hidden) */
uint16_t ui_parts_cur_id(void);               /* ctx: MAIN. setting id of the cursor row (help panel) */
uint16_t ui_parts_row_id(uint8_t i);          /* ctx: MAIN. the setting of visible row i, 0xFFFF = none (T16: grey rows) */
uint8_t ui_parts_risky(uint8_t i);          /* ctx: MAIN. 1 = visible row i shows a risky value (feature C2, ui_risky) */
uint8_t ui_parts_line(uint8_t i, char *buf); /* ctx: MAIN. visible row i (0..9, after scrolling) into buf (UI_COLS+1 bytes); returns 1 for the cursor row, 0 otherwise; empty line past the end */
#endif
