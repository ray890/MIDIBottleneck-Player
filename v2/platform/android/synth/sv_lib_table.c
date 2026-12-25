/* this build's table of Sonivox entry points (sv_lib_table.h). Compiled into each library build with that build's
 * defines; in a variant build sv_variant_names.h is force-included with MIDIBN_SV_PREFIX, so every name below is the prefixed one.
 * MIDIBN_SV_TABLE names the table (midibn_sv_lib_std when not set). */
#include "eas.h"
#include "eas_audioconst.h"
#include "sv_lib_table.h"

EAS_RESULT MIDIBN_SetStreamPolyphony(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
EAS_I32 MIDIBN_StreamActiveVoices(EAS_HANDLE streamHandle);
EAS_I32 MIDIBN_MaxVoices(void);
EAS_RESULT MIDIBN_SetMasterVolume(EAS_DATA_HANDLE pEASData, EAS_I32 volume);
void MIDIBN_SetLimiter(EAS_DATA_HANDLE pEASData, EAS_I32 on);
void MIDIBN_SetFineGain(EAS_DATA_HANDLE pEASData, EAS_I32 target, EAS_I32 current);
EAS_I32 MIDIBN_FineGain(EAS_DATA_HANDLE pEASData);
EAS_U32 MIDIBN_LimiterBlocks(EAS_DATA_HANDLE pEASData);
EAS_U32 MIDIBN_TakePrePeak(EAS_DATA_HANDLE pEASData);
void MIDIBN_TakeLimiterStats(EAS_DATA_HANDLE pEASData, EAS_U32* ceilingHits, EAS_I32* swingRatio);
void MIDIBN_VoiceCounters(EAS_DATA_HANDLE pEASData, EAS_U32* out);
void MIDIBN_VoiceTables(EAS_DATA_HANDLE pEASData, EAS_I32* cap, EAS_U32* grows);
EAS_RESULT MIDIBN_SetStreamPolyphonyKeepRoom(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);
void* MIDIBN_PrepareVoiceRoom(EAS_I32 voices);
EAS_I32 MIDIBN_AdoptVoiceRoom(EAS_DATA_HANDLE pEASData, void* room);
void MIDIBN_FreeVoiceRoom(void* room);
#define MIDIBN_SV_ROOM_CALLS MIDIBN_SetStreamPolyphonyKeepRoom, MIDIBN_PrepareVoiceRoom, MIDIBN_AdoptVoiceRoom, MIDIBN_FreeVoiceRoom
EAS_I32 MIDIBN_ShedReleasingVoices(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 maxCount, EAS_I32* releasing);
void MIDIBN_SetNotesOffFade(EAS_DATA_HANDLE pEASData, EAS_I32 fade);
void MIDIBN_SetFastRelease(EAS_DATA_HANDLE pEASData, EAS_I32 on);
void MIDIBN_SetBehind(EAS_DATA_HANDLE pEASData, EAS_I32 behind);
void MIDIBN_SetSameKeyLimit(EAS_DATA_HANDLE pEASData, EAS_I32 limit);
void MIDIBN_SetStealRule(EAS_DATA_HANDLE pEASData, EAS_I32 rule);
void* MIDIBN_ParseDLS(int (*readAt)(void*, void*, int, int), int (*sizeOf)(void*), void* handle, EAS_RESULT* pResult);
void MIDIBN_AddRefDLS(void* dls);
void MIDIBN_ReleaseDLS(void* dls);
EAS_RESULT MIDIBN_SetStreamDLS(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, void* dls);

#ifndef MIDIBN_SV_TABLE
#define MIDIBN_SV_TABLE midibn_sv_lib_std
#endif
#ifdef _REVERB_ENABLED
#define MIDIBN_SV_REVERB 1
#else
#define MIDIBN_SV_REVERB 0
#endif

#ifdef MIDIBN_SV_MULTI_RATE
/* sf2/SVXRATE.md recommendation 1): one library build runs at 22,050 or 16,000 Hz, so it
 * fills two tables: MIDIBN_SV_TABLE at 22,050 Hz (the library's own entry points) and MIDIBN_SV_TABLE_R16K at 16,000 Hz (Init,
 * Config and ParseDLS wrappers that pass the 16,000 Hz row; everything else the same code). They stay two separate objects so
 * that dls_bank.cpp's "parsed by another library" check still reads the bank again after a rate change. */
#include "eas_rate.h"
#ifndef MIDIBN_SV_TABLE_R16K
#define MIDIBN_SV_TABLE_R16K midibn_sv_lib_r16k
#endif
const S_EAS_RATE* MIDIBN_RateRow(EAS_I32 sampleRate);
const S_EAS_LIB_CONFIG* MIDIBN_ConfigRate(const S_EAS_RATE* pRate);
EAS_RESULT EAS_InitRate(EAS_DATA_HANDLE* ppEASData, const S_EAS_RATE* pRate);
void* MIDIBN_ParseDLSRate(int (*readAt)(void*, void*, int, int), int (*sizeOf)(void*), void* handle, EAS_RESULT* pResult, const S_EAS_RATE* pRate);
static const S_EAS_LIB_CONFIG* MIDIBN_Config16k(void) { return MIDIBN_ConfigRate(MIDIBN_RateRow(16000)); }
static EAS_RESULT MIDIBN_Init16k(EAS_DATA_HANDLE* ppEASData) { return EAS_InitRate(ppEASData, MIDIBN_RateRow(16000)); }
static void* MIDIBN_ParseDLS16k(int (*readAt)(void*, void*, int, int), int (*sizeOf)(void*), void* handle, EAS_RESULT* pResult)
{
    return MIDIBN_ParseDLSRate(readAt, sizeOf, handle, pResult, MIDIBN_RateRow(16000));
}
#if (NUM_OUTPUT_CHANNELS == 1)
#define MIDIBN_SV_THIS MIDIBN_SV_MONO
#define MIDIBN_SV_THIS_R16K MIDIBN_SV_MONO_R16K
#else
#define MIDIBN_SV_THIS MIDIBN_SV_STD
#define MIDIBN_SV_THIS_R16K MIDIBN_SV_R16K
#endif
#define MIDIBN_SV_COMMON_CALLS \
    MIDIBN_SetStreamPolyphony, MIDIBN_StreamActiveVoices, MIDIBN_MaxVoices, MIDIBN_SetMasterVolume, MIDIBN_SetLimiter, \
    MIDIBN_SetFineGain, MIDIBN_FineGain, MIDIBN_LimiterBlocks, MIDIBN_TakePrePeak, MIDIBN_TakeLimiterStats, MIDIBN_VoiceCounters, MIDIBN_ShedReleasingVoices, \
    MIDIBN_SetNotesOffFade, MIDIBN_SetFastRelease, MIDIBN_SetBehind, MIDIBN_SetSameKeyLimit, MIDIBN_SetStealRule
const MIDIBN_SvLib MIDIBN_SV_TABLE = {
    MIDIBN_SV_THIS, 22050, NUM_OUTPUT_CHANNELS, 128, MIDIBN_SV_REVERB,
    EAS_Config, EAS_Init, EAS_Shutdown, EAS_Render, EAS_SetParameter, EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream,
    MIDIBN_SV_COMMON_CALLS,
    MIDIBN_ParseDLS, MIDIBN_AddRefDLS, MIDIBN_ReleaseDLS, MIDIBN_SetStreamDLS, MIDIBN_VoiceTables, MIDIBN_SV_ROOM_CALLS
};
const MIDIBN_SvLib MIDIBN_SV_TABLE_R16K = {
    MIDIBN_SV_THIS_R16K, 16000, NUM_OUTPUT_CHANNELS, 64, MIDIBN_SV_REVERB,
    MIDIBN_Config16k, MIDIBN_Init16k, EAS_Shutdown, EAS_Render, EAS_SetParameter, EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream,
    MIDIBN_SV_COMMON_CALLS,
    MIDIBN_ParseDLS16k, MIDIBN_AddRefDLS, MIDIBN_ReleaseDLS, MIDIBN_SetStreamDLS, MIDIBN_VoiceTables, MIDIBN_SV_ROOM_CALLS
};
#ifdef MIDIBN_SV_MONO_PATH
/* SVXRATE.md recommendation 3): the stereo build's mono path (eas_monopath.h) fills the two mono tables,
 * which used to come from a separate mono build. Their Init makes a one-channel engine (no reverb: Sonivox's reverb is stereo only);
 * everything else is the same code. Separate objects again, so that dls_bank.cpp reads the bank again after a change to or from mono,
 * as it did with the separate build. */
const S_EAS_LIB_CONFIG* MIDIBN_ConfigRateChannels(const S_EAS_RATE* pRate, EAS_I32 channels);
EAS_RESULT EAS_InitRateChannels(EAS_DATA_HANDLE* ppEASData, const S_EAS_RATE* pRate, EAS_I32 channels);
static const S_EAS_LIB_CONFIG* MIDIBN_ConfigMono(void) { return MIDIBN_ConfigRateChannels(MIDIBN_RateRow(22050), 1); }
static const S_EAS_LIB_CONFIG* MIDIBN_ConfigMono16k(void) { return MIDIBN_ConfigRateChannels(MIDIBN_RateRow(16000), 1); }
static EAS_RESULT MIDIBN_InitMono(EAS_DATA_HANDLE* ppEASData) { return EAS_InitRateChannels(ppEASData, MIDIBN_RateRow(22050), 1); }
static EAS_RESULT MIDIBN_InitMono16k(EAS_DATA_HANDLE* ppEASData) { return EAS_InitRateChannels(ppEASData, MIDIBN_RateRow(16000), 1); }
const MIDIBN_SvLib midibn_sv_lib_mono = {
    MIDIBN_SV_MONO, 22050, 1, 128, 0,
    MIDIBN_ConfigMono, MIDIBN_InitMono, EAS_Shutdown, EAS_Render, EAS_SetParameter, EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream,
    MIDIBN_SV_COMMON_CALLS,
    MIDIBN_ParseDLS, MIDIBN_AddRefDLS, MIDIBN_ReleaseDLS, MIDIBN_SetStreamDLS, MIDIBN_VoiceTables, MIDIBN_SV_ROOM_CALLS
};
const MIDIBN_SvLib midibn_sv_lib_mono_r16k = {
    MIDIBN_SV_MONO_R16K, 16000, 1, 64, 0,
    MIDIBN_ConfigMono16k, MIDIBN_InitMono16k, EAS_Shutdown, EAS_Render, EAS_SetParameter, EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream,
    MIDIBN_SV_COMMON_CALLS,
    MIDIBN_ParseDLS16k, MIDIBN_AddRefDLS, MIDIBN_ReleaseDLS, MIDIBN_SetStreamDLS, MIDIBN_VoiceTables, MIDIBN_SV_ROOM_CALLS
};
#endif
#else
#if (NUM_OUTPUT_CHANNELS == 1) && (_OUTPUT_SAMPLE_RATE == 16000)
#define MIDIBN_SV_THIS MIDIBN_SV_MONO_R16K
#elif (NUM_OUTPUT_CHANNELS == 1)
#define MIDIBN_SV_THIS MIDIBN_SV_MONO
#elif (_OUTPUT_SAMPLE_RATE == 16000)
#define MIDIBN_SV_THIS MIDIBN_SV_R16K
#else
#define MIDIBN_SV_THIS MIDIBN_SV_STD
#endif

const MIDIBN_SvLib MIDIBN_SV_TABLE = {
    MIDIBN_SV_THIS, _OUTPUT_SAMPLE_RATE, NUM_OUTPUT_CHANNELS, BUFFER_SIZE_IN_MONO_SAMPLES, MIDIBN_SV_REVERB,
    EAS_Config, EAS_Init, EAS_Shutdown, EAS_Render, EAS_SetParameter, EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream,
    MIDIBN_SetStreamPolyphony, MIDIBN_StreamActiveVoices, MIDIBN_MaxVoices, MIDIBN_SetMasterVolume, MIDIBN_SetLimiter,
    MIDIBN_SetFineGain, MIDIBN_FineGain, MIDIBN_LimiterBlocks, MIDIBN_TakePrePeak, MIDIBN_TakeLimiterStats, MIDIBN_VoiceCounters, MIDIBN_ShedReleasingVoices,
    MIDIBN_SetNotesOffFade, MIDIBN_SetFastRelease, MIDIBN_SetBehind, MIDIBN_SetSameKeyLimit, MIDIBN_SetStealRule,
    MIDIBN_ParseDLS, MIDIBN_AddRefDLS, MIDIBN_ReleaseDLS, MIDIBN_SetStreamDLS, MIDIBN_VoiceTables, MIDIBN_SV_ROOM_CALLS
};
#endif
