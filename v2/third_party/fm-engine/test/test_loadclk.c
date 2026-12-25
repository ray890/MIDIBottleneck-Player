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
/* test_loadclk.c - checks the load clock of the PC profile (fmsynth_set_load_clock, 12-10). Every check prints one
 * PASS or FAIL line; exit 0 = all passed. Built at 44,100 Hz with the normal (any-rate) build, PC profile.
 * The load clock here is a counter that moves a chosen number of 24 MHz ticks at every read (the engine reads it
 * several times per block), so a big step is a slow computer and a small step a fast one. Checks:
 *  a. no load clock: the governor's prediction stays 0 in every block, it never acts, and the song's fingerprint
 *     is printed on the line "fingerprint ..." (build.sh compares it with test_fmsynth's);
 *  b. a slow load clock (every block over its playing time): the governor acts: its voice cap falls, held notes
 *     are faded out; without the clock the same notes all stay;
 *  c. a fast load clock: the governor sees times above 0 but never acts; the song is bit-identical to a.;
 *  d. a slow load clock with the automatic voice limit off (setting 0x0401 = 0): the song is bit-identical to the
 *     run without a clock (message timing never reads the load clock); also with the placement option on;
 *  e. the clock removed again (fn = 0) after a slow run: the song is bit-identical to a.;
 *  f. a slow load clock with the automatic voice limit on, the song: the governor acts (informational numbers).
 * The song is seq.h (generated test data). Reads the engine's governor state (governor/governor.h). Own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fmsynth.h"
#include "seq.h"
#include "core/fmx_config.h"
#include "governor/governor.h"
#ifndef FMSYNTH_UNSETTLED_BANKS
#define FMSYNTH_UNSETTLED_BANKS 0
#endif
#define RATE 44100u
#define BLK 128u                                     /* frames per engine block at 44,100 Hz */
#define SET_GOV 0x0401u                              /* settings.h SET_VOICE_GOV */
#define STEP_FAST 8u                                 /* ticks per read: a block of some tens of reads stays far below 60 % */
#define STEP_SLOW (AUDIO_BLOCK_TICKS24 / 4u)         /* five reads already exceed a block's playing time */

static int s_fail;
static void check(int ok, const char *what, const char *detail)
{
    printf("%s: %s%s%s\n", ok ? "PASS" : "FAIL", what, detail ? " " : "", detail ? detail : "");
    if (!ok) s_fail = 1;
}

typedef struct { uint32_t now, step, reads; } fake_clock_t;
static uint32_t fake_now(void *user)
{
    fake_clock_t *c = (fake_clock_t *)user;
    c->reads++;
    c->now += c->step;
    return c->now;
}
static fake_clock_t s_clk = { 0xFFFF0000u, 0u, 0u };   /* starts just below the 32-bit wrap: the wrap is crossed early */

typedef struct { uint32_t pred_max, shed, actions_seen, cap_min, reads; seq_fp_t fp; } res_t;
static void watch(res_t *r)
{
    if (g_gov.pred_ticks > r->pred_max) r->pred_max = g_gov.pred_ticks;
    if ((uint32_t)g_gov.cap < r->cap_min) r->cap_min = (uint32_t)g_gov.cap;
    r->shed = g_gov.shed_total;
}

/* one run of the song from a fresh start, as test_fmsynth does it (128-frame calls, each message at its block).
   step: 0 = no load clock, else the fake clock with that step. gov: the setting 0x0401. place: the placement option. */
static int song(uint32_t step, int gov, int place, res_t *r)
{
    static int32_t buf[BLK * 2];
    uint32_t blk, e = 0;
    memset(r, 0, sizeof *r); r->cap_min = 0xFFFFFFFFu;
    fp_init(&r->fp);
    s_clk.step = step; s_clk.reads = 0u;
    fmsynth_set_load_clock(step ? fake_now : 0, &s_clk);
    if (fmsynth_init(RATE) != 0) return -1;
    fmsynth_set_placement(place);
    if (fmsynth_set((uint16_t)SET_GOV, -1, gov) != 0) return -4;
    for (blk = 0; blk < SEQ_BLOCKS; blk++) {
        for (; e < SEQ_N && g_seq[e].blk <= blk; e++) {
            if (g_seq[e].unsettled && !FMSYNTH_UNSETTLED_BANKS) continue;
            if (place) {
                const seq_ev_t *m = &g_seq[e];
                int q = (m->b[0] == 0xF0u) ? fmsynth_sysex(m->b, m->n, 0u)
                                           : fmsynth_event(m->b[0], m->n > 1u ? m->b[1] : 0u, m->n > 2u ? m->b[2] : 0u, 0u);
                if (q != 0) return -2;
            } else if (fmsynth_midi(g_seq[e].b, g_seq[e].n) != 0) return -2;
        }
        fmsynth_render_s32(buf, BLK);
        fp_add(&r->fp, buf, BLK);
        watch(r);
    }
    r->reads = s_clk.reads;
    fmsynth_shutdown();
    fmsynth_set_load_clock(0, 0);
    return 0;
}
static int same(const seq_fp_t *a, const seq_fp_t *b) { return a->h32 == b->h32 && a->h16 == b->h16 && a->frames == b->frames; }

/* b.: n held notes, then blocks rendered; returns the voices sounding at the end */
static int held(uint32_t step, uint32_t notes, uint32_t blocks, res_t *r, uint32_t *voices)
{
    static int32_t buf[BLK * 2];
    fmsynth_stats_t st;
    uint32_t i;
    memset(r, 0, sizeof *r); r->cap_min = 0xFFFFFFFFu;
    s_clk.step = step; s_clk.reads = 0u;
    fmsynth_set_load_clock(step ? fake_now : 0, &s_clk);
    if (fmsynth_init(RATE) != 0) return -1;
    for (i = 0; i < notes; i++) if (fmsynth_event(0x90u, (uint8_t)(40u + i), 100u, 0u) != 0) return -2;
    for (i = 0; i < blocks; i++) { fmsynth_render_s32(buf, BLK); watch(r); }
    if (fmsynth_stats(&st) != 0) return -3;
    *voices = st.voices;
    r->reads = s_clk.reads;
    fmsynth_shutdown();
    fmsynth_set_load_clock(0, 0);
    return 0;
}

int main(void)
{
    static res_t a, b0, b1, c, d0, d1, dp0, dp1, e, f;
    const uint32_t high = AUDIO_BLOCK_TICKS24 * 90u / 100u, notes = 24u;
    uint32_t v0 = 0, v1 = 0;
    char t[240];
    int r;

    r = song(0u, 1, 0, &a);
    fp_print("fingerprint", &a.fp);
    sprintf(t, "(run %d, largest prediction %u ticks, voices shed %u, lowest cap %u of %u)", r, a.pred_max, a.shed, a.cap_min, (unsigned)VOICE_MAX);
    check(r == 0 && a.pred_max == 0u && a.shed == 0u && a.cap_min == (uint32_t)VOICE_MAX,
          "a. no load clock: the prediction is 0 in every block and the governor never acts", t);

    r = held(0u, notes, 60u, &b0, &v0);
    sprintf(t, "(run %d, %u of %u notes sounding, voices shed %u, lowest cap %u)", r, v0, notes, b0.shed, b0.cap_min);
    check(r == 0 && v0 == notes && b0.shed == 0u && b0.cap_min == (uint32_t)VOICE_MAX,
          "b. held notes, no load clock: all stay, the governor does not act", t);
    r = held(STEP_SLOW, notes, 60u, &b1, &v1);
    sprintf(t, "(run %d, %u of %u notes sounding, voices shed %u, lowest cap %u of %u, largest prediction %u ticks = %u %% of a block)",
            r, v1, notes, b1.shed, b1.cap_min, (unsigned)VOICE_MAX, b1.pred_max, b1.pred_max / (AUDIO_BLOCK_TICKS24 / 100u));
    check(r == 0 && b1.shed > 0u && b1.cap_min < (uint32_t)VOICE_MAX && v1 < notes && b1.pred_max > high,
          "b. held notes, a slow load clock: the governor acts (voices shed, the voice cap falls)", t);

    r = song(STEP_FAST, 1, 0, &c);
    sprintf(t, "(run %d, largest prediction %u ticks = %u.%u %% of a block, voices shed %u, lowest cap %u, %u clock reads = %u per block)",
            r, c.pred_max, c.pred_max * 100u / AUDIO_BLOCK_TICKS24, (c.pred_max * 1000u / AUDIO_BLOCK_TICKS24) % 10u,
            c.shed, c.cap_min, c.reads, c.reads / SEQ_BLOCKS);
    check(r == 0 && c.pred_max > 0u && c.pred_max < AUDIO_BLOCK_TICKS24 * 60u / 100u && c.shed == 0u && (c.cap_min == (uint32_t)VOICE_MAX || c.cap_min >= 4096u),   /* local change: since 24 Dec the cap is "as many as fit", which can lie below a pool of 65,535 */
          "c. a fast load clock: the governor sees the time but never acts", t);
    check(same(&c.fp, &a.fp), "c. a fast load clock: the song is bit-identical to no load clock", NULL);

    r = song(0u, 0, 0, &d0);
    check(r == 0 && same(&d0.fp, &a.fp), "d. automatic voice limit off, no load clock: the song is unchanged", NULL);
    r = song(STEP_SLOW, 0, 0, &d1);
    sprintf(t, "(run %d, largest prediction %u %% of a block, voices shed %u, lowest cap %u)", r, d1.pred_max / (AUDIO_BLOCK_TICKS24 / 100u), d1.shed, d1.cap_min);
    check(r == 0 && d1.pred_max > high && d1.shed == 0u && same(&d1.fp, &d0.fp),
          "d. a slow load clock, automatic voice limit off: nothing shed, the song is bit-identical", t);
    r = song(0u, 0, 1, &dp0);
    if (r == 0) r = song(STEP_SLOW, 0, 1, &dp1);
    check(r == 0 && dp1.pred_max > high && dp1.shed == 0u && same(&dp1.fp, &dp0.fp),
          "d. the same with the placement option on: bit-identical", NULL);

    r = song(0u, 1, 0, &e);
    check(r == 0 && same(&e.fp, &a.fp) && e.pred_max == 0u && e.shed == 0u,
          "e. the load clock removed after slow runs: bit-identical to a., prediction 0 again", NULL);

    r = song(STEP_SLOW, 1, 0, &f);
    sprintf(t, "(run %d, voices shed %u, lowest cap %u of %u, sound %s)", r, f.shed, f.cap_min, (unsigned)VOICE_MAX,
            same(&f.fp, &a.fp) ? "unchanged" : "changed");
    check(r == 0 && f.shed > 0u && f.cap_min < (uint32_t)VOICE_MAX && !same(&f.fp, &a.fp),
          "f. the song, a slow load clock, automatic voice limit on: the governor acts and the sound changes", t);

    printf("%s\n", s_fail ? "RESULT: FAIL" : "RESULT: PASS");
    return s_fail;
}
