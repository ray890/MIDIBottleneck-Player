/*----------------------------------------------------------------------------
 * eas_monopath.h (MIDIBN local modification; Apache 2.0 section 4(b))
 *
 * Mono as a second mixing path inside the stereo library (sf2/SVXRATE.md recommendation 3), so that the player
 * carries one Sonivox instead of a separate mono build. Sonivox fixes the channel count at compile time (NUM_OUTPUT_CHANNELS), so
 * the four files whose code depends on it (eas_wtsynth.c, eas_wtengine.c, eas_dlssynth.c, eas_mixer.c) are compiled a second time
 * with NUM_OUTPUT_CHANNELS=1, without _REVERB_ENABLED (Sonivox's reverb is stereo only) and with MIDIBN_SV_MONO_COPY, this header
 * force-included: each name those files define becomes sv_m1_<name>. Both copies are today's source with today's defines, so each
 * path's per-sample loops are the code its own build had. The structures they share have one layout in both channel counts.
 *
 * The choice is made per engine (EAS_InitRateChannels sets S_EAS_DATA.midibnChannels): the voice manager calls the synth through
 * S_VOICE_MGR.midibnSynthIf (wtSynth or sv_m1_wtSynth, set in VMInitialize), and EAS_Render picks the mix engine's prep and post once
 * per block. Nothing is tested per sample. The library is built this way when MIDIBN_SV_MONO_PATH is defined.
 *
 * The list below is every global name the four files define (nm, WSL gcc, standard defines), except midibn_sv_float_filter (one switch
 * for both copies: its definition is left out of the mono copy). A name added to those files must be added here: otherwise the link
 * fails with a duplicate definition.
 *----------------------------------------------------------------------------
*/
#ifndef _EAS_MONOPATH_H
#define _EAS_MONOPATH_H

#ifdef MIDIBN_SV_MONO_COPY
#define DLS_MuteVoice sv_m1_DLS_MuteVoice
#define DLS_ReleaseVoice sv_m1_DLS_ReleaseVoice
#define DLS_StartVoice sv_m1_DLS_StartVoice
#define DLS_SustainPedal sv_m1_DLS_SustainPedal
#define DLS_UpdateVoice sv_m1_DLS_UpdateVoice
#define EAS_MixEngineInit sv_m1_EAS_MixEngineInit
#define EAS_MixEnginePost sv_m1_EAS_MixEnginePost
#define EAS_MixEnginePrep sv_m1_EAS_MixEnginePrep
#define EAS_MixEngineShutdown sv_m1_EAS_MixEngineShutdown
#define MIDIBN_FinishMixLimited sv_m1_MIDIBN_FinishMixLimited
#define SynthMasterGain sv_m1_SynthMasterGain
#define WT_Interpolate sv_m1_WT_Interpolate
#define WT_InterpolateNoLoop sv_m1_WT_InterpolateNoLoop
#define WT_NoiseGenerator sv_m1_WT_NoiseGenerator
#define WT_ProcessVoice sv_m1_WT_ProcessVoice
#define WT_VoiceFilter sv_m1_WT_VoiceFilter
#define WT_VoiceGain sv_m1_WT_VoiceGain
#define WT_CheckSampleEnd sv_m1_WT_CheckSampleEnd
#define WT_InitVoiceRange sv_m1_WT_InitVoiceRange
#define WT_SetFilterCoeffs sv_m1_WT_SetFilterCoeffs
#define WT_SetFilterCoeffsFloat sv_m1_WT_SetFilterCoeffsFloat
#define WT_UpdateLFO sv_m1_WT_UpdateLFO
#define wtSynth sv_m1_wtSynth
#endif

#endif
