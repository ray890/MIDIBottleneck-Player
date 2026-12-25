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
/* set_tab_diag.inc - group SET_G_DIAG (0x0A), owner section 16 (16.6). Menu: DIAGNOSTICS (expert menu).
   0x0A00..0x0A02 are never saved (NOSAVE); 0x0A03 is saved. Names are PH (placeholders). */
SETROW(SET_DIAG_SLOW_PCT, E_ | N_, SET_FMT_PCT, MN(DIAGNOSTICS), 0, 100, 0, "SLOW PERCENT", 0)
SETROW(SET_DIAG_SLOW_SECS, E_ | N_, SET_FMT_INT, MN(DIAGNOSTICS), 1, 600, 30, "SLOW SECONDS", 0)
SETROW(SET_DIAG_ECHO, E_ | N_, SET_FMT_ONOFF, MN(DIAGNOSTICS), 0, 1, 0, "ECHO", 0)
SETROW(SET_DIAG_LOG_FLASH, E_, SET_FMT_ONOFF, MN(DIAGNOSTICS), 0, 1, 1, "LOG IN FLASH", 0)
