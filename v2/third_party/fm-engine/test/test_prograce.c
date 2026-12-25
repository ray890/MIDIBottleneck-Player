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
/* test_prograce.c - N29: program changes in quick succession through the package API. The part must end on the
 * newest voice, the settings must show it, and the engine must stop asking for voices (the old code went on
 * alternating between the two for ever). Every check prints one PASS or FAIL line; exit 0 = all passed. Own code. */
#include <stdio.h>
#include "fmsynth.h"
#include "parts/parts.h"
#include "settings/settings.h"
#define BLK 128u

static int s_fail;
static void check(int ok, const char *what, int n)
{
    printf("%s: %s (gap %d)\n", ok ? "PASS" : "FAIL", what, n);
    if (!ok) s_fail = 1;
}
static void blocks(int n)
{
    static int32_t b[BLK * 2u];
    while (n-- > 0) fmsynth_render_s32(b, BLK);
}
static void midi(uint8_t st, uint8_t a, uint8_t v)
{
    uint8_t m[3];
    m[0] = st; m[1] = a; m[2] = v;
    if (fmsynth_midi(m, (st & 0xF0u) == 0xC0u ? 2u : 3u) != 0) { printf("FAIL: midi refused\n"); s_fail = 1; }
}
static int ends_on(uint8_t p, int bank, int prog)
{
    uint32_t w;
    blocks(60);
    w = g_part_prog_req[p];
    blocks(60);
    return g_part_prog_req[p] == w && (int)PART_REQ_BANK5(w) == bank && (int)PART_REQ_PROG(w) == prog
        && part_get(p)->prog == prog && set_get_p(SET_PART_BANK, p) == bank && set_get_p(SET_PART_PROGRAM, p) == prog;
}

int main(void)
{
    int g;
    if (fmsynth_init(44100u) != 0) { printf("FAIL: init\n"); return 2; }
    blocks(20);
    for (g = 0; g <= 5; g++) {
        midi(0xC0u, 3u, 0u); blocks(g); midi(0xC0u, 9u, 0u);
        check(ends_on(0u, 0, 9), "two program changes end on the second", g);
        midi(0xC0u, 4u, 0u); blocks(g); midi(0xB0u, 0u, 1u); midi(0xB0u, 32u, 5u); midi(0xC0u, 7u, 0u);
        check(ends_on(0u, 13, 7), "a bank select between", g);
        midi(0xC0u, 5u, 0u); blocks(g); midi(0xB0u, 0u, 0u); midi(0xB0u, 32u, 0u); midi(0xC0u, 2u, 0u);
        check(ends_on(0u, 0, 2), "back to the first bank", g);
        midi(0xC1u, 20u, 0u); midi(0xC5u, 21u, 0u); midi(0xCFu, 22u, 0u); blocks(g);
        midi(0xC1u, 30u, 0u); midi(0xC5u, 31u, 0u); midi(0xCFu, 32u, 0u);
        check(ends_on(1u, 0, 30) && ends_on(5u, 0, 31) && ends_on(15u, 0, 32), "three channels", g);
        midi(0xC0u, 6u, 0u); blocks(1);
        (void)set_put_p(SET_PART_BANK, 0u, 13); (void)set_put_p(SET_PART_PROGRAM, 0u, 40);
        check(ends_on(0u, 13, 40), "a settings change after a program change is kept whole", g);
        (void)set_put_p(SET_PART_BANK, 0u, 13); (void)set_put_p(SET_PART_PROGRAM, 0u, 42);
        midi(0xC0u, 8u, 0u);                              /* same block: the block takes commands first, then MIDI */
        check(ends_on(0u, 0, 8), "in one block the program change is the newer one", g);
        (void)set_put_p(SET_PART_BANK, 0u, 0); (void)set_put_p(SET_PART_PROGRAM, 0u, 41);
        blocks(g + 2); midi(0xC0u, 10u, 0u);
        check(ends_on(0u, 0, 10), "a later program change wins over a settings change", g);
    }
    return s_fail;
}
