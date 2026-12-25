/*----------------------------------------------------------------------------
 * eas_rate.h (MIDIBN local modification; Apache 2.0 section 4(b))
 *
 * The output sample rate as a per-engine row instead of compile-time macros, so that one build of the library can run at
 * 22,050 Hz or 16,000 Hz (sf2/SVXRATE.md recommendation 1). Every value that today's headers derive from
 * _OUTPUT_SAMPLE_RATE is a field here. EAS_RATE_ROW fills a row with STATIC INITIALIZERS written with today's macro
 * expressions and a literal rate, so each value is folded by the compiler exactly as the macro was: never computed at run
 * time, because the 9x build's x87 arithmetic could round a double differently (SVXRATE2.md "Notes for the change").
 *
 * The row is kept per engine: S_EAS_DATA.pRate, copied into S_VOICE_MGR.pRate, S_REVERB_OBJECT.pRate and
 * S_WT_INT_FRAME.pRate. A fixed-rate build (every build today) has one row made from its macros (eas_public.c).
 *----------------------------------------------------------------------------
*/
#ifndef _EAS_RATE_H
#define _EAS_RATE_H

#include "eas_types.h"
#include "eas_audioconst.h"   /* before the EAS_MAX_* test below: a 44,100 Hz build's block is 256 */

typedef struct s_eas_rate_tag
{
    EAS_I32     sampleRate;         /* _OUTPUT_SAMPLE_RATE */
    EAS_I32     blockFrames;        /* BUFFER_SIZE_IN_MONO_SAMPLES */
    EAS_I32     updateBits;         /* SYNTH_UPDATE_PERIOD_IN_BITS */
    EAS_I32     frameLength;        /* AUDIO_FRAME_LENGTH */
    EAS_I32     dlsRateConvert;     /* DLS_RATE_CONVERT */
    EAS_I32     dlsLFOConvert;      /* DLS_LFO_FREQUENCY_CONVERT */
    EAS_I32     filterAdjust;       /* FILTER_CUTOFF_FREQ_ADJUST */
    EAS_I32     bankRetune;         /* cents added to the built-in 22,050 Hz bank's pitch (MIDIBN_SONIVOX_FOREIGN_RATE_BANK; 0 = none) */
    /* the reverb (eas_reverbdata.h), as int like the macros */
    int         reverbUpdateBits;   /* REVERB_UPDATE_PERIOD_IN_BITS */
    EAS_I32     reverbUpdateSamples;    /* REVERB_UPDATE_PERIOD_IN_SAMPLES */
    EAS_I32     reverbModuloSamples;    /* REVERB_MODULO_UPDATE_PERIOD_IN_SAMPLES */
    EAS_U16     reverbXfadeSamples;     /* (EAS_U16) REVERB_XFADE_PERIOD_IN_SAMPLES, as ReverbInit stores it */
    EAS_I16     reverbXfadeIncrement;   /* REVERB_XFADE_PHASE_INCREMENT */
    int         defaultAp0Length;   /* DEFAULT_AP0_LENGTH */
    int         defaultAp1Length;   /* DEFAULT_AP1_LENGTH */
    int         ap1In;              /* AP1_IN */
    int         delay0In;           /* DELAY0_IN */
    int         delay1In;           /* DELAY1_IN */
    int         delay0Out;          /* DELAY0_OUT */
    int         delay1Out;          /* DELAY1_OUT */
    /* the output limiter (eas_mixer.c) */
    EAS_I32     limiterHold;        /* MIDIBN_HOLD */
    EAS_I32     limiterReleaseA24;  /* MIDIBN_RELEASE_A24 */
    /* the rescale of the built-in bank's envelopes and LFOs when it plays at another rate (eas_voicemgt.c) */
    double      bankRescale;
} S_EAS_RATE;

/* One row. rate, block, bits, frame, dlsRate, dlsLFO, filterAdj, reverbBits and retune are literals (or today's macros in a
 * fixed-rate build). The derived fields repeat eas_reverbdata.h's and eas_mixer.c's expressions with the macro names spelled out. */
#define EAS_RATE_AP_SAMPLES(rate)       ((int)(((double) (double) (20.0/1000.0)) * ((double) (rate))))
#define EAS_RATE_DELAY_SAMPLES(rate)    ((int)(((double) (double) (65.0/1000.0)) * ((double) (rate))))
#define EAS_RATE_XFADE_SAMPLES(rate)    (((100.0 / 1000.0)) * (rate))
/* the output limiter's hold (20 ms) and release (MIDIBN_HOLD and MIDIBN_RELEASE_A24 before an earlier change); also used by eas_mixer.c
 * to give the limiter's per-sample loop these values as constants for the rows a build carries */
#define EAS_RATE_LIMITER_HOLD(rate)     ((rate) / 50)
#define EAS_RATE_LIMITER_A24(rate)      ((EAS_I32) ((16777216LL * 1000 + 99LL * (rate) / 2) / (99LL * (rate))))
#define EAS_RATE_ROW(rate, block, bits, frame, dlsRate, dlsLFO, filterAdj, reverbBits, retune) \
    { (rate), (block), (bits), (frame), (dlsRate), (dlsLFO), (filterAdj), (retune), \
      (reverbBits), \
      (EAS_I32)(0x1L << (reverbBits)), \
      (EAS_I32)((EAS_I32)(0x1L << (reverbBits)) -1), \
      (EAS_U16) EAS_RATE_XFADE_SAMPLES(rate), \
      (EAS_I16)(65536 / ((EAS_I16) EAS_RATE_XFADE_SAMPLES(rate) / (EAS_I16)(EAS_I32)(0x1L << (reverbBits)))), \
      (int)(((double) (17.0/1000.0))  * ((double) (rate))), \
      (int)(((double) (16.5/1000.0))  * ((double) (rate))), \
      (0 + EAS_RATE_AP_SAMPLES(rate) + 5), \
      ((0 + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_AP_SAMPLES(rate) + 5), \
      (((0 + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_DELAY_SAMPLES(rate) + 5), \
      (((0 + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_DELAY_SAMPLES(rate) - 1), \
      ((((0 + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_AP_SAMPLES(rate) + 5) + EAS_RATE_DELAY_SAMPLES(rate) + 5) + EAS_RATE_DELAY_SAMPLES(rate) - 1), \
      EAS_RATE_LIMITER_HOLD(rate), \
      EAS_RATE_LIMITER_A24(rate), \
      ((22050.0 / 128.0) / ((double) (rate) / (double) (EAS_I32)(0x1L << (bits)))) }

/* the largest block and synth update of the rows a build carries: the size of the fixed buffers */
#ifdef BUFFER_SIZE_IN_MONO_SAMPLES
#define EAS_MAX_BLOCK_FRAMES        BUFFER_SIZE_IN_MONO_SAMPLES
#define EAS_MAX_UPDATE_SAMPLES      (EAS_I32)(0x1L << SYNTH_UPDATE_PERIOD_IN_BITS)
#else
#define EAS_MAX_BLOCK_FRAMES        128
#define EAS_MAX_UPDATE_SAMPLES      (EAS_I32)(0x1L << 7)
#endif

#endif
