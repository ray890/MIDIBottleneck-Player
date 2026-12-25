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
/* fmx_rate.h - the sample rate chosen at start-up (portable package only, FMX_RUNTIME_RATE). See fmx_rate.c. */
#ifndef FMX_RATE_H
#define FMX_RATE_H
#include <stdint.h>
/* 0 = ok, -1 = outside 8,000 .. 96,000 Hz. Works out every per-sample value for rate r. */
int      fmx_rate_set(uint32_t r);
/* sets the next block's quantum (g_fmx_q and the ramp steps); returns the block's frame count */
uint32_t fmx_rate_block(void);
/* the frame count of a coming block, nothing changed: 0 = the next block fmx_rate_block() computes, 1 = the one after */
uint32_t fmx_rate_peek(uint32_t ahead);
/* the per-rate tables for rate r, without touching the engine (tests) */
void     fmx_rate_tables(uint32_t r, int32_t *lut, int32_t *adj, int32_t *svf_g, int32_t *ap_a, int32_t *dtone);
#endif
