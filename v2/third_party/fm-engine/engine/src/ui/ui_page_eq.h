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
/* ui_page_eq.h - the Equalizer page (research/18 question 10, answered Yes: SELECT = band, KNOB 1 frequency,
 * KNOB 2 gain, KNOB 3 width, KNOB 4 band on/off; the pattern of stock's filter effect). State and text only;
 * ui_screen.c draws the lines. Flash code, MAIN only; never called from RAM code. Own code.
 * Fixed requirements FR-SPK-0..4: the equalizer is not the speaker correction. This page writes only the band
 * rows of group 0x06 (ids 0x0610..0x062F, set_tab_eq.inc), never a speaker setting or the volume knob's gain.
 * Values change with set_put() only (run time; the automatic save keeps them), as the Effects page does. */
#ifndef UI_PAGE_EQ_H
#define UI_PAGE_EQ_H
#include "../core/fmx_types.h"
#include "../eq/eq.h"

#define UI_EQ_COUNT   EQ_BANDS                /* bands offered: the ones the engine accepts (eq.h, gate G-12-1) */
#define UI_EQ_ID(b)   ((uint16_t)(0x0610u + 4u * (uint16_t)(b)))   /* the band's TYPE row; +1 frequency, +2 gain, +3 width (Q) */
enum { UI_EQ_K_TYPE = 0, UI_EQ_K_FREQ, UI_EQ_K_GAIN, UI_EQ_K_WIDTH, UI_EQ_K_ONOFF, UI_EQ_LINES };

/* Question 2 (project decision of 11 Dec, then "Yes, build it."): below the bands, SELECT reaches one more row, the entry row of the
 * speaker settings page (ui_screen.c opens it on a SEL press). While it is chosen the knobs and SEL change no band. */
void    ui_eq_band_turn(int16_t clicks);      /* ctx: MAIN. SELECT: choose the band (or, past the last one, the speaker entry row), clamped */
uint8_t ui_eq_on_spk(void);                   /* ctx: MAIN. 1 = the speaker entry row is chosen, not a band */
void    ui_eq_freq_turn(int16_t clicks);      /* ctx: MAIN. KNOB 1: one click = one step of the engine's grid (1/24 octave) */
void    ui_eq_gain_turn(int16_t clicks);      /* ctx: MAIN. KNOB 2: one click = 0.5 dB, -18..+12 dB */
void    ui_eq_width_turn(int16_t clicks);     /* ctx: MAIN. KNOB 3: one click = the next width (Q) of a fixed list */
void    ui_eq_onoff_turn(int16_t clicks);     /* ctx: MAIN. KNOB 4: clockwise = band on (with its kept type), anticlockwise = off */
void    ui_eq_next_type(void);                /* ctx: MAIN. SELECT press: the next filter type (an off band keeps it for later) */
uint8_t ui_eq_band(void);                     /* ctx: MAIN. 0..UI_EQ_COUNT-1 */
uint8_t ui_eq_type(uint8_t band);             /* ctx: MAIN. the type shown: the live one, or the one kept while the band is off (never 0) */
uint8_t ui_eq_on(uint8_t band);               /* ctx: MAIN. 1 = the band's type is not OFF */
uint16_t ui_eq_cur_id(void);                  /* ctx: MAIN. the setting of the last knob turned (help panel) */
uint8_t ui_eq_risky(uint8_t k);               /* ctx: MAIN. 1 = detail line k shows a risky value (feature C2, ui_risky) */
void    ui_eq_band_line(uint8_t band, char *buf);   /* ctx: MAIN. the overview row of a band (UI_COLS+1 bytes) */
void    ui_eq_line(uint8_t k, char *buf);     /* ctx: MAIN. detail line k (UI_EQ_K_*) of the chosen band (UI_COLS+1 bytes) */
#ifdef UI_EQ_TEST_HOOK
void    ui_eq_test_reset(void);               /* ctx: MAIN. host tests: band 1, nothing kept */
#endif
#endif
