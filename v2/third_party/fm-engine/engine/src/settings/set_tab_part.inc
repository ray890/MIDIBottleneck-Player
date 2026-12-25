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
/* set_tab_part.inc - group SET_G_PART (0x02), owner section 6 (6.10). Names are PH (placeholders).
   Global rows first, then the per-part rows 0x0210..0x021E (the part detail page), then 0x02F0. */
SETROW(SET_PART_COUNT, 0, SET_FMT_INT, MN(MIDI), 1, 16, 16, "PART COUNT", 0)   /* PH name; PART_COUNT_MIN = 1 (6.1) */
SETROW(SET_PART_DX7_MODE, 0, SET_FMT_ENUM, MN(FM_ENGINE), 0, 2, 0, "DX7 MODE", "OFF|CORE|CORE+STEPS")   /* PH name, PH option words */
SETROW(SET_PART_DX7_STRICT_OVF, E_ | N_, SET_FMT_ONOFF, MN(FM_ENGINE), 0, 1, 0, "STRICT OVERFLOW", 0)   /* PH name; R112 test switch: not saved */
SETROW(SET_PART_DX7_STRICT_CC, E_ | N_, SET_FMT_ONOFF, MN(FM_ENGINE), 0, 1, 0, "STRICT CC", 0)   /* PH name */
SETROW(SET_PART_MVOL_SYX, 0, SET_FMT_ENUM, MN(MIDI), 0, 1, 1, "SYSEX VOLUME", "IGNORE|OBEY")   /* PH name, PH option words; default 1 is a PROPOSAL */
/* R112 (research/17): 1..16 = only that part is heard (the others still play, silently). Not saved: every start is OFF. */
SETROW(SET_PART_SOLO, E_ | N_, SET_FMT_ENUM, MN(MIDI), 0, 16, 0, "SOLO PART", "OFF|1|2|3|4|5|6|7|8|9|10|11|12|13|14|15|16")   /* PROVISIONAL name */
/* Per-part rows. The default of SET_PART_RX_CH is the part's own number (set in set_fill_defaults);
   the row's def is 0. SET_PART_BANK max 79 is section 5's top bank number (banks 0..6 and 8..79 exist;
   2, 3, 4 and 6 are the native hybrid banks DMXOPL, Sonivox, a private sound set and Apogee, src/gm/gm_hyb.c). */
SETROW(SET_PART_RX_CH, P_, SET_FMT_CH, MN(PART), 0, 16, 0, "RECEIVE CHANNEL", 0)   /* PH name; 16 = off */
SETROW(SET_PART_BANK, P_, SET_FMT_INT, MN(PART), 0, 79, 0, "BANK", 0)   /* PH name; max 79 = the top slot bank (5.2, PART_BANK_MAX); default BANK_FACTORY = 0 */
SETROW(SET_PART_PROGRAM, P_, SET_FMT_INT, MN(PART), 0, 127, 0, "PROGRAM", 0)   /* PH name */
SETROW(SET_PART_LEVEL, P_, SET_FMT_INT, MN(PART), 0, 127, 127, "LEVEL", 0)   /* PH name */
SETROW(SET_PART_PAN, P_, SET_FMT_INT, MN(PART), 0, 127, 64, "PAN", 0)   /* PH name */
SETROW(SET_PART_REV_SEND, P_, SET_FMT_INT, MN(PART), 0, 127, 0, "REVERB SEND", 0)   /* BP name (11.4 stock page); default 0 per 11.4 */
SETROW(SET_PART_DLY_SEND, P_, SET_FMT_INT, MN(PART), 0, 127, 0, "DELAY SEND", 0)   /* BP name (11.4 stock page); default 0 per 11.4 */
SETROW(SET_PART_BEND_RANGE, P_, SET_FMT_SEMI, MN(PART), 0, 24, 2, "BEND RANGE", 0)   /* PH name */
SETROW(SET_PART_TRANSPOSE, P_, SET_FMT_SEMI, MN(PART), -24, 24, 0, "TRANSPOSE", 0)   /* PH name */
SETROW(SET_PART_TUNE, P_, SET_FMT_CENT, MN(PART), -100, 100, 0, "TUNE", 0)   /* PH name */
SETROW(SET_PART_MONO, P_, SET_FMT_ONOFF, MN(PART), 0, 1, 0, "MONO", 0)   /* PH name */
SETROW(SET_PART_GLIDE, P_, SET_FMT_INT, MN(PART), 0, 99, 0, "GLIDE TIME", 0)   /* PH name; x 10 ms */
SETROW(SET_PART_GLIDE_ON, P_, SET_FMT_ONOFF, MN(PART), 0, 1, 0, "GLIDE", 0)   /* PH name */
SETROW(SET_PART_RX_PC, P_, SET_FMT_ONOFF, MN(PART), 0, 1, 1, "RECEIVE PROGRAM", 0)   /* PH name */
SETROW(SET_PART_VOICE_MAX, P_ | H_ | N_, SET_FMT_INT, MN(NONE), 0, 0, 0, "VOICE MAXIMUM", 0)   /* reserved (O-06-11); PH name */
/* LOCK (idea 4, user "yes" 11-25): one stored value per part, bit 0 sound, 1 volume, 2 pan, 3 bend range
   (PART_LOCK_* in parts.h). Hidden from the menu: the Parts page shows it as four ON/OFF rows
   "LOCK SOUND", "LOCK VOLUME", "LOCK PAN", "LOCK BEND" (PROVISIONAL words). Default 0 = nothing locked. */
SETROW(SET_PART_LOCK, P_ | H_, SET_FMT_INT, MN(PART), 0, 15, 0, "LOCK", 0)   /* PH name */
SETROW(SET_PART_MVOL_GAIN, H_ | N_, SET_FMT_INT, MN(NONE), 0, 32768, 32768, "MASTER VOLUME", 0)   /* run-time only, not shown (13.8); PH name */
