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
/* set_tab_fm.inc - group SET_G_FM (0x0E), owner section 4 (4.6). Menu: FM ENGINE.
   SET_FM_COMPAT is the flag word FM_COMPAT_* (bits 0..6, fm_ctrl.h); default = DETUNE | WHEELPMS | VELSCALE
   = 0x08 | 0x20 | 0x40 = 104 (the "set" flags of 4.6; ONSET and KEYSYNC wait for G-04-1). Name is PH. */
SETROW(SET_FM_COMPAT, 0, SET_FMT_INT, MN(FM_ENGINE), 0, 127, 104, "FM COMPATIBILITY", 0)
