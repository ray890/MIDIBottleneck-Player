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
/* pg_browse.h - WP-13-7 PROPOSAL: the Browser page (blueprint 13.6 item 2: "Better patch browsing", "Patch
 * favorites", "Improved preset organization"). Built only with FMX_UI_PROPOSALS = 1; not wired yet (the R71
 * item 4 idea: SEL on Home opens it). Every word PROVISIONAL.
 * Rows 2..12: 11 voice names around the cursor, with number and a star for favourites. SELECT: cursor.
 * KNOB 1: bank (names from preset_bank_info). KNOB 2: ALL voices of the bank, or FAVOURITES of every bank.
 * The voice under the cursor is loaded for listening after the cursor has rested UI_AUDITION_MS, through the
 * part's BANK and PROGRAM settings (no flash write). SEL: keep it. HOME: back to the voice of entry.
 * Hold SEL: favourite on or off (ui_fav.c; written to flash only when the page is left; ui_fav_task() repeats a refused write and tells a failed one). Flash code, MAIN only.
 * Fixed requirements FR-SPK-0..4: nothing here reaches speaker or EQ. Own code. */
#ifndef PG_BROWSE_H
#define PG_BROWSE_H
#include "../core/fmx_types.h"

#define UI_AUDITION_MS  150u
#define UI_BROWSE_ROWS  11u
enum { UI_BROWSE_ALL = 0, UI_BROWSE_FAV = 1 };

void    ui_browse_open(uint8_t part, uint32_t now_ms);        /* ctx: MAIN. remembers the part's voice of entry; cursor on it, ALL view */
void    ui_browse_cursor(int16_t clicks, uint32_t now_ms);    /* ctx: MAIN. SELECT: move, clamped; starts the rest timer */
void    ui_browse_bank(int16_t clicks, uint32_t now_ms);      /* ctx: MAIN. KNOB 1: next / previous bank that holds voices (ALL view) */
void    ui_browse_view(int16_t clicks);                       /* ctx: MAIN. KNOB 2: right = FAVOURITES, left = ALL */
uint8_t ui_browse_tick(uint32_t now_ms);                      /* ctx: MAIN. 1 = the resting cursor's voice was loaded now */
void    ui_browse_keep(void);                                 /* ctx: MAIN. SEL: the cursor's voice stays (loaded now if still waiting); the caller returns Home */
void    ui_browse_home(void);                                 /* ctx: MAIN. HOME: the voice of entry back; the caller returns Home */
int     ui_browse_fav(void);                                  /* ctx: MAIN. hold SEL: ui_fav_toggle of the cursor's voice (1, 0, -1) */
uint8_t ui_browse_view_index(void);                           /* ctx: MAIN */
uint8_t ui_browse_at(uint8_t *bank, uint8_t *index);          /* ctx: MAIN. the cursor's voice; 0 = none (empty favourites) */
void    ui_browse_draw(void);                                 /* ctx: MAIN. writes text rows 0..14 */
#endif
