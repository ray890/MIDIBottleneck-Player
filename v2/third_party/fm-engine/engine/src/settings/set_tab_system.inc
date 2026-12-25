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
/* set_tab_system.inc - group SET_G_SYSTEM (0x00), owner section 13 (13.7). */
SETROW(SET_SYS_AUTOSAVE, SET_F_HIDDEN, SET_FMT_ONOFF, MN(SYSTEM), 0, 1, 1, "AUTOSAVE", 0)   /* hidden: settings are always kept; the id stays for stored data and tests, the value is no longer read */
SETROW(SET_SYS_STARTUP_SLOT, R_, SET_FMT_INT, MN(SYSTEM), 0, 9, 0, "START-UP SLOT", 0)   /* PH name; 0 = last autosaved state, 1..9 = that slot */
