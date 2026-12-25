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
/* rc_test.h - the fixed test table of group 6 (section 15.4, WP-15-7). A test is a constant entry; no test is
   ever added at run time, and none takes an address or data to run (rule B2). Other sections add entries here. */
#ifndef RC_TEST_TABLE_H
#define RC_TEST_TABLE_H
#include "../core/fmx_types.h"

enum { RCT_POLL_RUNNING = 1, RCT_POLL_PASSED = 2, RCT_POLL_FAILED = 3 };
typedef struct {
    uint8_t id;
    int (*start)(uint32_t arg);                                   /* ctx: MAIN. 0 = started, else refused */
    /* ctx: MAIN. once per pass, returns within 1 ms; RCT_POLL_*. Detail bytes go to out[0..*n-1] (cap bytes at most);
       *n is 0 at the first poll and keeps its value between polls; what it holds when the test ends is what RC_TEST_RESULT sends. */
    int (*poll)(uint32_t *value, uint8_t *out, uint8_t cap, uint8_t *n);
} rc_test_t;
extern const rc_test_t rc_tests[];                                /* ends with id 0 */
#endif
