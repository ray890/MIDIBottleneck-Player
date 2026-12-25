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
/* set_tab_bridge.inc - group SET_G_BRIDGE (0x09), owner section 14 (14.5). Menu: BRIDGE (expert menu).
   Names are PH (placeholders). */
SETROW(SET_BRIDGE_ENABLE, E_, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 1, "BRIDGE", 0)
SETROW(SET_BRIDGE_DEVICE_ID, E_, SET_FMT_INT, MN(BRIDGE), 0, 126, 0, "DEVICE ID", 0)
SETROW(SET_BRIDGE_STATUS_USB, E_, SET_FMT_ENUM, MN(BRIDGE), 0, 2, 1, "STATUS USB", "NEVER|WHEN ASKED|ALWAYS")   /* PH option words */
SETROW(SET_BRIDGE_STATUS_BLE, E_, SET_FMT_ENUM, MN(BRIDGE), 0, 1, 0, "STATUS BLUETOOTH", "NEVER|WHEN ASKED")   /* PH option words */
SETROW(SET_BRIDGE_STATUS_FAST_MS, E_, SET_FMT_MS, MN(BRIDGE), 10, 250, 50, "STATUS FAST", 0)
SETROW(SET_BRIDGE_STATUS_IDLE_MS, E_, SET_FMT_MS, MN(BRIDGE), 250, 2000, 500, "STATUS IDLE", 0)
SETROW(SET_BRIDGE_STATUS_BLE_MS, E_, SET_FMT_MS, MN(BRIDGE), 100, 1000, 150, "BLUETOOTH REPEAT", 0)
SETROW(SET_BRIDGE_CDC, E_, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 1, "SERIAL PORT", 0)
SETROW(SET_BRIDGE_BLE_CMDS, E_, SET_FMT_ENUM, MN(BRIDGE), 0, 1, 0, "BLUETOOTH ACCESS", "READ ONLY|READ AND PLAY")   /* PH option words */
