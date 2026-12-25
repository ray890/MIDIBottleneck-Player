/* links the standard Sonivox build and the three speed variants (mono, 16,000 Hz, both) into one program and plays
 * the same loud passage through each table: proves the builds do not share state or names, and prints a checksum, the peak, the
 * clipped-sample count and the limiter's block count per variant, limiter on and off. Built and run by v2/tools/sv-variant-check.sh.
 * Exit code 0 = every variant rendered, nothing clipped with the limiter on, and the standard build's output is identical when the
 * variants are also used in the same process (no shared state). */
#include <stdio.h>
#include <string.h>
#include "sv_lib_table.h"

static unsigned long long fnv(unsigned long long h, const EAS_PCM* p, int n)
{
    const unsigned char* b = (const unsigned char*) p;
    int i;
    for (i = 0; i < n * (int) sizeof(EAS_PCM); i++) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}

typedef struct { unsigned long long sum; int peak; long clipped; unsigned limited; int ok; } Result;

static Result play(const MIDIBN_SvLib* L, int limiter)
{
    Result r; EAS_DATA_HANDLE d = NULL; EAS_HANDLE s = NULL; EAS_PCM buf[2 * 256]; int blk, k;
    memset(&r, 0, sizeof r); r.sum = 1469598103934665603ULL;
    if (L->Init(&d) != EAS_SUCCESS || !d) return r;
    if (L->OpenMIDIStream(d, &s, NULL) != EAS_SUCCESS) { L->Shutdown(d); return r; }
    L->SetLimiter(d, limiter);
    L->SetMasterVolume(d, 100);
    for (blk = 0; blk < 3 * L->sample_rate / L->block_frames; blk++) {
        EAS_I32 got = 0;
        if (blk == 2) {   /* a loud full chord on 8 channels (piano, strings, brass, organ) */
            int ch, n;
            for (ch = 0; ch < 8; ch++) {
                EAS_U8 pc[2] = { (EAS_U8) (0xC0 | ch), (EAS_U8) (ch * 8) };
                EAS_U8 vol[3] = { (EAS_U8) (0xB0 | ch), 7, 127 };
                L->WriteMIDIStream(d, s, pc, 2); L->WriteMIDIStream(d, s, vol, 3);
                for (n = 0; n < 6; n++) { EAS_U8 on[3] = { (EAS_U8) (0x90 | ch), (EAS_U8) (36 + 7 * n + ch), 127 }; L->WriteMIDIStream(d, s, on, 3); }
            }
        }
        if (blk == 2 * L->sample_rate / L->block_frames) {   /* everything off after about 2 s */
            int ch; for (ch = 0; ch < 8; ch++) { EAS_U8 off[3] = { (EAS_U8) (0xB0 | ch), 123, 0 }; L->WriteMIDIStream(d, s, off, 3); }
        }
        if (L->Render(d, buf, L->block_frames, &got) != EAS_SUCCESS || got != L->block_frames) { L->Shutdown(d); return r; }
        for (k = 0; k < got * L->channels; k++) {
            int v = buf[k] < 0 ? -buf[k] : buf[k];
            if (v > r.peak) r.peak = v;
            if (buf[k] == 32767 || buf[k] == -32768) r.clipped++;
        }
        r.sum = fnv(r.sum, buf, got * L->channels);
    }
    r.limited = L->LimiterBlocks(d);
    L->CloseMIDIStream(d, s);
    L->Shutdown(d);
    r.ok = 1;
    return r;
}

int main(void)
{
    const MIDIBN_SvLib* libs[4] = { &midibn_sv_lib_std, &midibn_sv_lib_mono, &midibn_sv_lib_r16k, &midibn_sv_lib_mono_r16k };
    const char* names[4] = { "standard", "mono", "16000 Hz", "mono + 16000 Hz" };
    Result first = play(libs[0], 1), again;
    int i, lim, fail = 0;
    for (i = 0; i < 4; i++) {
        const MIDIBN_SvLib* L = libs[i];
        printf("%-16s variant %d, %d Hz, %d channel(s), %d frames per block, reverb %s, config %d Hz %d ch\n", names[i], L->variant,
               L->sample_rate, L->channels, L->block_frames, L->has_reverb ? "yes" : "no", (int) L->Config()->sampleRate, (int) L->Config()->numChannels);
        if (L->variant != i || L->Config()->sampleRate != L->sample_rate || L->Config()->numChannels != L->channels) fail = 1;
        for (lim = 1; lim >= 0; lim--) {
            Result r = play(L, lim);
            printf("  limiter %-3s: checksum %016llx, peak %d, clipped samples %ld, limited blocks %u%s\n", lim ? "on" : "off", r.sum, r.peak,
                   r.clipped, r.limited, r.ok ? "" : "  RENDER FAILED");
            if (!r.ok || (lim && r.clipped)) fail = 1;
        }
    }
    again = play(libs[0], 1);
    printf("standard again after the variants: %s\n", again.sum == first.sum ? "identical" : "DIFFERENT");
    if (again.sum != first.sum) fail = 1;
    printf("%s\n", fail ? "SV VARIANT TEST FAIL" : "SV VARIANT TEST PASS");
    return fail;
}
