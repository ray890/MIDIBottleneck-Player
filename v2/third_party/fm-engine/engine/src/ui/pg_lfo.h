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
/* pg_lfo.h - WP-13-9 PROPOSAL: the LFO page (the sound's low-frequency wobble: vibrato and tremolo).
 * Built only with FMX_UI_PROPOSALS = 1 (ui_proposals.h); not wired to any button yet. Every word PROVISIONAL.
 * Two sheets of four knobs (SELECT changes sheet), in one of two orders to compare:
 *   layout 0, stock order (the project decisions R71 item 7, a PROPOSAL): WAVE, SPEED, PITCH DEPTH, AMP DEPTH;
 *            DELAY, PITCH SENS, LFO SYNC, OSC SYNC
 *   layout 1, blueprint 13.6 order: SPEED, DELAY, PITCH DEPTH, AMP DEPTH; WAVE, LFO SYNC, PITCH SENS, -
 * Rows 3..9 are a picture of the wobble over a fixed time: flat during the delay, fading in, then the wave at
 * its speed. Values change only through preset_edit_param(); a read-only part changes nothing and the page
 * says so. Flash code, MAIN only. Fixed requirements FR-SPK-0..4: nothing here reaches speaker or EQ. Own code. */
#ifndef PG_LFO_H
#define PG_LFO_H
#include "../core/fmx_types.h"

#define UI_LFO_GFX_FIRST 3u
#define UI_LFO_GFX_LAST  9u
#define UI_LFO_NONE      255u                 /* a knob with no job on this sheet */
#define UI_LFO_WAVES     6u

void        ui_lfo_open(uint8_t part);        /* ctx: MAIN. part 0-based; sheet 1 */
void        ui_lfo_set_layout(uint8_t l);     /* ctx: MAIN. 0 = stock order, 1 = blueprint order; others ignored */
uint8_t     ui_lfo_layout(void);              /* ctx: MAIN */
void        ui_lfo_sheet(int16_t clicks);     /* ctx: MAIN. SELECT: sheet 0 or 1; clamped */
uint8_t     ui_lfo_sheet_index(void);         /* ctx: MAIN */
uint8_t     ui_lfo_param(uint8_t k);          /* ctx: MAIN. parameter number of KNOB k+1 (k 0..3) on the shown sheet, UI_LFO_NONE if none */
int         ui_lfo_knob(uint8_t k, int16_t clicks);   /* ctx: MAIN. change, clamped to the parameter's range; PRESET_OK or the edit buffer's error */
uint8_t     ui_lfo_readonly(void);            /* ctx: MAIN. 1 = the last change was refused */
const char *ui_lfo_wave_name(uint8_t w);      /* ctx: ANY. at most 7 characters; "?" past the end */
int8_t      ui_lfo_wave_at(uint8_t wave, uint8_t phase, uint8_t step);   /* ctx: ANY (pure). -100..100; step = cycle half for sample and hold */
void        ui_lfo_draw(void);                /* ctx: MAIN. writes text rows 0..14 and installs the picture's callback */
void        ui_lfo_leave(void);               /* ctx: MAIN */
#endif
