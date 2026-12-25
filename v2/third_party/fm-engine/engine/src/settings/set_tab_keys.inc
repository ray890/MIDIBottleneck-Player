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
/* set_tab_keys.inc - group SET_G_KEYS (0x03), owner section 7 (7.8). Names are PH (placeholders).
   Menu: KEYBOARD. Applied only through keys_setting_changed() (never posted by the service). */
/* 0x0300 KEYS PART: no menu row any more (user, R201/R202: the Channels page replaces it and the selection is never
   kept). The id is now the command id that carries the selected channel to the sound task. The row itself STAYS,
   hidden, never stored and fixed at 0: set_task() applies SET_APPLY_PER_PASS rows per pass in table order, so removing
   a row moves the delivery of every later setting and changed the sound of a USB song (golden sim/s15_gm4_regression,
   12-06; settings/test_table pins this). Its only value 0 selects channel 1, as at start-up and after DEFAULTS. An old
   saved value of it is skipped on load (set_store.c skips SET_F_NOSAVE rows). */
SETROW(SET_KEYS_PART, H_ | N_, SET_FMT_CH, MN(KEYBOARD), 0, 0, 0, "KEYS PART", 0)   /* PH name; hidden, never stored */
SETROW(SET_KEYS_OCTAVE, 0, SET_FMT_INT, MN(KEYBOARD), -FMX_OCTAVE_RANGE_MAX, FMX_OCTAVE_RANGE_MAX, 0, "KEYS OCTAVE", 0)   /* PH name; the table allows the widest OCTAVE RANGE, the keys refuse what the range in force does not (R70); default 0 (placeholder, O-07-4) */
SETROW(SET_KEYS_VELOCITY, 0, SET_FMT_INT, MN(KEYBOARD), 1, 127, 100, "KEYS VELOCITY", 0)   /* PH name; default 100 (placeholder, O-07-4) */
SETROW(SET_KEYS_LOCAL, 0, SET_FMT_ONOFF, MN(KEYBOARD), 0, 1, 1, "LOCAL", 0)   /* PH name */
SETROW(SET_KEYS_PROTECT, 0, SET_FMT_ONOFF, MN(KEYBOARD), 0, 1, 1, "KEYS PROTECT", 0)   /* PH name */
SETROW(SET_KEYS_TO_MIDI_OUT, H_ | N_, SET_FMT_INT, MN(NONE), 0, 0, 0, "KEYS TO MIDI", 0)   /* reserved (O-07-8), not shown; PH name */
SETROW(SET_KEYS_VEL_MODE, 0, SET_FMT_ENUM, MN(KEYBOARD), 0, 1, 0, "VELOCITY MODE", "FIXED|MEASURED")   /* PH name, PH option words; gate G-07-1 */
SETROW(SET_KEYS_DEBOUNCE, E_, SET_FMT_INT, MN(KEYBOARD), 1, 4, 2, "DEBOUNCE", 0)   /* PH name; gate G-07-2 */
SETROW(SET_KEYS_RESERVE, H_ | N_, SET_FMT_INT, MN(NONE), 0, 0, 0, "KEYS RESERVE", 0)   /* reserved (O-07-9), not shown; PH name */
/* R70 (user: "I wonder if it could become adjustable setting"): how far the keys' octave may go, +-2 / +-3 / +-4. Saved; default 3 = the range before this row.
   PROVISIONAL name. Last in the group (ascending IDs); changing it pulls KEYS OCTAVE into the new range (set_wire.c hook_keys). */
SETROW(SET_KEYS_OCT_RANGE, 0, SET_FMT_INT, MN(KEYBOARD), FMX_OCTAVE_RANGE_MIN, FMX_OCTAVE_RANGE_MAX, FMX_OCTAVE_RANGE_DEF, "OCTAVE RANGE", 0)   /* PROVISIONAL name */
