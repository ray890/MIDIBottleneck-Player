/*----------------------------------------------------------------------------
 *
 * File:
 * eas_mixer.c
 *
 * Contents and purpose:
 * This file contains the critical components of the mix engine that
 * must be optimized for best performance.
 *
 * Copyright Sonic Network Inc. 2005

 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 *----------------------------------------------------------------------------
 * Revision Control:
 *   $Revision: 706 $
 *   $Date: 2007-05-31 17:22:51 -0700 (Thu, 31 May 2007) $
 *----------------------------------------------------------------------------
*/

//3 dls: This module is in the midst of being converted from a synth
//3 specific module to a general purpose mix engine

/*------------------------------------
 * includes
 *------------------------------------
*/
#include "eas_data.h"
#include "eas_host.h"
#include "eas_math.h"
#include "eas_mixer.h"
#include "eas_config.h"
#include "eas_report.h"

#ifdef _MAXIMIZER_ENABLED
EAS_I32 MaximizerProcess (EAS_VOID_PTR pInstData, EAS_I32 *pSrc, EAS_I32 *pDst, EAS_I32 numSamples);
#endif

/*------------------------------------
 * defines
 *------------------------------------
*/

/* need to boost stereo by ~3dB to compensate for the panner */
#define STEREO_3DB_GAIN_BOOST       512

/*----------------------------------------------------------------------------
 * EAS_MixEngineInit()
 *----------------------------------------------------------------------------
 * Purpose:
 * Prepares the mix engine for work, allocates buffers, locates effects modules, etc.
 *
 * Inputs:
 * pEASData         - instance data
 * pInstData        - pointer to variable to receive instance data handle
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT EAS_MixEngineInit (S_EAS_DATA *pEASData)
{

    /* check Configuration Module for mix buffer allocation */
    if (pEASData->staticMemoryModel)
        pEASData->pMixBuffer = EAS_CMEnumData(EAS_CM_MIX_BUFFER);
    else
        pEASData->pMixBuffer = EAS_HWMalloc(pEASData->hwInstData, EAS_MAX_BLOCK_FRAMES * NUM_OUTPUT_CHANNELS * sizeof(EAS_I32));
    if (pEASData->pMixBuffer == NULL)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_FATAL, "Failed to allocate mix buffer memory\n"); */ }
        return EAS_ERROR_MALLOC_FAILED;
    }
    EAS_HWMemSet((void *)(pEASData->pMixBuffer), 0, EAS_MAX_BLOCK_FRAMES * NUM_OUTPUT_CHANNELS * sizeof(EAS_I32));

    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * EAS_MixEnginePrep()
 *----------------------------------------------------------------------------
 * Purpose:
 * Performs prep before synthesize a buffer of audio, such as clearing
 * audio buffers, etc.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void EAS_MixEnginePrep (S_EAS_DATA *pEASData, EAS_I32 numSamples)
{

    /* clear the mix buffer */
#if (NUM_OUTPUT_CHANNELS == 2)
    EAS_HWMemSet(pEASData->pMixBuffer, 0, numSamples * (EAS_I32) sizeof(long) * 2);
#else
    EAS_HWMemSet(pEASData->pMixBuffer, 0, (EAS_I32) numSamples * (EAS_I32) sizeof(long));
#endif

    /* need to clear other side-chain effect buffers (chorus & reverb) */
}

/*----------------------------------------------------------------------------
 * EAS_MixEnginePost
 *----------------------------------------------------------------------------
 * Purpose:
 * This routine does the post-processing after all voices have been
 * synthesized. It calls any sweeteners and does the final mixdown to
 * the output buffer.
 *
 * Inputs:
 *
 * Outputs:
 *
 * Notes:
 *----------------------------------------------------------------------------
*/
void EAS_MixEnginePost (S_EAS_DATA *pEASData, EAS_I32 numSamples)
{
    EAS_U16 gain;

//3 dls: Need to restore the mix engine metrics

    /* calculate the gain multiplier */
#ifdef _MAXIMIZER_ENABLED
    if (pEASData->effectsModules[EAS_MODULE_MAXIMIZER].effect)
    {
        EAS_I32 temp;
        temp = MaximizerProcess(pEASData->effectsModules[EAS_MODULE_MAXIMIZER].effectData, pEASData->pMixBuffer, pEASData->pMixBuffer, numSamples);
        temp = (temp * pEASData->masterGain) >> 15;
        if (temp > 32767)
            gain = 32767;
        else
            gain = (EAS_U16) temp;
    }
    else
        gain = (EAS_U16) pEASData->masterGain;
#else
    gain = (EAS_U16) pEASData->masterGain;
#endif

    /* Not using all the gain bits for now
     * Reduce the input to the compressor by 6dB to prevent saturation
     */
#ifdef _COMPRESSOR_ENABLED
    if (pEASData->effectsModules[EAS_MODULE_COMPRESSOR].effectData)
        gain = gain >> 5;
    else
        gain = gain >> 4;
#else
    gain = gain >> 4;
#endif

    /* convert 32-bit mix buffer to 16-bit output format */
#if (NUM_OUTPUT_CHANNELS == 2)
    if (pEASData->midibnLimiterOn)   /* MIDIBN local modification: with the limiter on, it is the last stage (volume, reverb, then limiter) and ends this
                                      * function (the other effect modules below are not built in this player; off = the unchanged code path) */
    {
        MIDIBN_FinishMixLimited(pEASData, gain, numSamples);
        return;
    }
    {   /* the real height of the mix before the library saturates it (same arithmetic as SynthMasterGain) */
        EAS_I32 *pm = pEASData->pMixBuffer;
        EAS_I32 km, nm = (EAS_I32) ((EAS_U16) numSamples * 2);
        EAS_U32 hi = pEASData->midibnPrePeak;
        for (km = 0; km < nm; km++)
        {
            long long v = ((long long) (pm[km] >> 7) * (EAS_I32) gain) >> 9;
            EAS_U32 a = (EAS_U32) (v < 0 ? (v < -2147483647LL ? 2147483647LL : -v) : (v > 2147483647LL ? 2147483647LL : v));
            if (a > hi) hi = a;
        }
        pEASData->midibnPrePeak = hi;
    }
    SynthMasterGain(pEASData->pMixBuffer, pEASData->pOutputAudioBuffer, gain, (EAS_U16) ((EAS_U16) numSamples * 2));
#else
    if (pEASData->midibnLimiterOn)   /* MIDIBN local modification: the mono build's output limiter (MIDIBN_FinishMixLimited below) */
    {
        MIDIBN_FinishMixLimited(pEASData, gain, numSamples);
        return;
    }
    {   /* the real height of the mix before the library saturates it (as in the stereo branch) */
        EAS_I32 *pm = pEASData->pMixBuffer;
        EAS_I32 km, nm = (EAS_I32) (EAS_U16) numSamples;
        EAS_U32 hi = pEASData->midibnPrePeak;
        for (km = 0; km < nm; km++)
        {
            long long v = ((long long) (pm[km] >> 7) * (EAS_I32) gain) >> 9;
            EAS_U32 a = (EAS_U32) (v < 0 ? (v < -2147483647LL ? 2147483647LL : -v) : (v > 2147483647LL ? 2147483647LL : v));
            if (a > hi) hi = a;
        }
        pEASData->midibnPrePeak = hi;
    }
    SynthMasterGain(pEASData->pMixBuffer, pEASData->pOutputAudioBuffer, gain, (EAS_U16) numSamples);
#endif

#ifdef _ENHANCER_ENABLED
    /* enhancer effect */
    if (pEASData->effectsModules[EAS_MODULE_ENHANCER].effectData)
        (*pEASData->effectsModules[EAS_MODULE_ENHANCER].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_ENHANCER].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

#ifdef _GRAPHIC_EQ_ENABLED
    /* graphic EQ effect */
    if (pEASData->effectsModules[EAS_MODULE_GRAPHIC_EQ].effectData)
        (*pEASData->effectsModules[EAS_MODULE_GRAPHIC_EQ].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_GRAPHIC_EQ].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

#ifdef _COMPRESSOR_ENABLED
    /* compressor effect */
    if (pEASData->effectsModules[EAS_MODULE_COMPRESSOR].effectData)
        (*pEASData->effectsModules[EAS_MODULE_COMPRESSOR].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_COMPRESSOR].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

#ifdef _WOW_ENABLED
    /* WOW requires a 32-bit buffer, borrow the mix buffer and
     * pass it as the destination buffer
     */
    /*lint -e{740} temporarily passing a parameter through an existing I/F */
    if (pEASData->effectsModules[EAS_MODULE_WOW].effectData)
        (*pEASData->effectsModules[EAS_MODULE_WOW].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_WOW].effectData,
            pEASData->pOutputAudioBuffer,
            (EAS_PCM*) pEASData->pMixBuffer,
            numSamples);
#endif

#ifdef _TONECONTROLEQ_ENABLED
    /* ToneControlEQ effect */
    if (pEASData->effectsModules[EAS_MODULE_TONECONTROLEQ].effectData)
        (*pEASData->effectsModules[EAS_MODULE_TONECONTROLEQ].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_TONECONTROLEQ].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

#ifdef _REVERB_ENABLED
    /* Reverb effect */
    if (pEASData->effectsModules[EAS_MODULE_REVERB].effectData)
        (*pEASData->effectsModules[EAS_MODULE_REVERB].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_REVERB].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

#ifdef _CHORUS_ENABLED
    /* Chorus effect */
    if (pEASData->effectsModules[EAS_MODULE_CHORUS].effectData)
        (*pEASData->effectsModules[EAS_MODULE_CHORUS].effect->pfProcess)
            (pEASData->effectsModules[EAS_MODULE_CHORUS].effectData,
            pEASData->pOutputAudioBuffer,
            pEASData->pOutputAudioBuffer,
            numSamples);
#endif

}

/* MIDIBN local modification: SynthMasterGain's arithmetic, (mix >> 7) * gain >> 9, in 64 bits. Where EAS_I32 is
 * 32 bits (Windows, where long is 32-bit) the 32-bit product wrapped once the mix was 128 times (42 dB) above full scale, and the
 * limiter then received a sign-flipped wave (loud crackle) instead of a loud one. Held within +-2^30 so that the reverb's wet
 * signal added after it cannot wrap either; up to that height (32,768 times full scale) the result is the same as before where
 * EAS_I32 is 64 bits (Android arm64, Linux). Test: platform/android/synth/tests/sv_limiter_wrap_test.c. */
static EAS_I32 MIDIBN_MasterGainNoWrap (EAS_I32 mix, EAS_U16 nGain)
{
    long long v = ((long long) (mix >> 7) * (EAS_I32) nGain) >> 9;
    return (EAS_I32) (v > 0x3FFFFFFFLL ? 0x3FFFFFFFLL : (v < -0x3FFFFFFFLL ? -0x3FFFFFFFLL : v));
}

/*----------------------------------------------------------------------------
 * The limiter's gain law (MIDIBN local modification; Apache 2.0 section 4(b)), shared by the stereo and mono builds
 *----------------------------------------------------------------------------
 * The gain (16.16, 65536 = unity) needed for a frame is ceiling / peak. Looking ahead INSIDE the block (no added delay), the gain may
 * fall by at most MIDIBN_ATTACK_SLOPE per sample, so a peak later in the block is met by a smooth fall. The gain is never above the
 * need, so the output never passes the ceiling.
 * Recovery: until 12-13 the gain recovered by 30 / 65536 of the MISSING gain per sample. At 28 dB of reduction that is
 * about 0.1 dB per sample: between two crests of a low note the gain rose by dBs and the next crest pulled it down again, a gain
 * moving at audio rate that was heard as distortion (19.7 % at 60 Hz, 5.9 % at 440 Hz; tests/sv_limiter_distortion_test.c). Now:
 *   - hold: after the gain was pulled down, or while peaks keep needing about the present gain (within 1/64, 0.14 dB), the gain
 *     stays where it is for pRate->limiterHold samples (20 ms: longer than half a period of the lowest piano note, A0 at 27.5 Hz, so a
 *     steady tone's crests come back before the hold ends and its gain does not move at all);
 *   - release: then it recovers in the dB domain, the dB reduction falling with a time constant of 99 ms at any depth (the old
 *     release's time constant near unity), until a peak needs about the present gain again (hold) or it reaches unity.
 * The release step is gain * a * -ln(gain): a 33-entry table of -ln over one octave plus the octave count; one 64-bit multiply
 * per releasing sample, nothing while holding or at unity (cheap on a 386). While the gain is unity and no frame passes the
 * ceiling the output is exactly the input (bit-identical to the limiter before an earlier change, which did the same then).
 * Stage 2 (the output) also counts the output samples at the ceiling (midibnCeilingHits) and keeps the largest gain change within
 * one block as the smallest ratio lowest / highest gain of a block (midibnSwingRatio, 16.16; MIDIBN_TakeLimiterStats).
 *----------------------------------------------------------------------------
*/
#define MIDIBN_CEILING              32766
#define MIDIBN_ATTACK_SLOPE         1024     /* the gain (16.16) may fall by at most this per sample */
/* the release's a = 1 / (99 ms * rate) in 2^-24 units (7686 at 22,050 Hz, 10592 at 16,000 Hz), integer arithmetic only */
#define MIDIBN_LN2_16               45426    /* ln 2 in 16.16 */

/* -ln(x / 65536) * 65536 for x = 32768 + 1024 i, i = 0..32 (x from one half to one) */
static const EAS_I32 midibnNegLn[33] =
{
    45426, 43409, 41453, 39553, 37707, 35911, 34164, 32461, 30802, 29184, 27605, 26063, 24556, 23083, 21643, 20233, 18854,
    17502, 16178, 14880, 13608, 12360, 11135, 9932, 8751, 7591, 6451, 5331, 4230, 3146, 2081, 1032, 0
};

/* the gain after one release step from g (0 < g < 65536): g + g * a * -ln(g), rounded up so it always reaches unity */
#if defined(_MSC_VER)
#define MIDIBN_FORCE_INLINE __forceinline
#else
#define MIDIBN_FORCE_INLINE __inline__ __attribute__((always_inline))
#endif
static MIDIBN_FORCE_INLINE EAS_I32 MIDIBN_ReleaseStep (EAS_I32 g, EAS_I32 releaseA24)   /* inlined as before */
{
    EAS_I32 x = g, e = 0, i, f, ln;

    while (x < 32768)
    {
        x <<= 1;
        e++;
    }
    i = (x - 32768) >> 10;
    f = (x - 32768) & 1023;
    ln = e * MIDIBN_LN2_16 + midibnNegLn[i] - (((midibnNegLn[i] - midibnNegLn[i + 1]) * f) >> 10);
    return g + (EAS_I32) (((long long) (g * releaseA24) * ln + ((1LL << 40) - 1)) >> 40);
}

/* Limits numFrames (at most one block) frames of ch (1 or 2) channels of pBuf in place; writes the 16-bit result to pOut if not
 * NULL. *pGain is the stage's gain in 16.16 (0 = unity), *pHold its hold samples left. pStats: the counters to add to (stage 2) or
 * NULL. Returns 1 if the gain was below unity at any frame. */
/* the body takes the row's hold and release as arguments and is always inlined, so MIDIBN_LimitCore below can give
 * it CONSTANTS for the rows a build carries: with run-time values the 32-bit builds kept the gain on the stack in the per-sample
 * loop (two stages per block), which the 486 paid for. Same arithmetic either way (identical output). */
static MIDIBN_FORCE_INLINE EAS_I32 MIDIBN_LimitCoreAt (const EAS_I32 limiterHold, const EAS_I32 limiterReleaseA24, EAS_I32 *pBuf,
    EAS_PCM *pOut, EAS_I32 numFrames, EAS_I32 ch, EAS_I32 *pGain, EAS_I32 *pHold, S_EAS_DATA *pStats)
{
    EAS_I32 need[EAS_MAX_BLOCK_FRAMES];
    EAS_I32 g = *pGain, hold = *pHold, k, c, limited = 0, gLo, gHi;
    EAS_U32 hits = 0;

    if (g <= 0 || g > 65536)
        g = 65536;
    if (hold < 0 || hold > limiterHold)
        hold = 0;
    if (numFrames > EAS_MAX_BLOCK_FRAMES)
        numFrames = EAS_MAX_BLOCK_FRAMES;
    gLo = gHi = g;
    for (k = 0; k < numFrames; k++)
    {
        long long peak = 0;

        for (c = 0; c < ch; c++)
        {
            long long v = pBuf[ch * k + c];
            if (v < 0)
                v = -v;
            if (v > peak)
                peak = v;
        }
        if (peak > MIDIBN_CEILING)
        {
            long long n = ((long long) MIDIBN_CEILING << 16) / peak;
            need[k] = n < 1 ? 1 : (EAS_I32) n;
        }
        else
            need[k] = 65536;
    }
    for (k = numFrames - 2; k >= 0; k--)   /* look ahead inside the block: the gain may fall by at most the slope per sample */
        if (need[k] > need[k + 1] + MIDIBN_ATTACK_SLOPE)
            need[k] = need[k + 1] + MIDIBN_ATTACK_SLOPE;
    for (k = 0; k < numFrames; k++)
    {
        EAS_I32 n = need[k];

        if (n < g)
        {
            g = n;                                   /* attack */
            hold = limiterHold;
        }
        else if (g < 65536)
        {
            if (n < 65536 && n - g <= (g >> 6))
                hold = limiterHold;                  /* a peak needs about the present gain: hold it */
            else if (hold > 0)
                hold--;
            else
            {
                EAS_I32 rel = MIDIBN_ReleaseStep(g, limiterReleaseA24);
                if (rel > n)
                    rel = n;
                g = rel > 65536 ? 65536 : rel;
            }
        }
        if (g < 65536)
        {
            limited = 1;
            if (g < gLo) gLo = g;
            if (g > gHi) gHi = g;
            for (c = 0; c < ch; c++)
            {
                long long o = ((long long) pBuf[ch * k + c] * g) >> 16;
                if (o > 32767) o = 32767; else if (o < -32768) o = -32768;   /* backstop; the gain keeps the values under the ceiling */
                if (o >= MIDIBN_CEILING || o <= -MIDIBN_CEILING)
                    hits++;
                pBuf[ch * k + c] = (EAS_I32) o;
            }
        }
        else
        {
            gHi = 65536;
            for (c = 0; c < ch; c++)
            {
                EAS_I32 o = pBuf[ch * k + c];                  /* unity: unchanged (the need is unity, so |o| <= ceiling) */
                if (o >= MIDIBN_CEILING || o <= -MIDIBN_CEILING)
                    hits++;
            }
        }
        if (pOut != NULL)
            for (c = 0; c < ch; c++)
                pOut[ch * k + c] = (EAS_PCM) pBuf[ch * k + c];
    }
    if (pStats != NULL)
    {
        pStats->midibnCeilingHits += hits;
        if (gLo < gHi)
        {
            EAS_I32 r = (EAS_I32) (((long long) gLo << 16) / gHi);
            if (pStats->midibnSwingRatio <= 0 || r < pStats->midibnSwingRatio)
                pStats->midibnSwingRatio = r;
        }
    }
    *pGain = g;
    *pHold = hold;
    return limited;
}

/* One limiter stage at the row's hold and release: constants for the rows this build carries (compared by value, so the constant
 * call is used only when it computes exactly what the row's values would), the row's own values for any other row. */
#if defined(_MSC_VER)
#define MIDIBN_NO_INLINE __declspec(noinline)
#else
#define MIDIBN_NO_INLINE __attribute__((noinline))
#endif
/* each its own function, so each compiles like the single-rate limiter did (one copy inlined into a shared caller got other registers) */
#define MIDIBN_LIMIT_AT_RATE(name, rate) \
static MIDIBN_NO_INLINE EAS_I32 name (EAS_I32 *pBuf, EAS_PCM *pOut, EAS_I32 numFrames, EAS_I32 ch, EAS_I32 *pGain, EAS_I32 *pHold, S_EAS_DATA *pStats) \
{ \
    return MIDIBN_LimitCoreAt(EAS_RATE_LIMITER_HOLD(rate), EAS_RATE_LIMITER_A24(rate), pBuf, pOut, numFrames, ch, pGain, pHold, pStats); \
}
#if defined(MIDIBN_SV_MULTI_RATE)
MIDIBN_LIMIT_AT_RATE(MIDIBN_LimitAt22050, 22050)
MIDIBN_LIMIT_AT_RATE(MIDIBN_LimitAt16000, 16000)
#else
MIDIBN_LIMIT_AT_RATE(MIDIBN_LimitAtFixed, _OUTPUT_SAMPLE_RATE)
#endif

static EAS_I32 MIDIBN_LimitCore (const S_EAS_RATE *pRate, EAS_I32 *pBuf, EAS_PCM *pOut, EAS_I32 numFrames, EAS_I32 ch, EAS_I32 *pGain, EAS_I32 *pHold,
    S_EAS_DATA *pStats)
{
#if defined(MIDIBN_SV_MULTI_RATE)
    if (pRate->limiterHold == EAS_RATE_LIMITER_HOLD(22050) && pRate->limiterReleaseA24 == EAS_RATE_LIMITER_A24(22050))
        return MIDIBN_LimitAt22050(pBuf, pOut, numFrames, ch, pGain, pHold, pStats);
    if (pRate->limiterHold == EAS_RATE_LIMITER_HOLD(16000) && pRate->limiterReleaseA24 == EAS_RATE_LIMITER_A24(16000))
        return MIDIBN_LimitAt16000(pBuf, pOut, numFrames, ch, pGain, pHold, pStats);
#else
    if (pRate->limiterHold == EAS_RATE_LIMITER_HOLD(_OUTPUT_SAMPLE_RATE) && pRate->limiterReleaseA24 == EAS_RATE_LIMITER_A24(_OUTPUT_SAMPLE_RATE))
        return MIDIBN_LimitAtFixed(pBuf, pOut, numFrames, ch, pGain, pHold, pStats);
#endif
    return MIDIBN_LimitCoreAt(pRate->limiterHold, pRate->limiterReleaseA24, pBuf, pOut, numFrames, ch, pGain, pHold, pStats);
}

#if (NUM_OUTPUT_CHANNELS == 2)
/*----------------------------------------------------------------------------
 * The output limiter as the LAST stage  (MIDIBN local modification, Apache 2.0 section 4(b))
 *----------------------------------------------------------------------------
 * The order with the limiter on: Sonivox's master volume (in the voices' mix) -> reverb (its wet signal ADDED to the 32-bit mix,
 * never saturated; its input is a limited copy of the mix) -> the finer part of the volume (midibnFineGain, on dry and wet
 * together) -> the limiter -> 16-bit output. Nothing comes after the limiter, so nothing can clip after it.
 *
 * One limiter stage (MIDIBN_LimitFrames): one gain for both channels (the stereo picture does not move). The gain needed for a frame
 * is ceiling / peak. Looking ahead INSIDE the block (no added delay), the gain may fall by at most 1/64 per sample, so a loud
 * peak that comes later in the block is met by a smooth fall (about 1.5 ms from unity to one half); a peak in the first samples
 * of a block can only be met by a steeper fall. It holds for 20 ms, then recovers in dB with a time constant of 99 ms (,
 * MIDIBN_LimitCore above). The result never exceeds
 * the ceiling (the gain is never above ceiling / peak), so the saturation that follows is only a backstop that cannot act. While
 * the gain is 1.0 the audio passes unchanged (transparent). Counts the blocks in which a gain was below 1.0 (midibnLimiterBlocks).
 *
 * The ceiling is 32766, one step under the 16-bit maximum: a limited peak is therefore never counted as a clipped sample by the
 * player's clip detector (which counts 32767 and -32768).
 *----------------------------------------------------------------------------
*/
/* One stage of the stereo limiter (MIDIBN_LimitCore). pStats: the counters to add to (stage 2, the output) or NULL. */
static EAS_I32 MIDIBN_LimitFrames (const S_EAS_RATE *pRate, EAS_I32 *pBuf, EAS_PCM *pOut, EAS_I32 numFrames, EAS_I32 *pGain, EAS_I32 *pHold, S_EAS_DATA *pStats)
{
    return MIDIBN_LimitCore(pRate, pBuf, pOut, numFrames, 2, pGain, pHold, pStats);
}

extern EAS_BOOL MIDIBN_ReverbIsActive (EAS_VOID_PTR pInstData);
extern void MIDIBN_ReverbAddWet (EAS_VOID_PTR pInstData, EAS_PCM *pSrc, EAS_I32 *pMix, EAS_I32 numSamples);

/* The signal path with the limiter on, for each block of up to EAS_MAX_BLOCK_FRAMES frames:
 *   mix = the voices' mix after Sonivox's master volume (SynthMasterGain's arithmetic, no saturation)
 *   reverb active:  send = a limited copy of the mix (stage 1; the reverb's 16-bit input, so it never saturates), wet = the reverb
 *                   of the send; mix = mix + wet
 *   mix = mix * fine gain (the finer part of the volume: it scales the dry and the reverb together, so a volume change is heard
 *                   at once in the reverb tail too, and 0 percent is silence)
 *   output = limiter stage 2 on mix: the only limiter that shapes what is heard, with the ceiling as its limit whatever the volume */
void MIDIBN_FinishMixLimited (S_EAS_DATA *pEASData, EAS_U16 nGain, EAS_I32 numFrames)
{
    EAS_I32 *mix = pEASData->pMixBuffer;
    EAS_I32 tmp[2 * EAS_MAX_BLOCK_FRAMES], wet[2 * EAS_MAX_BLOCK_FRAMES];
    EAS_I32 done = 0, limited = 0;
    EAS_I32 fineFrom, fineTo;
    EAS_VOID_PTR reverb = NULL;

#ifdef _REVERB_ENABLED
    reverb = pEASData->effectsModules[EAS_MODULE_REVERB].effectData;
    if (reverb != NULL && !MIDIBN_ReverbIsActive(reverb))
        reverb = NULL;
#endif
    /* the finer part of the volume: ramped from where it was to where it is going, across this call (no click, exact silence at 0) */
    fineTo = pEASData->midibnFineGainSet ? pEASData->midibnFineGainTarget : 65536;
    fineFrom = pEASData->midibnFineGainSet ? pEASData->midibnFineGain : 65536;

    while (done < numFrames)
    {
        EAS_I32 n = numFrames - done, k;
        EAS_I32 *p = mix + 2 * done;
        EAS_PCM *out = pEASData->pOutputAudioBuffer + 2 * done;

        if (n > EAS_MAX_BLOCK_FRAMES)
            n = EAS_MAX_BLOCK_FRAMES;
        /* MIDIBottleneck (on every build since an earlier change, as in an earlier change): a silent block with the reverb off and the limiter at rest is written as
         * silence at once; every step below would give exactly zeros and leave the meter and the limiter unchanged. */
        if (reverb == NULL && pEASData->midibnLimiterGain2 == 65536)
        {
            for (k = 0; k < 2 * n && p[k] == 0; k++) {}
            if (k == 2 * n)
            {
                EAS_HWMemSet(out, 0, 2 * n * (EAS_I32) sizeof(EAS_PCM));
                done += n;
                continue;
            }
        }
        /* the same arithmetic as SynthMasterGain, without its saturation */
        for (k = 0; k < 2 * n; k++)
            p[k] = MIDIBN_MasterGainNoWrap(p[k], nGain);
        if (reverb != NULL)
        {
            MIDIBN_PROF_BEGIN(midibnT0)
            for (k = 0; k < 2 * n; k++)
            {
                tmp[k] = p[k];
                wet[k] = 0;
            }
            MIDIBN_LimitFrames(pEASData->pRate, tmp, out, n, &pEASData->midibnLimiterGain, &pEASData->midibnLimiterHold, NULL);   /* stage 1: the reverb's input (out is scratch here) */
            MIDIBN_ReverbAddWet(reverb, out, wet, n);
            for (k = 0; k < 2 * n; k++)
                p[k] += wet[k];
            MIDIBN_PROF_END(MIDIBN_PROF_REVERB, midibnT0)
        }
        {
        MIDIBN_PROF_BEGIN(midibnT1)
        /* while the volume is not moving, no 64-bit division per frame (the same result; at 100 % nothing to do) */
        if (fineFrom == fineTo)
        {
            if (fineTo != 65536)
                for (k = 0; k < 2 * n; k++)
                    p[k] = (EAS_I32) (((long long) p[k] * fineTo) >> 16);
        }
        else
        for (k = 0; k < n; k++)
        {
            long long fg = fineFrom + ((long long) (fineTo - fineFrom) * (done + k + 1)) / numFrames;

            p[2 * k] = (EAS_I32) (((long long) p[2 * k] * fg) >> 16);
            p[2 * k + 1] = (EAS_I32) (((long long) p[2 * k + 1] * fg) >> 16);
        }
        MIDIBN_PROF_END(MIDIBN_PROF_FINE, midibnT1)
        }
        {
        MIDIBN_PROF_BEGIN(midibnT2)
        for (k = 0; k < 2 * n; k++)   /* the real height before the limiter */
        {
            long long v = p[k] < 0 ? -(long long) p[k] : (long long) p[k];
            if (v > 2147483647LL) v = 2147483647LL;
            if ((EAS_U32) v > pEASData->midibnPrePeak) pEASData->midibnPrePeak = (EAS_U32) v;
        }
        MIDIBN_PROF_END(MIDIBN_PROF_METER, midibnT2)
        }
        {
        MIDIBN_PROF_BEGIN(midibnT3)
        limited |= MIDIBN_LimitFrames(pEASData->pRate, p, out, n, &pEASData->midibnLimiterGain2, &pEASData->midibnLimiterHold2, pEASData);   /* stage 2: the output */
        MIDIBN_PROF_END(MIDIBN_PROF_LIMIT, midibnT3)
        }
        done += n;
    }
    if (pEASData->midibnFineGainSet)
        pEASData->midibnFineGain = fineTo;
    pEASData->midibnLimiterBlocks += (EAS_U32) limited;
}
#else
/*----------------------------------------------------------------------------
 * The output limiter for the MONO build (MIDIBN local modification; Apache 2.0 section 4(b))
 *----------------------------------------------------------------------------
 * The stereo limiter above with one channel: the same ceiling, attack slope (look-ahead inside the block) and release, the same finer
 * part of the volume and meter. The mono build has no reverb (Sonivox's reverb is stereo only), so there is no stage 1.
*/
static EAS_I32 MIDIBN_LimitMono (const S_EAS_RATE *pRate, EAS_I32 *pBuf, EAS_PCM *pOut, EAS_I32 numFrames, EAS_I32 *pGain, EAS_I32 *pHold, S_EAS_DATA *pStats)
{
    return MIDIBN_LimitCore(pRate, pBuf, pOut, numFrames, 1, pGain, pHold, pStats);
}

void MIDIBN_FinishMixLimited (S_EAS_DATA *pEASData, EAS_U16 nGain, EAS_I32 numFrames)
{
    EAS_I32 *mix = pEASData->pMixBuffer;
    EAS_I32 done = 0, limited = 0;
    EAS_I32 fineTo = pEASData->midibnFineGainSet ? pEASData->midibnFineGainTarget : 65536;
    EAS_I32 fineFrom = pEASData->midibnFineGainSet ? pEASData->midibnFineGain : 65536;

    while (done < numFrames)
    {
        EAS_I32 n = numFrames - done, k;
        EAS_I32 *p = mix + done;
        EAS_PCM *out = pEASData->pOutputAudioBuffer + done;

        if (n > EAS_MAX_BLOCK_FRAMES)
            n = EAS_MAX_BLOCK_FRAMES;
        if (pEASData->midibnLimiterGain2 == 65536)   /* a silent block with the limiter at rest: silence at once */
        {
            for (k = 0; k < n && p[k] == 0; k++) {}
            if (k == n)
            {
                EAS_HWMemSet(out, 0, n * (EAS_I32) sizeof(EAS_PCM));
                done += n;
                continue;
            }
        }
        for (k = 0; k < n; k++)
            p[k] = MIDIBN_MasterGainNoWrap(p[k], nGain);
        if (fineFrom == fineTo)
        {
            if (fineTo != 65536)
                for (k = 0; k < n; k++)
                    p[k] = (EAS_I32) (((long long) p[k] * fineTo) >> 16);
        }
        else
        for (k = 0; k < n; k++)
        {
            long long fg = fineFrom + ((long long) (fineTo - fineFrom) * (done + k + 1)) / numFrames;
            p[k] = (EAS_I32) (((long long) p[k] * fg) >> 16);
        }
        for (k = 0; k < n; k++)
        {
            long long v = p[k] < 0 ? -(long long) p[k] : (long long) p[k];
            if (v > 2147483647LL) v = 2147483647LL;
            if ((EAS_U32) v > pEASData->midibnPrePeak) pEASData->midibnPrePeak = (EAS_U32) v;
        }
        limited |= MIDIBN_LimitMono(pEASData->pRate, p, out, n, &pEASData->midibnLimiterGain2, &pEASData->midibnLimiterHold2, pEASData);
        done += n;
    }
    if (pEASData->midibnFineGainSet)
        pEASData->midibnFineGain = fineTo;
    pEASData->midibnLimiterBlocks += (EAS_U32) limited;
}
#endif

#ifndef NATIVE_EAS_KERNEL
/*----------------------------------------------------------------------------
 * SynthMasterGain
 *----------------------------------------------------------------------------
 * Purpose:
 * Mixes down audio from 32-bit to 16-bit target buffer
 *
 * Inputs:
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
void SynthMasterGain (long *pInputBuffer, EAS_PCM *pOutputBuffer, EAS_U16 nGain, EAS_U16 numSamples) {

    /* loop through the buffer */
    while (numSamples) {
        long s;

        numSamples--;
        /* read a sample from the input buffer and add some guard bits */
        s = *pInputBuffer++;

        /* add some guard bits */
        /*lint -e{704} <avoid divide for performance>*/
        s = s >> 7;

        /* apply master gain */
        s *= (long) nGain;

        /* shift to lower 16-bits */
        /*lint -e{704} <avoid divide for performance>*/
        s = s >> 9;

        /* saturate */
        s = SATURATE(s);

        *pOutputBuffer++ = (EAS_PCM)s;
    }
}
#endif

/*----------------------------------------------------------------------------
 * EAS_MixEngineShutdown()
 *----------------------------------------------------------------------------
 * Purpose:
 * Shuts down effects modules and deallocates memory
 *
 * Inputs:
 * pEASData         - instance data
 * pInstData        - instance data handle
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT EAS_MixEngineShutdown (S_EAS_DATA *pEASData)
{

    /* check Configuration Module for static memory allocation */
    if (!pEASData->staticMemoryModel && (pEASData->pMixBuffer != NULL))
        EAS_HWFree(pEASData->hwInstData, pEASData->pMixBuffer);

    return EAS_SUCCESS;
}

#ifdef UNIFIED_MIXER
#ifndef NATIVE_MIX_STREAM
/*----------------------------------------------------------------------------
 * EAS_MixStream
 *----------------------------------------------------------------------------
 * Mix a 16-bit stream into a 32-bit buffer
 *
 * pInputBuffer 16-bit input buffer
 * pMixBuffer   32-bit mix buffer
 * numSamples   number of samples to mix
 * gainLeft     initial gain left or mono
 * gainRight    initial gain right
 * gainLeft     left gain increment per sample
 * gainRight    right gain increment per sample
 * flags        bit 0 = stereo source
 *              bit 1 = stereo output
 *----------------------------------------------------------------------------
*/
void EAS_MixStream (EAS_PCM *pInputBuffer, EAS_I32 *pMixBuffer, EAS_I32 numSamples, EAS_I32 gainLeft, EAS_I32 gainRight, EAS_I32 gainIncLeft, EAS_I32 gainIncRight, EAS_I32 flags)
{
    EAS_I32 temp;
    EAS_INT src, dest;

    /* NOTE: There are a lot of optimizations that can be done
     * in the native implementations based on register
     * availability, etc. For example, it may make sense to
     * break this down into 8 separate routines:
     *
     * 1. Mono source to mono output
     * 2. Mono source to stereo output
     * 3. Stereo source to mono output
     * 4. Stereo source to stereo output
     * 5. Mono source to mono output - no gain change
     * 6. Mono source to stereo output - no gain change
     * 7. Stereo source to mono output - no gain change
     * 8. Stereo source to stereo output - no gain change
     *
     * Other possibilities include loop unrolling, skipping
     * a gain calculation every 2 or 4 samples, etc.
     */

    /* no gain change, use fast loops */
    if ((gainIncLeft == 0) && (gainIncRight == 0))
    {
        switch (flags & (MIX_FLAGS_STEREO_SOURCE | MIX_FLAGS_STEREO_OUTPUT))
        {
            /* mono to mono */
            case 0:
                gainLeft >>= 15;
                for (src = dest = 0; src < numSamples; src++, dest++)
                {

                    pMixBuffer[dest] += (pInputBuffer[src] * gainLeft) >> NUM_MIXER_GUARD_BITS;
                }
                break;

            /* mono to stereo */
            case MIX_FLAGS_STEREO_OUTPUT:
                gainLeft >>= 15;
                gainRight >>= 15;
                for (src = dest = 0; src < numSamples; src++, dest+=2)
                {
                    pMixBuffer[dest] += (pInputBuffer[src] * gainLeft) >> NUM_MIXER_GUARD_BITS;
                    pMixBuffer[dest+1] += (pInputBuffer[src] * gainRight) >> NUM_MIXER_GUARD_BITS;
                }
                break;

            /* stereo to mono */
            case MIX_FLAGS_STEREO_SOURCE:
                gainLeft >>= 15;
                gainRight >>= 15;
                for (src = dest = 0; src < numSamples; src+=2, dest++)
                {
                    temp = (pInputBuffer[src] * gainLeft) >> NUM_MIXER_GUARD_BITS;
                    temp += ((pInputBuffer[src+1] * gainRight) >> NUM_MIXER_GUARD_BITS);
                    pMixBuffer[dest] += temp;
                }
                break;

            /* stereo to stereo */
            case MIX_FLAGS_STEREO_SOURCE | MIX_FLAGS_STEREO_OUTPUT:
                gainLeft >>= 15;
                gainRight >>= 15;
                for (src = dest = 0; src < numSamples; src+=2, dest+=2)
                {
                    pMixBuffer[dest] += (pInputBuffer[src] * gainLeft) >> NUM_MIXER_GUARD_BITS;
                    pMixBuffer[dest+1] += (pInputBuffer[src+1] * gainRight) >> NUM_MIXER_GUARD_BITS;
                }
                break;
        }
    }

    /* gain change - do gain increment */
    else
    {
        switch (flags & (MIX_FLAGS_STEREO_SOURCE | MIX_FLAGS_STEREO_OUTPUT))
        {
            /* mono to mono */
            case 0:
                for (src = dest = 0; src < numSamples; src++, dest++)
                {
                    gainLeft += gainIncLeft;
                    pMixBuffer[dest] += (pInputBuffer[src] * (gainLeft >> 15)) >> NUM_MIXER_GUARD_BITS;
                }
                break;

            /* mono to stereo */
            case MIX_FLAGS_STEREO_OUTPUT:
                for (src = dest = 0; src < numSamples; src++, dest+=2)
                {
                    gainLeft += gainIncLeft;
                    gainRight += gainIncRight;
                    pMixBuffer[dest] += (pInputBuffer[src] * (gainLeft >> 15)) >> NUM_MIXER_GUARD_BITS;
                    pMixBuffer[dest+1] += (pInputBuffer[src] * (gainRight >> 15)) >> NUM_MIXER_GUARD_BITS;
                }
                break;

            /* stereo to mono */
            case MIX_FLAGS_STEREO_SOURCE:
                for (src = dest = 0; src < numSamples; src+=2, dest++)
                {
                    gainLeft += gainIncLeft;
                    gainRight += gainIncRight;
                    temp = (pInputBuffer[src] * (gainLeft >> 15)) >> NUM_MIXER_GUARD_BITS;
                    temp += ((pInputBuffer[src+1] * (gainRight >> 15)) >> NUM_MIXER_GUARD_BITS);
                    pMixBuffer[dest] += temp;
                }
                break;

            /* stereo to stereo */
            case MIX_FLAGS_STEREO_SOURCE | MIX_FLAGS_STEREO_OUTPUT:
                for (src = dest = 0; src < numSamples; src+=2, dest+=2)
                {
                    gainLeft += gainIncLeft;
                    gainRight += gainIncRight;
                    pMixBuffer[dest] += (pInputBuffer[src] * (gainLeft >> 15)) >> NUM_MIXER_GUARD_BITS;
                    pMixBuffer[dest+1] += (pInputBuffer[src+1] * (gainRight >> 15)) >> NUM_MIXER_GUARD_BITS;
                }
                break;
        }
    }
}
#endif
#endif

