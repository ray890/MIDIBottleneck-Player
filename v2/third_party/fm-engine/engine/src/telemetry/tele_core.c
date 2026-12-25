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
/* tele_core.c - the counter table and tele_max() (WP-16-1); the writer side of the
   windows (WP-16-3, 16.3). No 64-bit types, no 16-bit arrays (R7). */
#include "telemetry.h"

tele_t g_tele;   /* zero-initialised: valid from the first block */

FMX_RAMDATA const uint8_t tele_max_writer[TELE_MAX_COUNT] = TELE_MAX_WRITER_INIT;   /* read by RAM code (tele_max in the audio interrupt): kept in RAM (review-bridge-rest H1) */

/* The private bank number of each writer; element w is read and written only by writer w. */
static uint8_t s_wbank[TELE_WRITERS];

FMX_RAMCODE void tele_max(uint8_t id, uint32_t v)
{
    if (id < TELE_MAX_FIRST || id >= TELE_MAX_FIRST + TELE_MAX_COUNT)
        return;                       /* not a max word */
    if (v > g_tele.c[id])
        g_tele.c[id] = v;
    {
        const uint8_t k = (uint8_t)(id - TELE_MAX_FIRST);
        const uint8_t w = tele_max_writer[k];
        if (w < TELE_WRITERS) {
            const uint8_t b = s_wbank[w];
            if (v > g_tele.win[b][k])
                g_tele.win[b][k] = v;
        }
    }
}

/* 16.3: a writer that sees win_bank != bank first zeroes its own cells in the new bank,
   then sets bank and its win_ack. MAIN folds the bank it left only after seeing that ack
   (all accesses volatile, in this order). */
FMX_RAMCODE void tele_win_enter(uint8_t writer)
{
    if (writer >= TELE_WRITERS)
        return;
    {
        const uint8_t b = (uint8_t)(g_tele.win_bank & 1u);
        if (b != s_wbank[writer]) {
            for (uint8_t k = 0; k < TELE_MAX_COUNT; k++)
                if (tele_max_writer[k] == writer)
                    g_tele.win[b][k] = 0u;
            s_wbank[writer] = b;
            g_tele.win_ack[writer] = b;
        }
    }
}
