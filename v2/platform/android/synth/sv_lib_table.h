/* one Sonivox library build as a table of its entry points, so that the synth can switch at run time between
 * the standard build (stereo, 22,050 Hz) and the speed variants (mono, 16,000 Hz, both). Sonivox fixes its channel count and rate at
 * compile time, so each variant is a separate build of the same sources with its names prefixed (sv_variant_names.h); sv_lib_table.c is
 * compiled into every build and fills in that build's table. The standard build's table is midibn_sv_lib_std (always linked). */
#ifndef MIDIBN_SV_LIB_TABLE_H
#define MIDIBN_SV_LIB_TABLE_H
#include "eas.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MIDIBN_SV_STD = 0, MIDIBN_SV_MONO = 1, MIDIBN_SV_R16K = 2, MIDIBN_SV_MONO_R16K = 3, MIDIBN_SV_VARIANTS = 4 };

typedef struct MIDIBN_SvLib {
    int variant;               /* MIDIBN_SV_* */
    int sample_rate;           /* _OUTPUT_SAMPLE_RATE of this build */
    int channels;              /* NUM_OUTPUT_CHANNELS of this build */
    int block_frames;          /* BUFFER_SIZE_IN_MONO_SAMPLES: frames per Render call */
    int has_reverb;            /* the mono builds have none (Sonivox's reverb is stereo only) */
    const S_EAS_LIB_CONFIG* (*Config)(void);
    EAS_RESULT (*Init)(EAS_DATA_HANDLE* ppEASData);
    EAS_RESULT (*Shutdown)(EAS_DATA_HANDLE pEASData);
    EAS_RESULT (*Render)(EAS_DATA_HANDLE pEASData, EAS_PCM* pOut, EAS_I32 numRequested, EAS_I32* pNumGenerated);
    EAS_RESULT (*SetParameter)(EAS_DATA_HANDLE pEASData, EAS_I32 module, EAS_I32 param, EAS_I32 value);
    EAS_RESULT (*OpenMIDIStream)(EAS_DATA_HANDLE pEASData, EAS_HANDLE* pStreamHandle, EAS_HANDLE streamHandle);
    EAS_RESULT (*WriteMIDIStream)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_U8* pBuffer, EAS_I32 count);
    EAS_RESULT (*CloseMIDIStream)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle);
    EAS_RESULT (*SetStreamPolyphony)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
    EAS_I32 (*StreamActiveVoices)(EAS_HANDLE streamHandle);
    EAS_I32 (*MaxVoices)(void);
    EAS_RESULT (*SetMasterVolume)(EAS_DATA_HANDLE pEASData, EAS_I32 volume);
    void (*SetLimiter)(EAS_DATA_HANDLE pEASData, EAS_I32 on);
    void (*SetFineGain)(EAS_DATA_HANDLE pEASData, EAS_I32 target, EAS_I32 current);
    EAS_I32 (*FineGain)(EAS_DATA_HANDLE pEASData);
    EAS_U32 (*LimiterBlocks)(EAS_DATA_HANDLE pEASData);
    EAS_U32 (*TakePrePeak)(EAS_DATA_HANDLE pEASData);
    void (*TakeLimiterStats)(EAS_DATA_HANDLE pEASData, EAS_U32* ceilingHits, EAS_I32* swingRatio);   //
    void (*VoiceCounters)(EAS_DATA_HANDLE pEASData, EAS_U32* out);
    EAS_I32 (*ShedReleasingVoices)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 maxCount, EAS_I32* releasing);
    void (*SetNotesOffFade)(EAS_DATA_HANDLE pEASData, EAS_I32 fade);
    void (*SetFastRelease)(EAS_DATA_HANDLE pEASData, EAS_I32 on);
    void (*SetBehind)(EAS_DATA_HANDLE pEASData, EAS_I32 behind);
    void (*SetSameKeyLimit)(EAS_DATA_HANDLE pEASData, EAS_I32 limit);
    void (*SetStealRule)(EAS_DATA_HANDLE pEASData, EAS_I32 rule);   // 0 least audible, 1 Sonivox original, 2 oldest, 3 quietest
    /* DLS: a parsed collection holds rate-dependent values, so it belongs to one build (parse it again for another variant) */
    void* (*ParseDLS)(int (*readAt)(void*, void*, int, int), int (*sizeOf)(void*), void* handle, EAS_RESULT* pResult);
    void (*AddRefDLS)(void* dls);
    void (*ReleaseDLS)(void* dls);
    EAS_RESULT (*SetStreamDLS)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, void* dls);
    void (*VoiceTables)(EAS_DATA_HANDLE pEASData, EAS_I32* cap, EAS_U32* grows);   // room in the voice tables, grows at note starts
    /* the voice limit without growing the tables (render thread), and the room grown on another thread (sonivox_midi_stream.c) */
    EAS_RESULT (*SetStreamPolyphonyKeepRoom)(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
    void* (*PrepareVoiceRoom)(EAS_I32 voices);
    EAS_I32 (*AdoptVoiceRoom)(EAS_DATA_HANDLE pEASData, void* room);
    void (*FreeVoiceRoom)(void* room);
} MIDIBN_SvLib;

extern const MIDIBN_SvLib midibn_sv_lib_std;
/* The other three tables: the 16,000 Hz one from MIDIBN_SV_MULTI_RATE, the two mono ones from the mono path (MIDIBN_SV_MONO_PATH). */
extern const MIDIBN_SvLib midibn_sv_lib_mono;
extern const MIDIBN_SvLib midibn_sv_lib_r16k;
extern const MIDIBN_SvLib midibn_sv_lib_mono_r16k;

#ifdef __cplusplus
}
#endif
#endif
