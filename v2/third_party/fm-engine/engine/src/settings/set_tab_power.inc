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
/* set_tab_power.inc - group SET_G_POWER (0x0B), owner section 17 (17.4). Menu: POWER (expert menu).
   Names are PH (placeholders). */
SETROW(SET_POWER_SHOW, E_, SET_FMT_ENUM, MN(POWER), 0, 1, 0, "BATTERY SHOWN", "VOLTS|PERCENT")   /* PH name, PH option words */
SETROW(SET_POWER_WARN, E_, SET_FMT_ONOFF, MN(POWER), 0, 1, 1, "BATTERY NOTICE", 0)   /* PH name */
