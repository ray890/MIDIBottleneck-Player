/*----------------------------------------------------------------------------
 *
 * File:
 * eas_synth.h
 *
 * Contents and purpose:
 * Declarations, interfaces, and prototypes for synth.
 *
 * Copyright Sonic Network Inc. 2004, 2005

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
 *   $Revision: 718 $
 *   $Date: 2007-06-08 16:43:16 -0700 (Fri, 08 Jun 2007) $
 *----------------------------------------------------------------------------
*/

#ifndef _EAS_SYNTH_H
#define _EAS_SYNTH_H

#include "eas_types.h"
#include "eas_sndlib.h"
#include "eas_rate.h"

#ifdef _WT_SYNTH
#include "eas_wtsynth.h"
#endif

#ifdef _FM_SYNTH
#include "eas_fmsynth.h"
#endif

#ifndef NUM_OUTPUT_CHANNELS
#define NUM_OUTPUT_CHANNELS         2
#endif

#ifndef MAX_SYNTH_VOICES
#define MAX_SYNTH_VOICES            64
#endif

#ifndef MAX_VIRTUAL_SYNTHESIZERS
#define MAX_VIRTUAL_SYNTHESIZERS    4
#endif

/* defines */
#ifndef NUM_PRIMARY_VOICES
#define NUM_PRIMARY_VOICES      MAX_SYNTH_VOICES
#elif !defined(NUM_SECONDARY_VOICES)
#define NUM_SECONDARY_VOICES    (MAX_SYNTH_VOICES - NUM_PRIMARY_VOICES)
#endif

#if defined(EAS_WT_SYNTH)
#define NUM_WT_VOICES           MAX_SYNTH_VOICES

/* FM on MCU */
#elif defined(EAS_FM_SYNTH)
#define NUM_FM_VOICES           MAX_SYNTH_VOICES

/* wavetable drums on MCU, wavetable melodic on DSP */
#elif defined(EAS_SPLIT_WT_SYNTH)
#define NUM_WT_VOICES           MAX_SYNTH_VOICES

/* wavetable drums and FM melodic on MCU */
#elif defined(EAS_HYBRID_SYNTH)
#define NUM_WT_VOICES           NUM_PRIMARY_VOICES
#define NUM_FM_VOICES           NUM_SECONDARY_VOICES

/* wavetable drums on MCU, FM melodic on DSP */
#elif defined(EAS_SPLIT_HYBRID_SYNTH)
#define NUM_WT_VOICES           NUM_PRIMARY_VOICES
#define NUM_FM_VOICES           NUM_SECONDARY_VOICES

/* FM synth on DSP */
#elif defined(EAS_SPLIT_FM_SYNTH)
#define NUM_FM_VOICES           MAX_SYNTH_VOICES

#else
#error "Unrecognized architecture option"
#endif

#define NUM_SYNTH_CHANNELS      16

#define DEFAULT_SYNTH_VOICES    MAX_SYNTH_VOICES

/* use the following values to specify unassigned channels or voices */
#define UNASSIGNED_SYNTH_CHANNEL    NUM_SYNTH_CHANNELS
#define UNASSIGNED_SYNTH_VOICE      MAX_SYNTH_VOICES

/* MIDIBN local modification (prompt 021, the user's "the voice maximum made at the size actually needed"):
 * the per-voice tables of S_VOICE_MGR (voices, wtVoices, midibnAge, midibnNextRegion, midibnKeyNext/Prev/Of, midibnStart, midibnQ)
 * are one block with room for midibnVoiceCap voices instead of MAX_SYNTH_VOICES. It starts at MIDIBN_VOICE_CAP_START voices and only
 * grows (VMReserveVoices in eas_voicemgt.c): to the voice limit when it is set (MIDIBN_SetStreamPolyphony), and, doubling, when a
 * new note needs a voice past the end (voices that are fading out still hold theirs, so more than the limit can be in use for a
 * moment). Every voice past the end is free, exactly as the unused voices of the full tables were, so the sound is the same.
 * MAX_SYNTH_VOICES stays the build's maximum and the "no voice" value. With MIDIBN_FULL_VOICE_SCAN (the benchmarks' "before", every
 * scan up to MAX_SYNTH_VOICES) the tables start full. */
#if defined(MIDIBN_FULL_VOICE_SCAN) || defined(_SECONDARY_SYNTH) || defined(EAS_SPLIT_WT_SYNTH)   /* these scan to MAX_SYNTH_VOICES */
#define MIDIBN_VOICE_CAP_START      MAX_SYNTH_VOICES
#elif MAX_SYNTH_VOICES < 64
#define MIDIBN_VOICE_CAP_START      MAX_SYNTH_VOICES
#else
#define MIDIBN_VOICE_CAP_START      64
#endif
typedef struct { unsigned int voice; unsigned int start; } S_MIDIBN_QENTRY;


/* synth parameters are updated every SYNTH_UPDATE_PERIOD_IN_SAMPLES */
#define SYNTH_UPDATE_PERIOD_IN_SAMPLES  (EAS_I32)(0x1L << SYNTH_UPDATE_PERIOD_IN_BITS)

/* stealing weighting factors */
#define NOTE_AGE_STEAL_WEIGHT           1
#define NOTE_GAIN_STEAL_WEIGHT          4
#define CHANNEL_POLY_STEAL_WEIGHT       12
#define CHANNEL_PRIORITY_STEAL_WEIGHT   2
#define NOTE_MATCH_PENALTY              128
#define SYNTH_PRIORITY_WEIGHT           8

/* default synth master volume */
#define DEFAULT_SYNTH_MASTER_VOLUME     0x7fff

#define DEFAULT_SYNTH_PRIORITY          5

/* default tuning values */
#define DEFAULT_PITCH_BEND_SENSITIVITY      200     /* 2 semitones */
#define DEFAULT_FINE_PITCH                  0       /* 0 cents */
#define DEFAULT_COARSE_PITCH                0       /* 0 semitones */

/* default drum channel is 10, but is internally 9 due to unit offset */
#define DEFAULT_DRUM_CHANNEL            9

/* drum channel can simultaneously play this many voices at most */
#define DEFAULT_CHANNEL_POLYPHONY_LIMIT 2

/* default instrument is acoustic piano */
#define DEFAULT_MELODY_BANK_MSB         0x79
#define DEFAULT_RHYTHM_BANK_MSB         0x78
#define DEFAULT_MELODY_BANK_NUMBER      (DEFAULT_MELODY_BANK_MSB << 8)
#define DEFAULT_RHYTHM_BANK_NUMBER      (DEFAULT_RHYTHM_BANK_MSB << 8)
#define DEFAULT_SYNTH_PROGRAM_NUMBER    0

#define DEFAULT_PITCH_BEND      0x2000  /* 0x2000 == (0x40 << 7) | 0x00 */
#define DEFAULT_MOD_WHEEL       0
#define DEFAULT_CHANNEL_VOLUME  0x64
#define DEFAULT_PAN             0x40    /* decimal 64, center */

#ifdef _REVERB
#define DEFAULT_REVERB_SEND     40      /* some reverb */
#endif

#ifdef _CHORUS
#define DEFAULT_CHORUS_SEND     0       /* no chorus */
#endif

#define DEFAULT_EAS_FILTER_CUTOFF_FREQUENCY 0           /* EAS synth uses a different default */
#define DEFAULT_FILTER_RESONANCE        0
#define DEFAULT_EXPRESSION              0x7F

#define DEFAULT_CHANNEL_PRESSURE        0

#define DEFAULT_REGISTERED_PARAM        0x3FFF

#define DEFAULT_CHANNEL_STATIC_GAIN     0
#define DEFAULT_CHANNEL_STATIC_PITCH    0

#define DEFAULT_LFO_MOD_WHEEL_TO_PITCH_CENTS            50
#define DEFAULT_LFO_CHANNEL_PRESSURE_TO_PITCH_CENTS     50

#define DEFAULT_KEY_NUMBER          0x69
#define DEFAULT_VELOCITY            0x64
#define DEFAULT_REGION_INDEX        0
#define DEFAULT_ARTICULATION_INDEX  0
#define DEFAULT_VOICE_GAIN          0
#define DEFAULT_AGE                 0
#define DEFAULT_SP_MIDI_PRIORITY    16


/* filter defines */
#define DEFAULT_FILTER_ZERO     0
#define FILTER_CUTOFF_MAX_PITCH_CENTS       1919
#define FILTER_CUTOFF_MIN_PITCH_CENTS       -4467
#define A5_PITCH_OFFSET_IN_CENTS            6900

/*------------------------------------
 * S_SYNTH_CHANNEL data structure
 *------------------------------------
*/

/* S_SYNTH_CHANNEL.m_nFlags */
#define CHANNEL_FLAG_SUSTAIN_PEDAL                      0x01
#define CHANNEL_FLAG_MUTE                               0x02
#define CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS          0x04
#define CHANNEL_FLAG_RHYTHM_CHANNEL                     0x08
#define CHANNEL_FLAG_EXTERNAL_AUDIO                     0x10
#define DEFAULT_CHANNEL_FLAGS                           0

/* macros for extracting virtual synth and channel numbers */
#define GET_VSYNTH(a) ((a) >> 4)
#define GET_CHANNEL(a) ((a) & 15)

typedef struct s_synth_channel_tag
{
    /* use static channel parameters to reduce MIPs */
    /* parameters shared by multiple voices assigned to same channel */
    EAS_I32     staticPitch;        /* (pitch bend * pitch sens) + fine pitch */
    EAS_I16     staticGain;         /* (CC7 * CC11 * master vol)^2  */

    EAS_U32     regionIndex;        /* index of first region in program (MIDIBN local modification (19): was EAS_U16) */

    EAS_U16     bankNum;            /* play programs from this bank */
    EAS_I16     pitchBend;          /* pitch wheel value */
    EAS_I16     pitchBendSensitivity;
    EAS_I16     registeredParam;    /* currently selected registered param */


#if defined(_FM_SYNTH)
    EAS_I16     lfoAmt;             /* amount of LFO to apply to voice */
#endif

    EAS_U8      programNum;         /* play this instrument number */
    EAS_U8      modWheel;           /* CC1 */
    EAS_U8      volume;             /* CC7 */
    EAS_U8      pan;                /* CC10 */

    EAS_U8      expression;         /* CC11 */

    /* the following parameters are controlled by RPNs */
    EAS_I8      finePitch;
    EAS_I8      coarsePitch;

    EAS_U8      channelPressure;    /* applied to all voices on a given channel */

    EAS_U8      channelFlags;       /* bit field channelFlags for */
                                    /* CC64, SP-MIDI channel masking */

    EAS_U8      pool;               /* SPMIDI channel voice pool */
    EAS_U8      mip;                /* SPMIDI MIP setting */
    EAS_U8      midibnMipOrder;     /* MIDIBN local modification: the place in a MIP message being read; becomes pool only when it is complete */

#ifdef  _REVERB
    EAS_U8      reverbSend;         /* CC91 */
#endif

#ifdef  _CHORUS
    EAS_U8      chorusSend;         /* CC93 */
#endif
} S_SYNTH_CHANNEL;

/*------------------------------------
 * S_SYNTH_VOICE data structure
 *------------------------------------
*/

/* S_SYNTH_VOICE.m_nFlags */
#define VOICE_FLAG_UPDATE_VOICE_PARAMETERS              0x01
#define VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF         0x02
#define VOICE_FLAG_DEFER_MIDI_NOTE_OFF                  0x04
#define VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET           0x08
#define VOICE_FLAG_DEFER_MUTE                           0x40
/* MIDIBN local modification (prompt 019): set together with VOICE_FLAG_DEFER_MIDI_NOTE_OFF on a stolen voice when its
 * note-off came while the sustain pedal was down; cleared when that pedal goes up. VMDeferredStopNote gives the pedal mark only
 * to such a note; any other held-back note-off releases its note (eas_voicemgt.c, file header item 5). */
#define VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL              0x10
/* MIDIBN local modification (21): a voice started by an SFZ release trigger; later note-offs and the pedal leave it alone (it
 * plays to its end, or, looped, was released right after it started) */
#define VOICE_FLAG_MIDIBN_RELEASE_TRIGGER               0x20
#define DEFAULT_VOICE_FLAGS                             0

/* S_SYNTH_VOICE.m_eState */
typedef enum {

    eVoiceStateFree = 0,
    eVoiceStateStart,
    eVoiceStatePlay,
    eVoiceStateRelease,
    eVoiceStateMuting,
    eVoiceStateStolen,
    eVoiceStateInvalid          /* should never be in this state! */

} E_VOICE_STATE;
#define DEFAULT_VOICE_STATE     eVoiceStateFree

typedef struct s_synth_voice_tag
{

/* These parameters are common to both wavetable and FM
 * synthesizers. The voice manager should only access this data.
 * Any other data should be manipulated by the code that is
 * specific to that synthesizer and reflected back through the
 * common state data available here.
 */
    /* MIDIBN local modification (19): regionIndex is 32 bits (was EAS_U16 at offset 0, gain at 2, age at 4,
     * nextRegionIndex at 6). The record stays 16 bytes for the steal scan (MIDIBNStealScanSSE2/AVX2 in eas_voicemgt.c, which now
     * reads gain from the record's second 32-bit word); a stolen voice's next region index is S_VOICE_MGR.midibnNextRegion[v].
     * The field is "unsigned int", exactly 32 bits on every target we build, not EAS_U32: EAS_U32 is 64 bits on 64-bit Windows (the
     * x64 build's patched eas_types.h, sonivox.cmake) and on LP64 Linux and Android, which made the record 24 bytes. Every value
     * it holds (an index of at most REGION_INDEX_MASK with the two top flags) fits in 32 bits, and reads widen back unchanged. */
    unsigned int        regionIndex;        /* index to wave and playback params */
    EAS_U16             age;                /* large value means old note. MIDIBN local modification: no longer used, the age of voice v is S_VOICE_MGR.midibnAge[v] (eas_synth.h) */
    EAS_I16             gain;               /* current gain */
    EAS_U8              voiceState;         /* current voice state */
    EAS_U8              voiceFlags;         /* misc flags/bit fields */
    EAS_U8              channel;            /* this voice plays on this synth channel */
    EAS_U8              note;               /* 12 <= key number <= 108 */
    EAS_U8              velocity;           /* 0 <= velocity <= 127 */
    EAS_U8              nextChannel;        /* play stolen voice on this channel */
    EAS_U8              nextNote;           /* 12 <= key number <= 108 */
    EAS_U8              nextVelocity;       /* 0 <= velocity <= 127 */
} S_SYNTH_VOICE;

/*------------------------------------
 * S_SYNTH data structure
 *
 * One instance for each MIDI stream
 *------------------------------------
*/

/* S_SYNTH.m_nFlags */
#define SYNTH_FLAG_RESET_IS_REQUESTED                   0x01
#define SYNTH_FLAG_SP_MIDI_ON                           0x02
#define SYNTH_FLAG_UPDATE_ALL_CHANNEL_PARAMETERS        0x04
#define SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING       0x08
#define DEFAULT_SYNTH_FLAGS     SYNTH_FLAG_UPDATE_ALL_CHANNEL_PARAMETERS

typedef struct s_synth_tag
{
    struct s_eas_data_tag   *pEASData;
    const S_EAS             *pEAS;

#ifdef DLS_SYNTHESIZER
    S_DLS                   *pDLS;
#endif

#ifdef EXTERNAL_AUDIO
    EAS_EXT_PRG_CHG_FUNC    cbProgChgFunc;
    EAS_EXT_EVENT_FUNC      cbEventFunc;
    EAS_VOID_PTR            *pExtAudioInstData;
#endif

    S_SYNTH_CHANNEL         channels[NUM_SYNTH_CHANNELS];
    EAS_I32                 totalNoteCount;
    EAS_U16                 maxPolyphony;
    EAS_U16                 numActiveVoices;
    EAS_U16                 masterVolume;
    EAS_U8                  channelsByPriority[NUM_SYNTH_CHANNELS];
    EAS_U32                 poolCount[NUM_SYNTH_CHANNELS];   /* MIDIBN local modification: was EAS_U8, which read 0 at exactly 256 voices;
                                                              * was EAS_U16. Notes cut by all notes off stay counted (VMAllNotesOff), so
                                                              * after 65,536 of them it read 0 with a voice sounding and the next note skipped the
                                                              * key group and voices-per-key checks */
    EAS_U16                 poolAlloc[NUM_SYNTH_CHANNELS];   /* MIDIBN local modification: was EAS_U8 */
    EAS_U8                  synthFlags;
    EAS_I8                  globalTranspose;
    EAS_U8                  vSynthNum;
    EAS_U8                  refCount;
    EAS_U8                  priority;
    /* MIDIBN local modification (21): per (channel, key) the note-on velocity for SFZ release triggers (0 = no note held); bit 7
     * = its note-off came while the sustain pedal was down, so trigger=release regions wait for the pedal to go up */
    EAS_U8                  midibnNoteVel[NUM_SYNTH_CHANNELS * 128];
} S_SYNTH;

/*------------------------------------
 * S_VOICE_MGR data structure
 *
 * One instance for each EAS library instance
 *------------------------------------
*/
typedef struct s_voice_mgr_tag
{
    S_SYNTH                 *pSynth[MAX_VIRTUAL_SYNTHESIZERS];
    EAS_PCM                 voiceBuffer[EAS_MAX_UPDATE_SAMPLES];

#ifdef _FM_SYNTH
    EAS_PCM                 operMixBuffer[EAS_MAX_UPDATE_SAMPLES];
    S_FM_VOICE              fmVoices[NUM_FM_VOICES];
#endif

#ifdef _WT_SYNTH
    S_WT_VOICE              *wtVoices;   /* MIDIBN: midibnVoiceCap entries (was [NUM_WT_VOICES]) */
#endif

    /* MIDIBN: sized for 2 channels in every build, one layout for both channel counts (eas_monopath.h) */
#ifdef _REVERB
    EAS_PCM                 reverbSendBuffer[2 * EAS_MAX_UPDATE_SAMPLES];
#endif

#ifdef _CHORUS
    EAS_PCM                 chorusSendBuffer[2 * EAS_MAX_UPDATE_SAMPLES];
#endif
    S_SYNTH_VOICE           *voices;     /* MIDIBN: midibnVoiceCap entries (was [MAX_SYNTH_VOICES]) */
    EAS_I32                 midibnVoiceCap;   /* MIDIBN: room in the per-voice tables (see eas_synth.h top) */
    EAS_U32                 midibnVoiceGrows; /* MIDIBN: how often the tables grew while notes played (counts only) */
    void                    *midibnHw;        /* MIDIBN: the EAS_HW_DATA_HANDLE the tables are allocated with */
    void                    *midibnVoiceBlock;/* MIDIBN: the one allocation holding every per-voice table */
    const void              *midibnSynthIf;   /* MIDIBN: this engine's S_SYNTH_INTERFACE (the stereo wtSynth or the mono copy's; eas_monopath.h) */

    EAS_SNDLIB_HANDLE       pGlobalEAS;

#ifdef DLS_SYNTHESIZER
    S_DLS                   *pGlobalDLS;
#endif

#ifdef _SPLIT_ARCHITECTURE
    EAS_FRAME_BUFFER_HANDLE pFrameBuffer;
#endif

#if defined(_SECONDARY_SYNTH) || defined(EAS_SPLIT_WT_SYNTH)
    EAS_U16                 maxPolyphonyPrimary;
    EAS_U16                 maxPolyphonySecondary;
#endif

    EAS_I32                 workload;
    EAS_I32                 maxWorkLoad;

    EAS_U16                 activeVoices;
    EAS_U16                 maxPolyphony;

    EAS_U16                 age;

    /* MIDIBN local modification: every voice with an index >= voiceEnd is free. The voice scans (note on, note off, stealing,
     * rendering) stop here instead of at MAX_SYNTH_VOICES, so their cost follows the voices in use, not the build maximum. */
    EAS_I32                 voiceEnd;

    /* MIDIBN local modification: live counters (read by MIDIBN_VoiceCounters in sonivox_midi_stream.c), all counted since the
     * synth opened: notes that took over a sounding voice, notes that could not start at all, program changes whose sound was
     * missing in the loaded DLS bank (the built-in sound is used), program changes whose exact bank was missing (the default
     * bank is used) and program changes for which no sound was found at all (program 0 of the default bank is used). */
    EAS_U32                 midibnStolen;
    EAS_U32                 midibnNotesDropped;
    EAS_U32                 midibnDlsMissing;
    EAS_U32                 midibnBankFallback;
    EAS_U32                 midibnNoInstrument;
    /* MIDIBN local modification (prompt 019): note-offs that had to wait until their note had started (the note-off
     * came in the same block as the note-on, or while the note waited in a stolen voice) and found the sustain pedal down by
     * then (read by MIDIBN_PedalDeferredNoteOffs in sonivox_midi_stream.c; it only counts) */
    EAS_U32                 midibnPedalDeferredOffs;
    /* MIDIBN local modification (prompt 019): 0 (the original, the default) = "all notes off" and "all sound off"
     * (VMAllNotesOff) end the channel's notes at once (each voice is muted: it fades out over one 128-frame block); 1 = they let
     * the notes go instead (each voice enters its own release, as at a note-off). Set by MIDIBN_SetNotesOffFade in
     * sonivox_midi_stream.c (the player's "Stop and jump" choice). */
    EAS_U8                  midibnNotesOffFade;

    /* MIDIBN local modification (prompt 019): how many voices one key (channel and note) may use at once; a new note
     * on a key that already has this many takes over the oldest of them. 2 = Sonivox's own limit (DEFAULT_CHANNEL_POLYPHONY_LIMIT, the
     * value after VMInitialize), 0 = no limit. Set by MIDIBN_SetSameKeyLimit in sonivox_midi_stream.c (the player's "Voices per key"). */
    EAS_U16                 midibnSameKeyLimit;

    /* MIDIBN local modification (prompt 019, project decision): "Faster release fade". 0 (the original, the
     * default after VMInitialize) = a released note fades with its own release; 1 = released notes fade 4 times faster (the
     * release step is applied 4 times per block: WT_UpdateVoice in eas_wtsynth.c, DLS_UpdateVoice in eas_dlssynth.c), so they free
     * their voice sooner. Set by MIDIBN_SetFastRelease in sonivox_midi_stream.c (the player's "Performance" section). */
    EAS_U8                  midibnFastRelease;

    /* MIDIBN local modification (prompt 021, the user's): which voice a new note cuts when every voice is
     * busy. 0 (after VMInitialize) = "Least audible", 1 = "Sonivox original", 2 = "Oldest note", 3 = "Quietest"
     * (midibnStealW and VMStealVoice in eas_voicemgt.c). One per engine; set by MIDIBN_SetStealRule in sonivox_midi_stream.c on the
     * render thread (the player's ADVANCED "Voice cutting" setting). Read only when a voice must be cut. */
    EAS_U8                  midibnStealRule;

    /* MIDIBN local modification (the user's): the velocity of the note VMStartVoice is starting, set just before
     * it calls VMStealVoice, which compares that note's expected level with the voice it would cut (MIDIBNRefuseNewNote). */
    EAS_U8                  midibnNewVelocity;

    /* MIDIBN local modification (prompt 014): data for faster voice bookkeeping, same results as the original scans.
     *  midibnAge[v]      the note age of voice v (it was S_SYNTH_VOICE.age; a separate array of 16-bit values so that the
     *                    "all older notes get younger" update runs over contiguous memory instead of the whole voice record);
     *  midibnKeyHead/Next/Prev/Of  a doubly linked list per (channel, key) of the voices that play, or are about to play (stolen),
     *                    that key, in ascending voice order, so note off and the polyphony limit look at the few voices of one
     *                    key instead of every voice. All values are voice number + 1 (key + 1 for midibnKeyOf); 0 = none, so a
     *                    zeroed manager is a valid empty one. */
    EAS_U16                 *midibnAge;          /* midibnVoiceCap entries (each table below too) */
    /* MIDIBN local modification (19): the region a stolen voice plays next (was S_SYNTH_VOICE.nextRegionIndex, 16-bit) */
    EAS_U32                 *midibnNextRegion;
    EAS_U32                 midibnRandSeed;   /* MIDIBN local modification (20): SFZ lorand/hirand, starts at 0 (repeatable) */
    EAS_I32                 midibnLastVoice;  /* MIDIBN local modification (21): the voice VMStartVoice last took, -1 = none */
    EAS_U16                 midibnKeyHead[256 * 128];
    EAS_U16                 *midibnKeyNext;
    EAS_U16                 *midibnKeyPrev;
    EAS_U16                 *midibnKeyOf;

    /* MIDIBN local modification (prompt 019): when each voice started its note, as a 32-bit count of note starts
     * (midibnStartCount, one more for every start), so that lowering the voice limit can cut the OLDEST voices (the user's choice,
     * 11-20). Sonivox's own 16-bit age is a stamp that repeats after 65,536 notes (a few seconds of a dense song) and is changed by
     * the "all older notes get younger" update, so it cannot tell which voice is oldest. Used for nothing Sonivox does by itself
     * (Which voice a new note steals is chosen by eas_voicemgt.c: since an earlier change it cuts the least audible voice first, and uses this
     * start count only to break ties toward the oldest; before that change this field was not used for stealing at all.) */
    unsigned int            midibnStartCount;   /* 32 bits on every target (EAS_U32 is 64 bits on 64-bit Linux and Android) */
    unsigned int            *midibnStart;

    /* MIDIBN local modification (project decision): the cheaper rule for choosing the voice
     * to cut. Only while every voice is busy AND the host says the synth is behind (midibnBehind, set by MIDIBN_SetBehind once per
     * audio block), the voice to cut is the one that started longest ago among the released ones (else the longest-held one),
     * found from this queue of note starts (oldest first) instead of comparing all voices. An entry is stale (skipped) when its
     * voice is free or has started another note since (its start count differs). Otherwise (not behind, or a voice is free) the
     * choice and the sound are exactly Sonivox's own. Capacity 2 per voice: after a compaction at most one live entry per voice
     * is left, so room for at least MAX_SYNTH_VOICES new ones remains.
     * 2 * midibnVoiceCap entries; at most one live entry per voice in use, so the choice is the same at any size. */
    unsigned char           midibnBehind;
    unsigned int            midibnBehindCuts;   /* voices cut under rule 0 in this block while behind */
    /* MIDIBN local modification (the user's): the loudness table of steal rule 0 "Least audible" (MIDIBNScoresReady
     * and its partners in eas_voicemgt.c). midibnScore[v] = level << 16 | order for a sounding voice v below voiceEnd, 0x7FFFFFFF for
     * a free or muting one; the lowest is the voice to cut. Built at the first note that finds every voice busy after a render, then
     * kept up to date by rule 0's own starts and cuts; every other change of a voice's state clears midibnScoreValid (built again). */
    unsigned char           midibnScoreValid;
    int                     midibnScoreMin;     /* the voice with the lowest score, -1 = not known (scan for it) */
    int                     midibnSounding;     /* voices neither free nor muting (only while midibnScoreValid) */
    int                     midibnSpareHint;    /* no voice below this one is free (only while midibnScoreValid) */
    unsigned int            midibnScoreBase;    /* midibnStartCount when the table was built */
    int                     *midibnScore;       /* midibnVoiceCap entries, in the per-voice block */
    EAS_U16                 midibnKeyTop[256 * 128];   /* the level of the loudest voice on each (channel, key), as midibnKeyHead */
    unsigned int            midibnQHead;
    unsigned int            midibnQTail;
    S_MIDIBN_QENTRY         *midibnQ;

/* limits the number of voice starts in a frame for split architecture */
#ifdef MAX_VOICE_STARTS
    EAS_U16                 numVoiceStarts;
#endif
    /* MIDIBN local modification: midibnStartCount when the note-on (or release trigger) being handled began: a voice whose
     * midibnStart is not before it is another layer of the same note (VMCheckKeyGroup) */
    unsigned int            midibnNoteStart;
    const S_EAS_RATE        *pRate;     /* MIDIBN: the engine's rate row (eas_rate.h), copied in EAS_Init */
} S_VOICE_MGR;

#endif /* #ifdef _EAS_SYNTH_H */


