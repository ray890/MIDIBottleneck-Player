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
/* ui_panel.h - logical names of the panel (13-ui.md 13.1, WP-13-5). Own code.
 * Spelled exactly as 13.1. The link to the hardware is ui_panel_map.h only. */
#ifndef UI_PANEL_H
#define UI_PANEL_H
#include "../core/fmx_types.h"

enum { UI_BTN_OCT_DN = 0, UI_BTN_OCT_UP, UI_BTN_FX, UI_BTN_SEL, UI_BTN_ENV, UI_BTN_LFO, UI_BTN_EDIT,
       UI_BTN_GLO, UI_BTN_HOME, UI_BTN_SAVE, UI_BTN_ARP, UI_BTN_SEQ, UI_BTN_PLAY, UI_BTN_REC,
       UI_BTN_COUNT = 14 };
enum { UI_ENC_K1 = 0, UI_ENC_K2, UI_ENC_K3, UI_ENC_K4, UI_ENC_SELECT, UI_ENC_X5, UI_ENC_X6,
       UI_ENC_COUNT = 7 };
#define UI_KEY_COUNT   27u
#define UI_KEYS_WHITE  0x05AD5AD5u   /* key indexes 0 2 4 6 7 9 11 12 14 16 18 19 21 23 24 26 (16 keys) */
#define UI_KEYS_BLACK  0x0252A52Au   /* key indexes 1 3 5 8 10 13 15 17 20 22 25 (11 keys)              */

/* Modifier buttons (13.2: "the bits of EDIT and of the PARTS button").
 * There is no PARTS button: PLAY/STOP is all notes off (R249, 24 Dec), so it must act while keys are held. */
#define UI_BTN_NONE 0xFFu
#ifndef UI_PARTS_MOD_BTN
#define UI_PARTS_MOD_BTN UI_BTN_NONE
#endif
#define UI_MOD_MASK ((1u << UI_BTN_EDIT) | ((UI_PARTS_MOD_BTN) < 32u ? (1u << ((UI_PARTS_MOD_BTN) & 31u)) : 0u))

#endif
