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
/* set_tab_ui.inc - group SET_G_UI (0x0D), owner section 13 (13.7). Menus: KEYBOARD (follow), DISPLAY.
   Names are PH (placeholders). */
SETROW(SET_UI_EXPERT, 0, SET_FMT_ONOFF, MN(DISPLAY), 0, 1, 1, "EXPERT MENUS", 0)   /* default ON since 4 Dec: connected, so OFF now hides the expert rows; ON keeps the menus as they were */
SETROW(SET_UI_KEY_LIGHTS, 0, SET_FMT_ONOFF, MN(DISPLAY), 0, 1, 1, "KEY LIGHTS", 0)
SETROW(SET_UI_KEYS_FOLLOW, 0, SET_FMT_ONOFF, MN(KEYBOARD), 0, 1, 1, "KEYS FOLLOW", 0)
SETROW(SET_UI_ACCEL, 0, SET_FMT_ONOFF, MN(DISPLAY), 0, 1, 1, "KNOB SPEED-UP", 0)
SETROW(SET_UI_LED_EXT, H_ | N_, SET_FMT_INT, MN(NONE), 0, 0, 0, "LED EXTERNAL", 0)   /* reserved, not shown */
