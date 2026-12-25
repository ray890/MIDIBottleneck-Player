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
/* set_tab_midi.inc - group SET_G_MIDI (0x01), owner section 8 (8.11). Names are PH (placeholders).
   Menu: MIDI, all expert except SET_MIDI_TIMING (13.8). */
SETROW(SET_MIDI_FULL_MODE, E_, SET_FMT_ENUM, MN(MIDI), 0, 2, 0, "QUEUE FULL", "WAIT|DROP NEW|DROP OLD")   /* PH name, PH option words (DROP OLD: project decision of 24 Dec, T15); default pending G-08-1 */
SETROW(SET_MIDI_WAIT_LIMIT_MS, E_, SET_FMT_MS, MN(MIDI), 0, 5000, 500, "WAIT LIMIT", 0)   /* PH name; 0 = no limit, else 50..5000: 1..49 become 50 in set_clamp (L2) */
SETROW(SET_MIDI_TIMING, 0, SET_FMT_ENUM, MN(MIDI), 0, 1, 0, "MIDI TIMING", "NEXT BLOCK|STEADY")   /* PH name, PH option words */
SETROW(SET_MIDI_STEADY_DELAY, E_, SET_FMT_INT, MN(MIDI), 40, 200, 40, "STEADY DELAY", 0)   /* PH name; unit 0.1 ms */
SETROW(SET_MIDI_MERGE, E_, SET_FMT_ENUM, MN(MIDI), 0, 2, 1, "MERGE", "NEVER|PRESSURE|ALWAYS")   /* PH name, PH option words */
SETROW(SET_MIDI_BUDGET_MAX_PCT, E_, SET_FMT_PCT, MN(MIDI), 10, 60, 50, "BUDGET MAXIMUM", 0)   /* PH name */
/* R92 (user 24/25 Nov): processing time per event, off by default. PROVISIONAL names (the user's to choose). */
SETROW(SET_MIDI_PROC_MODEL, E_, SET_FMT_ONOFF, MN(MIDI), 0, 1, 0, "PROCESS MODEL", 0)   /* PROVISIONAL name */
SETROW(SET_MIDI_PROC_TIME, E_, SET_FMT_INT, MN(MIDI), 1, 1000, 32, "PROCESS TIME", 0)   /* PROVISIONAL name; unit 10 us (32 = 320 us, a MIDI cable) */
/* R110 (project decision of 25 Nov): the R92 model's step-aside on a nearly full queue, on by default. PROVISIONAL name. */
/* R112: test switches (GLO's TEST group) are not saved: every switch-on starts at the default (safe) value. */
/* R113 (project decision of 25 Nov): "Process protect safeguard off by default for now." */
SETROW(SET_MIDI_PROC_PROTECT, E_ | N_, SET_FMT_ONOFF, MN(MIDI), 0, 1, 0, "PROCESS PROTECT", 0)   /* PROVISIONAL name */
/* R110 (project decision of 25 Nov): note-off protection, on by default (= the behaviour before R110). PROVISIONAL name.
   T15 (project decision of 24 Dec): it says whether QUEUE FULL's DROP modes are note-based (1) or event-based (0); saved, no test switch. */
SETROW(SET_MIDI_NOTEOFF_PROT, E_, SET_FMT_ONOFF, MN(MIDI), 0, 1, 1, "NOTE-OFF PROTECT", 0)   /* PROVISIONAL name */
/* R206 (project decision of 6 Dec): "a default-off switch to also light the key with midi in (which also reacts to octave mode)".
   Saved, off by default; read every MAIN pass by key_lights.c. PROVISIONAL name (the user's to choose). */
SETROW(SET_MIDI_KEY_LIGHTS, 0, SET_FMT_ONOFF, MN(MIDI), 0, 1, 0, "MIDI KEY LIGHTS", 0)   /* PROVISIONAL name */
