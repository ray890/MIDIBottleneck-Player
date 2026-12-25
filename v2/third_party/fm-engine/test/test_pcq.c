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
/* test_pcq.c - the queue barriers switch and the automatic voice limit's read call (12-11). Every check prints one
 * PASS or FAIL line; exit 0 = all passed. 44,100 Hz, the normal (any-rate) build, PC profile. build.sh builds it
 * twice: with the queue's memory barriers (the default) and with -DFMSYNTH_QUEUE_ONE_THREAD=1 (barriers left out).
 *  q. three renders, each printed as a line "fingerprint-<name> ...": the song (seq.h, generated test data) with
 *     the placement option off and on, and a flood (thousands of controller and note messages in single blocks,
 *     so the queue fills, merges and is applied early). build.sh compares the lines of the two builds: they must
 *     be bit-identical (one thread, so the barriers order nothing).
 *  g. fmsynth_auto_limit(): idle, the full cap (fmsynth_voice_max()), voices allowed = the voice limit, 0 shed,
 *     on; with a slow fake load clock (as test_loadclk.c) and held notes, a lower cap and a shed count that rises,
 *     equal to the engine's own figures (governor/governor.h); setting 0x0401 = 0: off, the full cap again.
 *     With -DFMSYNTH_STAGE_TIMES=1 also: fmsynth_stats_t.voices_shed equals the shed count. Own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fmsynth.h"
#include "seq.h"
#include "core/fmx_config.h"
#include "governor/governor.h"
#define RATE 44100u
#define BLK 128u
#define SET_GOV 0x0401u                              /* settings.h SET_VOICE_GOV */
#define STEP_SLOW (AUDIO_BLOCK_TICKS24 / 4u)         /* as test_loadclk.c: five reads exceed a block's playing time */

static int s_fail;
static void check(int ok, const char *what, const char *detail)
{
    printf("%s: %s%s%s\n", ok ? "PASS" : "FAIL", what, detail ? " " : "", detail ? detail : "");
    if (!ok) s_fail = 1;
}

typedef struct { uint32_t now, step; } fake_clock_t;
static uint32_t fake_now(void *user) { fake_clock_t *c = (fake_clock_t *)user; c->now += c->step; return c->now; }
static fake_clock_t s_clk = { 0xFFFF0000u, 0u };

static int32_t s_buf[BLK * 2];

/* the song from a fresh start, as test_loadclk.c renders it; place: the placement option */
static int song(int place, seq_fp_t *fp)
{
    uint32_t blk, e = 0;
    fp_init(fp);
    if (fmsynth_init(RATE) != 0) return -1;
    fmsynth_set_placement(place);
    for (blk = 0; blk < SEQ_BLOCKS; blk++) {
        for (; e < SEQ_N && g_seq[e].blk <= blk; e++) {
            const seq_ev_t *m = &g_seq[e];
            int q;
            if (m->unsettled) continue;
            q = (m->b[0] == 0xF0u) ? fmsynth_sysex(m->b, m->n, 0u)
                                   : fmsynth_event(m->b[0], m->n > 1u ? m->b[1] : 0u, m->n > 2u ? m->b[2] : 0u, place ? 96u : 0u);
            if (q != 0) return -2;
        }
        fmsynth_render_s32(s_buf, BLK);
        fp_add(fp, s_buf, BLK);
    }
    fmsynth_shutdown();
    return 0;
}

/* a flood: per burst 3,000 messages in one block (controllers that merge, notes on and off), then some blocks */
static int flood(seq_fp_t *fp)
{
    uint32_t burst, i, b;
    fp_init(fp);
    if (fmsynth_init(RATE) != 0) return -1;
    for (burst = 0; burst < 6u; burst++) {
        for (i = 0; i < 3000u; i++) {
            const uint8_t ch = (uint8_t)(i % 16u), k = (uint8_t)(36u + (i * 7u + burst) % 48u);
            int q;
            switch (i % 4u) {
            case 0:  q = fmsynth_event((uint8_t)(0xB0u | ch), 7u, (uint8_t)(i % 128u), 0u); break;
            case 1:  q = fmsynth_event((uint8_t)(0x90u | ch), k, (uint8_t)(1u + i % 127u), 0u); break;
            case 2:  q = fmsynth_event((uint8_t)(0xE0u | ch), (uint8_t)(i % 128u), (uint8_t)(64u + i % 8u), 0u); break;
            default: q = fmsynth_event((uint8_t)(0x80u | ch), k, 64u, 0u); break;
            }
            if (q != 0) return -2;
        }
        for (b = 0; b < 40u; b++) { fmsynth_render_s32(s_buf, BLK); fp_add(fp, s_buf, BLK); }
    }
    fmsynth_shutdown();
    return 0;
}

int main(void)
{
    static seq_fp_t f0, f1, ff;
    fmsynth_auto_limit_t l0, l1, l2, l3;
    fmsynth_stats_t st;
    uint32_t i, shed_mid = 0, cap_min = 0xFFFFFFFFu, rises = 0, prev = 0, match = 1;
    char t[240];
    int r;

#if defined(FMX_EVQ_ONE_THREAD) && FMX_EVQ_ONE_THREAD
    printf("build: queue barriers left out (-DFMSYNTH_QUEUE_ONE_THREAD=1)\n");
#else
    printf("build: queue barriers kept (the default)\n");
#endif
    /* q. renders compared across the two builds by build.sh */
    r = song(0, &f0); fp_print("fingerprint-song", &f0);
    check(r == 0, "q. the song, placement off: rendered", NULL);
    r = song(1, &f1); fp_print("fingerprint-song-placement", &f1);
    check(r == 0, "q. the song, placement on: rendered", NULL);
    r = flood(&ff); fp_print("fingerprint-flood", &ff);
    if (fmsynth_stats(&st) == 0) printf("flood: queue peak %u, applied early %u times\n", st.queue_peak, st.refills);
    check(r == 0 && st.refills > 0u, "q. the flood: rendered, the queue was applied early (refills above 0)", NULL);

    /* g. the read call */
    check(fmsynth_auto_limit(0) == -1, "g. out = 0: -1", NULL);
    fmsynth_set_load_clock(0, 0);
    if (fmsynth_init(RATE) != 0) return 1;
    for (i = 0; i < 24u; i++) (void)fmsynth_event(0x90u, (uint8_t)(40u + i), 100u, 0u);
    for (i = 0; i < 60u; i++) fmsynth_render_s32(s_buf, BLK);
    r = fmsynth_auto_limit(&l0);
    sprintf(t, "(cap %u of %u, allowed %u, shed %u, on %u)", l0.cap, (unsigned)fmsynth_voice_max(), l0.allowed, l0.shed, l0.enabled);
    check(r == 0 && l0.cap == fmsynth_voice_max() && l0.allowed == 32u && l0.shed == 0u && l0.enabled == 1u,
          "g. no load clock, 24 held notes: the full cap, 32 allowed (the default voice limit), nothing shed, on", t);
    fmsynth_shutdown();

    s_clk.step = STEP_SLOW;
    fmsynth_set_load_clock(fake_now, &s_clk);
    if (fmsynth_init(RATE) != 0) return 1;
    for (i = 0; i < 24u; i++) (void)fmsynth_event(0x90u, (uint8_t)(40u + i), 100u, 0u);
    for (i = 0; i < 60u; i++) {
        fmsynth_render_s32(s_buf, BLK);
        if (fmsynth_auto_limit(&l1) != 0) { match = 0; break; }
        if (l1.cap != (uint32_t)g_gov.cap || l1.shed != g_gov.shed_total || l1.allowed > l1.cap) match = 0;
        if (l1.cap < cap_min) cap_min = l1.cap;
        if (l1.shed > prev) rises++;
        prev = l1.shed;
        if (i == 29u) shed_mid = l1.shed;
    }
    sprintf(t, "(lowest cap %u of %u, shed %u after 30 blocks and %u after 60, rose in %u blocks)",
            cap_min, (unsigned)fmsynth_voice_max(), shed_mid, l1.shed, rises);
    check(match && cap_min < fmsynth_voice_max() && l1.shed > 0u && rises >= 2u && l1.enabled == 1u,
          "g. a slow load clock: a lower cap and a rising shed count, equal to the engine's own figures", t);
#if defined(FMSYNTH_STAGE_TIMES) && FMSYNTH_STAGE_TIMES
    r = fmsynth_stats(&st);
    sprintf(t, "(stats.voices_shed %u, shed %u)", st.voices_shed, l1.shed);
    check(r == 0 && st.voices_shed == l1.shed, "g. stage-times build: stats.voices_shed equals the shed count", t);
#endif
    (void)fmsynth_set((uint16_t)SET_GOV, -1, 0);
    for (i = 0; i < 4u; i++) fmsynth_render_s32(s_buf, BLK);
    r = fmsynth_auto_limit(&l2);
    sprintf(t, "(cap %u, on %u, shed %u)", l2.cap, l2.enabled, l2.shed);
    check(r == 0 && l2.enabled == 0u && l2.cap == fmsynth_voice_max() && l2.shed == l1.shed,
          "g. setting 0x0401 = 0: off, the full cap, the shed count kept", t);
    r = fmsynth_reset();
    for (i = 0; i < 2u; i++) fmsynth_render_s32(s_buf, BLK);
    if (r == 0) r = fmsynth_auto_limit(&l3);
    sprintf(t, "(cap %u, shed %u, on %u)", l3.cap, l3.shed, l3.enabled);
    check(r == 0 && l3.shed == 0u && l3.enabled == 1u, "g. after fmsynth_reset: the shed count starts at 0, on again", t);
    fmsynth_shutdown();
    fmsynth_set_load_clock(0, 0);

    printf("%s\n", s_fail ? "RESULT: FAIL" : "RESULT: PASS");
    return s_fail;
}
