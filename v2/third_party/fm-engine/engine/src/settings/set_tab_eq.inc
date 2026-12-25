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
/* set_tab_eq.inc - group SET_G_EQ (0x06), owner section 12 (12.3.4). Menu: EQ.
   EQ_BAND(n, type, freq): the four rows of band n (n = 1..8 on the screen, ID base 0x0610 + 4*(n-1)).
   Names are PH (placeholders). First-use layout (12.3.1): band 1 low shelf 100 Hz, band 2 bell 400 Hz,
   band 3 bell 2000 Hz, band 4 high shelf 8000 Hz; bands 5..8 OFF (frequency 1000: PH value). */
#define EQ_BAND(n, id, type, freq) \
    SETROW((id) + 0, H_, SET_FMT_ENUM, MN(NONE), 0, 6, type, "EQ" #n " TYPE", "OFF|PEAK|LOW SHELF|HIGH SHELF|HIGH PASS|LOW PASS|NOTCH") \
    SETROW((id) + 1, H_, SET_FMT_HZ, MN(NONE), 20, 20480, freq, "EQ" #n " FREQUENCY", 0) \
    SETROW((id) + 2, H_, SET_FMT_DB10, MN(NONE), -180, 120, 0, "EQ" #n " GAIN", 0) \
    SETROW((id) + 3, H_, SET_FMT_INT, MN(NONE), 30, 1600, 71, "EQ" #n " Q", 0)
SETROW(SET_EQ_ON, 0, SET_FMT_ONOFF, MN(EQ), 0, 1, 0, "EQ ON", 0)   /* PH name */
EQ_BAND(1, 0x0610, 2, 100)
EQ_BAND(2, 0x0614, 1, 400)
EQ_BAND(3, 0x0618, 1, 2000)
EQ_BAND(4, 0x061C, 3, 8000)
EQ_BAND(5, 0x0620, 0, 1000)
EQ_BAND(6, 0x0624, 0, 1000)
EQ_BAND(7, 0x0628, 0, 1000)
EQ_BAND(8, 0x062C, 0, 1000)
#undef EQ_BAND
