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
/* power.h - battery watchdog, final save at the low level (section 17.8, WP-17-7).
 * Two decided levels (project decision "Battery levels"): one final save at the low level, nothing
 * written at the critical level (their values are in power_levels.h). POWER_LOW is an early notice only; saving is still allowed there. */
#ifndef POWER_H
#define POWER_H
#include "../core/fmx_types.h"

typedef enum { POWER_UNKNOWN = 0, POWER_OK = 1, POWER_LOW = 2, POWER_NO_WRITE = 3, POWER_CRITICAL = 4 } power_state_t;

/* Notices for the screen, taken once with power_notice_take() (section 13 shows them). */
enum { POWER_NOTICE_NONE = 0, POWER_NOTICE_LOW = 1, POWER_NOTICE_NO_WRITE = 2, POWER_NOTICE_CRITICAL = 3 };

/* 1 = the watchdog acts as designed; 0 = measure and display only, writes always allowed.
   Default 1, except while power_levels.h still holds placeholders (then 0, unless a host test
   defines FMX_POWER_TEST_LEVELS). Set the build switch FMX_POWER_WATCHDOG to override (power.c). */

#define POWER_READ_MS        500u    /* one reading (median of 5 samples) this often */
#define POWER_FINAL_SAVE_MS  3000u   /* the final save gets at most this long */
#define POWER_FILTER_N       8u      /* the filtered value is the mean of the last 8 readings */
#define POWER_WORSE_COUNT    3u      /* readings in a row below a level before the state worsens */
#define POWER_PCT_UNKNOWN    255u
#define POWER_PCT_UNCAL      254u    /* R204: a reading exists, but the percent levels are still placeholders (shown as "--") */

void     power_init(void);                    /* ctx: INIT. 16 readings, decides the first state at once */
void     power_task(void);                    /* ctx: MAIN. */
uint32_t power_battery_mv(void);              /* ctx: MAIN. 0 = unknown (the divider formula is open item O-17-8) */
uint8_t  power_battery_pct(void);             /* ctx: MAIN. 0..100, 255 = unknown, 254 = levels still placeholders */
int      power_state(void);                   /* ctx: ANY. a power_state_t */
int      power_flash_write_allowed(void);     /* ctx: MAIN. 1 = allowed */
uint8_t  power_notice_take(void);             /* ctx: MAIN. a POWER_NOTICE_* once, then NONE */
int32_t  power_raw_filtered(void);            /* ctx: MAIN. for the monitor page; INT32_MIN-like -1 when no reading yet */
#endif
