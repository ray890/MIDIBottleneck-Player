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
/* aout_gap.h - what is played when an audio block comes late (T10, 24 Dec 2026; board patch 0003, app.h APP_AUDIO_GAP).
 * The audio hardware plays two halves of a buffer in turn. A block is rendered beside that buffer and handed over whole
 * (aout_gap_commit). When a block is about to miss its half, the timer interrupt (aout_gap_tick) writes a smooth
 * continuation of the sound now playing into it (its mirror image); the late block then follows in the next half,
 * blended in from that continuation. A longer gap fades to silence. In time: the block is copied unchanged.
 * It works on the finished sound: the same with the speaker, headphones, and the correction on or off. */
#ifndef AOUT_GAP_H
#define AOUT_GAP_H
#include <stdint.h>

#define AOUT_GAP_FRAMES 128u                  /* frames per half (the board's HALF_FRAMES; app.h APP_AUDIO_GAP) */

/* ctx: PUMP (timer interrupt, about every 0.1 ms, may nest inside the render) and the commit below.
   abuf: both halves (left, right pairs); free_half: the half not playing; now: a free-running count (may wrap);
   per_half: counts per half, at most 2^27; early: how many counts before the half's end the continuation is written.
   Returns 1 when it wrote one: at most once a half, one pass over 128 frames. */
int  aout_gap_tick(int32_t *abuf, uint32_t free_half, uint32_t now, uint32_t per_half, uint32_t early);
/* ctx: AUDIO, interrupts off. Hands a rendered block to the free half; returns 1 when it had to blend. */
int  aout_gap_commit(int32_t *abuf, const int32_t *block, uint32_t free_half, uint32_t now, uint32_t per_half);
void aout_gap_init(void);                     /* ctx: INIT (tests) */

#endif /* AOUT_GAP_H */
