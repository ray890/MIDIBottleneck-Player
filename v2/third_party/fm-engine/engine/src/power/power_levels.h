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
/* power_levels.h - the battery levels, alone in one file (WP-17-7, blueprint 17.8).
 * They are fixed constants of the program, not settings: no menu, MIDI message or bridge command
 * can change them. Only power.c may include this file (checked by tests/unit/power/test_power.c).
 *
 * Raw units are the readings of hal_battery_raw(). Higher = fuller (assumption, G-17-5 confirms).
 * PLACEHOLDER VALUES: the real ones come from the bench discharge run (WP-17-8, gate G-17-5,
 * tools/p0h_levels.py). While PWR_LEVELS_PLACEHOLDER is defined:
 *   - a build that defines FMX_PRODUCT_BUILD stops with an error (below);
 *   - power.c treats the watchdog as off (it measures, but never refuses a write), unless a host
 *     test defines FMX_POWER_TEST_LEVELS. So a device experiment build cannot be locked out of
 *     saving or sound by levels that were guessed.
 * Rules for filling in (17.8): RESET = last logged reading before the hardware reset;
 *   PWR_RAW_CRIT = reading 5 min before RESET; PWR_RAW_NOWRITE = 15 min before;
 *   PWR_RAW_LOW = 30 min before; PWR_RAW_HYST = (PWR_RAW_LOW - PWR_RAW_CRIT) / 10. */
#ifndef POWER_LEVELS_H
#define POWER_LEVELS_H
#include <stdint.h>

#define PWR_LEVELS_PLACEHOLDER 1
#if defined(PWR_LEVELS_PLACEHOLDER) && defined(FMX_PRODUCT_BUILD) && !defined(FMX_BENCH)
#error "power_levels.h still carries PWR_LEVELS_PLACEHOLDER: fill in the measured levels (gate G-17-5) before a product build"
#endif

static const int32_t PWR_RAW_LOW     = 2400;   /* PLACEHOLDER: below this = POWER_LOW, early notice only */
static const int32_t PWR_RAW_NOWRITE = 2300;   /* PLACEHOLDER: below this = POWER_NO_WRITE, one final save */
static const int32_t PWR_RAW_CRIT    = 2200;   /* PLACEHOLDER: below this = POWER_CRITICAL, nothing written */
static const int32_t PWR_RAW_HYST    = 20;     /* PLACEHOLDER: (LOW - CRIT) / 10 */

/* Raw reading at which the battery shows 0 %, 10 %, ... 100 % (11 points, rising). PLACEHOLDER. */
static const int32_t PWR_PCT_RAW[11] = { 2200, 2280, 2360, 2440, 2520, 2600, 2680, 2760, 2840, 2920, 3000 };
#endif
