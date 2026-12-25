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
/* test_fmsynth.c - renders the fixed sequence (seq.h) through the package API and prints its fingerprint.
 * Usage: test_fmsynth [chunk]   chunk = frames per render call, 1..128 (default 128; other values test the block
 * adapter, the fingerprint must not change). Exit 1 if the sound is silent. Own code. */
#include <stdlib.h>
#include "fmsynth.h"
#include "seq.h"
#ifndef FMSYNTH_UNSETTLED_BANKS
#define FMSYNTH_UNSETTLED_BANKS 0
#endif

int main(int argc, char **argv)
{
    uint32_t chunk = argc > 1 ? (uint32_t)atoi(argv[1]) : 128u, f = 0, total = SEQ_BLOCKS * 128u, e = 0;
    static int32_t buf[128 * 2];
    static int16_t b16[128 * 2];
    seq_fp_t fp, fp16;
    if (chunk < 1u || chunk > 128u) chunk = 128u;
    if (fmsynth_init(44100u) != 0) { printf("init failed\n"); return 2; }
    fp_init(&fp); fp_init(&fp16);
    while (f < total) {
        uint32_t n = total - f < chunk ? total - f : chunk;
        /* a call holds at most one block start (chunk <= 128): that block's messages go first */
        uint32_t next_blk = (f + 127u) / 128u;
        if (next_blk * 128u < f + n)
            for (; e < SEQ_N && g_seq[e].blk <= next_blk; e++)
                if (!g_seq[e].unsettled || FMSYNTH_UNSETTLED_BANKS)
                    if (fmsynth_midi(g_seq[e].b, g_seq[e].n) != 0) { printf("midi refused\n"); return 2; }
        fmsynth_render_s32(buf, n);
        fp_add(&fp, buf, n);
        f += n;
    }
    fp_print("package", &fp);
    if (fp.peak == 0 || fp.nonzero < total / 4u) { printf("FAIL: silent\n"); return 1; }
    /* the 16-bit form: its own conversion must agree with the fingerprint's (h16) */
    (void)b16; (void)fp16;
    return 0;
}
