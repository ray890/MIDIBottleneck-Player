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
/* test_reset.c - a restart leaves nothing of the cases rendered before it (11 Dec 2026, handover/reset-1211.md).
 * A player that keeps one engine for many renders (fmsynth_reset, or fmsynth_shutdown + fmsynth_init, between them)
 * must get the same sound for a case whatever it rendered before. The song is seq.h (generated test data) at the
 * default settings, case A. Each other case changes settings (GM SOUNDS, part count, part banks, GM drum stereo, voice
 * limit) and renders the song with a few extra notes; then case A again, after fmsynth_reset and after shutdown + init,
 * at 44,100 and at 48,000 Hz. Every A must equal the fresh A of its rate. Every check prints one PASS or FAIL line;
 * exit 0 = all passed. Built with the PC profile and the normal (any-rate) build. Own code. */
#include <stdlib.h>
#include <string.h>
#include "fmsynth.h"
#include "seq.h"
#ifndef FMSYNTH_UNSETTLED_BANKS
#define FMSYNTH_UNSETTLED_BANKS 0
#endif
#define MAXCHUNK 256u

static int s_fail;
static void check(int ok, const char *what, const char *detail)
{
    printf("%s: %s%s%s\n", ok ? "PASS" : "FAIL", what, detail ? " " : "", detail ? detail : "");
    if (!ok) s_fail = 1;
}
static int send(const seq_ev_t *e, uint32_t offset)
{
    if (e->b[0] == 0xF0u) return fmsynth_sysex(e->b, e->n, offset);
    return fmsynth_event(e->b[0], e->n > 1u ? e->b[1] : 0u, e->n > 2u ? e->b[2] : 0u, offset);
}
static int wanted(const seq_ev_t *e) { return !e->unsettled || FMSYNTH_UNSETTLED_BANKS; }

/* settings ids (firmware/src/settings/settings.h) */
#define ID_PART_COUNT   0x0200u
#define ID_PART_BANK    0x0211u
#define ID_GM_MODE      0x0C00u
#define ID_GM_BANK      0x0C04u
#define ID_GM_DRUMST    0x0C05u

typedef struct { const char *name; int gm_bank, part_count, part_bank, drum_stereo, gm_mode; uint32_t vlimit; } case_t;
static const case_t s_cases[] = {
    { "gm-sounds-2",     2, -1, -1, -1, -1, 0 },
    { "gm-sounds-1",     1, -1, -1, -1, -1, 0 },
    { "gm-sounds-3",     3, -1, -1, -1, -1, 0 },
    { "part-count-4",   -1,  4, -1, -1, -1, 0 },
    { "part-banks-2",   -1, -1,  2, -1, -1, 0 },
    { "part-banks-4",   -1, -1,  4, -1, -1, 0 },
    { "drum-stereo-off",-1, -1, -1,  0, -1, 0 },
    { "gm-mode-on",     -1, -1, -1, -1,  1, 0 },
    { "voice-limit-8",  -1, -1, -1, -1, -1, 8 },
};
#define NCASES (sizeof s_cases / sizeof s_cases[0])

/* the song in calls of 100 frames with placement on; *c = NULL is case A (no settings, no extra notes).
   reopen: 0 = fmsynth_init (fresh or after shutdown), 1 = fmsynth_reset (the engine must be running). */
static int song(uint32_t rate, const case_t *c, int reopen, seq_fp_t *fp)
{
    static int32_t buf[MAXCHUNK * 2];
    const uint32_t blk = rate == 48000u ? 0u : 128u;   /* events on their block at 44,100 Hz; by time at 48,000 Hz */
    const uint32_t total = (uint32_t)((uint64_t)SEQ_BLOCKS * 128u * rate / 44100u);
    uint32_t f = 0, e = 0;
    int p;
    fp_init(fp);
    if (reopen ? fmsynth_reset() != 0 : fmsynth_init(rate) != 0) return -1;
    fmsynth_set_placement(1);
    if (c) {
        if (c->gm_mode >= 0) (void)fmsynth_set(ID_GM_MODE, -1, c->gm_mode);
        if (c->gm_bank >= 0) (void)fmsynth_set(ID_GM_BANK, -1, c->gm_bank);
        if (c->part_count >= 0) (void)fmsynth_set(ID_PART_COUNT, -1, c->part_count);
        if (c->drum_stereo >= 0) (void)fmsynth_set(ID_GM_DRUMST, -1, c->drum_stereo);
        if (c->part_bank >= 0) for (p = 0; p < 16; p++) (void)fmsynth_set(ID_PART_BANK, p, c->part_bank);
        if (c->vlimit) (void)fmsynth_set_voice_limit(c->vlimit);
    }
    while (f < total) {
        const uint32_t n = total - f < 100u ? total - f : 100u;
        for (; e < SEQ_N; e++) {
            const uint32_t at = blk ? g_seq[e].blk * blk : (uint32_t)((uint64_t)g_seq[e].blk * 128u * rate / 44100u);
            if (at >= f + n) break;
            if (wanted(&g_seq[e]) && send(&g_seq[e], at - f) != 0) return -2;
        }
        if (c && f == 0u)                                  /* extra notes on every channel, drums included, held a while */
            for (p = 0; p < 16; p++) {
                (void)fmsynth_event((uint8_t)(0xC0u | p), (uint8_t)(p * 7 + 3), 0u, 0u);
                (void)fmsynth_event((uint8_t)(0x90u | p), (uint8_t)(40 + p * 2), 100u, 10u);
                (void)fmsynth_event((uint8_t)(0xB0u | p), 1u, 90u, 20u);
            }
        fmsynth_render_s32(buf, n);
        fp_add(fp, buf, n);
        f += n;
    }
    return 0;
}

static int same(const seq_fp_t *a, const seq_fp_t *b) { return a->h32 == b->h32 && a->h16 == b->h16 && a->frames == b->frames; }

int main(int argc, char **argv)
{
    static const uint32_t rates[2] = { 44100u, 48000u };
    unsigned r, k;
    int only = argc > 1 ? atoi(argv[1]) : -1;          /* a case number: only that case before A (for a search) */
    for (r = 0; r < 2u; r++) {
        seq_fp_t base, x, y;
        char d[160];
        if (song(rates[r], NULL, 0, &base) != 0) { check(0, "fresh A", NULL); continue; }
        fmsynth_shutdown();
        for (k = 0; k < NCASES; k++) {
            int ok = 1;
            if (only >= 0 && (int)k != only) continue;
            /* via fmsynth_reset: case, reset, A */
            ok &= song(rates[r], &s_cases[k], 0, &x) == 0;
            ok &= song(rates[r], NULL, 1, &x) == 0;
            fmsynth_shutdown();
            /* via shutdown + init: case, shutdown, init, A */
            ok &= song(rates[r], &s_cases[k], 0, &y) == 0;
            fmsynth_shutdown();
            ok &= song(rates[r], NULL, 0, &y) == 0;
            fmsynth_shutdown();
            snprintf(d, sizeof d, "(%u Hz, after %s: reset %s, shutdown + init %s)", (unsigned)rates[r], s_cases[k].name,
                     same(&x, &base) ? "same" : "DIFFERENT", same(&y, &base) ? "same" : "DIFFERENT");
            check(ok && same(&x, &base) && same(&y, &base), "case A after another case = fresh A", d);
        }
        {   /* every case in a row on one engine (fmsynth_reset between them), then A */
            int ok = song(rates[r], &s_cases[0], 0, &x) == 0;
            for (k = 1; k < NCASES; k++) ok &= song(rates[r], &s_cases[k], 1, &x) == 0;
            ok &= song(rates[r], NULL, 1, &x) == 0;
            fmsynth_shutdown();
            snprintf(d, sizeof d, "(%u Hz)", (unsigned)rates[r]);
            check(ok && same(&x, &base), "case A after all cases in a row = fresh A", d);
        }
    }
    puts(s_fail ? "test_reset: FAIL" : "test_reset: PASS");
    return s_fail;
}
