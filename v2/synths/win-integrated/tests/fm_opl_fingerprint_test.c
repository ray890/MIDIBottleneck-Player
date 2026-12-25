/* fm_opl_fingerprint_test.c - (12-03). Fingerprints the engine's OPL (DMX/OP2-style) sound sets, which no other test renders
 * (fm-engine-test and fm-render-wav render the DX7 path and the default General MIDI set). Generated notes only.
 * For each set: a fresh engine start per sound, General MIDI mode, the set selected, then every General MIDI program as a two-note
 * interval (notes 45 and 81, so the key scaling at both ends of the keyboard counts), held 0.4 s, released, 0.3 s of release tail;
 * and every drum note 35..81 for 0.4 s. The 16-bit stereo output of all sounds is hashed (FNV-1a 64) into one number per set.
 * Sets (fm_altbank_select selector; engine setting 0x0C04 = 1 = the DMXOPL bank):
 *   0 DMXOPL: the engine's bank 1, in every build. Public builds ship FM1's public DMXOPL-only set (engine-gen/dmxopl-public.c); private
 *     builds use the full bank file. Both give the same hash (checked 12-03), so one constant serves both build kinds.
 *   3 Apogee Sound System: always built in, public.
 *   1, 2, 4 (private sets 1, 2 and 3): PRIVATE builds only (selector not built in = skipped, in public builds).
 * Usage: midibn-fm-opl-test [--print]   Exit 0 = every built-in set equals its expected hash (--print: always 0, shows the hashes);
 * 1 = a hash differs (an OPL sound changed; re-record only after FM1's change notice explains it); 2 = engine or selection error. */
#include <stdio.h>
#include <string.h>
#include "fmsynth.h"

#ifndef FMX_RATE_HZ
#define FMX_RATE_HZ 44100u
#endif
int fm_altbank_select(int gm, int parts);
int fm_altbank_have(int sel);
/* the sets this build was made with, one bit per selector (fm.cmake); DMXOPL and Apogee are in every build. A missing one
 * was "skipped" before and the test passed, even with no set at all. */
#ifndef MIDIBN_FM_EXPECTED_SETS
#define MIDIBN_FM_EXPECTED_SETS 9
#endif

/* Expected hashes at 44,100 Hz, indexed by selector. All recorded on 12-03 from the engine of the FM1 project as it was that day (x64, x86 and
 * XP builds agree). Re-record with --print only when an OPL sound change from FM1 is announced. */
enum { kSel = 5 };
static const char *const k_name[kSel] = { "DMXOPL", "private set 1", "private set 2", "Apogee", "private set 3" };
static const unsigned long long k_want[kSel] = {
    /* 11 Dec 2026 (queue 5): a drum on a part using the DMXOPL-slot bank (DMXOPL, Apogee, private sets 1-3 all sit in that slot) now
       ends at its note-off (at least 7 quanta); this test sends a drum note-on and never a note-off, so those drums now ring on. Each value below
       was measured both ways: with gm_hyb_drum_keyoff forced to return 0 all five old values came back exactly, so that one change is the whole difference. */
    0x9e4f4a777d264748ull,   /* 0 DMXOPL (the same in public and private builds); before that sync a21327d3fb7c2cf4; before that sync it was bc73cb1724750d48:
                                changed by FM1's DMX tuning law and effects return level only (the old value returns with HYB_DMX_TUNING=0 and
                                the old fx_eff.c and fx_dist.c, measured 10 Dec 2026); before that sync 6cb7f30efa0e444a */
    0xaa7c841ceec9425cull,   /* 1 private set 1; before that sync 50369ad930913e0e; before that sync b4cf8d104d5a1349 (same two causes as DMXOPL above: the old value returns
                                with HYB_DMX_TUNING=0 and the old fx_eff.c and fx_dist.c, measured in a private x64 build 10 Dec 2026); at an earlier commit e520657aac913667 */
    0x74bf40e12ca333f8ull,   /* 2 private set 2; before that sync 7e04510167592cac; before that sync bede7a677ef3318b (same causes, same measurement 10 Dec 2026); at an earlier commit 8b9f3d9c27de3a8d */
    0x3c501e8d69f2a214ull,   /* 3 Apogee; before that sync a83cdc675d554cbe; before that sync a1dac5d359648e8d (same two causes and the same measurement as DMXOPL above). */
    0x70eea994f02e2cf9ull    /* 4 private set 3; before that sync 68715857c2a68127; before that sync d3e8d687840bbe17 (same causes, same measurement 10 Dec 2026); at an earlier commit 14a5e0b99784b85d */
};

enum { kProgs = 128, kDrumLo = 35, kDrumHi = 81 };

static unsigned long long g_h;
static void feed(uint32_t frames)
{
    static int16_t buf[128 * 2];
    while (frames) {
        uint32_t n = frames < 128u ? frames : 128u, i;
        fmsynth_render_s16(buf, n);
        for (i = 0; i < n * 2u; i++) { g_h ^= (uint16_t)buf[i]; g_h *= 1099511628211ull; }
        frames -= n;
    }
}
static void m3(uint8_t a, uint8_t b, uint8_t c) { uint8_t m[3]; m[0] = a; m[1] = b; m[2] = c; (void)fmsynth_midi(m, (a & 0xF0u) == 0xC0u ? 2u : 3u); }

static int start(int sel)
{
    static const uint8_t gm_on[6] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    if (fmsynth_init(FMX_RATE_HZ) != 0) return -2;
    if (fm_altbank_select(sel, 0) != 0) return -1;
    (void)fmsynth_set(0x0550, -1, 1);   /* reverb and delay, which the engine started with when the sums below were recorded */
    (void)fmsynth_set(0x0540, -1, 1);
    (void)fmsynth_set(0x0C00, -1, 1);   /* General MIDI mode */
    (void)fmsynth_set(0x0C04, -1, 1);   /* General MIDI sounds: the engine's bank 1 (the selector swaps the records) */
    (void)fmsynth_midi(gm_on, sizeof gm_on);
    { unsigned long long keep = g_h; feed(FMX_RATE_HZ / 2u); g_h = keep; }   /* the reset and the set setting take effect within this half second; not hashed */
    return 0;
}

static int run(int sel, unsigned long long *out)
{
    int i;
    g_h = 1469598103934665603ull;
    for (i = 0; i < kProgs + (kDrumHi - kDrumLo + 1); i++) {
        int rc = start(sel);
        if (rc != 0) return rc;
        if (i < kProgs) {
            m3(0xC0, (uint8_t)i, 0); m3(0x90, 45, 100); m3(0x90, 81, 100);
            feed(FMX_RATE_HZ * 4u / 10u);
            m3(0x80, 45, 0); m3(0x80, 81, 0);
            feed(FMX_RATE_HZ * 3u / 10u);
        } else {
            m3(0x99, (uint8_t)(i - kProgs + kDrumLo), 100);
            feed(FMX_RATE_HZ * 4u / 10u);
        }
        fmsynth_shutdown();
    }
    *out = g_h;
    return 0;
}

int main(int argc, char **argv)
{
    const int print = argc > 1 && strcmp(argv[1], "--print") == 0;
    int s, bad = 0, ran = 0, missing = 0;
    if (FMX_RATE_HZ != 44100u) { printf("NOT RUN: the expected hashes are for 44,100 Hz, this program renders at %u\n", (unsigned)FMX_RATE_HZ); return 2; }
    for (s = 0; s < kSel; s++) {
        unsigned long long h = 0;
        int rc;
        if (!fm_altbank_have(s)) {
            const int wanted = (MIDIBN_FM_EXPECTED_SETS >> s) & 1;
            printf("%-28s %s\n", k_name[s], wanted ? "MISSING: this build was made with it" : "not built into this program, NOT RUN");
            if (wanted) missing = 1;
            continue;
        }
        if ((rc = run(s, &h)) != 0) { fprintf(stderr, "%s: engine error %d\n", k_name[s], rc); return 2; }
        ran++;
        printf("%-28s %016llx expected %016llx%s\n", k_name[s], h, k_want[s], h == k_want[s] ? "" : "  DIFFERENT");
        if (h != k_want[s] && !print) bad = 1;
    }
    (void)fm_altbank_select(0, 0);
    if (missing) { printf("FAIL: a sound set is missing from this program (%d sets)\n", ran); return 1; }
    if (print) { printf("hashes shown, nothing judged (%d sets)\n", ran); return 0; }
    printf("%s (%d sets)\n", bad ? "FAIL: an OPL sound set renders differently from the recorded fingerprint" : "PASS", ran);
    return bad;
}
