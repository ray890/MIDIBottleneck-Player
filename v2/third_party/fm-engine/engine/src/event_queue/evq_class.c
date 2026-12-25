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
/* evq_class.c - event classifier and merge-key table (blueprint 8.3 and 8.5, WP-08-1). Own code.
 * Pure functions, no state, no allocation. */
#include "event_queue.h"

#define N EVQ_MERGE_KEY_NONE
/* Merge list: key 2..15 = controllers 1, 2, 4, 5, 7, 10, 11, 71, 74, 91, 93, 16, 17, 18. */
const uint8_t EVQ_CC_MERGE_KEY[128] = {
    /*   0 */ N, 2, 3, N, 4, 5, N, 6,
    /*   8 */ N, N, 7, 8, N, N, N, N,
    /*  16 */ 13, 14, 15, N, N, N, N, N,
    /*  24 */ N, N, N, N, N, N, N, N,
    /*  32 */ N, N, N, N, N, N, N, N,
    /*  40 */ N, N, N, N, N, N, N, N,
    /*  48 */ N, N, N, N, N, N, N, N,
    /*  56 */ N, N, N, N, N, N, N, N,
    /*  64 */ N, N, N, N, N, N, N, 9,
    /*  72 */ N, N, 10, N, N, N, N, N,
    /*  80 */ N, N, N, N, N, N, N, N,
    /*  88 */ N, N, N, 11, N, 12, N, N,
    /*  96 */ N, N, N, N, N, N, N, N,
    /* 104 */ N, N, N, N, N, N, N, N,
    /* 112 */ N, N, N, N, N, N, N, N,
    /* 120 */ N, N, N, N, N, N, N, N
};
#undef N

/* ctx: ANY */
uint8_t evq_classify(const midi_ev_t *ev)
{
    uint8_t st = ev->status;
    switch (st >> 4) {
    case 0x8: return EVC_RELEASE;
    case 0x9: return ev->data2 == 0 ? EVC_RELEASE : EVC_NOTE_ON;
    case 0xD:
    case 0xE: return EVC_MERGE;
    case 0xB: {
        uint8_t cc = ev->data1;
        if (cc == 0x40 || cc == 0x42) return ev->data2 < 64 ? EVC_RELEASE : EVC_OTHER;
        if (cc == 0x78 || cc == 0x79 || (cc >= 0x7B && cc <= 0x7F)) return EVC_RELEASE;
        if (cc < 128 && EVQ_CC_MERGE_KEY[cc] != EVQ_MERGE_KEY_NONE) return EVC_MERGE;
        return EVC_OTHER;
    }
    default: return EVC_OTHER;   /* An, Cn, system messages, and any byte below 0x80 */
    }
}
