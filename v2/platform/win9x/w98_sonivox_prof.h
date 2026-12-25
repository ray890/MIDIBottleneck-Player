/* profile points inside Sonivox, for the Windows 10 render profile only (never in a program for others).
 * The profile build of the Sonivox library force-includes this file (-include ... -DMIDIBN_SONIVOX_PROFILE); every other build
 * sees the empty MIDIBN_PROF_BEGIN/END fallbacks written at the top of each instrumented Sonivox file, so their code is unchanged.
 * Uses the processor's cycle counter (RDTSC, Pentium or later): the profile program is run on the development PC only.
 * The counters live in w98_sonivox_bench.cpp (midibn_prof_cycles); the benchmark prints them when they are not all zero. */
#ifndef W98_SONIVOX_PROF_H
#define W98_SONIVOX_PROF_H
#ifdef MIDIBN_SONIVOX_PROFILE
#ifdef __cplusplus
extern "C" {
#endif
extern unsigned long long midibn_prof_cycles[16];
#ifdef __cplusplus
}
#endif
static __inline__ unsigned long long midibn_rdtsc(void) { unsigned long long t; __asm__ __volatile__("rdtsc" : "=A"(t)); return t; }
#define MIDIBN_PROF_BEGIN(v) unsigned long long v = midibn_rdtsc();
#define MIDIBN_PROF_END(i, v) midibn_prof_cycles[i] += midibn_rdtsc() - (v);
/* the points (w98_sonivox_bench.cpp names them) */
#define MIDIBN_PROF_PREP 1      /* EAS_MixEnginePrep: clearing the mix buffer */
#define MIDIBN_PROF_PARSE 2     /* EAS_Render's parse step (the MIDI stream's events were already written) */
#define MIDIBN_PROF_VOICES 3    /* VMRender: every voice (control updates + the three parts below) */
#define MIDIBN_PROF_INTERP 4    /* wavetable read with interpolation (WT_Interpolate / NoLoop / noise) */
#define MIDIBN_PROF_FILTER 5    /* the per-voice low-pass filter (WT_VoiceFilter) */
#define MIDIBN_PROF_GAIN 6      /* the voice's gain and left/right placement, added into the stereo mix (WT_VoiceGain) */
#define MIDIBN_PROF_POST 7      /* EAS_MixEnginePost: master volume, reverb, limiter, 16-bit output */
#define MIDIBN_PROF_REVERB 8    /* reverb (limited path: stage 1 limiter + reverb) */
#define MIDIBN_PROF_LIMIT 9     /* limiter stage 2 + writing the 16-bit output */
#define MIDIBN_PROF_FINE 10     /* the finer part of the volume (per-frame ramp) */
#define MIDIBN_PROF_METER 11    /* the peak meter before the limiter */
#endif
#endif
