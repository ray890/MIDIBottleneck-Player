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
/* rc_tasks.h - the per-pass tasks and shared items of the section-15 handler files (WP-15-5, 15-7, 15-8).
   bridge_task() calls the three tasks once per main-loop pass; each returns at once when it has nothing to do. */
#ifndef RC_TASKS_H
#define RC_TASKS_H
#include "../core/fmx_types.h"

extern uint8_t g_rc_stage[4096];             /* the staging buffer of RC_DATA_* (15.6); 4,096 bytes of RAM (O-15-11) */
int  rc_data_writable(uint8_t region, uint8_t sector);   /* ctx: ANY (pure). 1 only for STOR_BANKS 0..71 and STOR_USER 0..5 (wire regions 2 and 4) */
int  rc_stage_lend(uint8_t on);              /* ctx: MAIN. on = 1: borrow the staging buffer for a self-test (1 = granted, only when no transfer holds it); 0 = give back */
void rc_data_task(void);                  /* ctx: MAIN. time-out of an idle transfer; progress of a queued write */
void rc_test_task(void);                     /* ctx: MAIN. polls the running entry of the test table */
void rc_system_task(void);                   /* ctx: MAIN. the steps of RC_RESTART after its response */
#endif
