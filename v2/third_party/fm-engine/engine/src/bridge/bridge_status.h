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
/* bridge_status.h - the MBFM status report (section 14.8, WP-14-6): one member per field, in order. */
#ifndef BRIDGE_STATUS_H
#define BRIDGE_STATUS_H
#include "bridge.h"

/* Field 0 (kind) is always 0 and field 1 (seq) is kept by the bridge per transport; the rest are here, in the
   order of 14.8. The figures come from tele_snapshot() (section 16), which fills this structure. */
typedef struct {
    uint32_t queue_depth, queue_limit, queue_peak;                    /* 4-6, u21 */
    uint32_t dropped_note_on, dropped_release, dropped_other;         /* 7-9, u35 */
    uint32_t voices_stolen;                                           /* 12, u35 */
    uint32_t slow_blocks;                                             /* 13, u28 */
    uint32_t handled_messages;                                        /* 16, u35 */
    uint32_t accepted, blocked_ms, refused, late;                     /* 18-21, u35 */
    uint32_t max_late_tenth_ms;                                       /* 22, u21 */
    uint32_t wait_limit_ms;                                           /* 24, u28 */
    uint32_t sysex_damaged;                                           /* 27, u28 */
    uint16_t boot_id;                                                 /* 3, u14 */
    uint16_t voices, voice_limit;                                     /* 10-11, u14 */
    uint16_t render_peak_tenth_pct, render_worst_tenth_pct;           /* 14-15, u14 */
    uint16_t cpu_tenth_pct, render_avg_tenth_pct, voice_peak;         /* 17, 23, 26, u14 */
    uint8_t  flags;                                                   /* 2, u7: bits of 14.8 */
    uint8_t  full_mode;                                               /* 25, u7 */
    uint8_t  test_load_pct;                                           /* 28, u7 */
} bridge_status_t;

#define BRIDGE_STATUS_BODY  90u     /* kind .. testLoadPct */
#define BRIDGE_STATUS_FRAME 99u     /* 7 header + body + check + F7 */

uint8_t  bridge_status_wanted(void);                       /* ctx: MAIN. bit n = a report is due on transport n (BR_T_*); 0 = none */
void     bridge_status_emit(uint8_t tr, const bridge_status_t *st);   /* ctx: MAIN. sends to transport tr (BR_T_*) if it is due, if changed or idle time passed and the frame fits */
uint32_t bridge_status_skipped(void);                      /* ctx: MAIN. reports left out for lack of room */

/* Subscriptions (used by BR_CMD_SUBSCRIBE and the events). lease_s 0 = until power-off. */
void     br_sub_set(uint8_t tr, uint8_t status_on, uint32_t event_mask, uint32_t lease_s);   /* ctx: MAIN */
void     br_sub_now(uint8_t tr);                           /* ctx: MAIN. one report is due on this transport (STATUS_NOW) */
uint32_t br_sub_event_mask(uint8_t tr);                    /* ctx: MAIN. mask in force now (0 when the lease has ended) */
void     br_sub_intervals(uint8_t tr, uint16_t *fast_ms, uint16_t *idle_ms);   /* ctx: MAIN. in force for this transport */
void     br_sub_init(void);                                /* ctx: INIT */
uint16_t br_status_encode(uint8_t *body, uint8_t seq, const bridge_status_t *st);   /* ctx: MAIN. body starts at kind; returns BRIDGE_STATUS_BODY */
#endif
