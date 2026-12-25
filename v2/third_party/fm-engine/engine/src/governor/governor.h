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
/* governor.h - sheds voices when a block would miss its deadline (section 9.7). */
#ifndef GOVERNOR_H
#define GOVERNOR_H
#include "../core/fmx_types.h"
#include "../voice_pool/vp_idx.h"   /* vp_cnt_t (bigpool b: two bytes in a wide PC pool, one byte on the FM-1) */

typedef struct {
    uint32_t cost_q8;        /* ticks per cost unit per quantum, Q8, smoothed (hybrid step 6; was per voice) */
    uint32_t fixed_ticks;    /* non-voice, non-MIDI time of a block, smoothed      */
    uint32_t calm_blocks;    /* blocks in a row predicted below high_pct           */
    uint32_t shed_total;     /* running total, mirrored to TELE_GOV_SHED           */
    uint32_t pred_ticks;     /* the last block's prediction (for the tests and the status report) */
    uint8_t  enabled;        /* default 1                                          */
    vp_cnt_t cap;            /* governor's own cap, GOV_MIN_VOICES..VOICE_MAX      */
    uint8_t  high_pct;       /* act when the predicted block exceeds this share (GOV_ALONE_PCT at the latest without KEEP AUDIO BLOCK ON TIME); default GOV_HIGH_PCT_DEFAULT */
    uint8_t  late_run;       /* late blocks in a row (T17)                         */
    uint32_t last_cost_q8;   /* the last block's own cost and fixed time, not smoothed (T17: one slow block alone changes nothing) */
    uint32_t last_fixed;
    uint32_t idle_ticks;     /* render time of a block without voices: work that is no voice's cost */
} gov_t;
extern gov_t g_gov;

void gov_block_plan(void);                    /* ctx: AUDIO */
uint32_t gov_block_used(void);                /* ctx: AUDIO. the one measure of block time: load-clock ticks since this block began */
void gov_set_enabled(uint8_t on);             /* ctx: AUDIO. off: the cap is released and overruns are only counted */

/* PROVISIONAL numbers: the blueprint's figures (9.7), not measured. Gate G-09-3 sets the final ones from
 * a stress file on the device. */
#define GOV_HIGH_PCT_DEFAULT 97u   /* PROVISIONAL: default of the gov_t field high_pct (setting 0x0402); 90 until 24 Dec 2026: it took notes that had room */
/* PROVISIONAL [simulator]: the highest share while KEEP AUDIO BLOCK ON TIME is off (or not built). A block can grow after
 * the plan, and then nothing else catches it: at 97 % without it 4 to 165 blocks of a song's first minute were late, at
 * 90 % none or 1 (handover/needless-1224.md). */
#define GOV_ALONE_PCT  90u
#define GOV_LATE_PCT   97u         /* PROVISIONAL: a prediction above this counts as late: held notes may go too, before the block is late */
#define GOV_MIN_VOICES  4u
#define GOV_SILENT_LEVEL  7168u   /* fm_voice_level() value for -48 dB (04-fm-engine.md 4.3 item 8) */
#endif
