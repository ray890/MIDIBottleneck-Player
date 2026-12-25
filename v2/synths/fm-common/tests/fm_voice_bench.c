/* fm_voice_bench.c - (project decision, slice S8): engine load at 16/32/64/128 voices and 44,100/48,000 Hz on a dense
 * synthetic passage built in code (no MIDI files). Command line: fm_voice_bench [block_frames=256] [seconds=10] [repeats=3].
 * For each rate and voice limit: load % = render time / audio time (median of the repeats), the worst block as % of its duration
 * (median of the repeats' worst), the most voices sounding, and an FNV checksum of the output. Offline, no sound device. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "fmsynth.h"
#include "fm_voice_keep.h"

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static uint32_t s_rng = 12345u;
static uint32_t rnd(void) { s_rng = s_rng * 1664525u + 1013904223u; return s_rng >> 8; }

typedef struct { double load, worst; uint32_t peak; uint64_t hash; } run_t;

static int16_t s_buf[2 * 4096];
static uint8_t s_held[16][128];

/* One pass: fresh engine, 16 channels with varied programs, each block ~6 new notes (a dense, busy texture) and notes released
   after ~0.6 s on average, so far more notes are requested than any limit allows. */
static int one_run(uint32_t rate, int limit, uint32_t blk, double secs, run_t *r)
{
    uint32_t total = (uint32_t)(secs * rate), done = 0, nblk = 0, ch, i, k;
    double busy = 0.0, worst = 0.0;
    uint64_t h = 1469598103934665603ull;
    uint32_t warm = rate;          /* 1 s unmeasured warm-up */
    fmsynth_stats_t st;
    s_rng = 12345u;
    memset(s_held, 0, sizeof s_held);
    fmsynth_shutdown();
    if (fmsynth_init(rate) != 0) return -1;
    for (ch = 0; ch < 16; ch++) if (ch != 9) (void)fmsynth_event((uint8_t)(0xC0 | ch), (uint8_t)((ch * 11u + 3u) % 120u), 0, 0);
    r->peak = 0;
    for (;;) {
        double t0, t1, dt;
        uint32_t f = blk;
        if (done >= total + warm) break;
        (void)fm_voice_keep(limit);
        for (i = 0; i < 6; i++) {   /* new notes: all channels, drums included */
            ch = rnd() % 16u;
            k = ch == 9 ? 35u + rnd() % 30u : 28u + rnd() % 70u;
            if (!s_held[ch][k]) { s_held[ch][k] = 1; (void)fmsynth_event((uint8_t)(0x90 | ch), (uint8_t)k, (uint8_t)(70 + rnd() % 58u), 0); }
        }
        for (i = 0; i < 5; i++) {   /* releases (drums need none) */
            ch = rnd() % 16u; k = rnd() % 128u;
            if (s_held[ch][k] && ch != 9) { s_held[ch][k] = 0; (void)fmsynth_event((uint8_t)(0x80 | ch), (uint8_t)k, 40, 0); }
        }
        if ((nblk & 1023u) == 1023u) memset(s_held, 0, sizeof s_held);   /* keep the table from filling for good */
        t0 = now_s();
        fmsynth_render_s16(s_buf, f);
        t1 = now_s();
        dt = t1 - t0;
        if (done >= warm) {
            double pct = dt / ((double)f / (double)rate) * 100.0;
            busy += dt;
            if (pct > worst) worst = pct;
            for (i = 0; i < f * 2u; i += 7u) { h ^= (uint16_t)s_buf[i]; h *= 1099511628211ull; }
            memset(&st, 0, sizeof st); (void)fmsynth_stats(&st);
            if (st.voices > r->peak) r->peak = st.voices;
        }
        done += f; nblk++;
    }
    r->load = busy / ((double)total / (double)rate) * 100.0;
    r->worst = worst; r->hash = h;
    return 0;
}
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static double median(double *v, int n) { qsort(v, (size_t)n, sizeof *v, cmpd); return v[n / 2]; }

int main(int argc, char **argv)
{
    static const uint32_t rates[2] = { 44100u, 48000u };
    static const int limits[4] = { 16, 32, 64, 128 };
    uint32_t blk = argc > 1 ? (uint32_t)atoi(argv[1]) : 256u;
    double secs = argc > 2 ? atof(argv[2]) : 10.0;
    int reps = argc > 3 ? atoi(argv[3]) : 3, ri, li, j;
    if (blk < 16u || blk > 4096u || reps < 1 || reps > 15) { fprintf(stderr, "usage: fm_voice_bench [block 16..4096] [seconds] [repeats 1..15]\n"); return 2; }
    printf("fm_voice_bench: block %u frames, %.1f s per run, median of %d runs\n", (unsigned)blk, secs, reps);
    printf("rate   limit  load%%  worst-block%%  voices-peak  checksum\n");
    for (ri = 0; ri < 2; ri++) for (li = 0; li < 4; li++) {
        double ld[15], wo[15], pk[15];
        run_t r; uint64_t h = 0;
        for (j = 0; j < reps; j++) {
            if (one_run(rates[ri], limits[li], blk, secs, &r) != 0) { printf("init failed at %u Hz\n", (unsigned)rates[ri]); return 1; }
            ld[j] = r.load; wo[j] = r.worst; pk[j] = (double)r.peak; h = r.hash;
        }
        printf("%-6u %-5d  %6.1f  %9.1f     %6.0f       %016llx\n", (unsigned)rates[ri], limits[li], median(ld, reps), median(wo, reps),
               median(pk, reps), (unsigned long long)h);
        fflush(stdout);
    }
    return 0;
}
