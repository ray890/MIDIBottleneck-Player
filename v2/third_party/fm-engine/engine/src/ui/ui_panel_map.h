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
/* ui_panel_map.h - the one link between the logical panel names and the hardware (13.1).
 * Own code. Order [SOURCE: fm1-base device/panel.c B_NAME and E_NAME, the board layer's
 * calibrated panel order: buttons FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC,
 * OCT-, OCT+; encoders SELECT, ALGORITHM, PRESETS, KNOB 1-4]. Confirmed by the user in the
 * emulator 2026-11-22 (build 6 used FM1 Open's order and was shifted by two buttons).
 * Light indexes below are still unverified (gate G-13-2). */
#ifndef UI_PANEL_MAP_H
#define UI_PANEL_MAP_H
#include "ui_panel.h"

/* bit of hal_buttons() per logical button, in ui_panel.h order:
 * OCT-, OCT+, FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC */
static const uint8_t UI_BTN_BIT[UI_BTN_COUNT] = { 12, 13, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
/* argument of hal_enc() per encoder, in ui_panel.h order:
 * KNOB 1, KNOB 2, KNOB 3, KNOB 4, SELECT, X5 = PRESETS, X6 = ALGORITHM */
static const uint8_t UI_ENC_ID[UI_ENC_COUNT]  = { 3, 4, 5, 6, 0, 2, 1 };
/* raw steps per click (default 1) */
static const uint8_t UI_ENC_DIV[UI_ENC_COUNT] = { 1, 1, 1, 1, 1, 1, 1 };
#define UI_LED_KEY0  0u      /* light index of key 0; key i = UI_LED_KEY0 + i */
#define UI_LED_BTN0  27u     /* light index of button b = UI_LED_BTN0 + b     */
#define UI_LED_FULL  255u    /* full level                                    */

#endif
