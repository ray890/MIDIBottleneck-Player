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
/* pg_env.h - WP-13-9: the Env page (blueprint 13.6 item 6, "Better envelope visualization").
 * Built with FMX_UI_PROPOSALS = 1 (the default, ui_proposals.h); the ENV button opens it (ui_screen.c). Words PROVISIONAL.
 * Rows 3..10 are a picture of the shown envelope on a FIXED time scale (the user, queue 35 b, 11 Dec 2026): left half
 * from key down (levels 1..3, then level 3 held), right half from key up (level 3 to level 4). Both halves have the same
 * marks at the same places for every sound: 0, 0.1, 0.3, 1, 3, 10, 30, 100 s, evenly spaced, time running evenly between
 * two marks (PROVISIONAL: chosen so that a 10 ms attack and a one-minute decay both show). What lasts longer runs off the
 * half's right edge with a ">" above it. Times are the engine's (fm_env.c), for the key C3 (note 60) with the
 * operator's output level and rate scaling; velocity and keyboard level scaling are left out. Heights follow the
 * level numbers. The release is drawn as if the key is let go once level 3 is reached.
 * Operators 1..6, then the pitch envelope (ENV again).
 * Sheets (SELECT): RATE 1-4, LEVEL 1-4 on KNOBS 1-4. Values change only through preset_edit_param() (one call
 * per knob click group); a read-only part (General MIDI sets) changes nothing and the page says so.
 * Flash code, MAIN only. Fixed requirements FR-SPK-0..4: no speaker or EQ setting is reachable here. Own code. */
#ifndef PG_ENV_H
#define PG_ENV_H
#include "../core/fmx_types.h"

#define UI_ENV_PITCH    6u                    /* the pitch envelope, shown after operator 6 */
#define UI_ENV_GFX_FIRST 3u                   /* text rows of the picture */
#define UI_ENV_GFX_LAST  10u
#define UI_ENV_PTS      6u                    /* corner points of the picture */
#define UI_ENV_SECTIONS 7u                    /* sections between the time marks of one half */
#define UI_ENV_SEC_W    14u                   /* pixels of one section */
#define UI_ENV_HALF_W   (UI_ENV_SECTIONS * UI_ENV_SEC_W)      /* 98 */
#define UI_ENV_X(h)     ((int16_t)((h) ? 128 : 6))            /* left edge of half h: 0 = key held, 1 = key up */
#define UI_ENV_KEY      60                    /* the key the times are for */

void    ui_env_open(uint8_t part);            /* ctx: MAIN. part 0-based; operator 1, RATE sheet */
void    ui_env_op(int16_t clicks);            /* ctx: MAIN. choose operator 1..6, then PITCH; clamped */
void    ui_env_set_op(uint8_t op);            /* ctx: MAIN. 0..5 = operator 1..6 (EDIT + black key), UI_ENV_PITCH; others ignored */
void    ui_env_press(void);                   /* ctx: MAIN. ENV pressed on the page: pitch envelope, again = back to the operator */
void    ui_env_sheet(int16_t clicks);         /* ctx: MAIN. SELECT: 0 = RATE, 1 = LEVEL; clamped */
int     ui_env_knob(uint8_t k, int16_t clicks);   /* ctx: MAIN. KNOB k+1 (k 0..3): change, clamped 0..99; PRESET_OK or the edit buffer's error */
uint8_t ui_env_part(void);                    /* ctx: MAIN */
uint8_t ui_env_index(void);                   /* ctx: MAIN. 0..5 operator, UI_ENV_PITCH */
uint8_t ui_env_sheet_index(void);             /* ctx: MAIN. 0 = RATE, 1 = LEVEL */
uint8_t ui_env_readonly(void);                /* ctx: MAIN. 1 = the last change was refused (read-only sound) */
uint8_t ui_env_param(uint8_t i);              /* ctx: MAIN. parameter number of value i (0..3 rates, 4..7 levels) of the shown envelope */
uint8_t ui_env_value(uint8_t i);              /* ctx: MAIN. value i of the shown envelope (edit buffer; 0 if none) */
/* the picture, worked out from the values (pure). Corners: 0 key down, 1..3 levels 1..3 reached, 4 key up, 5 level 4 reached */
typedef struct { uint8_t r[4], l[4], pitch, level, ratescl, transpose; } ui_env_in_t;   /* level, ratescl, transpose: operators only; all values within range */
typedef struct {
    uint32_t t[UI_ENV_PTS];                   /* engine steps of 64 samples (1.45 ms) since key down (0..3) or key up (4, 5) */
    int16_t  xs[UI_ENV_PTS], ys[UI_ENV_PTS];  /* corners in screen pixels; past the last mark: the half's right edge */
    uint8_t  y[2][UI_ENV_HALF_W + 1u];        /* the curve's pixel row in every column of the two halves */
} ui_env_pic_t;
void    ui_env_shape(const ui_env_in_t *in, ui_env_pic_t *pic);   /* ctx: ANY */
uint32_t ui_env_col_time(uint8_t c);          /* ctx: ANY. column 0..UI_ENV_HALF_W of a half -> engine steps */
uint8_t ui_env_time_col(uint32_t t);          /* ctx: ANY. engine steps -> column; the last column from 100 s on */
void    ui_env_draw(void);                    /* ctx: MAIN. writes text rows 0..14 and installs the picture's callback */
void    ui_env_leave(void);                   /* ctx: MAIN. removes the callback (the page is no longer shown) */
#endif
