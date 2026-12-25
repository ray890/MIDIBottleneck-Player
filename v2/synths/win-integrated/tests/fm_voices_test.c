/* fm_voices_test.c - the FM voice pool and the player's voice limit after engine resets (private test builds only).
 * project decision of 11-28. Checks, offline (no sound device):
 *   1. the build's pool is 65,535 (it was 254) and the engine itself starts at its table default, 32;
 *   2. with the player's limit (64, kept by fm_voice_keep() at every block start, as fm_win_output.cpp does) more than 32 and at most
 *      64 notes sound at once; after a General MIDI reset (GM System On), a GS reset and an XG reset the limit is still 64;
 *   3. after an engine settings reset (fmsynth_reset) the engine is back at 32, and fm_voice_keep() puts 64 back;
 *   4. at 254 more than 64 notes sound at once.
 * Prints PASS / FAIL lines and exits 1 on any failure. */
#include <stdio.h>
#include <string.h>
#include "fmsynth.h"
#include "fm_voice_keep.h"

static int s_fail, s_checks;
static void check(int ok, const char *what, long got)
{
    s_checks++;
    if (!ok) { s_fail++; printf("FAIL: %s (got %ld)\n", what, got); }
}

static int s_want = 64;
static int16_t s_buf[2 * 4096];
static int s_part2_peak;   /* run_part2: the loudest sample of the note (silence would equal silence) */
static void blocks(int n)   /* n engine blocks, the limit kept at each block start (the player's render loop) */
{
    while (n-- > 0) {
        const uint32_t f = fmsynth_block_frames(NULL);
        (void)fm_voice_keep(s_want);
        fmsynth_render_s16(s_buf, f);
    }
}
static uint32_t sounding(void)
{
    fmsynth_stats_t st;
    memset(&st, 0, sizeof st);
    (void)fmsynth_stats(&st);
    return st.voices;
}
static void notes_on(int count)   /* count held notes spread over parts 1..8 (not the drum part) */
{
    int i;
    for (i = 0; i < count; i++) {
        const int ch = (i / 40) % 8, note = 30 + (i % 40) * 2 + (i / 320);
        (void)fmsynth_event((uint8_t)(0x90 | (ch == 9 ? 0 : ch)), (uint8_t)note, 100, 0);
    }
}
static void all_off(void) { fmsynth_panic(); blocks(400); }
static long cap(void) { return (long)fmsynth_get((uint16_t)MIDIBN_FM_SET_VOICE_CAP, -1); }

/* fresh reset, General MIDI mode on (as the player gives it), up to two optional SysEx, one note on part 2: hash of the output.
 * Since the engine copy of 10 Dec 2026 General MIDI belongs to each part and a reset leaves no part in it, where GS and XG
 * messages are ignored; so the mode is asked for here first, as in the engine package's own GS/XG test. */
static uint64_t run_part2(const uint8_t *sx, uint32_t sxlen, const uint8_t *sx2, uint32_t sx2len)
{
    uint64_t h = 1469598103934665603ull;
    int b;
    uint32_t i;
    (void)fmsynth_reset();
    s_want = 64;
    blocks(2);
    (void)fmsynth_set(0x0C00, -1, 1); blocks(20);
    if (sx) { (void)fmsynth_sysex(sx, sxlen, 0); blocks(20); }
    if (sx2) { (void)fmsynth_sysex(sx2, sx2len, 0); blocks(20); }
    (void)fmsynth_event(0x91, 60, 100, 0);
    for (b = 0; b < 12; b++) {
        const uint32_t f = fmsynth_block_frames(NULL);
        (void)fm_voice_keep(s_want);
        fmsynth_render_s16(s_buf, f);
        for (i = 0; i < f * 2u; i++) { h ^= (uint16_t)s_buf[i]; h *= 1099511628211ull; }
    }
    for (i = 0, s_part2_peak = 0; i < 2u * 4096u; i++) { const int a = s_buf[i] < 0 ? -(int)s_buf[i] : s_buf[i]; if (a > s_part2_peak) s_part2_peak = a; }
    all_off();
    return h;
}

int main(void)
{
    static const uint8_t gm_on[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    static const uint8_t gs_reset[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    static const uint8_t xg_reset[] = { 0xF0, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, 0xF7 };
    uint32_t v;
    if (fmsynth_init(FMX_RATE_HZ) != 0) { printf("FAIL: fmsynth_init\n"); return 1; }

    check(fmsynth_voice_max() == 65535u, "pool is 65,535 voices", (long)fmsynth_voice_max());
    check(cap() == 32, "engine starts at its own default 32", cap());
    check(fmsynth_set_voice_limit(254u) == 0 && cap() == 254, "limit 254 accepted", cap());
    check(fmsynth_set_voice_limit(65536u) != 0, "limit 65,536 refused", 65536);

    s_want = 64;
    blocks(2);
    check(cap() == 64, "player limit 64 after start", cap());
    notes_on(120); blocks(20); v = sounding();
    check(v > 32u && v <= 64u, "64 limit: more than 32, at most 64 notes sound", (long)v);
    all_off();

    (void)fmsynth_sysex(gm_on, (uint32_t)sizeof gm_on, 0);     blocks(50);
    check(cap() == 64, "limit still 64 after GM System On", cap());
    (void)fmsynth_sysex(gs_reset, (uint32_t)sizeof gs_reset, 0); blocks(50);
    check(cap() == 64, "limit still 64 after GS reset", cap());
    (void)fmsynth_sysex(xg_reset, (uint32_t)sizeof xg_reset, 0); blocks(50);
    check(cap() == 64, "limit still 64 after XG reset", cap());
    notes_on(120); blocks(20); v = sounding();
    check(v > 32u && v <= 64u, "after the resets: more than 32, at most 64 notes sound", (long)v);
    all_off();

    check(fmsynth_reset() == 0, "fmsynth_reset", 0);
    check(cap() == 32, "engine settings reset goes back to 32 (why the player keeps its limit)", cap());
    blocks(1);
    check(cap() == 64, "limit put back to 64 at the next block", cap());
    notes_on(120); blocks(20); v = sounding();
    check(v > 32u && v <= 64u, "after fmsynth_reset: more than 32, at most 64 notes sound", (long)v);
    all_off();

    s_want = 254;
    notes_on(200); blocks(20); v = sounding();
    check(v == 200u, "254 limit: all 200 held notes sound", (long)v);

    /* GS and XG SysEx reach the engine (bridge_task -> gm_sysex). Same note on part 2 from a fresh reset:
     * twice without SysEx gives the same sound (control); with the GS "use for rhythm part" message for part 2 (drum map 1) it differs;
     * XG System On (a reset of the sound set-up) also changes it, found 1 Dec. */
    {
        static const uint8_t gs_rhythm_p2[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x12, 0x15, 0x01, 0x18, 0xF7 };
        uint64_t h_a, h_b, h_c;
        h_a = run_part2(NULL, 0, NULL, 0);
        h_b = run_part2(NULL, 0, NULL, 0);
        check(s_part2_peak > 100, "control: the part 2 note is audible", (long)s_part2_peak);
        check(h_a == h_b, "control: the same part 2 note twice from a reset sounds the same", (long)(h_a ^ h_b));
        h_c = run_part2(gs_rhythm_p2, (uint32_t)sizeof gs_rhythm_p2, NULL, 0);
        check(h_c != h_a, "GS 'use for rhythm part' for part 2 changes the sound (the SysEx reached the engine)", 0);
        /* XG System On resets the sound set-up: after the GS message it puts part 2 back, so the note sounds as the control again */
        h_c = run_part2(gs_rhythm_p2, (uint32_t)sizeof gs_rhythm_p2, xg_reset, (uint32_t)sizeof xg_reset);
        check(h_c == h_a, "XG System On also reaches the engine (after the GS message, part 2 sounds as the control again)", (long)(h_c ^ h_a));
    }

    fmsynth_shutdown();
    printf("%s: %d checks, %d failures\n", s_fail ? "FAIL" : "PASS", s_checks, s_fail);
    return s_fail ? 1 : 0;
}
