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
/* set_tab_voice.inc - group SET_G_VOICE (0x04), owner section 9 (9.9). Menu: VOICES. */
#ifndef FMX_VOICE_CAP_MAX   /* the PC package's larger voice pool (FM Core phase 1, = VOICE_MAX there); the FM-1 never defines it */
#define FMX_VOICE_CAP_MAX 32
#endif
SETROW(SET_VOICE_CAP, 0, SET_FMT_INT, MN(VOICES), 1, FMX_VOICE_CAP_MAX, 32, "VOICE LIMIT", 0)   /* BP name (13.8, first row of the first menu); PH values: max = VOICE_MAX (32 in voice_pool.h), default from gate G-09-1 not yet set, VOICE_MAX used */
SETROW(SET_VOICE_GOV, 0, SET_FMT_ONOFF, MN(VOICES), 0, 1, 1, "AUTO VOICE LIMIT", 0)   /* PH name (project decision of 11-23, SET_NAME_MAX = 16 characters); on = the processor-load governor sheds voices, off = overruns only counted */
SETROW(SET_VOICE_GOV_HIGH_PCT, E_, SET_FMT_PCT, MN(VOICES), 70, 100, 97, "AUTO LIMIT HIGH", 0)   /* PH name; PROVISIONAL default = GOV_HIGH_PCT_DEFAULT; acts at 90 at the latest while KEEP AUDIO BLOCK ON TIME is off (GOV_ALONE_PCT) */
/* R112 (research/17): OFF = a new note at the voice limit is not played instead of cutting an old one. Not saved. */
SETROW(SET_VOICE_STEAL, E_ | N_, SET_FMT_ONOFF, MN(VOICES), 0, 1, 1, "STEAL VOICES", 0)   /* PROVISIONAL name */
/* project decision of 24 Dec 2026. Start value ON: PROVISIONAL (nothing changes while there is time). */
SETROW(SET_VOICE_ON_TIME, 0, SET_FMT_ONOFF, MN(VOICES), 0, 1, 1, "KEEP AUDIO BLOCK ON TIME", 0)
