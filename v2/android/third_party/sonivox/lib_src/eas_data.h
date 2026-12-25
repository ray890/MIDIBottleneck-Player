/*----------------------------------------------------------------------------
 *
 * File:
 * eas_data.h
 *
 * Contents and purpose:
 * This header defines all types, to support dynamic allocation of the
 * memory resources needed for persistent EAS data.
 *
 * Copyright 2004 Sonic Network Inc.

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
 *   $Revision: 842 $
 *   $Date: 2007-08-23 14:32:31 -0700 (Thu, 23 Aug 2007) $
 *----------------------------------------------------------------------------
*/

#ifndef _EAS_DATA_H
#define _EAS_DATA_H

#include <stdint.h>

#include "eas_types.h"
#include "eas_synthcfg.h"
#include "eas.h"
#include "eas_audioconst.h"
#include "eas_rate.h"
#include "eas_sndlib.h"
#include "eas_pcm.h"
#include "eas_pcmdata.h"
#include "eas_synth.h"
#include "eas_miditypes.h"
#include "eas_effects.h"

#ifdef AUX_MIXER
#include "eas_auxmixdata.h"
#endif

#ifdef JET_INTERFACE
#include "jet.h"
#endif

#ifdef _METRICS_ENABLED
#include "eas_perf.h"
#endif

#ifndef MAX_NUMBER_STREAMS
#define MAX_NUMBER_STREAMS          4
#endif

/* flags for S_EAS_STREAM */
#define STREAM_FLAGS_PARSED         1
#define STREAM_FLAGS_PAUSE          2
#define STREAM_FLAGS_LOCATE         4
#define STREAM_FLAGS_RESUME         8

/* structure for parsing a stream */
typedef struct s_eas_stream_tag
{
    void                            *pParserModule;
    EAS_U32                         time;
    EAS_U32                         frameLength;
    EAS_I32                         repeatCount;
    EAS_VOID_PTR                    handle;
    EAS_U8                          volume;
    EAS_BOOL8                       streamFlags;
} S_EAS_STREAM;

/* default master volume is -10dB */
#define DEFAULT_VOLUME              90
#define DEFAULT_STREAM_VOLUME       100
#define DEFAULT_STREAM_GAIN         14622

/* 10 dB of boost available for individual parsers */
#define STREAM_VOLUME_HEADROOM      10

/* amalgamated persistent data type */
typedef struct s_eas_data_tag
{
#ifdef _CHECKED_BUILD
    EAS_U32                         handleCheck;
#endif
    EAS_HW_DATA_HANDLE              hwInstData;

    S_EFFECTS_MODULE                effectsModules[NUM_EFFECTS_MODULES];

#ifdef _METRICS_ENABLED
    S_METRICS_INTERFACE             *pMetricsModule;
    EAS_VOID_PTR                    pMetricsData;
#endif

    EAS_I32                         *pMixBuffer;
    EAS_PCM                         *pOutputAudioBuffer;

#ifdef AUX_MIXER
    S_EAS_AUX_MIXER                 auxMixer;
#endif

#ifdef _MAXIMIZER_ENABLED
    EAS_VOID_PTR                    pMaximizerData;
#endif

    S_EAS_STREAM                    streams[MAX_NUMBER_STREAMS];

    S_VOICE_MGR                     *pVoiceMgr;

#ifdef JET_INTERFACE
    JET_DATA_HANDLE                 jetHandle;
#endif

    EAS_U32                         renderTime;
    EAS_I16                         masterGain;
    /* MIDIBN local modification: optional output limiter as the LAST stage (eas_mixer.c, MIDIBN_FinishMixLimited): after the
     * volume and after the reverb. limiterOn is set by MIDIBN_SetLimiter (sonivox_midi_stream.c); limiterGain is the gain of the
     * first stage (the dry mix, before the reverb) and limiterGain2 of the second stage (dry + reverb, after it), both in 16.16
     * fixed point (0 = not started yet = 65536 = unity); limiterBlocks counts the render blocks in which a gain was below unity.
     * fineGain / fineGainTarget: the part of the volume finer than Sonivox's own 1 dB master steps (16.16, ramped across each
     * block), applied before the limiter so the volume never changes the level after it (fineGainSet 0 = unity). */
    EAS_I32                         midibnLimiterOn;
    EAS_I32                         midibnLimiterGain;
    EAS_I32                         midibnLimiterGain2;
    EAS_U32                         midibnLimiterBlocks;
    /* the stages' hold samples left (eas_mixer.c MIDIBN_LimitCore); the output samples at the ceiling, and the smallest
     * ratio lowest / highest gain within one block (16.16; 0 = none) since MIDIBN_TakeLimiterStats last took them */
    EAS_I32                         midibnLimiterHold;
    EAS_I32                         midibnLimiterHold2;
    EAS_U32                         midibnCeilingHits;
    EAS_I32                         midibnSwingRatio;
    EAS_I32                         midibnFineGain;
    EAS_I32                         midibnFineGainTarget;
    EAS_I32                         midibnFineGainSet;
    /* the highest absolute sample (16-bit scale, so 32768 = full scale) the finished mix reached BEFORE any saturation or
     * limiting, since MIDIBN_TakePrePeak last cleared it. Limiter off: after the master volume (where the library saturates);
     * limiter on: after the master volume, reverb and fine gain, just before the limiter. */
    EAS_U32                         midibnPrePeak;
    EAS_U8                          masterVolume;
    EAS_BOOL8                       staticMemoryModel;
#ifdef FILE_HEADER_SEARCH
    EAS_BOOL8                       searchHeaderFlag;
#endif
    const S_EAS_RATE                *pRate;     /* MIDIBN: this engine's rate row (eas_rate.h), set first in EAS_Init */
    EAS_I32                         midibnChannels;   /* MIDIBN: output channels of this engine, 1 or 2 (eas_monopath.h), set with pRate */
} S_EAS_DATA;

#endif

