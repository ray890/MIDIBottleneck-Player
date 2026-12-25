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
/* tele_load.c - the "slow synth" test load (WP-16-7, 16.8 aid 2). Runs inside the audio interrupt, so:
   it ends by itself after a counted number of blocks, never needs MAIN, and its loop reads the timer at
   most TELE_LOAD_SPIN_CAP times (the end condition is the block count and the timer only).
   It never touches a speaker-correction setting, CTL_SPK or aout_knob_gain (FR-SPK-0..4). */
#include "telemetry.h"
#include "../core/fmx_config.h"
#include "../hal/hal.h"

#define SET_ID_SLOW_PCT  0x0A00u      /* SET_DIAG_SLOW_PCT */

/* AUDIO's private state; s_ends is written by AUDIO and read by MAIN (one writer). */
static uint32_t s_target;       /* ticks every block is lengthened to */
static uint32_t s_left;         /* blocks still to burn */
static uint32_t s_prev_burn;    /* ticks the previous block was lengthened by */
static volatile uint32_t s_ends;
static uint32_t s_ends_seen;    /* MAIN's */

FMX_RAMCODE void tele_ctl_setting(uint16_t id, uint32_t value)
{
    uint32_t pct, blocks;
    if (id != SET_ID_SLOW_PCT)
        return;
    pct = value & 0xFFu;
    blocks = value >> 8;
    if (pct == 0u || blocks == 0u) {          /* writing 0 stops it within this block */
        s_left = 0u;
        s_target = 0u;
        tele_set(TELE_SLOW_PCT, 0u);
        return;
    }
    if (pct > 100u)
        pct = 100u;
    s_target = pct * AUDIO_BLOCK_TICKS24 / 100u;
    s_left = blocks;
    tele_set(TELE_SLOW_PCT, pct);
}

/* Step 1 of tele_block_end(): lengthen the block to the chosen share of its time. A block that is
   already slower is not lengthened. */
FMX_RAMCODE void tele_load_burn(uint32_t t0)
{
    uint32_t now, b0, spin = 0u;
    if (s_left == 0u) {
        s_prev_burn = 0u;
        return;
    }
    b0 = hal_load_ticks24();
    now = b0;
    while ((uint32_t)(now - t0) < s_target && spin < TELE_LOAD_SPIN_CAP) {
        now = hal_load_ticks24();
        spin++;
    }
    s_prev_burn = now - b0;
    tele_count(TELE_AUDIO_SLOW_BLOCKS, 1u);
    s_left--;
    if (s_left == 0u) {
        tele_set(TELE_SLOW_PCT, 0u);
        s_target = 0u;
        s_ends++;                             /* MAIN sees it through tele_load_ended() */
    }
}

FMX_RAMCODE uint32_t tele_prev_burn_ticks(void) { return s_prev_burn; }

/* ctx: MAIN. The CTL_SETTING value of 16.8: pct | (blocks << 8), blocks = secs * 24,000,000 / AUDIO_BLOCK_TICKS24.
   Seconds are limited to 60 while the percent is above 90. */
uint32_t tele_load_pack(uint8_t pct, uint16_t secs)
{
    uint32_t blocks;
    if (pct == 0u)
        return 0u;
    if (pct > 100u)
        pct = 100u;
    if (secs < 1u)
        secs = 1u;
    if (secs > TELE_LOAD_SECS_MAX)
        secs = (uint16_t)TELE_LOAD_SECS_MAX;
    if (pct > 90u && secs > TELE_LOAD_SECS_HIGH_MAX)
        secs = (uint16_t)TELE_LOAD_SECS_HIGH_MAX;
    /* 24,000,000 / 69,632 = 344 remainder 46,592 (kept in 32 bits: secs * 46,592 < 28 million) */
    blocks = (uint32_t)secs * 344u + (uint32_t)secs * 46592u / AUDIO_BLOCK_TICKS24;
    return (uint32_t)pct | (blocks << 8);
}

/* ctx: MAIN */
int tele_load_ended(void)
{
    const uint32_t e = s_ends;
    if (e == s_ends_seen)
        return 0;
    s_ends_seen = e;
    return 1;
}
