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
/* set_tab_spk.inc - group SET_G_SPK (0x07), owners sections 12 (0x0700-0x0703) and 11 (0x0704-0x0707) (12.4.7).
   Menu: the speaker-correction menu (name pending G-13-5, so UI_MENU_SPEAKER). Names are PH (placeholders). */
/* Build 36 (project decision of 3 Dec): the three rows are shown in
   GLO's AUDIO group (they were hidden while the name was open, QUESTION-QUEUE 10; names still PROVISIONAL).
   Question 2 (project decision of 11 Dec): SPEAKER MODE, STRENGTH, OUTPUT and LIMITER are shown on their own page
   inside the Equalizer page (ui_screen.c s_spk_rows), no longer in GLO. Their rows here are unchanged (menu value
   AUDIO kept, so the table and anything built from it stay the same). */
SETROW(SET_SPK_MODE, 0, SET_FMT_ENUM, MN(AUDIO), 0, 2, 0, "SPEAKER MODE", "OFF|MANUAL|AUTO")   /* option words from SPK_MODE_* names; PH */
SETROW(SET_SPK_STRENGTH, 0, SET_FMT_PCT, MN(AUDIO), 0, 100, 50, "SPEAKER STRENGTH", 0)
SETROW(SET_SPK_OUTPUT, 0, SET_FMT_ENUM, MN(AUDIO), 0, 2, 0, "SPEAKER OUTPUT", "DETECT|SPEAKER|HEADPHONES")   /* default 0 is a PH value: by gate G-12-2 */
/* 0x0703 AUTO RATE removed (project decision of 5 Dec 2026): nothing read it; an old saved value of it is
   skipped on load as an unknown id (set_store.c), so no hidden row is needed. */
SETROW(SET_SPK_BASS_FILTER, H_, SET_FMT_ONOFF, MN(NONE), 0, 1, 0, "BASS FILTER", 0)
SETROW(SET_SPK_BASS_FREQ, H_, SET_FMT_HZ, MN(NONE), 200, 400, 300, "BASS FREQUENCY", 0)   /* 200, 250, 300, 350, 400 Hz: the range holds 5 snapped values; set_clamp rounds to them (L3), the owner snaps too */
SETROW(SET_SPK_BASS_SLOPE, H_, SET_FMT_ENUM, MN(NONE), 0, 1, 1, "BASS SLOPE", "12 DB|24 DB")
/* 0x0707/0x0708 (R118): from build 32 no menu rows and never saved. They are the two halves of SPEAKER LIMITER
   (0x070B): the bass limiter (on/off) and the speaker ceiling (R193: OFF / LIMIT / SATURATE), and always follow it
   (set_spk_lim_sync); set_put() of either id changes that half of SPEAKER LIMITER (old remote commands), and
   set_init() maps an old snapshot's entries (set_store.c). */
SETROW(SET_SPK_BASS_LIMIT, H_ | N_, SET_FMT_ONOFF, MN(NONE), 0, 1, 1, "BASS LIMIT", 0)
SETROW(SET_SPK_CEILING, H_ | N_, SET_FMT_ENUM, MN(NONE), 0, 2, 1, "SPEAKER CEILING", "OFF|LIMIT|SATURATE")
/* Build 32 DEVICE TEST rows (GLO's DEVICE TEST group; PROVISIONAL names): never saved, so every switch-on starts at the
   safe default. Speaker path only (never headphones, never the computer copy). Menu DIAGNOSTICS so GLO may list them. */
SETROW(SET_SPK_TEST, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 20, 0, "CORRECTION TEST", "OFF|5%|10%|15%|20%|25%|30%|35%|40%|45%|50%|55%|60%|65%|70%|75%|80%|85%|90%|95%|100%")
SETROW(SET_SPK_GAIN_OFS, N_, SET_FMT_DB, MN(DIAGNOSTICS), -24, 12, 0, "EQ GAIN OFFSET", 0)   /* -24..+12 dB (2 Dec, 10:05 PM decision) */
/* SPEAKER LIMITER (project decision of 2 Dec; R193, 4 Dec: six modes in the user's order; PROVISIONAL name
   and words): saved, GLO's AUDIO group. Bass limiter = odd values; speaker ceiling: 0/1 off, 2/3 SATURATE, 4/5 LIMIT
   (settings.c set_spk_lim_sync). 5 = MULTI-BAND (the default). Snapshots before version 3 stored the four-mode
   numbers: 2 FULL RANGE and 3 MULTI-BAND load as 4 and 5 (set_store.c). Mode 3 is shown as "BASS LIM+SAT" (user,
   4 Dec 2026: "BASS LIM+SAT"), as "BASS LIMIT + SATURATE" did not fit the menu's 12-character value field. */
SETROW(SET_SPK_LIMITER, 0, SET_FMT_ENUM, MN(AUDIO), 0, 5, 5, "SPEAKER LIMITER", "OFF|BASS ONLY|SATURATE|BASS LIM+SAT|FULL RANGE|MULTI-BAND")
/* Build 33 DEVICE TEST rows (R174: "make the multi-band limiter configurable as experimental settings"; research/33
   section 4; PROVISIONAL names): never saved, so every switch-on starts at research/32 option (a). Values are indices
   (spk_bass.h BL_DEF_*); speaker path only. Full words since 24 Dec 2026 (user, R94), PROVISIONAL; at most 16
   characters, so three of them stand without LIMITER. */
SETROW(SET_SPK_LIM_SPLIT, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 26, 16, "LIMITER SPLIT", "100 HZ|110 HZ|120 HZ|130 HZ|140 HZ|150 HZ|160 HZ|170 HZ|180 HZ|190 HZ|200 HZ|250 HZ|300 HZ|350 HZ|400 HZ|450 HZ|500 HZ|550 HZ|600 HZ|650 HZ|700 HZ|750 HZ|800 HZ|850 HZ|900 HZ|950 HZ|1000 HZ")
SETROW(SET_SPK_LIM_SLOPE, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 1, 1, "LIMITER SLOPE", "GENTLE|STEEP")
SETROW(SET_SPK_LIM_LOOK, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 10, 6, "LOOK-AHEAD", "OFF|0.5 MS|1.0 MS|1.5 MS|2.0 MS|2.5 MS|3.0 MS|3.5 MS|4.0 MS|4.5 MS|5.0 MS")
SETROW(SET_SPK_LIM_ATTACK, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 18, 9, "LIMITER ATTACK", "0.1 MS|0.2 MS|0.3 MS|0.4 MS|0.5 MS|0.6 MS|0.7 MS|0.8 MS|0.9 MS|1.0 MS|2 MS|3 MS|4 MS|5 MS|6 MS|7 MS|8 MS|9 MS|10 MS")
SETROW(SET_SPK_LIM_CLIP, N_, SET_FMT_ONOFF, MN(DIAGNOSTICS), 0, 1, 1, "SAFETY CLIP", 0)
SETROW(SET_SPK_LIM_HOLD, N_, SET_FMT_MS, MN(DIAGNOSTICS), 0, 50, 23, "LIMITER HOLD", 0)
SETROW(SET_SPK_LIM_RELEASE, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 49, 8, "LIMITER RELEASE", "10 MS|20 MS|30 MS|40 MS|50 MS|60 MS|70 MS|80 MS|90 MS|100 MS|110 MS|120 MS|130 MS|140 MS|150 MS|160 MS|170 MS|180 MS|190 MS|200 MS|210 MS|220 MS|230 MS|240 MS|250 MS|260 MS|270 MS|280 MS|290 MS|300 MS|310 MS|320 MS|330 MS|340 MS|350 MS|360 MS|370 MS|380 MS|390 MS|400 MS|410 MS|420 MS|430 MS|440 MS|450 MS|460 MS|470 MS|480 MS|490 MS|500 MS")
SETROW(SET_SPK_LIM_BASS_OFS, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 18, 12, "BASS LEVEL", "-6.0 DB|-5.5 DB|-5.0 DB|-4.5 DB|-4.0 DB|-3.5 DB|-3.0 DB|-2.5 DB|-2.0 DB|-1.5 DB|-1.0 DB|-0.5 DB|0.0 DB|+0.5 DB|+1.0 DB|+1.5 DB|+2.0 DB|+2.5 DB|+3.0 DB")
/* TONE FOLLOW TIME (project decision of 5 Dec 2026; PH name): how fast
   the speaker correction's tone follows the volume knob (and a strength change). Never saved. Values are indices of
   spk_corr.c s_slew_tab (ceiling step per tick, cB): 150, 60, 30, 15, 8, 4, 2. The labels are the time of a full 0 to
   100 % glide with the built-in curve (654 cB, a tick = 8 blocks = 23.2 ms), rounded. Default 2 = 30 cB = 0.5 s =
   spk_corr.c SPK_SLEW_CB (project decision of 6 Dec 2026; was 3 = 1 s).
   FR-SPK: only the glide time changes, not where the correction ends up. */
SETROW(SET_SPK_TONE_FOLLOW, N_, SET_FMT_ENUM, MN(DIAGNOSTICS), 0, 6, 2, "TONE FOLLOW TIME", "0.1 S|0.25 S|0.5 S|1 S|2 S|4 S|8 S")
