/* fm_oplimit_test.c - (a): what the engine's "Operator limit" (setting 0x0809: 0 = off, 1..5 = a new note keeps at most 5/4/3/2/1
 * operators; the test's own "value" numbers below are 0 = off, 1..4 = 4..1 operators, 5 = 5 operators, mapped in energy()) does to every General MIDI program and drum, in the three General MIDI sound sets (0x0C04 = 2 Sonivox native FM, 0 Sonivox as
 * DX7 voices, 1 DMXOPL). Offline, no sound card; generated notes only. Nothing is played.
 * For each set, program and limit it renders one note and measures the loudness (sum of squares of the left channel).
 * Rule checked: a limit must NEVER silence a note that is audible with the limit off (carriers are kept first); a limit of 4 must not change
 * a sound that has at most 4 operators. value 5 = at most 5 operators (see main). two six-operator banks
 * (General MIDI off) must be changed by the limits 4 and 5, with 5 different from 4. Usage: midibn-fm-oplimit-test [--list]   Exit 0 = rule holds, 1 = some note went silent.
 * every sound must be audible with the limit off (silence would pass every rule above), each lower limit (3, 2, 1 operators)
 * must change some sounds of every set, and the three General MIDI sets must be three different ones.
 * The summary lines are the evidence quoted in the report: per set and limit, how many sounds are silent and the mean loudness against off. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "fmsynth.h"

#ifndef FMX_RATE_HZ
#define FMX_RATE_HZ 44100u
#endif

enum { kProgs = 128, kDrumLo = 35, kDrumHi = 81, kSets = 4, kGmSets = 3, kVals = 6 };   /* kVals: setting values 0..5 (5 = 5 ops) */
/* Sets 0..2: General MIDI on, 0x0C04 = the value. Set 3: General MIDI off (0x0C00 = 0), every part's bank
 * (0x0211, the player's "Sounds when General MIDI is off", FmCore kFmPartBank) = the value; these banks have six-operator DX7 voices. */
static const int k_set_value[kSets] = { 2, 0, 1, 0 };
static const char* const k_set_name[kSets] = { "Sonivox native FM", "Sonivox as DX7 voices", "DMXOPL", "FM-1 factory DX7 voices" };

static void m3(uint8_t a, uint8_t b, uint8_t c) { uint8_t m[3]; m[0] = a; m[1] = b; m[2] = c; (void)fmsynth_midi(m, (a & 0xF0u) == 0xC0u ? 2u : 3u); }

static double energy(unsigned set, int item, int limit)
{
    static const uint8_t gm_on[6] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    static int16_t buf[128 * 2];
    double e = 0;
    uint32_t left = FMX_RATE_HZ * 4u / 10u;
    if (fmsynth_init(FMX_RATE_HZ) != 0) return -1;
    if (set < (unsigned)kGmSets) {
        (void)fmsynth_set(0x0C00, -1, 1);
        (void)fmsynth_set(0x0C04, -1, k_set_value[set]);
    } else {
        int p;
        (void)fmsynth_set(0x0C00, -1, 0);
        for (p = 0; p < 16; p++) (void)fmsynth_set(0x0211, p, k_set_value[set]);
    }
    {   /* this test's value order is the player's stored order (0 off, 1..4 = 4..1 operators, 5 = 5; the saved-settings meaning, kept); the engine's row (FM1) is OFF|5|4|3|2|1; same mapping as fm_core.cpp's op_limit_engine_value */
        static const int k_engine_value[6] = { 0, 2, 3, 4, 5, 1 };
        (void)fmsynth_set(0x0809, -1, k_engine_value[limit]);
    }
    if (set < (unsigned)kGmSets) (void)fmsynth_midi(gm_on, sizeof gm_on);
    { uint32_t w = FMX_RATE_HZ / 2u; while (w) { uint32_t n = w < 128u ? w : 128u; fmsynth_render_s16(buf, n); w -= n; } }   /* the reset and the settings take effect */
    if (item < kProgs) { m3(0xC0, (uint8_t)item, 0); m3(0x90, 60, 100); m3(0x90, 67, 100); }
    else m3(0x99, (uint8_t)(item - kProgs + kDrumLo), 100);
    while (left) {
        uint32_t n = left < 128u ? left : 128u, i;
        fmsynth_render_s16(buf, n);
        for (i = 0; i < n; i++) e += (double)buf[2 * i] * (double)buf[2 * i];
        left -= n;
    }
    fmsynth_shutdown();
    return e;
}

int main(int argc, char** argv)
{
    const int list = argc > 1 && strcmp(argv[1], "--list") == 0;
    const int items = kProgs + (kDrumHi - kDrumLo + 1);
    /* (project decision of 12-17): value 5 = at most 5 operators (set_wire.c local change). Checked too: value 5 changes no sound of the two sets
     * with at most 4 operators, changes some six-operator DX7 sounds (so the engine applies it), and differs from value 1 (4 operators)
     * there (so 5 is not taken as 4 or as off). */
    int basic_fail = 0;
    static double gm_off[kGmSets][kProgs + kDrumHi - kDrumLo + 1];
    int lost_total = 0, changed4_total = 0, changed5_total = 0, six_fail = 0;
    unsigned s;
    for (s = 0; s < kSets; s++) {
        int silent[kVals] = { 0 }, lost[kVals] = { 0 }, same[kVals] = { 0 }, audible_off = 0, it, lim, five_not_four = 0, step[kVals] = { 0 };
        double ratio_sum[kVals] = { 0 };
        const int n_items = s < (unsigned)kGmSets ? items : kProgs;   /* General MIDI off: no drum channel, programs only */
        for (it = 0; it < n_items; it++) {
            double off = energy(s, it, 0), e_val[kVals];
            if (off < 0) { fprintf(stderr, "engine refused %u Hz\n", (unsigned)FMX_RATE_HZ); return 2; }
            const int aud = off > 1.0e4;
            audible_off += aud;
            for (lim = 0; lim < kVals; lim++) {
                double e = lim == 0 ? off : energy(s, it, lim);
                e_val[lim] = e;
                if (e <= 1.0e4) silent[lim]++;
                if (aud && e <= 1.0e4) { lost[lim]++; if (list) printf("  set %u item %d (%s): limit value %d is silent\n", s, it, it < kProgs ? "program" : "drum", lim); }
                if (aud) ratio_sum[lim] += e / off;
                if (e == off) same[lim]++;
            }
            if (e_val[5] != e_val[1]) five_not_four++;
            for (lim = 2; lim <= 4; lim++) if (e_val[lim] != e_val[lim - 1]) step[lim]++;   /* 3 against 4 operators, 2 against 3, 1 against 2 */
            if (s < (unsigned)kGmSets) gm_off[s][it] = off;
        }
        printf("%-24s (%d sounds audible with the limit off)\n", k_set_name[s], audible_off);
        for (lim = 0; lim < kVals; lim++) {
            static const char* const k_val_name[kVals] = { "off", "4 ops", "3 ops", "2 ops", "1 op", "5 ops" };
            printf("  value %d (%s): silent %3d, silenced by the limit %3d, identical to off %3d, mean loudness against off %.2f\n", lim,
                   k_val_name[lim], silent[lim], lost[lim], same[lim], audible_off ? ratio_sum[lim] / audible_off : 0.0);
            lost_total += lost[lim];
        }
        {
            const int ok = audible_off == n_items && step[2] > 0 && step[3] > 0 && step[4] > 0;
            printf("  %d of %d sounds audible; 3 operators differs from 4 in %d, 2 from 3 in %d, 1 from 2 in %d: %s\n", audible_off, n_items,
                   step[2], step[3], step[4], ok ? "ok" : "FAIL (a silent sound, or a limit that does nothing)");
            if (!ok) basic_fail++;
        }
        if (s < (unsigned)kGmSets) {
            unsigned o;
            for (o = 0; o < s; o++) {
                int d = 0;
                for (it = 0; it < n_items; it++) if (gm_off[o][it] != gm_off[s][it]) d++;
                if (d < n_items / 2) { printf("  FAIL: %s and %s differ in only %d of %d sounds: the same set?\n", k_set_name[o], k_set_name[s], d, n_items); basic_fail++; }
            }
        }
        /* a limit of 4 or 5 must leave a sound of at most 4 operators as it is: the three General MIDI sets have no sound above 4
         * operators (the "Sonivox as DX7 voices" set too: the limit 4 changed none of it, 17 Dec run) */
        if (s < (unsigned)kGmSets) { changed4_total += n_items - same[1]; changed5_total += n_items - same[5]; }
        else {
            /* the six-operator banks must be changed by the limit 4 and by the limit 5, and 5 must differ from 4 */
            const int ch4 = n_items - same[1], ch5 = n_items - same[5];
            const int ok = ch4 > 0 && ch5 > 0 && five_not_four > 0;
            printf("  six-operator check: value 1 (4 ops) changed %d sound(s), value 5 (5 ops) changed %d, value 5 differs from value 1 in %d: %s\n",
                   ch4, ch5, five_not_four, ok ? "ok" : "FAIL");
            if (!ok) six_fail++;
        }
    }
    printf("RESULT: %s; %d note(s) silenced by a limit; %d note(s) changed by the limit 4 and %d by the limit 5 in the sets with at most 4 operators "
           "per sound; the limits 4 and 5 %s the six-operator DX7 sounds\n", (lost_total || changed4_total || changed5_total || six_fail || basic_fail) ? "FAIL" : "PASS", lost_total, changed4_total, changed5_total,
           six_fail ? "DO NOT BOTH CHANGE" : "both change");
    return (lost_total || changed4_total || changed5_total || six_fail || basic_fail) ? 1 : 0;
}
