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
/* set_tab_preset.inc - group SET_G_PRESET (0x0F), owner section 5 (5.11). Menu: SYSEX. Names are PH (placeholders). */
SETROW(SET_PRESET_RX_BULK, 0, SET_FMT_ENUM, MN(SYSEX), 0, 2, 1, "RECEIVE BULK", "IGNORE|ASK|STORE")   /* PH option words */
SETROW(SET_PRESET_RX_VOICE, 0, SET_FMT_ONOFF, MN(SYSEX), 0, 1, 1, "RECEIVE VOICE", 0)
SETROW(SET_PRESET_RX_PARAM, 0, SET_FMT_ONOFF, MN(SYSEX), 0, 1, 1, "RECEIVE CHANGES", 0)
SETROW(SET_PRESET_TX_CH, 0, SET_FMT_CH, MN(SYSEX), 0, 15, 0, "SEND CHANNEL", 0)
SETROW(SET_PRESET_DUMP_REQ, 0, SET_FMT_ONOFF, MN(SYSEX), 0, 1, 1, "DUMP REQUEST", 0)
SETROW(SET_PRESET_AUTOSAVE, 0, SET_FMT_ONOFF, MN(SYSTEM), 0, 1, 1, "AUTOSAVE", 0)   /* PH name; on: the session record is autosaved; off: sound changes are lost at restart */
SETROW(SET_PRESET_CHECKSUM, E_, SET_FMT_ENUM, MN(SYSEX), 0, 1, 0, "CHECKSUM", "STRICT|ACCEPT WRONG")   /* PH option words */
