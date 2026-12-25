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
/* set_tab_gm.inc - group SET_G_GM (0x0C), owner section 10 (10.2). Menu: GM. Names are PH (placeholders). */
SETROW(SET_GM_MODE, 0, SET_FMT_ENUM, MN(GM), 0, 2, 0, "GM MODE", "OFF|ON|MIXED")   /* step 5 (R201 choice 4): a shortcut for all channels; the shown value is derived from the parts (ui_screen.c), 2 = MIXED is shown, never applied */
SETROW(SET_GM_SYSEX_SWITCH, 0, SET_FMT_ONOFF, MN(GM), 0, 1, 0, "GM SYSEX SWITCH", 0)
SETROW(SET_GM_QUALITY, 0, SET_FMT_ENUM, MN(GM), 0, 1, 0, "GM QUALITY", "FULL BANK|LITE BANK")   /* PH name, PH option words; 1 reserved */
SETROW(SET_GM_REV_DEFAULT, 0, SET_FMT_INT, MN(GM), 0, 127, 40, "GM REVERB", 0)
/* GM SOUNDS: the FM-1 and private builds (FMSYNTH_UNSETTLED_BANKS=1) read the full row, with option 3, a private
   sound set, from set_tab_gm_private.inc; the public engine package (FMX_PORTABLE without that switch) has
   options 0..2 only. hybrid step 7: PROVISIONAL name and option words (user's decision, handover/hyb7.md) */
#if !defined(FMX_PORTABLE) || (defined(FMSYNTH_UNSETTLED_BANKS) && FMSYNTH_UNSETTLED_BANKS)
#include "set_tab_gm_private.inc"
#else
SETROW(SET_GM_BANK, 0, SET_FMT_ENUM, MN(GM), 0, 2, 0, "GM SOUNDS", "SONIVOX ON DX7|DMXOPL|SONIVOX")
#endif
SETROW(SET_GM_DRUM_STEREO, 0, SET_FMT_ONOFF, MN(GM), 0, 1, 1, "GM DRUM STEREO", 0)   /* hybrid step 7, decision E2: Sonivox drums in stereo, on by default; PROVISIONAL name */
/* project decision of 12-11. What leaving GM mode does
   with the MIDI volume, modulation and pitch bend a song left: 0 KEEP (C), 1 RESTORE (A, as before GM), 2 RESET (B, start
   values). PROVISIONAL name and option words (the user decides names). */
SETROW(SET_GM_AFTER_SONG, 0, SET_FMT_ENUM, MN(GM), 0, 2, 0, "AFTER GM SONG", "KEEP|RESTORE|RESET")
