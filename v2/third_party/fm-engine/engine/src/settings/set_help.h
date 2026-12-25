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
/* set_help.h - one plain-English help text per settings row (feature idea C1, user "yes" 2026-11-25).
 * The texts live in flash, in their own table keyed by setting id (set_help.c), so that adding a row
 * to a set_tab_*.inc file and adding its help are separate edits. ALL WORDING IS PROVISIONAL: the
 * user's to change. tests/unit/settings/test_help.c fails when a row of the settings table has no
 * text, or a text does not fit the help panel (SET_HELP_LINES lines of SET_HELP_COLS characters). */
#ifndef SET_HELP_H
#define SET_HELP_H
#include "settings.h"

#define SET_HELP_COLS  40u   /* one line of the small 6 x 8 font (240 pixels / 6), R183       */
#define SET_HELP_LINES 19u   /* the help panel's small-font text lines, 9 pixels apart (project decision of 11 Dec 2026) */
#define SET_HELP_PITCH 9     /* pixels from one line to the next: a 1-pixel gap under the 8-pixel letters          */
#define SET_HELP_BREAK_GAP 1 /* extra pixels after a line that ends at an explicit line break (user: "another gap between each line break"; size PROVISIONAL: 2 would push the longest text, SPEAKER LIMITER, 4 pixels past the panel) */
#define SET_HELP_Y0    18    /* pixel row of the first line                                                        */

/* ctx: ANY. The help text of setting id, or NULL when it has none. The 32 equaliser band rows share
   the four texts of band 1 (type, frequency, gain, Q). */
const char *set_help(uint16_t id);
uint16_t set_help_count(void);           /* ctx: ANY. Number of entries in the help table (for the tests). */
uint16_t set_help_id_at(uint16_t n);     /* ctx: ANY. The id of entry n (ascending), 0xFFFF past the end (for the tests). */
#endif
