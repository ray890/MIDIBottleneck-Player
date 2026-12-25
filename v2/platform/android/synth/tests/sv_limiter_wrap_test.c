/* the limiter path's master-volume step must not wrap where EAS_I32 is 32 bits (Windows: long is 32-bit; armv7).
 *
 * MIDIBN_FinishMixLimited (eas_mixer.c) scales the voices' mix with Sonivox's master gain as (mix >> 7) * gain >> 9. In 32-bit
 * arithmetic that product wraps once the mix is more than 128 times (42 dB) above the 16-bit output's full scale; the limiter
 * then receives a wrapped (sign-flipped) wave and turns it into loud crackle instead of limiting it. A dense passage measured
 * 134 times (360 voices, volume 100) and 346 times (630 voices, volume 200) above full scale before the limiter.
 *
 * The test feeds one block of a smooth wave 300 times above full scale and checks that the limited output keeps the wave's
 * sign at every sample (a wrapped product flips it) and never goes above the ceiling.
 * Build and run: sv_limiter_wrap_test.sh (compiles eas_mixer.c with 32-bit EAS_I32, as on Windows, and on the host's own types).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "eas_data.h"

/* the library functions eas_mixer.c's other functions refer to (not called here) */
void EAS_HWMemSet (void *p, int v, EAS_I32 n) { memset(p, v, (size_t) n); }
void *EAS_HWMalloc (void *h, EAS_I32 n) { (void) h; return malloc((size_t) n); }
void EAS_HWFree (void *h, void *p) { (void) h; free(p); }
EAS_VOID_PTR EAS_CMEnumData (EAS_INT dataModule) { (void) dataModule; return NULL; }
extern void MIDIBN_FinishMixLimited (S_EAS_DATA *pEASData, EAS_U16 nGain, EAS_I32 numFrames);

int main (void)
{
    static S_EAS_DATA d;
    static EAS_I32 mix[2 * BUFFER_SIZE_IN_MONO_SAMPLES];
    static EAS_PCM out[2 * BUFFER_SIZE_IN_MONO_SAMPLES];
    const int n = BUFFER_SIZE_IN_MONO_SAMPLES;
    const EAS_U16 gain = 0x7fff >> 4;   /* master volume 100: the largest gain */
    int k, bad = 0, peak = 0, wanted = 0;

    memset(&d, 0, sizeof d);
    d.pMixBuffer = mix;
    d.pOutputAudioBuffer = out;
    d.midibnLimiterOn = EAS_TRUE;
    d.midibnLimiterGain = d.midibnLimiterGain2 = 65536;
    for (k = 0; k < n; k++)
    {
        /* the mix value whose output would be 300 times full scale at the peak: out = (mix >> 7) * gain >> 9 */
        double s = sin(2.0 * 3.14159265358979 * (k + 0.5) / n) * 300.0 * 32767.0;
        long long m = (long long) (s * 65536.0 / gain);
        if (m > 2147483647LL) m = 2147483647LL; else if (m < -2147483647LL) m = -2147483647LL;
        mix[2 * k] = mix[2 * k + 1] = (EAS_I32) m;
    }
    MIDIBN_FinishMixLimited(&d, gain, n);
    for (k = 0; k < n; k++)
    {
        const int want = (k + 0.5) < n / 2.0 ? 1 : -1, v = out[2 * k];
        if (abs(v) > peak) peak = abs(v);
        if (abs(v) > 32766) bad++;
        if (v != 0 && (v > 0 ? 1 : -1) != want) bad++, wanted++;
    }
    printf("EAS_I32 is %d bits: output peak %d, samples with the wrong sign %d, problems %d -> %s\n",
           (int) (8 * sizeof(EAS_I32)), peak, wanted, bad, bad ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
