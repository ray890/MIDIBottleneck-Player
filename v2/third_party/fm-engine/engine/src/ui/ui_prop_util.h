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
/* ui_prop_util.h - small shared drawing helpers of the PROPOSED pages (ui_proposals.h). Own code. */
#ifndef UI_PROP_UTIL_H
#define UI_PROP_UTIL_H
#include "ui.h"

/* writes text into text row `row`, padded with spaces to all 30 columns (unchanged cells cost no redraw) */
static inline void ui_prop_row(uint8_t row, const char *text, uint8_t attr)
{
    char b[UI_COLS + 1u];
    uint8_t i = 0;
    while (i < UI_COLS && text[i]) { b[i] = text[i]; i++; }
    while (i < UI_COLS) b[i++] = ' ';
    b[UI_COLS] = 0;
    ui_puts(0, row, b, attr);
}
/* R253: a line at the edge of a list that may be longer than the screen: 29 cells of text, then an arrow or a space */
static inline void ui_prop_edge(uint8_t row, const char *p, uint8_t attr, uint8_t sym)
{
    uint8_t c;
    for (c = 0; c < UI_COLS - 1u; c++) ui_set_cell(c, row, (uint8_t)(*p ? *p++ : ' '), attr);
    ui_set_cell(UI_COLS - 1u, row, sym, UI_C_NORMAL);
}
/* the four knob fields of rows 11 (names) and 12 (values): columns 0, 8, 15, 23, 7 characters each */
static inline uint8_t ui_prop_field_col(uint8_t k) { return (uint8_t)(k == 0u ? 0u : k == 1u ? 8u : k == 2u ? 15u : 23u); }
/* writes s into knob field k of row `row`, padded to 7 characters */
static inline void ui_prop_field(uint8_t row, uint8_t k, const char *s, uint8_t attr)
{
    char b[8];
    uint8_t i = 0;
    while (i < 7u && s[i]) { b[i] = s[i]; i++; }
    while (i < 7u) b[i++] = ' ';
    b[7] = 0;
    ui_puts(ui_prop_field_col(k), row, b, attr);
}
#endif
