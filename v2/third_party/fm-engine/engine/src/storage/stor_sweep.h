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
/* stor_sweep.h - clears the old firmware's leftovers from our data areas (R205, project decision of 6 Dec 2026).
 *
 * The board came with M-VAVE's FM1 Open, whose data fills sectors of our data areas. Our loaders
 * already reject it (marker and checksum); this sweep erases it so the areas start clean.
 * Once per start, one bounded step per main-loop pass, it visits every sector of the table in
 * stor_sweep.c (STOR_SETTINGS 0..3, STOR_BANKS 0..72, STOR_SESSION 0..1, STOR_USER 0..18) and
 * erases a sector only when it is not blank (0xFF) and does not begin with the marker of the
 * format that sector holds (every loader of ours checks that marker first). A sector of ours, even
 * a torn one or one of a newer format version, keeps its marker and is never erased, so a start
 * with nothing foreign left erases nothing ("first start-up" needs no stored flag).
 * Never visited: STOR_DEVICE (boot journal sectors 1 and 2; sector 0), STOR_USER 19 and 20 (panel calibration), STOR_UPDATE,
 * the identity area and everything below 0x093000.
 * Erases go through stor_erase_request(): deferred, power-gated, refused in safe mode, waiting for
 * silence and STOR_IDLE_MS like any unforced write; at most one is queued at a time, and only while
 * storage has nothing else to do.
 */
#ifndef STOR_SWEEP_H
#define STOR_SWEEP_H
#include "../core/fmx_types.h"

#define STOR_SWEEP_CHUNK 256u   /* bytes read per step while checking a sector for blank */

void     stor_sweep_init(void);    /* ctx: INIT. starts a new pass (the zeroed state at reset is the same) */
void     stor_sweep_task(void);    /* ctx: MAIN. one bounded step (at most one 256-byte and two short reads) */
int      stor_sweep_done(void);    /* ctx: MAIN. 1 = this start's pass has finished */
uint16_t stor_sweep_erased(void);  /* ctx: MAIN. sectors erased in this pass */
uint16_t stor_sweep_failed(void);  /* ctx: MAIN. erases refused or failed in this pass (not retried this start) */
#endif
