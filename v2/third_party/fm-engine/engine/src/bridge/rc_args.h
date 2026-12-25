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
/* rc_args.h - the argument reader every section-15 handler uses (WP-15-1). Rule C2: read and check every
   argument first, then act. After the first problem all later reads return 0 and change nothing. */
#ifndef RC_ARGS_H
#define RC_ARGS_H
#include "bridge_int.h"

typedef struct {
    const uint8_t *p, *end;
    uint8_t bad;       /* number (from 1) of the first argument that was out of range, else 0 */
    uint8_t n;         /* arguments read so far */
    uint8_t lenerr;    /* 1 = the arguments were too short */
} rc_args_t;

void     rc_args_init(rc_args_t *a, const bridge_req_t *rq);                       /* ctx: MAIN */
uint32_t rc_u(rc_args_t *a, uint8_t nbytes, uint32_t max);                          /* ctx: MAIN. 0 and an error record when short or above max */
int32_t  rc_s35(rc_args_t *a, int32_t min, int32_t max);                            /* ctx: MAIN. same, signed */
uint16_t rc_raw(rc_args_t *a, uint8_t *dst, uint16_t cap);                          /* ctx: MAIN. all the rest, plain 7-bit bytes; too many is a value error */
uint8_t  rc_part(rc_args_t *a);                                                     /* ctx: MAIN. 0..15 */
uint8_t  rc_args_err(const rc_args_t *a, bridge_rsp_t *rs);                         /* ctx: MAIN. BR_OK, BR_ERR_LENGTH, or BR_ERR_VALUE with the argument number appended */
#endif
