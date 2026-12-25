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
/* set_tab_fx.inc - group SET_G_FX (0x05), owner section 11 (11.4). ID = 0x0500 | (fx << 4) | param.
   fx numbers: DIST 0, FILTER 1, PHASER 2, CHORUS 3, DELAY 4, REVERB 5, LIMITER 6, MASTER 7.
   All rows are hidden (the FX page edits them) except the DC blocker, an expert row on EFFECTS (13.8).
   Names are PH (placeholders) except where the stock page names are given (11.4): REV TIME, DLY TIME,
   FEEDBACK, RETURN. Omitted: the reserved DELAY param 5 (SYNC) and the LIMITER test row. */
SETROW(0x0500, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "DISTORTION ON", 0)
SETROW(0x0501, H_, SET_FMT_INT, MN(NONE), 0, 127, 40, "DISTORTION DRIVE", 0)
SETROW(0x0502, H_, SET_FMT_INT, MN(NONE), 0, 127, 100, "DISTORTION TONE", 0)
SETROW(0x0503, H_, SET_FMT_INT, MN(NONE), 0, 127, 100, "DISTORTION LEVEL", 0)
SETROW(0x0510, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "FILTER ON", 0)
SETROW(0x0511, H_, SET_FMT_ENUM, MN(NONE), 0, 2, 0, "FILTER TYPE", "LOW PASS|BAND PASS|HIGH PASS")
SETROW(0x0512, H_, SET_FMT_INT, MN(NONE), 0, 127, 127, "FILTER CUTOFF", 0)
SETROW(0x0513, H_, SET_FMT_INT, MN(NONE), 0, 127, 0, "FILTER RESONANCE", 0)
SETROW(0x0520, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "PHASER ON", 0)
SETROW(0x0521, H_, SET_FMT_INT, MN(NONE), 0, 127, 40, "PHASER RATE", 0)
SETROW(0x0522, H_, SET_FMT_INT, MN(NONE), 0, 127, 80, "PHASER DEPTH", 0)
SETROW(0x0523, H_, SET_FMT_INT, MN(NONE), 0, 127, 60, "PHASER FEEDBACK", 0)
SETROW(0x0524, H_, SET_FMT_INT, MN(NONE), 0, 127, 64, "PHASER MIX", 0)
SETROW(0x0530, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "CHORUS ON", 0)
SETROW(0x0531, H_, SET_FMT_INT, MN(NONE), 0, 127, 50, "CHORUS RATE", 0)
SETROW(0x0532, H_, SET_FMT_INT, MN(NONE), 0, 127, 60, "CHORUS DEPTH", 0)
SETROW(0x0533, H_, SET_FMT_INT, MN(NONE), 0, 127, 64, "CHORUS MIX", 0)
/* All six effects start OFF, in General MIDI too (project decision of 24 Dec 2026, R249 choice 7; delay and reverb were ON before).
   fx.c PDEF holds the same defaults. */
SETROW(0x0540, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "DELAY ON", 0)
SETROW(0x0541, H_, SET_FMT_INT, MN(NONE), 0, 127, 20, "DELAY TIME", 0)
SETROW(0x0542, H_, SET_FMT_INT, MN(NONE), 0, 127, 50, "FEEDBACK", 0)   /* stock page name */
SETROW(0x0543, H_, SET_FMT_INT, MN(NONE), 0, 127, 100, "RETURN", 0)   /* stock page name; two effects use it (delay, reverb): PH, see report */
SETROW(0x0544, H_, SET_FMT_INT, MN(NONE), 0, 127, 64, "DELAY DAMPING", 0)
SETROW(0x0550, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "REVERB ON", 0)
SETROW(0x0551, H_, SET_FMT_INT, MN(NONE), 0, 127, 64, "REVERB TIME", 0)
SETROW(0x0552, H_, SET_FMT_INT, MN(NONE), 0, 127, 100, "REVERB RETURN", 0)
SETROW(0x0553, H_, SET_FMT_INT, MN(NONE), 0, 127, 64, "REVERB DAMPING", 0)
SETROW(0x0554, H_, SET_FMT_ENUM, MN(NONE), 0, 1, 0, "REVERB TYPE", "STOCK|RESERVED")   /* 1 reserved (G-11-3) */
/* 0x0561 (the old LIMITER FIX compare row) is retired and reserved, build 36 (project decision of 3 Dec): the corrected -0.5 dBFS
   ceiling is now permanent. */
/* R112 (research/17 question 6): OFF skips the master limiter (step 2 of the output stage). Never saved: every start is ON. */
SETROW(SET_FX_FINAL_LIM, E_ | N_, SET_FMT_ONOFF, MN(EFFECTS), 0, 1, 1, "FINAL LIMITER", 0)   /* PROVISIONAL name */
SETROW(0x0570, E_ | N_, SET_FMT_ONOFF, MN(EFFECTS), 0, 1, 1, "DC BLOCKER", 0)   /* PH name; R112 test switch: not saved */
/* R112 (research/17): ON skips the six effects at once (their own settings stay). Never saved: every start is OFF. */
SETROW(SET_FX_BYPASS, E_ | N_, SET_FMT_ONOFF, MN(EFFECTS), 0, 1, 0, "EFFECTS BYPASS", 0)   /* PROVISIONAL name */
