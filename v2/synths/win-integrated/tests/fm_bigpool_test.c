/* fm_bigpool_test.c - (the project decisions, planning chat 11:38 PM 11-30: "FM voice maximum raised to 65,535 once FM1 reports the
 * engine commit ...; default stays 64"). The engine's wide voice pool, offline, no sound device:
 *   1. the limit goes to 1,024, then 65,535: memory is reserved for exactly the limit (fmsynth_voice_pool), 1,024 held notes sound;
 *   2. back to 64: the limit applies at once, the memory follows once the voices above it have ended;
 *   3. memory refused (the test allocator returns nothing): fmsynth_set_voice_limit -3, and as the player does (fm_win_output.cpp
 *      apply_voice_limit) the old limit stays in force, the pool keeps its size, sound goes on and fm_voice_keep does not retry;
 *   4. 65,535 again once memory is there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "fmsynth.h"
#include "fm_voice_keep.h"

static int s_refuse;   /* 1: every reservation that grows the pool is refused */
static long s_refused;   /* how often that happened (shows a retry, which leaves the pool as it was) */
void *fm_test_realloc(void *p, size_t n)
{
    if (s_refuse && n > 0) { s_refused++; return NULL; }
    return realloc(p, n);
}

static int s_fail, s_checks;
static void check(int ok, const char *what, long got)
{
    s_checks++;
    if (!ok) { s_fail++; printf("FAIL: %s (got %ld)\n", what, got); }
}
static int s_keep = 64;   /* the player's keep_voices_ */
static int16_t s_buf[2 * 4096];
static long s_peak;
static void blocks(int n)
{
    while (n-- > 0) {
        const uint32_t f = fmsynth_block_frames(NULL);
        uint32_t i;
        (void)fm_voice_keep(s_keep);
        fmsynth_render_s16(s_buf, f);
        for (i = 0; i < 2 * f; i++) { long a = s_buf[i] < 0 ? -(long)s_buf[i] : s_buf[i]; if (a > s_peak) s_peak = a; }
    }
}
static uint32_t sounding(void)
{
    fmsynth_stats_t st;
    memset(&st, 0, sizeof st);
    (void)fmsynth_stats(&st);
    return st.voices;
}
static void held_notes(void)   /* 16 parts x 64 keys = 1,024 held notes (one key holds one voice), drum part included */
{
    int ch, k;
    for (ch = 0; ch < 16; ch++)
        for (k = 0; k < 64; k++) (void)fmsynth_event((uint8_t)(0x90 | ch), (uint8_t)(32 + k), 90, 0);
}
static long cap(void) { return (long)fmsynth_get((uint16_t)MIDIBN_FM_SET_VOICE_CAP, -1); }
static int apply(int n)   /* fm_win_output.cpp apply_voice_limit */
{
    const int r = fmsynth_set_voice_limit((uint32_t)n);
    if (r == -3) (void)fmsynth_set_voice_limit((uint32_t)s_keep);
    else s_keep = n;
    return r;
}

int main(void)
{
    uint32_t v;
    if (fmsynth_init(FMX_RATE_HZ) != 0) { printf("FAIL: fmsynth_init\n"); return 1; }
    check(fmsynth_voice_max() == 65535u, "the build's maximum is 65,535", (long)fmsynth_voice_max());
    check(apply(64) == 0 && cap() == 64 && fmsynth_voice_pool() == 64u, "player start: limit 64, memory for 64", (long)fmsynth_voice_pool());
    blocks(20);

    /* 1. 1,024 and 65,535 */
    check(apply(1024) == 0 && cap() == 1024 && fmsynth_voice_pool() == 1024u, "limit 1,024: memory for 1,024", (long)fmsynth_voice_pool());
    held_notes(); blocks(60);
    v = sounding();
    check(v > 900u && v <= 1024u, "limit 1,024: about 1,024 held notes sound", (long)v);
    check(apply(65535) == 0 && cap() == 65535 && fmsynth_voice_pool() == 65535u, "limit 65,535 while notes sound: memory for 65,535", (long)fmsynth_voice_pool());
    s_peak = 0; blocks(20);
    v = sounding();
    check(v > 900u && s_peak > 0, "notes go on sounding after the pool grew", (long)v);
    printf("1,024 held notes at limit 65,535: %lu sounding, peak level %ld\n", (unsigned long)v, s_peak);

    /* 2. back to 64 */
    check(apply(64) == 0 && cap() == 64, "limit 64 accepted", cap());
    blocks(5);
    check(fmsynth_voice_pool() > 64u, "memory stays while the voices above 64 still sound", (long)fmsynth_voice_pool());
    fmsynth_panic(); blocks(600);
    check(sounding() == 0u, "all notes ended", (long)sounding());
    check(fmsynth_voice_pool() == 64u, "memory back to 64 voices once they ended", (long)fmsynth_voice_pool());

    /* 3. memory refused */
    s_refuse = 1;
    check(apply(65535) == -3, "limit 65,535 with no memory: -3", -3);
    check(cap() == 64 && s_keep == 64 && fmsynth_voice_pool() == 64u, "refused: the limit stays 64, memory for 64", cap());
    check(apply(1024) == -3 && cap() == 64, "limit 1,024 with no memory: -3, still 64", cap());
    check(s_refused >= 2, "the refusals came from the test allocator", s_refused);
    s_refused = 0;
    held_notes(); s_peak = 0; blocks(60);
    v = sounding();
    check(s_refused == 0, "refused: the limit kept at each block does not ask for the memory again", s_refused);
    check(v > 0u && v <= 64u && s_peak > 0, "refused: sound goes on at the old limit", (long)v);
    check(fmsynth_voice_pool() == 64u, "refused: fm_voice_keep did not grow the pool", (long)fmsynth_voice_pool());
    fmsynth_panic(); blocks(600);

    /* 4. memory there again */
    s_refuse = 0;
    check(apply(65535) == 0 && cap() == 65535 && fmsynth_voice_pool() == 65535u, "memory there again: limit 65,535", (long)fmsynth_voice_pool());
    check(apply(64) == 0, "back to 64", cap());
    blocks(5);
    check(fmsynth_voice_pool() == 64u, "memory back to 64 (no voice sounding)", (long)fmsynth_voice_pool());

    /* 5. (project decision: FM "should be able to have the same max voice limit as Sonivox"): a dense passage at a limit
     *    of 4,096 renders without a crash; all 16 parts x 128 keys struck again and again, so released notes pile up on held ones. */
    {
        uint32_t most = 0;
        int round, ch, k;
        clock_t t0, t1;
        double ms64, ms4096;
        held_notes(); t0 = clock(); blocks(200); t1 = clock(); ms64 = 1000.0 * (double)(t1 - t0) / CLOCKS_PER_SEC;
        fmsynth_panic(); blocks(600);
        check(apply(4096) == 0 && cap() == 4096 && fmsynth_voice_pool() == 4096u, "limit 4,096: memory for 4,096", (long)fmsynth_voice_pool());
        s_peak = 0; t0 = clock();
        for (round = 0; round < 8; round++) {
            for (ch = 0; ch < 16; ch++)
                for (k = 0; k < 128; k++) (void)fmsynth_event((uint8_t)(0x90 | ch), (uint8_t)k, 100, 0);
            blocks(2);
            v = sounding(); if (v > most) most = v;
            for (ch = 0; ch < 16; ch++)
                for (k = 0; k < 128; k++) (void)fmsynth_event((uint8_t)(0x80 | ch), (uint8_t)k, 0, 0);
            blocks(2);
            v = sounding(); if (v > most) most = v;
        }
        held_notes(); blocks(200 - 32);
        t1 = clock(); ms4096 = 1000.0 * (double)(t1 - t0) / CLOCKS_PER_SEC;
        v = sounding(); if (v > most) most = v;
        check(most > 2048u && most <= 4096u && s_peak > 0, "limit 4,096: a dense passage sounds more than 2,048 voices at once, within the limit", (long)most);
        printf("dense passage at limit 4,096: most %lu voices at once, peak level %ld; 200 blocks took %.0f ms (1,024 held notes at limit 64: %.0f ms)\n",
               (unsigned long)most, s_peak, ms4096, ms64);
        fmsynth_panic(); blocks(600);
        check(apply(64) == 0, "back to 64 after the dense passage", cap());
        blocks(5);
        check(fmsynth_voice_pool() == 64u, "memory back to 64 after the dense passage", (long)fmsynth_voice_pool());
    }
    fmsynth_shutdown();
    printf("fm bigpool: %d checks, %d failures\n", s_checks, s_fail);
    return s_fail ? 1 : 0;
}
