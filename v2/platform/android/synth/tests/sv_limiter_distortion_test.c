/* the Sonivox output limiter must not distort a loud steady tone (project decision of 12-13; project decision: the limiter is on by default everywhere).
 *
 * Before the limiter's gain recovered linearly in gain (30 / 65536 of the missing gain per sample). At 28 dB of reduction
 * that is about 0.1 dB per sample, so the gain rose between the crests of a low note and every crest was flattened again: gain
 * modulation at audio rate (harmonic distortion 19.7 % at 60 Hz, 14.6 % at 110 Hz, 5.9 % at 440 Hz; 0.6-1 % at +3 dB).
 *
 * The test feeds MIDIBN_FinishMixLimited 2 s of a steady sine 3, 10 and 28 dB over the ceiling at 60, 110 and 440 Hz and measures the
 * total harmonic distortion (harmonics 2 to 9 below Nyquist) of the output's last second (the first second holds the attack).
 * Threshold 0.5 % (-46 dB): a limiter whose gain is steady on a steady tone adds no harmonics, so what is left is the 16-bit rounding
 * (about 0.003 %); 0.5 % is under the roughly 1 % at which low harmonics of a pure tone start to be heard, with room to spare, and well
 * under what the old release gave at every level (0.6 % at +3 dB to 19.7 % at +28 dB).
 * It also checks that the output never passes the ceiling, and that a signal that never reaches the ceiling passes bit-identically.
 * Build and run: sv_limiter_distortion_test.sh (stereo 22,050 Hz, mono 22,050 Hz and stereo 16,000 Hz; 32-bit and host EAS_I32).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "eas_data.h"

void EAS_HWMemSet (void *p, int v, EAS_I32 n) { memset(p, v, (size_t) n); }
void *EAS_HWMalloc (void *h, EAS_I32 n) { (void) h; return malloc((size_t) n); }
void EAS_HWFree (void *h, void *p) { (void) h; free(p); }
EAS_VOID_PTR EAS_CMEnumData (EAS_INT dataModule) { (void) dataModule; return NULL; }
extern void MIDIBN_FinishMixLimited (S_EAS_DATA *pEASData, EAS_U16 nGain, EAS_I32 numFrames);

#define SR _OUTPUT_SAMPLE_RATE
#define CH NUM_OUTPUT_CHANNELS
#define B BUFFER_SIZE_IN_MONO_SAMPLES
#define GAIN 512   /* (mix >> 7) * 512 >> 9 = mix / 128 exactly: the mix is the wanted pre-limiter value times 128 */

static S_EAS_DATA d;
static EAS_I32 mix[CH * B];
static EAS_PCM out[CH * B];
static short res[CH * 3 * SR];
static int failures = 0;

static void reset (void)
{
    memset(&d, 0, sizeof d);
    d.pMixBuffer = mix;
    d.pOutputAudioBuffer = out;
    d.midibnLimiterOn = EAS_TRUE;
    d.midibnLimiterGain = d.midibnLimiterGain2 = 65536;
}

/* renders frames `from` to `to` of value(i) (the pre-limiter value of frame i, all channels) into res */
static void render (double (*value)(long, void *), void *ctx, long from, long to)
{
    long f0, k;
    for (f0 = from; f0 < to; f0 += B)
    {
        long n = to - f0 < B ? to - f0 : B;
        for (k = 0; k < n; k++)
        {
            long long m = (long long) floor(value(f0 + k, ctx) + 0.5) * 128;
            int c;
            for (c = 0; c < CH; c++)
                mix[CH * k + c] = (EAS_I32) m;
        }
        MIDIBN_FinishMixLimited(&d, GAIN, (EAS_I32) n);
        memcpy(res + CH * f0, out, (size_t) (CH * n) * sizeof(short));
    }
}

typedef struct { double amp, freq; } SINE;
static double sine (long i, void *ctx) { const SINE *s = (const SINE *) ctx; return s->amp * sin(2.0 * 3.14159265358979323846 * s->freq * i / SR); }

static double harmonic (long from, long to, double f)
{
    double re = 0, im = 0;
    long i;
    for (i = from; i < to; i++)
    {
        double ph = 2.0 * 3.14159265358979323846 * f * i / SR;
        re += res[CH * i] * cos(ph);
        im += res[CH * i] * sin(ph);
    }
    return sqrt(re * re + im * im);
}

int main (void)
{
    static const double levels[3] = {3, 10, 28}, freqs[3] = {60, 110, 440};
    int li, fi;
    long i;

    printf("Sonivox limiter, %d channel(s), %d Hz, EAS_I32 %d bits\n", CH, SR, (int) (8 * sizeof(EAS_I32)));
    for (li = 0; li < 3; li++)
        for (fi = 0; fi < 3; fi++)
        {
            SINE s;
            double f1, hs = 0, thd;
            int h, peak = 0;
            s.amp = 32766.0 * pow(10.0, levels[li] / 20.0);
            s.freq = freqs[fi];
            reset();
            render(sine, &s, 0, SR);
            d.midibnSwingRatio = 0;   /* the counters of the second second only (no attack in it) */
            d.midibnCeilingHits = 0;
            render(sine, &s, SR, 2L * SR);
            for (i = 0; i < CH * 2L * SR; i++)
                if (abs(res[i]) > peak) peak = abs(res[i]);
            f1 = harmonic(SR, 2L * SR, s.freq);
            for (h = 2; h <= 9; h++)
                if (h * s.freq < SR / 2.0)
                {
                    double a = harmonic(SR, 2L * SR, h * s.freq);
                    hs += a * a;
                }
            thd = 100.0 * sqrt(hs) / f1;
            printf("  +%2.0f dB %3.0f Hz: THD %6.3f %%, peak %d, ceiling hits %lu, largest gain swing in a block %.2f dB -> %s\n", levels[li], freqs[fi], thd, peak,
                   (unsigned long) d.midibnCeilingHits, d.midibnSwingRatio > 0 ? -20.0 * log10(d.midibnSwingRatio / 65536.0) : 0.0,
                   thd < 0.5 && peak <= 32766 ? "PASS" : "FAIL");
            if (!(thd < 0.5 && peak <= 32766))
                failures++;
        }
    {
        /* never reaching the ceiling (a sum of sines whose peak is 32766 at most, and the very value 32766): exactly unchanged */
        static double q[3 * SR];
        long diff = 0;
        reset();
        for (i = 0; i < 3L * SR; i++)
        {
            double t = (double) i / SR;
            q[i] = 14000.0 * sin(2 * 3.14159265358979 * 55.0 * t) + 9000.0 * sin(2 * 3.14159265358979 * 440.3 * t)
                 + 6000.0 * sin(2 * 3.14159265358979 * 3001.0 * t) + 3766.0 * sin(2 * 3.14159265358979 * 7.0 * t);
            if (i % 5000 == 0) q[i] = (i / 5000) % 2 ? 32766.0 : -32766.0;   /* the ceiling itself, now and then */
            q[i] = floor(q[i] + 0.5);
            if (q[i] > 32766) q[i] = 32766; else if (q[i] < -32766) q[i] = -32766;
        }
        for (i = 0; i < 3L * SR; i += B)
        {
            long n = 3L * SR - i < B ? 3L * SR - i : B, k;
            int ch;
            for (k = 0; k < n; k++)
                for (ch = 0; ch < CH; ch++)
                    mix[CH * k + ch] = (EAS_I32) ((long long) q[i + k] * 128);
            MIDIBN_FinishMixLimited(&d, GAIN, (EAS_I32) n);
            for (k = 0; k < n; k++)
                for (ch = 0; ch < CH; ch++)
                    if (out[CH * k + ch] != (EAS_PCM) q[i + k])
                        diff++;
        }
        printf("  never reaching the ceiling: %ld of %ld samples differ from the input, limiter blocks %u -> %s\n", diff,
               (long) (CH * 3L * SR), (unsigned) d.midibnLimiterBlocks, diff == 0 && d.midibnLimiterBlocks == 0 ? "PASS" : "FAIL");
        /* the counter: every output sample at +-32766 counts, limited or not (here the values put at the ceiling, all channels) */
        printf("  ceiling hits %lu (expected %ld) -> %s\n", (unsigned long) d.midibnCeilingHits, (long) CH * ((3L * SR + 4999) / 5000),
               (long) d.midibnCeilingHits == (long) CH * ((3L * SR + 4999) / 5000) ? "PASS" : "FAIL");
        if ((long) d.midibnCeilingHits != (long) CH * ((3L * SR + 4999) / 5000))
            failures++;
        if (diff != 0 || d.midibnLimiterBlocks != 0)
            failures++;
    }
    {
        /* recovery: 1 s at +28 dB, then a sine at -6 dBFS. The dB release (99 ms) brings the gain back to unity within about 0.7 s
         * (20 ms hold, the dB reduction down to about 0.3 dB in 4.6 time constants, then the last steps); from 1 s after the loud
         * part the output must be exactly the input again, and 0.2 s after it the gain must be on its way up (not stuck). */
        static SINE s;
        long diff = 0, k;
        double lvl02;
        reset();
        s.amp = 32766.0 * pow(10.0, 28 / 20.0);
        s.freq = 60;
        render(sine, &s, 0, SR);
        s.amp = 16383.0;
        render(sine, &s, SR, SR + SR / 5);
        lvl02 = d.midibnLimiterGain2 / 65536.0;
        render(sine, &s, SR + SR / 5, 3L * SR);
        for (k = 2L * SR; k < 3L * SR; k++)
            if (res[CH * k] != (short) floor(s.amp * sin(2.0 * 3.14159265358979323846 * s.freq * k / SR) + 0.5))
                diff++;
        printf("  recovery: gain 0.2 s after the loud part %.1f dB (at the loud part -28.0), %ld samples differ from 1 s after it, gain now %d -> %s\n",
               20.0 * log10(lvl02), diff, (int) d.midibnLimiterGain2, diff == 0 && lvl02 > 0.1 && d.midibnLimiterGain2 == 65536 ? "PASS" : "FAIL");
        if (!(diff == 0 && lvl02 > 0.1 && d.midibnLimiterGain2 == 65536))
            failures++;
    }
    printf("%s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
