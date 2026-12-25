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
/* ui_page_fx.h - the Effects page (blueprint 13.6; project decision of 24 Dec, R249 choice 6): eight tiles (six effects,
 * EQUALIZER, SPEAKER); SEL opens the framed effect's list, HOME and FX return to the tiles. This file draws
 * the tiles; ui_screen.c draws the list's lines. Flash code, MAIN only; never called from RAM code. Own code.
 * Fixed requirements FR-SPK-0..4: the lists hold only settings of group 0x05 effects 0..5, the EQUALIZER tile
 * writes only SET_EQ_ON, and the SPEAKER tile only reads SET_SPK_MODE: no knob does anything there. Values change with
 * set_put() only (run time, never saved here), as the GLO page does. */
#ifndef UI_PAGE_FX_H
#define UI_PAGE_FX_H
#include "../core/fmx_types.h"

#define UI_FX_COUNT 6u                        /* distortion, filter, phaser, chorus, delay, reverb (order of the ids) */

enum { UI_FX_LIST = 0, UI_FX_EQ, UI_FX_SPK };
void    ui_fx_home(void);                     /* ctx: MAIN. to the tiles; the frame stays where it was */
uint8_t ui_fx_inside(void);                   /* ctx: MAIN. 1 = an effect's list is open, 0 = the tiles */
uint8_t ui_fx_open(void);                     /* ctx: MAIN. SEL: UI_FX_LIST = the list is open now; UI_FX_EQ / UI_FX_SPK = the caller opens that page */
uint8_t ui_fx_on_spk(void);                   /* ctx: MAIN. 1 = the tiles are shown and the frame is on SPEAKER */
/* The tiles and the four columns below them. cov: text rows a message owns now (bit n = row n); grey: ui_grey_why(). */
void    ui_fx_tiles_draw(uint16_t cov, const char *(*grey)(uint16_t id, uint8_t part));   /* ctx: MAIN */
void    ui_fx_tiles_leave(void);              /* ctx: MAIN. another page: gives the graphic rows back (nothing if not shown) */
const char *ui_fx_tile_word(uint8_t i);       /* ctx: MAIN. for tests: the word tile i shows (0..7) */
char    ui_fx_tile_look(uint8_t i);           /* ctx: MAIN. for tests: 'B' bright, 'D' dark, 'G' grey; lower case = not framed */
const char *ui_fx_tile_col(uint8_t k, uint8_t value);   /* ctx: MAIN. for tests: the name (0) or the value (1) shown above KNOB k+1 */
void    ui_fx_row(int16_t clicks);           /* ctx: MAIN. SELECT: move the frame, or the list's cursor; clamped */
void    ui_fx_knob(uint8_t k, int16_t clicks); /* ctx: MAIN. KNOB k+1 (0..3): k 0-2 the effect's main settings, clamped
                                                 (KNOB 1 changes the cursor row instead when it is an extra row);
                                                 k 3 = on (clicks > 0) or off (clicks < 0). Stock layout, project decision of 25 Nov */
const char *ui_fx_knob_label(uint8_t k);      /* ctx: MAIN. short name (<= 6 chars) of what KNOB k+1 changes now, PROVISIONAL */
#include "../settings/settings.h"
const set_desc_t *ui_fx_cur_desc(void);       /* ctx: MAIN. the cursor row's setting (help panel); NULL if none */
uint8_t ui_fx_rows(void);                     /* ctx: MAIN. rows of the shown effect */
const char *ui_fx_name(void);                 /* ctx: MAIN. name of the shown effect */
uint16_t ui_fx_row_id(uint8_t i);             /* ctx: MAIN. the setting of row i, 0xFFFF = none (T16: grey rows) */
uint8_t ui_fx_risky(uint8_t i);             /* ctx: MAIN. 1 = row i shows a risky value (feature C2, ui_risky; no effect row is listed yet) */
uint8_t ui_fx_line(uint8_t i, char *buf);    /* ctx: MAIN. row i as text into buf (UI_COLS+1 bytes); returns 1 if it is the cursor row */
#endif
