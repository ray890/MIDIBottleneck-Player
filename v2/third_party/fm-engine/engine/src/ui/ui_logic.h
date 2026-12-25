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
/* ui_logic.h - pure logic of the first screen slice (R72 trial): message timing, octave
 * range, preset stepping and the temporary trial settings.
 * No hal, no drawing, no globals: everything here is tested on the PC. Own code.
 * TEMPORARY: the trial settings exist only so the user can try the variants in the
 * emulator (project decision "Interface", R70/R72); they are removed once the user chooses. */
#ifndef UI_LOGIC_H
#define UI_LOGIC_H
#include "../core/fmx_types.h"
#include "../core/fmx_config.h"

/* ---- trial settings (run time only, nothing saved) ---- */
enum { UI_TR_MSG = 0, UI_TR_COUNT };
enum { UI_MSG_STOCK = 0, UI_MSG_LINE, UI_MSG_STYLES };      /* centre popup ~1 s | bottom line ~3 s */
typedef struct { uint8_t v[UI_TR_COUNT]; } ui_trial_t;
void        ui_trial_defaults(ui_trial_t *t);                         /* ctx: ANY. bottom line (project decision of 4 Dec) */
uint8_t     ui_trial_count(uint8_t item);                             /* ctx: ANY. number of choices of item */
void        ui_trial_turn(ui_trial_t *t, uint8_t item, int16_t clicks);   /* ctx: ANY. wraps round */
const char *ui_trial_label(uint8_t item, uint8_t choice);             /* ctx: ANY. working label, <= 16 chars */

/* ---- messages: one at a time, the newest replaces the old ---- */
#define UI_MSG_STOCK_MS 1000u
#define UI_MSG_LINE_MS  3000u
#define UI_MSG_LEN      20u
typedef struct { uint32_t t0; uint16_t dur; uint8_t on; uint8_t style; char text[UI_MSG_LEN + 1u]; } ui_msg_t;
void ui_msg_show(ui_msg_t *m, const char *text, uint32_t now_ms, uint8_t style);   /* ctx: ANY */
int  ui_msg_expired(ui_msg_t *m, uint32_t now_ms);   /* ctx: ANY. 1 once, when a shown message has run out (then off) */

/* ---- octave of the keys, -3..+3 as stock ---- */
#define UI_OCT_MIN FMX_OCTAVE_MIN
#define UI_OCT_MAX FMX_OCTAVE_MAX
int8_t ui_oct_step(int8_t cur, int8_t dir);          /* ctx: ANY. clamped; dir -1 or +1 */
int8_t ui_oct_step_lim(int8_t cur, int8_t dir, int8_t lim);   /* ctx: ANY. R70 OCTAVE RANGE: clamped to -lim..+lim; a cur already outside moves to the nearest end */

/* ---- program number 0..127, wrapping as the stock PRESETS knob ---- */
uint8_t ui_prog_step(uint8_t cur, int16_t clicks);   /* ctx: ANY */

/* ---- SAVE page (state slots 1..9): which slot, which action, and the overwrite question ----
 * SELECT turns the slot, KNOB 1 turns the action, a short SAVE press runs it, HOME asks "back". */
#define UI_SV_SLOTS 9u
enum { UI_SV_LOAD = 0, UI_SV_SAVE, UI_SV_START, UI_SV_ACTS };
enum { UI_SVR_NONE = 0, UI_SVR_ASK, UI_SVR_SAVE, UI_SVR_LOAD, UI_SVR_EMPTY, UI_SVR_SET_START, UI_SVR_CLEAR_START };
typedef struct { uint8_t slot; uint8_t act; uint8_t ask; } ui_save_t;   /* slot 1..9; act UI_SV_*; ask 1 = waiting for yes */
void    ui_save_open(ui_save_t *t, uint8_t start_slot);          /* ctx: ANY. cursor on the start-up slot (or slot 1), action LOAD */
void    ui_save_slot(ui_save_t *t, int16_t clicks);              /* ctx: ANY. clamped 1..9; cancels a question */
void    ui_save_act(ui_save_t *t, int16_t clicks);               /* ctx: ANY. wraps; cancels a question */
uint8_t ui_save_press(ui_save_t *t, uint8_t used, uint8_t start_slot);   /* ctx: ANY. a SAVE press: a UI_SVR_*; UI_SVR_ASK = the slot is used, press again to overwrite */
uint8_t ui_save_back(ui_save_t *t);                              /* ctx: ANY. 1 = a question was cancelled (stay), 0 = leave the page */

/* ---- performance save into a damaged storage area: warn, then a second press confirms ----
 * Any other button cancels (ui_perf_save_cancel). Wording is PROVISIONAL, the user's to change. */
#define UI_PERF_DAMAGED_MSG "DAMAGED: 7 LOST? SAVE=YES"   /* provisional wording; same style as "OVERWRITE? SAVE=YES" */
enum { UI_PSR_SAVE = 1, UI_PSR_WARN, UI_PSR_SAVE_REPLACE };
typedef struct { uint8_t warn; } ui_perf_save_t;                 /* warn 1 = the warning is showing, waiting for the second press */
uint8_t ui_perf_save_press(ui_perf_save_t *t, uint8_t damaged);  /* ctx: ANY. SAVE press: UI_PSR_SAVE (normal), _WARN (show the message, write nothing), _SAVE_REPLACE (confirmed) */
void    ui_perf_save_cancel(ui_perf_save_t *t);                  /* ctx: ANY. any other button: the warning goes away, nothing is written */

/* ---- help panel (feature C1): word wrap of a help text ----
 * Line `line` (0-based) of text wrapped at `width` characters (<= 40) into out (width + 1 bytes):
 * breaks at spaces, a word longer than a line is cut; '\n' ends a line, "\n\n" leaves an empty line (R201).
 * Returns 1 if that line exists, else 0 (out ""). */
uint8_t ui_wrap_line(const char *text, uint8_t width, uint8_t line, char *out);   /* ctx: ANY */
/* Pixel row of line `line`: y0 + pitch * line, plus `gap` for every earlier line that ended at an explicit '\n'
 * (the paragraph gap, project decision of 11 Dec 2026). Not clipped: for a line past the text it is the row it would have. */
int16_t ui_wrap_y(const char *text, uint8_t width, uint8_t line, int16_t y0, int16_t pitch, int16_t gap);   /* ctx: ANY */

/* ---- risky values (feature C2): a settings row whose current value is known to be risky is drawn in
 * the warning colour. A warning only, never a block. The list (one table in ui_logic.c, keyed by setting
 * id) and the colour are PROVISIONAL: the user's to approve; thresholds wait for device measurements. ---- */
enum { UI_RISK_ABOVE = 1, UI_RISK_BELOW, UI_RISK_EQUAL };          /* value > at, value < at, value == at */
typedef struct { uint16_t id; uint8_t how; int32_t at; } ui_risk_t;
uint8_t ui_risky(uint16_t id, int32_t v);                          /* ctx: ANY. 1 = value v of setting id is risky */
uint8_t ui_risk_count(void);                                       /* ctx: ANY. table size (tests) */
const ui_risk_t *ui_risk_at(uint8_t n);                            /* ctx: ANY. table row n, NULL past the end (tests) */
#endif
