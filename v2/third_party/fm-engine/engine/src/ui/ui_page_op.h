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
/* ui_page_op.h - the operator page (engine step 9, piece F2): the WAVE shape of each of the six DX7
 * operators of one part's sound, and the noise filter when an operator uses noise. State and text only;
 * ui_screen.c draws the lines. Flash code, MAIN only; never called from RAM code. Own code.
 * Every word on this page is PROVISIONAL (user, R106: "Placeholder names for me to test the feature then
 * I'll decide on names later"): the page title, "WAVE", "NOISE FILTER" and the shape names.
 * Values change only through the edit buffer (preset_edit_param, parameters 156..162), which sends them to
 * the part with its patch (preset_edit_task); nothing here writes audio state. Fixed requirements
 * FR-SPK-0..4: no speaker or EQ setting is reachable here. */
#ifndef UI_PAGE_OP_H
#define UI_PAGE_OP_H
#include "../core/fmx_types.h"

#define UI_OP_COUNT    6u                     /* operators 1..6 as the DX7 numbers them */
#define UI_OP_SHAPES   9u                     /* sine, the seven other OPL shapes, noise */
#define UI_OP_NOISE    8u                     /* the shape number of noise */

void        ui_op_open(uint8_t part);         /* ctx: MAIN. show part (0-based); operator 1, cursor on WAVE */
void        ui_op_op(int16_t clicks);         /* ctx: MAIN. KNOB 2: choose the operator 1..6, clamped */
void        ui_op_row(int16_t clicks);        /* ctx: MAIN. SELECT: move the cursor, clamped */
int         ui_op_turn(int16_t clicks);       /* ctx: MAIN. KNOB 1: change the cursor row, clamped (stops at the ends); PRESET_OK or the edit buffer's error (PRESET_ERR_READONLY on a DMXOPL/Sonivox/bank 4 part) */
void        ui_op_group(int16_t clicks);      /* ctx: MAIN. KNOB 3 (K34): cursor to the first row of the next (right) or previous (left) group of rows, wrapping */
uint8_t     ui_op_group_index(void);          /* ctx: MAIN. the cursor's group: 0 = the sound's rows, last = STORE TO */
int         ui_op_turn10(int16_t clicks);     /* ctx: MAIN. KNOB 4 (K34): as ui_op_turn, ten steps per click, clamped */
uint8_t     ui_op_part(void);                /* ctx: MAIN. shown part, 0-based */
uint8_t     ui_op_index(void);                /* ctx: MAIN. shown operator, 0-based (0 = operator 1) */
uint8_t     ui_op_shape(uint8_t op);          /* ctx: MAIN. wave shape of operator op (0-based) of the shown part, 0..8 */
uint8_t     ui_op_algorithm(void);            /* ctx: MAIN. R113 H3: the shown part's DX7 algorithm, 1..32 (edit buffer) */
int         ui_op_algo_turn(int16_t clicks);  /* ctx: MAIN. R113 H3: ALGORITHM knob: change it, clamped 1..32; PRESET_OK or the edit buffer's error */
uint8_t     ui_op_rows(void);                /* ctx: MAIN. 1 (WAVE), or 2 when any operator uses noise (NOISE FILTER) */
const char *ui_op_shape_name(uint8_t shape);  /* ctx: MAIN. PROVISIONAL short name, at most 9 characters; "?" past the end */
uint8_t     ui_op_line(uint8_t i, char *buf); /* ctx: MAIN. row i into buf (UI_COLS+1 bytes); 1 for the cursor row; empty past the end */
/* T31 (project decision of 24 Dec 2026, R249 choice 10): the shown operator's level, frequency and detuning on KNOBS 1-4, the first
 * view of the page (the screen opens it with ui_op_values(1)). Same path as the ENV page (preset_edit_param). Heard from
 * the next note: the engine works both out when a note starts. All words PROVISIONAL. */
void        ui_op_values(uint8_t on);         /* ctx: MAIN. 1 = the four values are chosen, 0 = the list's rows */
uint8_t     ui_op_on_values(void);            /* ctx: MAIN */
void        ui_op_next(void);                 /* ctx: MAIN. SEL: values, WAVE, (NOISE FILTER), STORE TO, values */
void        ui_op_set_op(uint8_t op);         /* ctx: MAIN. EDIT + black key: operator 0..5; others ignored */
int         ui_op_knob(uint8_t k, int16_t clicks);   /* ctx: MAIN. k 0 level, 1 coarse (ratios 0.5..31, then fixed 1..1000 Hz), 2 fine, 3 detune; PRESET_OK or the edit buffer's error */
uint8_t     ui_op_field(uint8_t k, char *b);  /* ctx: MAIN. the value of knob k (at most 7 characters); 1 = grey: it does nothing in this sound */
void        ui_op_freq_line(char *b);         /* ctx: MAIN. the frequency that results (UI_COLS+1 bytes); empty when there is none */
const char *ui_op_why(void);                  /* ctx: MAIN. why values are grey, or "" */
const char *ui_op_help(void);                 /* ctx: MAIN. the explanation of what is chosen */
/* the small picture of a shape (mock-up 1B): columns 26..29 of text row `row` (32 x 16 pixels at
 * x = UI_OP_PIC_X), a dark box, a grey middle line and one turn of the shape; nothing outside the box.
 * band: the row's band as ui_draw composes it (call from a ui_set_gfx callback). A shape past 8 draws sine. */
#define UI_OP_PIC_COL  26u
#define UI_OP_PIC_X    (UI_OP_PIC_COL * 8u)
#define UI_OP_PIC_W    32u
void        ui_op_pic_draw(uint16_t *band, uint8_t row, uint8_t shape);   /* ctx: MAIN */

/* The STORE TO row (project decision of 2026-11-25 to a panel way to store an edited sound; words PROVISIONAL): the last
 * row of the page, after WAVE (and NOISE FILTER). KNOB 1 there picks a place in the user banks (bank 56..79 =
 * USER 1..24, voice 1..32; stops at both ends); a short SAVE press stores the part's edited sound with its wave
 * shapes there (preset_store_part: the existing store and flash-write path), asking first when the place already
 * holds a sound (as the SAVE page asks). After a store the part's BANK and PROGRAM rows point at the stored place,
 * so the part, a saved state and the session use the stored sound. */
enum { UI_OP_ST_NONE = 0, UI_OP_ST_ASK, UI_OP_ST_STORED, UI_OP_ST_READONLY, UI_OP_ST_BUSY, UI_OP_ST_FAILED };
uint8_t     ui_op_on_store(void);             /* ctx: MAIN. 1 = the cursor is on the STORE TO row */
uint8_t     ui_op_store_bank(void);           /* ctx: MAIN. the chosen place: bank BANK_USER_FIRST.. (56..79) */
uint8_t     ui_op_store_index(void);          /* ctx: MAIN. the chosen place: voice 0..31 (shown 1..32) */
uint8_t     ui_op_store_used(void);           /* ctx: MAIN. 1 = the chosen place holds a sound (or damaged data) */
uint8_t     ui_op_asking(void);               /* ctx: MAIN. 1 = waiting for a second SAVE press to overwrite */
uint8_t     ui_op_back(void);                 /* ctx: MAIN. HOME: 1 = a question was cancelled (stay on the page) */
uint8_t     ui_op_store_press(void);          /* ctx: MAIN. a short SAVE press: UI_OP_ST_*; NONE when the cursor is not on STORE TO */
#endif
