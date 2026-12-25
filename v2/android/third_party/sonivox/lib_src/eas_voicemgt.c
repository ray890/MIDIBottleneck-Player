/*----------------------------------------------------------------------------
 *
 * File:
 * eas_voicemgt.c
 *
 * Contents and purpose:
 * Implements the synthesizer functions.
 *
 * Copyright Sonic Network Inc. 2004
 *
 * MIDIBN LOCAL MODIFICATIONS (Apache 2.0 section 4(b)), each marked "MIDIBN local modification" in the code:
 *  1. VMFindDLSDefaultBank and its one call in VMProgramChange (second DLS lookup in the default bank when the channel's own
 *     bank has no match).
 *  2. Voice scans stop at S_VOICE_MGR.voiceEnd (every voice from that index on is free; field added in eas_synth.h, raised in
 *     VMStartVoice, lowered at the end of VMAddSamples) instead of at MAX_SYNTH_VOICES, in VMAddSamples, VMStartVoice's
 *     voice range (find a free voice, polyphony limit, steal), VMStopNote, VMCheckKeyGroup, VMUpdateAllNotesAge,
 *     VMAllNotesOff, VMMuteAllVoices, VMReleaseAllVoices, VMDeferredStopNote, VMReleaseAllDeferredNoteOffs and
 *     VMCatchNotesForSustainPedal. The result is identical (the skipped voices are free); only the time per MIDI event
 *     changes, from proportional to the build maximum (4096) to proportional to the voices in use.
 *  3. Live counters (fields midibn* of S_VOICE_MGR in eas_synth.h): notes that took over a voice and notes that could not start
 *     (VMStartVoice), program changes whose instrument was missing in the loaded DLS bank, whose bank was missing and that
 *     found no sound at all (VMProgramChange). They only count; the audio is unchanged. Added 2026-10-30 (prompt 014).
 *  4. Faster voice bookkeeping, same results (prompt 014): the note ages live in S_VOICE_MGR.midibnAge[] (contiguous);
 *     per-(channel, key) lists of voices (VMKeyOf, VMKeyLink, VMKeyUnlink, VMInitVoiceAt) make VMStopNote and
 *     VMCheckPolyphonyLimiting visit only the voices of one key; VMFreeVoice does not call VMUpdateAllNotesAge (its argument was
 *     always 0 there, so it never changed anything); VMStealVoice has a shorter loop for one virtual synth with SP-MIDI off.
 *  5. Held-back note-offs and the sustain pedal (prompt 019, 2026-11-17). A note-off that has to
 *     wait until its note has started (it came in the same audio block as the note-on, or while the note waited in a stolen
 *     voice) was lost when the sustain pedal was down by then, so the note kept sounding for good. VMDeferredStopNote now
 *     follows the message order: if the note-off came while the pedal was down, the note gets the pedal mark and ends when the
 *     pedal goes up; if it came before the pedal went down, the note is released and the pedal's normal catch applies. To know
 *     which, VMStopNote sets the new voice flag VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL (eas_synth.h) on a stolen voice whose
 *     note-off came while the pedal was down; VMRetargetStolenVoice keeps it, VMReleaseAllDeferredNoteOffs clears it when the
 *     pedal goes up, VMStolenVoice and the deferred mute in VMAddSamples clear it. A counter of these note-offs
 *     (S_VOICE_MGR.midibnPedalDeferredOffs in eas_synth.h, read by MIDIBN_PedalDeferredNoteOffs in sonivox_midi_stream.c
 *     outside this library) only counts. Compiling with -DMIDIBN_ORIGINAL_DEFERRED_PEDAL_OFF restores the original behaviour of
 *     VMDeferredStopNote; that switch is for measuring only and is never set in a product build.
 *  6. Reset All Controllers (controller 121) in VMControlChange (prompt 019): it now releases the notes waiting for
 *     the sustain pedal before turning the pedal off, as the sustain pedal controller does; the original left them sounding.
 *  7. "Let notes fade out" for all notes off / all sound off (prompt 019, 2026-11-18): VMAllNotesOff mutes the
 *     channel's voices (each fades out over one block) as before unless the new field S_VOICE_MGR.midibnNotesOffFade
 *     (eas_synth.h; 0 after VMInitialize, set by MIDIBN_SetNotesOffFade in sonivox_midi_stream.c outside this library) is set;
 *     then each sounding voice of the channel enters its own release instead, as at a note-off. Off = the original, unchanged.
 *  8. "Voices per key" (prompt 019, 2026-11-20): the same-key limit of VMCheckPolyphonyLimiting, the fixed
 *     DEFAULT_CHANNEL_POLYPHONY_LIMIT (2), is now the new field S_VOICE_MGR.midibnSameKeyLimit (eas_synth.h; 2 after VMInitialize,
 *     set by MIDIBN_SetSameKeyLimit in sonivox_midi_stream.c outside this library; 0 = no limit). At 2 the behaviour is the original.
 *  2026-11-27) "Faster release fade": the new field S_VOICE_MGR.midibnFastRelease (eas_synth.h; 0 after
 *     VMInitialize = the original) makes released voices fade 4 times faster; applied in eas_wtsynth.c and eas_dlssynth.c.
 *  2026-12-22, the user's) Steal rule 0 "Least audible": when every voice is busy, the quietest voice is cut
 *     by loudness alone and the new note starts at once in a spare voice while the cut one fades out over the same block
 *     (MIDIBNLevel and what follows it; VMStartVoice). Rules 1 to 3 are unchanged.
 *  2026-12-22, the same request) A new note also starts at once, under steal rules 0, 2 and 3, when "Voices
 *     per key" replaces an older voice of its key (VMCheckPolyphonyLimiting, MIDIBNSwapIn). Which voice goes is chosen as before. With
 *     no limit per key, rules 2 and 3 are unchanged. Rule 1 "Sonivox original" is never changed. "Cheaper voice cutting when behind"
 *     keeps the late start under every rule: starting at once took 1.25 to 1.43 times the time at 64 and 256 voices, just when time is short.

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
 *   $Revision: 794 $
 *   $Date: 2007-08-01 00:08:48 -0700 (Wed, 01 Aug 2007) $
 *----------------------------------------------------------------------------
*/

/* includes */
#include "eas.h"
#include "eas_data.h"
#include "eas_config.h"
#include "eas_report.h"
#include "eas_midictrl.h"
#include "eas_host.h"
#include "eas_synth_protos.h"
#include "eas_vm_protos.h"
#include "eas_math.h"   /* MIDIBN local modification: NUM_EG1_FRAC_BITS and MULT_EG1_EG1 for MIDIBNExpectedLevel */

#ifdef DLS_SYNTHESIZER
#include "eas_mdls.h"
#endif

static int MIDIBNMakeRoom (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity, EAS_INT limit, EAS_INT *pVoiceNumber);   /* */
static void MIDIBNScoreAdd (S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth, EAS_INT voiceNum);   /* */
static EAS_INT MIDIBNSwapIn (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_INT victim);   /* */
static EAS_INT MIDIBNSpareVoice (S_VOICE_MGR *pVoiceMgr);   /* */
static void MIDIBNQueuePush (S_VOICE_MGR *pVoiceMgr, EAS_INT voiceNum);   /* the cheaper steal rule's queue of note starts */

// #define _DEBUG_VM

/* MIDIBN local modification: where the voice scans stop (see the file header). Compile with -DMIDIBN_FULL_VOICE_SCAN to get the
 * original behaviour (scan all MAX_SYNTH_VOICES), which the benchmarks use as their "before". */
/* MIDIBN local modification: what MIDIBNMakeRoom did: nothing (the caller goes on as for the other rules), a voice is ready
 * for the new note, the new note is refused, or the voice given is to be taken over late (VMStolenVoice) */
#define MIDIBN_ROOM_NO      0
#define MIDIBN_ROOM_READY   1
#define MIDIBN_ROOM_REFUSED 2
#define MIDIBN_ROOM_STEAL   3
/* MIDIBN local modification (project decision of 12-24): while the synth was behind, rule 0 took the cheaper choice of MIDIBNQueueSteal, where a cut voice is silent for a block or
 * two before its new note starts. With more notes in a block than voices, every voice was cut in every block, several times over, so for
 * tens of milliseconds next to nothing sounded. Rule 0 now keeps its own choice while behind (the new note starts at once, the quietest
 * voice goes, a refused note costs next to nothing), but in one block it cuts at most a quarter of the voices (16 at least) and looks at
 * MIDIBN_CUT_LOOKS voices at most for it; after that a new note gives way, counted like every note rule 0 refuses. */
#define MIDIBN_CUT_LOOKS    2000000u   /* Claude's choice: about half a millisecond on a phone (a guess, not measured) */

#ifdef MIDIBN_FULL_VOICE_SCAN
#define VM_VOICE_END(pMgr)  (MAX_SYNTH_VOICES)
#else
#define VM_VOICE_END(pMgr)  ((pMgr)->voiceEnd)
#endif

/* some defines for workload */
#define WORKLOAD_AMOUNT_SMALL_INCREMENT     5
#define WORKLOAD_AMOUNT_START_NOTE          10
#define WORKLOAD_AMOUNT_STOP_NOTE           10
#define WORKLOAD_AMOUNT_KEY_GROUP           10
#define WORKLOAD_AMOUNT_POLY_LIMIT          10

/* pointer to base sound library */
extern S_EAS easSoundLib;

#if 1   /* MIDIBN: always compiled; used for a row with a retune (was #ifdef MIDIBN_SONIVOX_FOREIGN_RATE_BANK) */
/* MIDIBN local modification: the built-in 22,050 Hz bank at another output rate. Its envelope and LFO values are
 * steps per synth update (22,050 / 128 = 172.3 updates per second); at this build's rate the updates come _OUTPUT_SAMPLE_RATE /
 * SYNTH_UPDATE_PERIOD_IN_SAMPLES times a second (16,000 / 64 = 250), so the unchanged values ran envelopes and vibrato 1.45 times too
 * fast. A copy of the bank's articulations is rescaled once (f = 172.3 / 250): linear steps (EG1 attack, all of EG2, LFO speed) times f,
 * EG1's per-update decay and release factors raised to the power f, the LFO delay (in updates) divided by f. Pitch: eas_wtsynth.c. */
#include <math.h>
#include <string.h>
#define MIDIBN_FR_MAX_ART 1024
/* MIDIBN: one rescaled copy per rate row (was one per program run, which a rate change would have left wrong). Only
 * rows with a retune use a copy: the 16,000 Hz row in the multi-rate build, the build's own row in a fixed-rate build. */
#define MIDIBN_FR_SLOTS 2
typedef struct { const S_EAS_RATE *pRate; S_EAS lib; S_ARTICULATION art[MIDIBN_FR_MAX_ART]; } S_MIDIBN_FR_COPY;
static S_MIDIBN_FR_COPY midibnForeign[MIDIBN_FR_SLOTS];
static int midibnForeignReady[MIDIBN_FR_SLOTS];
static EAS_I16 MIDIBN_FrClamp (double v, double lo, double hi)
{
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return (EAS_I16) (v < 0 ? v - 0.5 : v + 0.5);
}
static EAS_I16 MIDIBN_FrPow (EAS_I16 c, double f)   /* a Q15 per-update factor raised to the power f */
{
    if (c <= 0 || c >= 32767)
        return c;
    return MIDIBN_FrClamp(32768.0 * pow((double) c / 32768.0, f), 0, 32767);
}
static S_EAS *MIDIBN_ForeignRateLib (const S_EAS_RATE *pRate)
{
    /* the row's bankRescale is (22050.0 / 128.0) / ((double) rate / (double) (EAS_I32)(0x1L << bits)), a static initializer: the
     * same constant as the expression that stood here with _OUTPUT_SAMPLE_RATE and SYNTH_UPDATE_PERIOD_IN_SAMPLES */
    const double f = pRate->bankRescale;
    EAS_INT i, s, n = easSoundLib.numArticulations;
    S_ARTICULATION *midibnForeignArt;

    if (n > MIDIBN_FR_MAX_ART)
        return (S_EAS*) &easSoundLib;   /* not expected for the built-in bank (377); the unscaled bank still plays */
    for (s = 0; s < MIDIBN_FR_SLOTS; s++)
        if (midibnForeignReady[s] && midibnForeign[s].pRate == pRate)
            return &midibnForeign[s].lib;
    for (s = 0; s < MIDIBN_FR_SLOTS; s++)
        if (!midibnForeignReady[s])
            break;
    if (s == MIDIBN_FR_SLOTS)
        return (S_EAS*) &easSoundLib;   /* not expected: no build has more than MIDIBN_FR_SLOTS rows with a retune */
    midibnForeignArt = midibnForeign[s].art;
    {
        for (i = 0; i < n; i++)
        {
            S_ARTICULATION a = easSoundLib.pArticulations[i];
            a.eg1.attackTime = MIDIBN_FrClamp(a.eg1.attackTime * f, a.eg1.attackTime > 0 ? 1 : 0, 32767);
            a.eg1.decayTime = MIDIBN_FrPow(a.eg1.decayTime, f);
            a.eg1.releaseTime = MIDIBN_FrPow(a.eg1.releaseTime, f);
            a.eg2.attackTime = MIDIBN_FrClamp(a.eg2.attackTime * f, a.eg2.attackTime > 0 ? 1 : 0, 32767);
            a.eg2.decayTime = MIDIBN_FrClamp(a.eg2.decayTime * f, a.eg2.decayTime > 0 ? 1 : 0, 32767);
            a.eg2.releaseTime = MIDIBN_FrClamp(a.eg2.releaseTime * f, a.eg2.releaseTime > 0 ? 1 : 0, 32767);
            a.lfoFreq = MIDIBN_FrClamp(a.lfoFreq * f, a.lfoFreq > 0 ? 1 : 0, 32767);
            a.lfoDelay = MIDIBN_FrClamp(a.lfoDelay / f, 0, 32767);
            midibnForeignArt[i] = a;
        }
        memcpy(&midibnForeign[s].lib, &easSoundLib, sizeof(S_EAS));   /* S_EAS has const members: copied, not assigned */
        midibnForeign[s].lib.pArticulations = midibnForeignArt;
        midibnForeign[s].pRate = pRate;
        midibnForeignReady[s] = 1;
    }
    return &midibnForeign[s].lib;
}
#endif

#ifdef TEST_HARNESS
extern S_EAS easTestLib;
EAS_SNDLIB_HANDLE VMGetLibHandle(EAS_INT libNum)
{
    switch (libNum)
    {
        case 0:
            return &easSoundLib;
#ifdef _WT_SYNTH
        case 1:
            return &easTestLib;
#endif
        default:
            return NULL;
    }
}
#endif

/* pointer to synthesizer interface(s) */
#ifdef _WT_SYNTH
extern const S_SYNTH_INTERFACE wtSynth;
#endif

#ifdef _FM_SYNTH
extern const S_SYNTH_INTERFACE fmSynth;
#endif

typedef S_SYNTH_INTERFACE *S_SYNTH_INTERFACE_HANDLE;

/* wavetable on MCU */
#if defined(EAS_WT_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &wtSynth;

/* FM on MCU */
#elif defined(EAS_FM_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &fmSynth;

/* wavetable drums on MCU, FM melodic on DSP */
#elif defined(EAS_HYBRID_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &wtSynth;
const S_SYNTH_INTERFACE *const pSecondarySynth = &fmSynth;

/* wavetable drums on MCU, wavetable melodic on DSP */
#elif defined(EAS_SPLIT_WT_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &wtSynth;
extern const S_FRAME_INTERFACE wtFrameInterface;
const S_FRAME_INTERFACE *const pFrameInterface = &wtFrameInterface;

/* wavetable drums on MCU, FM melodic on DSP */
#elif defined(EAS_SPLIT_HYBRID_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &wtSynth;
const S_SYNTH_INTERFACE *const pSecondarySynth = &fmSynth;
extern const S_FRAME_INTERFACE fmFrameInterface;
const S_FRAME_INTERFACE *const pFrameInterface = &fmFrameInterface;

/* FM on DSP */
#elif defined(EAS_SPLIT_FM_SYNTH)
const S_SYNTH_INTERFACE *const pPrimarySynth = &fmSynth;
extern const S_FRAME_INTERFACE fmFrameInterface;
const S_FRAME_INTERFACE *const pFrameInterface = &fmFrameInterface;

#else
#error "Undefined architecture option"
#endif

/*----------------------------------------------------------------------------
 * inline functions
 *----------------------------------------------------------------------------
*/
EAS_INLINE const S_REGION* GetRegionPtr (S_SYNTH *pSynth, EAS_U32 regionIndex)
{
#if defined(DLS_SYNTHESIZER)
    if (regionIndex & FLAG_RGN_IDX_DLS_SYNTH)
        return &pSynth->pDLS->pDLSRegions[regionIndex & REGION_INDEX_MASK].wtRegion.region;
#endif
#if defined(_HYBRID_SYNTH)
    if (regionIndex & FLAG_RGN_IDX_FM_SYNTH)
        return &pSynth->pEAS->pFMRegions[regionIndex & REGION_INDEX_MASK].region;
    else
        return &pSynth->pEAS->pWTRegions[regionIndex].region;
#elif defined(_WT_SYNTH)
    return &pSynth->pEAS->pWTRegions[regionIndex].region;
#elif defined(_FM_SYNTH)
    return &pSynth->pEAS->pFMRegions[regionIndex].region;
#endif
}

/*lint -esym(715, voiceNum) used in some implementation */
EAS_INLINE const S_SYNTH_INTERFACE* GetSynthPtr (EAS_INT voiceNum)
{
#if defined(_HYBRID_SYNTH)
    if (voiceNum < NUM_PRIMARY_VOICES)
        return pPrimarySynth;
    else
        return pSecondarySynth;
#else
    return pPrimarySynth;
#endif
}

#if defined(MIDIBN_SV_MONO_PATH) && !defined(_HYBRID_SYNTH)
/* MIDIBN (eas_monopath.h): the engine's own synth interface, the stereo wtSynth or the mono copy's (VMInitialize) */
extern const S_SYNTH_INTERFACE sv_m1_wtSynth;
#define GetSynthPtr(voiceNum) ((const S_SYNTH_INTERFACE *) pVoiceMgr->midibnSynthIf)
#define pPrimarySynth ((const S_SYNTH_INTERFACE *) pVoiceMgr->midibnSynthIf)
#endif

EAS_INLINE EAS_INT GetAdjustedVoiceNum (EAS_INT voiceNum)
{
#if defined(_HYBRID_SYNTH)
    if (voiceNum >= NUM_PRIMARY_VOICES)
        return voiceNum - NUM_PRIMARY_VOICES;
#endif
    return voiceNum;
}

EAS_INLINE EAS_U8 VSynthToChannel (S_SYNTH *pSynth, EAS_U8 channel)
{
    /*lint -e{734} synthNum is always 0-15 */
    return channel | (pSynth->vSynthNum << 4);
}

/* MIDIBN local modification (prompt 014): per-key voice lists. Every voice that plays, or is about to play (stolen), a
 * (channel, key) is on the list of that key, in ascending voice order, so note off and the polyphony limit visit the few voices of
 * one key instead of scanning every voice (the original scans). The tag of a voice only changes when it starts (VMStartVoice),
 * when it is stolen (VMStolenVoice: the tag becomes the new note's) and when it is freed (InitVoice via VMInitVoiceAt);
 * retargeting a stolen voice does not change it. Values are voice number + 1; 0 = none (see eas_synth.h). */
EAS_INLINE EAS_U16 VMKeyOf (EAS_U8 channel, EAS_U8 note)
{
    return (EAS_U16) (((EAS_U16) channel << 7) | (note & 0x7f));
}

static void VMKeyUnlink (S_VOICE_MGR *pVoiceMgr, EAS_INT voiceNum)
{
    EAS_U16 key = pVoiceMgr->midibnKeyOf[voiceNum];
    EAS_U16 prev, next;

    if (key == 0)
        return;
    prev = pVoiceMgr->midibnKeyPrev[voiceNum];
    next = pVoiceMgr->midibnKeyNext[voiceNum];
    if (prev != 0)
        pVoiceMgr->midibnKeyNext[prev - 1] = next;
    else
        pVoiceMgr->midibnKeyHead[key - 1] = next;
    if (next != 0)
        pVoiceMgr->midibnKeyPrev[next - 1] = prev;
    pVoiceMgr->midibnKeyOf[voiceNum] = 0;
    pVoiceMgr->midibnKeyPrev[voiceNum] = 0;
    pVoiceMgr->midibnKeyNext[voiceNum] = 0;
}

static void VMKeyLink (S_VOICE_MGR *pVoiceMgr, EAS_INT voiceNum, EAS_U8 channel, EAS_U8 note)
{
    EAS_U16 key = VMKeyOf(channel, note);
    EAS_U16 prev = 0;
    EAS_U16 next = pVoiceMgr->midibnKeyHead[key];

    /* ascending voice order, the order of the original scans */
    while (next != 0 && (EAS_INT) (next - 1) < voiceNum)
    {
        prev = next;
        next = pVoiceMgr->midibnKeyNext[next - 1];
    }
    pVoiceMgr->midibnKeyPrev[voiceNum] = prev;
    pVoiceMgr->midibnKeyNext[voiceNum] = next;
    if (prev != 0)
        pVoiceMgr->midibnKeyNext[prev - 1] = (EAS_U16) (voiceNum + 1);
    else
        pVoiceMgr->midibnKeyHead[key] = (EAS_U16) (voiceNum + 1);
    if (next != 0)
        pVoiceMgr->midibnKeyPrev[next - 1] = (EAS_U16) (voiceNum + 1);
    pVoiceMgr->midibnKeyOf[voiceNum] = (EAS_U16) (key + 1);
}

/*----------------------------------------------------------------------------
 * InitVoice()
 *----------------------------------------------------------------------------
 * Initialize a synthesizer voice
 *----------------------------------------------------------------------------
*/
void InitVoice (S_SYNTH_VOICE *pVoice)
{
    pVoice->channel = UNASSIGNED_SYNTH_CHANNEL;
    pVoice->nextChannel = UNASSIGNED_SYNTH_CHANNEL;
    pVoice->note = pVoice->nextNote = DEFAULT_KEY_NUMBER;
    pVoice->velocity = pVoice->nextVelocity = DEFAULT_VELOCITY;
    pVoice->regionIndex = DEFAULT_REGION_INDEX;
    pVoice->age = DEFAULT_AGE;
    pVoice->voiceFlags = DEFAULT_VOICE_FLAGS;
    pVoice->voiceState = DEFAULT_VOICE_STATE;
}

/* MIDIBN local modification: InitVoice for voice number voiceNum, also taking it off its key list and resetting its age (the
 * original reset pVoice->age to DEFAULT_AGE in InitVoice) */
static void VMInitVoiceAt (S_VOICE_MGR *pVoiceMgr, EAS_INT voiceNum)
{
    VMKeyUnlink(pVoiceMgr, voiceNum);
    InitVoice(&pVoiceMgr->voices[voiceNum]);
    pVoiceMgr->midibnAge[voiceNum] = DEFAULT_AGE;
    pVoiceMgr->midibnScoreValid = 0;   /* */
    if (voiceNum < pVoiceMgr->midibnSpareHint)   /* */
        pVoiceMgr->midibnSpareHint = (int) voiceNum;
}

/* MIDIBN local modification (the user's): the per-voice tables (see eas_synth.h, MIDIBN_VOICE_CAP_START) are
 * one allocation, made again larger when more voices are needed: the voices so far are copied as they are (with every value a
 * voice keeps from its last note), and each new voice is set up as at start (zeroed, VMInitVoiceAt, the wavetable defaults), so it
 * is the same as an unused voice of the full tables. The note-start queue keeps its entries and positions. Never shrinks. */
/* (the user's measured a grow on the render thread at up to 5.2 ms, nearly a whole 5.8 ms block,
 * when the limit is raised while playing): the grow is three steps, so the large part can run on another thread.
 *  VMPrepareVoiceRoom (any thread, touches no synth data): allocates a block for cap voices, zeroes it and sets up EVERY voice in it
 *    as a new one (InitVoice, age DEFAULT_AGE, the wavetable defaults; a zeroed voice is on no key list, so VMInitVoiceAt's unlink
 *    has nothing to do), which is the large work.
 *  VMAdoptVoiceRoom (the thread that renders, or under its lock): copies the tables in use over the first voices of the room (every
 *    byte of voices [0, old room), and the queue [0, tail)), so the result is byte for byte the old one-step grow's, switches the
 *    pointers to it and leaves the OLD block in the room, to be freed by whoever owns the room. It allocates and sets up nothing.
 *  VMFreeVoiceRoom (any thread): frees a room (and the block in it).
 * VMReserveVoices does all three in turn (start-up, the voice limit set outside the render thread, a note that needs a voice past the
 * end), so the fingerprints run the same code as the worker path. */
#define MIDIBN_VT_ROUND(x)  ((((size_t) (x)) + 15u) & ~(size_t) 15u)
typedef struct { size_t oVoices, oWt, oQ, oNext, oStart, oAge, oKeyN, oKeyP, oKeyO, oScore, size; } S_MIDIBN_VT_LAYOUT;
struct S_MIDIBN_VOICE_ROOM_tag { EAS_I32 cap; char *block; void *hwBlock; void *hwRoom; S_MIDIBN_VT_LAYOUT lay; };

static void MIDIBNVoiceLayout (EAS_I32 cap, S_MIDIBN_VT_LAYOUT *l)
{
    size_t at = 0;
    l->oVoices = at;  at += MIDIBN_VT_ROUND(sizeof(S_SYNTH_VOICE) * (size_t) cap);
    l->oWt = at;
#ifdef _WT_SYNTH
    at += MIDIBN_VT_ROUND(sizeof(S_WT_VOICE) * (size_t) cap);
#endif
    l->oQ = at;       at += MIDIBN_VT_ROUND(sizeof(S_MIDIBN_QENTRY) * 2u * (size_t) cap);
    l->oNext = at;    at += MIDIBN_VT_ROUND(sizeof(EAS_U32) * (size_t) cap);
    l->oStart = at;   at += MIDIBN_VT_ROUND(sizeof(unsigned int) * (size_t) cap);
    l->oAge = at;     at += MIDIBN_VT_ROUND(sizeof(EAS_U16) * (size_t) cap);
    l->oKeyN = at;    at += MIDIBN_VT_ROUND(sizeof(EAS_U16) * (size_t) cap);
    l->oKeyP = at;    at += MIDIBN_VT_ROUND(sizeof(EAS_U16) * (size_t) cap);
    l->oKeyO = at;    at += MIDIBN_VT_ROUND(sizeof(EAS_U16) * (size_t) cap);
    l->oScore = at;   at += MIDIBN_VT_ROUND(sizeof(int) * (size_t) cap);   /* */
    l->size = at;
}

S_MIDIBN_VOICE_ROOM *VMPrepareVoiceRoom (void *hw, EAS_I32 voices)
{
    S_MIDIBN_VOICE_ROOM *room;
    S_SYNTH_VOICE *v;
    EAS_U16 *age;
    EAS_I32 cap = voices, i;

    if (cap > MAX_SYNTH_VOICES)
        cap = MAX_SYNTH_VOICES;
    if (cap < 1)
        return NULL;
    room = (S_MIDIBN_VOICE_ROOM *) EAS_HWMalloc((EAS_HW_DATA_HANDLE) hw, (EAS_I32) sizeof(S_MIDIBN_VOICE_ROOM));
    if (room == NULL)
        return NULL;
    MIDIBNVoiceLayout(cap, &room->lay);
    room->cap = cap;
    room->hwBlock = room->hwRoom = hw;
    room->block = (char *) EAS_HWMalloc((EAS_HW_DATA_HANDLE) hw, (EAS_I32) room->lay.size);
    if (room->block == NULL)
    {
        EAS_HWFree((EAS_HW_DATA_HANDLE) hw, room);
        return NULL;
    }
    EAS_HWMemSet(room->block, 0, (EAS_I32) room->lay.size);
    v = (S_SYNTH_VOICE *) (void *) (room->block + room->lay.oVoices);
    age = (EAS_U16 *) (void *) (room->block + room->lay.oAge);
    for (i = 0; i < cap; i++)
    {
        InitVoice(&v[i]);
        age[i] = DEFAULT_AGE;
    }
#ifdef _WT_SYNTH
    WT_InitVoiceRange((S_WT_VOICE *) (void *) (room->block + room->lay.oWt), 0, cap);
#endif
    return room;
}

EAS_BOOL VMAdoptVoiceRoom (S_VOICE_MGR *pVoiceMgr, S_MIDIBN_VOICE_ROOM *room)
{
    const EAS_I32 oldCap = pVoiceMgr->midibnVoiceCap;
    char *block, *oldBlock;
    void *oldHw;
    const S_MIDIBN_VT_LAYOUT *l;

    if (room == NULL || room->block == NULL || room->cap <= oldCap)
        return EAS_FALSE;
    block = room->block;
    l = &room->lay;
    if (oldCap > 0)
    {
        EAS_HWMemCpy(block + l->oVoices, pVoiceMgr->voices, (EAS_I32) (sizeof(S_SYNTH_VOICE) * (size_t) oldCap));
#ifdef _WT_SYNTH
        EAS_HWMemCpy(block + l->oWt, pVoiceMgr->wtVoices, (EAS_I32) (sizeof(S_WT_VOICE) * (size_t) oldCap));
#endif
        if (pVoiceMgr->midibnQTail > 0)
            EAS_HWMemCpy(block + l->oQ, pVoiceMgr->midibnQ, (EAS_I32) (sizeof(S_MIDIBN_QENTRY) * (size_t) pVoiceMgr->midibnQTail));
        EAS_HWMemCpy(block + l->oNext, pVoiceMgr->midibnNextRegion, (EAS_I32) (sizeof(EAS_U32) * (size_t) oldCap));
        EAS_HWMemCpy(block + l->oStart, pVoiceMgr->midibnStart, (EAS_I32) (sizeof(unsigned int) * (size_t) oldCap));
        EAS_HWMemCpy(block + l->oAge, pVoiceMgr->midibnAge, (EAS_I32) (sizeof(EAS_U16) * (size_t) oldCap));
        EAS_HWMemCpy(block + l->oKeyN, pVoiceMgr->midibnKeyNext, (EAS_I32) (sizeof(EAS_U16) * (size_t) oldCap));
        EAS_HWMemCpy(block + l->oKeyP, pVoiceMgr->midibnKeyPrev, (EAS_I32) (sizeof(EAS_U16) * (size_t) oldCap));
        EAS_HWMemCpy(block + l->oKeyO, pVoiceMgr->midibnKeyOf, (EAS_I32) (sizeof(EAS_U16) * (size_t) oldCap));
    }
    oldBlock = (char *) pVoiceMgr->midibnVoiceBlock;
    oldHw = pVoiceMgr->midibnHw;

    pVoiceMgr->midibnVoiceBlock = block;
    pVoiceMgr->midibnHw = room->hwBlock;
    pVoiceMgr->voices = (S_SYNTH_VOICE *) (void *) (block + l->oVoices);
#ifdef _WT_SYNTH
    pVoiceMgr->wtVoices = (S_WT_VOICE *) (void *) (block + l->oWt);
#endif
    pVoiceMgr->midibnQ = (S_MIDIBN_QENTRY *) (void *) (block + l->oQ);
    pVoiceMgr->midibnNextRegion = (EAS_U32 *) (void *) (block + l->oNext);
    pVoiceMgr->midibnStart = (unsigned int *) (void *) (block + l->oStart);
    pVoiceMgr->midibnAge = (EAS_U16 *) (void *) (block + l->oAge);
    pVoiceMgr->midibnKeyNext = (EAS_U16 *) (void *) (block + l->oKeyN);
    pVoiceMgr->midibnKeyPrev = (EAS_U16 *) (void *) (block + l->oKeyP);
    pVoiceMgr->midibnKeyOf = (EAS_U16 *) (void *) (block + l->oKeyO);
    pVoiceMgr->midibnScore = (int *) (void *) (block + l->oScore);   /* not copied, built again when needed */
    pVoiceMgr->midibnScoreValid = 0;
    pVoiceMgr->midibnVoiceCap = room->cap;

    room->block = oldBlock;   /* the old tables go back with the room, to be freed where it is freed */
    room->hwBlock = oldHw;
    room->cap = oldCap;
    return EAS_TRUE;
}

void VMFreeVoiceRoom (S_MIDIBN_VOICE_ROOM *room)
{
    if (room == NULL)
        return;
    if (room->block != NULL)
        EAS_HWFree((EAS_HW_DATA_HANDLE) room->hwBlock, room->block);
    EAS_HWFree((EAS_HW_DATA_HANDLE) room->hwRoom, room);
}

EAS_RESULT VMReserveVoices (S_VOICE_MGR *pVoiceMgr, EAS_I32 voices)
{
    S_MIDIBN_VOICE_ROOM *room;
    EAS_I32 cap = voices;

    if (cap > MAX_SYNTH_VOICES)
        cap = MAX_SYNTH_VOICES;
    if (cap <= pVoiceMgr->midibnVoiceCap)
        return EAS_SUCCESS;
    room = VMPrepareVoiceRoom(pVoiceMgr->midibnHw, cap);
    if (room == NULL)
        return EAS_ERROR_MALLOC_FAILED;
    (void) VMAdoptVoiceRoom(pVoiceMgr, room);
    VMFreeVoiceRoom(room);
    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * IncVoicePoolCount()
 *----------------------------------------------------------------------------
 * Updates the voice pool count when a voice changes state
 *----------------------------------------------------------------------------
*/
static void IncVoicePoolCount (S_VOICE_MGR *pVoiceMgr, S_SYNTH_VOICE *pVoice)
{
    S_SYNTH *pSynth;
    EAS_INT pool;

    /* ignore muting voices */
    if (pVoice->voiceState == eVoiceStateMuting)
        return;

    if (pVoice->voiceState == eVoiceStateStolen)
    {
        pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->nextChannel)];
        pool = pSynth->channels[GET_CHANNEL(pVoice->nextChannel)].pool;
    }
    else
    {
        pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->channel)];
        pool = pSynth->channels[GET_CHANNEL(pVoice->channel)].pool;
    }

    pSynth->poolCount[pool]++;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "IncVoicePoolCount: Synth=%d pool=%d\n", pSynth->vSynthNum, pool); */ }
#endif
}

/*----------------------------------------------------------------------------
 * DecVoicePoolCount()
 *----------------------------------------------------------------------------
 * Updates the voice pool count when a voice changes state
 *----------------------------------------------------------------------------
*/
static void DecVoicePoolCount (S_VOICE_MGR *pVoiceMgr, S_SYNTH_VOICE *pVoice)
{
    S_SYNTH *pSynth;
    EAS_INT pool;

    /* ignore muting voices */
    if (pVoice->voiceState == eVoiceStateMuting)
        return;

    if (pVoice->voiceState == eVoiceStateStolen)
    {
        pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->nextChannel)];
        pool = pSynth->channels[GET_CHANNEL(pVoice->nextChannel)].pool;
    }
    else
    {
        pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->channel)];
        pool = pSynth->channels[GET_CHANNEL(pVoice->channel)].pool;
    }

    pSynth->poolCount[pool]--;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "DecVoicePoolCount: Synth=%d pool=%d\n", pSynth->vSynthNum, pool); */ }
#endif
}

/*----------------------------------------------------------------------------
 * VMInitialize()
 *----------------------------------------------------------------------------
 * Purpose:
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMInitialize (S_EAS_DATA *pEASData)
{
    S_VOICE_MGR *pVoiceMgr;
    EAS_INT i;

    /* check Configuration Module for data allocation */
    if (pEASData->staticMemoryModel)
        pVoiceMgr = EAS_CMEnumData(EAS_CM_SYNTH_DATA);
    else
        pVoiceMgr = EAS_HWMalloc(pEASData->hwInstData, sizeof(S_VOICE_MGR));
    if (!pVoiceMgr)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMInitialize: Failed to allocate synthesizer memory\n"); */ }
        return EAS_ERROR_MALLOC_FAILED;
    }
    EAS_HWMemSet(pVoiceMgr, 0, sizeof(S_VOICE_MGR));

    /* initialize non-zero variables */
    /* MIDIBN local modification: see MIDIBN_ForeignRateLib; per rate row since an earlier change (a fixed-rate build's
     * row has a retune exactly when MIDIBN_SONIVOX_FOREIGN_RATE_BANK is set, eas_public.c EAS_FIXED_RETUNE) */
    if (pEASData->pRate->bankRetune != 0)
        pVoiceMgr->pGlobalEAS = MIDIBN_ForeignRateLib(pEASData->pRate);
    else
        pVoiceMgr->pGlobalEAS = (S_EAS*) &easSoundLib;
    pVoiceMgr->maxPolyphony = (EAS_U16) MAX_SYNTH_VOICES;
    pVoiceMgr->midibnSameKeyLimit = DEFAULT_CHANNEL_POLYPHONY_LIMIT;   /* MIDIBN local modification */

#if defined(_SECONDARY_SYNTH) || defined(EAS_SPLIT_WT_SYNTH)
    pVoiceMgr->maxPolyphonyPrimary = NUM_PRIMARY_VOICES;
    pVoiceMgr->maxPolyphonySecondary = NUM_SECONDARY_VOICES;
#endif

    /* set max workload to zero */
    pVoiceMgr->maxWorkLoad = 0;

    /* initialize the voice manager parameters */
    /* MIDIBN local modification: the per-voice tables, MIDIBN_VOICE_CAP_START voices to begin with; VMReserveVoices
     * sets each new voice up with VMInitVoiceAt (was a loop of InitVoice(&pVoiceMgr->voices[i]) over MAX_SYNTH_VOICES) */
    pVoiceMgr->midibnHw = (void *) pEASData->hwInstData;
#if defined(MIDIBN_SV_MONO_PATH) && !defined(_HYBRID_SYNTH)
    pVoiceMgr->midibnSynthIf = (pEASData->midibnChannels == 1) ? &sv_m1_wtSynth : &wtSynth;   /* MIDIBN */
#else
    pVoiceMgr->midibnSynthIf = pPrimarySynth;
#endif
    if (VMReserveVoices(pVoiceMgr, MIDIBN_VOICE_CAP_START) != EAS_SUCCESS)
    {
        if (!pEASData->staticMemoryModel)
            EAS_HWFree(pEASData->hwInstData, pVoiceMgr);
        return EAS_ERROR_MALLOC_FAILED;
    }
    (void) i;

    /* initialize the synth */
    /*lint -e{522} return unused at this time */
    pPrimarySynth->pfInitialize(pVoiceMgr);

    /* initialize the off-chip synth */
#ifdef _HYBRID_SYNTH
    /*lint -e{522} return unused at this time */
    pSecondarySynth->pfInitialize(pVoiceMgr);
#endif

    pEASData->pVoiceMgr = pVoiceMgr;
    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMInitMIDI()
 *----------------------------------------------------------------------------
 * Purpose:
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMInitMIDI (S_EAS_DATA *pEASData, S_SYNTH **ppSynth)
{
    EAS_RESULT result;
    S_SYNTH *pSynth;
    EAS_INT virtualSynthNum;

    *ppSynth = NULL;

    /* static memory model only allows one synth */
    if (pEASData->staticMemoryModel)
    {
        if (pEASData->pVoiceMgr->pSynth[0] != NULL)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMInitMIDI: No virtual synthesizer support for static memory model\n"); */ }
            return EAS_ERROR_NO_VIRTUAL_SYNTHESIZER;
        }

        /* check Configuration Module for data allocation */
        pSynth = EAS_CMEnumData(EAS_CM_MIDI_DATA);
        virtualSynthNum = 0;
    }

    /* dynamic memory model */
    else
    {
        for (virtualSynthNum = 0; virtualSynthNum < MAX_VIRTUAL_SYNTHESIZERS; virtualSynthNum++)
            if (pEASData->pVoiceMgr->pSynth[virtualSynthNum] == NULL)
                break;
        if (virtualSynthNum == MAX_VIRTUAL_SYNTHESIZERS)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMInitMIDI: Exceeded number of active virtual synthesizers"); */ }
            return EAS_ERROR_NO_VIRTUAL_SYNTHESIZER;
        }
        pSynth = EAS_HWMalloc(pEASData->hwInstData, sizeof(S_SYNTH));
    }

    /* make sure we have a valid memory pointer */
    if (pSynth == NULL)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMInitMIDI: Failed to allocate synthesizer memory\n"); */ }
        return EAS_ERROR_MALLOC_FAILED;
    }
    EAS_HWMemSet(pSynth, 0, sizeof(S_SYNTH));

    /* set the sound library pointer */
    if ((result = VMSetEASLib(pSynth, pEASData->pVoiceMgr->pGlobalEAS)) != EAS_SUCCESS)
    {
        VMMIDIShutdown(pEASData, pSynth);
        return result;
    }

    /* link in DLS bank if downloaded */
#ifdef DLS_SYNTHESIZER
    if (pEASData->pVoiceMgr->pGlobalDLS)
    {
        pSynth->pDLS = pEASData->pVoiceMgr->pGlobalDLS;
        DLSAddRef(pSynth->pDLS);
    }
#endif

    /* initialize MIDI state variables */
    pSynth->synthFlags = DEFAULT_SYNTH_FLAGS;
    pSynth->masterVolume = DEFAULT_SYNTH_MASTER_VOLUME;
    pSynth->refCount = 1;
    pSynth->priority = DEFAULT_SYNTH_PRIORITY;
    pSynth->poolAlloc[0] = (EAS_U16) pEASData->pVoiceMgr->maxPolyphony;

    VMInitializeAllChannels(pEASData->pVoiceMgr, pSynth);

    pSynth->vSynthNum = (EAS_U8) virtualSynthNum;
    pEASData->pVoiceMgr->pSynth[virtualSynthNum] = pSynth;

    *ppSynth = pSynth;
    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMReset()
 *----------------------------------------------------------------------------
 * Purpose:
 * We call this routine to start the process of reseting the synth.
 * This routine sets a flag for the entire synth indicating that we want
 * to reset.
 * We also force all voices to mute quickly.
 * However, we do not actually perform any synthesis in this routine. That
 * is, we do not ramp the voices down from this routine, but instead, we
 * let the "regular" synth processing steps take care of adding the ramp
 * down samples to the output buffer. After we are sure that all voices
 * have completed ramping down, we continue the process of resetting the
 * synth (from another routine).
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 * force - force reset even if voices are active
 *
 * Outputs:
 *
 * Side Effects:
 * - set a flag (in psSynthObject->m_nFlags) indicating synth reset requested.
 * - force all voices to update their envelope states to mute
 *
 *----------------------------------------------------------------------------
*/
void VMReset (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_BOOL force)
{

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMReset: request to reset synth. Force = %d\n", force); */ }
#endif

    /* force voices to off state - may cause audio artifacts */
    if (force)
    {
        pVoiceMgr->activeVoices -= pSynth->numActiveVoices;
        pSynth->numActiveVoices = 0;
        VMInitializeAllVoices(pVoiceMgr, pSynth->vSynthNum);
    }
    else
        VMMuteAllVoices(pVoiceMgr, pSynth);

    /* don't reset if voices are still playing */
    if (pSynth->numActiveVoices == 0)
    {
        EAS_INT i;

#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMReset: complete the reset process\n"); */ }
#endif

        VMInitializeAllChannels(pVoiceMgr, pSynth);
        for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
            pSynth->poolCount[i] = 0;

        /* set polyphony */
        if (pSynth->maxPolyphony < pVoiceMgr->maxPolyphony)
            pSynth->poolAlloc[0] = (EAS_U16) pVoiceMgr->maxPolyphony;
        else
            pSynth->poolAlloc[0] = (EAS_U16) pSynth->maxPolyphony;

        /* clear reset flag */
        pSynth->synthFlags &= ~SYNTH_FLAG_RESET_IS_REQUESTED;
    }

    /* handle reset after voices are muted */
    else
        pSynth->synthFlags |= SYNTH_FLAG_RESET_IS_REQUESTED;
}

/*----------------------------------------------------------------------------
 * VMInitializeAllChannels()
 *----------------------------------------------------------------------------
 * Purpose:
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
void VMInitializeAllChannels (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_INT i;

    VMResetControllers(pSynth);

    /* init each channel */
    pChannel = pSynth->channels;

    for (i = 0; i < NUM_SYNTH_CHANNELS; i++, pChannel++)
    {
        pChannel->channelFlags = DEFAULT_CHANNEL_FLAGS;
        pChannel->staticGain = DEFAULT_CHANNEL_STATIC_GAIN;
        pChannel->staticPitch = DEFAULT_CHANNEL_STATIC_PITCH;
        pChannel->pool = 0;

        /* the drum channel needs a different init */
        if (i == DEFAULT_DRUM_CHANNEL)
        {
            pChannel->bankNum = DEFAULT_RHYTHM_BANK_NUMBER;
            pChannel->channelFlags |= CHANNEL_FLAG_RHYTHM_CHANNEL;
        }
        else
            pChannel->bankNum = DEFAULT_MELODY_BANK_NUMBER;

        VMProgramChange(pVoiceMgr, pSynth, (EAS_U8) i, DEFAULT_SYNTH_PROGRAM_NUMBER);
    }

}

/*----------------------------------------------------------------------------
 * VMResetControllers()
 *----------------------------------------------------------------------------
 * Purpose:
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
void VMResetControllers (S_SYNTH *pSynth)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_INT i;

    pChannel = pSynth->channels;

    for (i = 0; i < NUM_SYNTH_CHANNELS; i++, pChannel++)
    {
        pChannel->pitchBend = DEFAULT_PITCH_BEND;
        pChannel->modWheel = DEFAULT_MOD_WHEEL;
        pChannel->volume = DEFAULT_CHANNEL_VOLUME;
        pChannel->pan = DEFAULT_PAN;
        pChannel->expression = DEFAULT_EXPRESSION;

#ifdef  _REVERB
        pSynth->channels[i].reverbSend = DEFAULT_REVERB_SEND;
#endif

#ifdef  _CHORUS
        pSynth->channels[i].chorusSend = DEFAULT_CHORUS_SEND;
#endif

        pChannel->channelPressure = DEFAULT_CHANNEL_PRESSURE;
        pChannel->registeredParam = DEFAULT_REGISTERED_PARAM;
        pChannel->pitchBendSensitivity = DEFAULT_PITCH_BEND_SENSITIVITY;
        pChannel->finePitch = DEFAULT_FINE_PITCH;
        pChannel->coarsePitch = DEFAULT_COARSE_PITCH;

        /* update all voices on this channel */
        pChannel->channelFlags |= CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;
    }
}

/*----------------------------------------------------------------------------
 * VMInitializeAllVoices()
 *----------------------------------------------------------------------------
 * Purpose:
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *----------------------------------------------------------------------------
*/
void VMInitializeAllVoices (S_VOICE_MGR *pVoiceMgr, EAS_INT vSynthNum)
{
    EAS_INT i;

    /* initialize the voice manager parameters */
    for (i = 0; i < pVoiceMgr->midibnVoiceCap; i++)   /* MIDIBN: voices past the tables are free (was MAX_SYNTH_VOICES) */
    {
        if (pVoiceMgr->voices[i].voiceState != eVoiceStateStolen)
        {
            if (GET_VSYNTH(pVoiceMgr->voices[i].channel) == vSynthNum)
                VMInitVoiceAt(pVoiceMgr, i);   /* MIDIBN local modification (was InitVoice) */
        }
        else
        {
            if (GET_VSYNTH(pVoiceMgr->voices[i].nextChannel) == vSynthNum)
                VMInitVoiceAt(pVoiceMgr, i);   /* MIDIBN local modification (was InitVoice) */
        }
    }
}

/*----------------------------------------------------------------------------
 * VMMuteVoice()
 *----------------------------------------------------------------------------
 * Mute the selected voice
 *----------------------------------------------------------------------------
*/
void VMMuteVoice (S_VOICE_MGR *pVoiceMgr, EAS_I32 voiceNum)
{
    S_SYNTH *pSynth;
    S_SYNTH_VOICE *pVoice;

    /* take no action if voice is already muted */
    pVoice = &pVoiceMgr->voices[voiceNum];
    if ((pVoice->voiceState == eVoiceStateMuting) || (pVoice->voiceState == eVoiceStateFree))
        return;

    /* one less voice in pool */
    DecVoicePoolCount(pVoiceMgr, pVoice);

    pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->channel)];
    GetSynthPtr(voiceNum)->pfMuteVoice(pVoiceMgr, pSynth, pVoice, GetAdjustedVoiceNum(voiceNum));
    pVoice->voiceState = eVoiceStateMuting;
    pVoiceMgr->midibnScoreValid = 0;   /* MIDIBN local modification */

}

/*----------------------------------------------------------------------------
 * VMReleaseVoice()
 *----------------------------------------------------------------------------
 * Release the selected voice
 *----------------------------------------------------------------------------
*/
void VMReleaseVoice (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_I32 voiceNum)
{
    S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[voiceNum];

    /* take no action if voice is already free, muting, or releasing */
    if (( pVoice->voiceState == eVoiceStateMuting) ||
        (pVoice->voiceState == eVoiceStateFree) ||
        (pVoice->voiceState == eVoiceStateRelease))
            return;

    /* stolen voices should just be muted */
    if (pVoice->voiceState == eVoiceStateStolen)
        VMMuteVoice(pVoiceMgr, voiceNum);

    /* release this voice */
    GetSynthPtr(voiceNum)->pfReleaseVoice(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], GetAdjustedVoiceNum(voiceNum));
    pVoice->voiceState = eVoiceStateRelease;
}

/*----------------------------------------------------------------------------
 * VMInitMIPTable()
 *----------------------------------------------------------------------------
 * Initialize the SP-MIDI MIP table in preparation for receiving MIP message
 *----------------------------------------------------------------------------
*/
void VMInitMIPTable (S_SYNTH *pSynth)
{
    EAS_INT i;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMInitMIPTable\n"); */ }
#endif

    /* clear SP-MIDI flag */
    pSynth->synthFlags &= ~SYNTH_FLAG_SP_MIDI_ON;
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
    {
        pSynth->channels[i].pool = 0;
        pSynth->channels[i].mip = 0;
        pSynth->channels[i].midibnMipOrder = 0;
    }

    /* MIDIBN local modification: every channel is in pool 0 now, so the voices counted in the other pools are too. A
     * complete message counts all voices again; after a faulty one they were counted out of pool 0 without being in it, the count
     * read 0 with a voice sounding, and the next note skipped the key group and voices-per-key checks */
    for (i = 1; i < NUM_SYNTH_CHANNELS; i++)
    {
        pSynth->poolCount[0] += pSynth->poolCount[i];
        pSynth->poolCount[i] = 0;
    }
}

/* MIDIBN local addition: a faulty MIP message ends SP-MIDI, as eas_midi.c says ("bad MIP message - unmute channels"): the
 * table was cleared, but the channels the last good message had muted stayed silent until the next good one or a reset */
void MIDIBN_EndSpMidi (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT i;

    VMInitMIPTable(pSynth);
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
        pSynth->channels[i].channelFlags &= ~CHANNEL_FLAG_MUTE;
    /* every channel is in pool 0: it has all voices again, as VMSetPolyphony gives it */
    pSynth->poolAlloc[0] = (EAS_U16) ((pSynth->maxPolyphony && pSynth->maxPolyphony < pVoiceMgr->maxPolyphony) ? pSynth->maxPolyphony : pVoiceMgr->maxPolyphony);
}

/*----------------------------------------------------------------------------
 * VMSetMIPEntry()
 *----------------------------------------------------------------------------
 * Sets the priority and MIP level for a MIDI channel
 *----------------------------------------------------------------------------
*/
/*lint -esym(715, pVoiceMgr) reserved for future use */
void VMSetMIPEntry (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 priority, EAS_U8 mip)
{

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMSetMIPEntry: channel=%d, priority=%d, MIP=%d\n", channel, priority, mip); */ }
#endif

    /* save data for use by MIP message processing */
    if (priority < NUM_SYNTH_CHANNELS)
    {
        pSynth->channels[channel].midibnMipOrder = priority;   /* MIDIBN: was pool, which stayed when the message broke off */
        pSynth->channels[channel].mip = mip;
    }
}

/*----------------------------------------------------------------------------
 * VMMIPUpdateChannelMuting()
 *----------------------------------------------------------------------------
 * This routine is called after an SP-MIDI message is received and
 * any time the allocated polyphony changes. It mutes or unmutes
 * channels based on polyphony.
 *----------------------------------------------------------------------------
*/
void VMMIPUpdateChannelMuting (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT i;
    EAS_INT maxPolyphony;
    EAS_INT channel;
    EAS_INT vSynthNum;
    EAS_INT pool;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMUpdateMIPTable\n"); */ }
#endif

    /* determine max polyphony */
    if (pSynth->maxPolyphony)
        maxPolyphony = pSynth->maxPolyphony;
    else
        maxPolyphony = pVoiceMgr->maxPolyphony;

    /* process channels */
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
    {

        /* channel must be in MIP message and must meet allocation target */
        if ((pSynth->channels[i].mip != 0) && (pSynth->channels[i].mip <= maxPolyphony))
            pSynth->channels[i].channelFlags &= ~CHANNEL_FLAG_MUTE;
        else
            pSynth->channels[i].channelFlags |= CHANNEL_FLAG_MUTE;

        /* reset voice pool count */
        pSynth->poolCount[i] = 0;
    }

    /* mute any voices on muted channels, and count unmuted voices */
    for (i = 0; i < pVoiceMgr->midibnVoiceCap; i++)   /* MIDIBN: was MAX_SYNTH_VOICES */
    {

        /* ignore free voices */
        if (pVoiceMgr->voices[i].voiceState == eVoiceStateFree)
            continue;

        /* get channel and virtual synth */
        if (pVoiceMgr->voices[i].voiceState != eVoiceStateStolen)
        {
            vSynthNum = GET_VSYNTH(pVoiceMgr->voices[i].channel);
            channel = GET_CHANNEL(pVoiceMgr->voices[i].channel);
        }
        else
        {
            vSynthNum = GET_VSYNTH(pVoiceMgr->voices[i].nextChannel);
            channel = GET_CHANNEL(pVoiceMgr->voices[i].nextChannel);
        }

        /* ignore voices on other synths */
        if (vSynthNum != pSynth->vSynthNum)
            continue;

        /* count voices */
        pool = pSynth->channels[channel].pool;

        /* deal with muted channels */
        if (pSynth->channels[channel].channelFlags & CHANNEL_FLAG_MUTE)
        {
            /* mute stolen voices scheduled to play on this channel */
            if (pVoiceMgr->voices[i].voiceState == eVoiceStateStolen)
            {
                pVoiceMgr->voices[i].voiceState = eVoiceStateMuting;
                pVoiceMgr->midibnScoreValid = 0;   /* MIDIBN local modification */
            }

            /* release voices that aren't already muting */
            else if (pVoiceMgr->voices[i].voiceState != eVoiceStateMuting)
            {
                VMReleaseVoice(pVoiceMgr, pSynth, i);
                pSynth->poolCount[pool]++;
            }
        }

        /* not muted, count this voice */
        else
            pSynth->poolCount[pool]++;
    }
}

/*----------------------------------------------------------------------------
 * VMUpdateMIPTable()
 *----------------------------------------------------------------------------
 * This routine is called at the end of the SysEx message to allow
 * the Voice Manager to complete the initialization of the MIP
 * table. It assigns channels to the appropriate voice pool based
 * on the MIP setting and calculates the voices allocated for each
 * pool.
 *----------------------------------------------------------------------------
*/
/*lint -esym(715, pVoiceMgr) reserved for future use */
void VMUpdateMIPTable (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_INT i;
    EAS_INT currentMIP;
    EAS_INT currentPool;
    EAS_INT priority[NUM_SYNTH_CHANNELS];

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMUpdateMIPTable\n"); */ }
#endif

    /* set SP-MIDI flag */
    pSynth->synthFlags |= SYNTH_FLAG_SP_MIDI_ON;

    /* MIDIBN local modification: the message is complete: its order is the pools' */
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
        pSynth->channels[i].pool = pSynth->channels[i].midibnMipOrder;

    /* sort channels into priority order */
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
        priority[i] = -1;
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
    {
        if (pSynth->channels[i].pool != DEFAULT_SP_MIDI_PRIORITY)
            priority[pSynth->channels[i].pool] = i;
    }

    /* process channels in priority order */
    currentMIP = 0;
    currentPool = -1;
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
    {
        /* stop when we run out of channels */
        if (priority[i] == -1)
            break;

        pChannel = &pSynth->channels[priority[i]];

        /* when 2 or more channels have the same MIP setting, they
         * share a common voice pool
         */
        if (pChannel->mip == currentMIP && currentPool != -1)
            pChannel->pool = (EAS_U8) currentPool;

        /* new voice pool */
        else
        {
            currentPool++;
            pSynth->poolAlloc[currentPool] = (EAS_U16) (pChannel->mip - currentMIP);
            currentMIP = pChannel->mip;
        }
    }

    /* set SP-MIDI flag */
    pSynth->synthFlags |= SYNTH_FLAG_SP_MIDI_ON;

    /* update channel muting */
    VMMIPUpdateChannelMuting (pVoiceMgr, pSynth);
}

/*----------------------------------------------------------------------------
 * VMMuteAllVoices()
 *----------------------------------------------------------------------------
 * Purpose:
 * We call this in an emergency reset situation.
 * This forces all voices to mute quickly.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 * - forces all voices to update their envelope states to mute
 *
 *----------------------------------------------------------------------------
*/
void VMMuteAllVoices (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT i;

    /* MIDIBN local modification (21): no SFZ release trigger for notes held before this */
    EAS_HWMemSet(pSynth->midibnNoteVel, 0, sizeof(pSynth->midibnNoteVel));

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMMuteAllVoices: about to mute all voices!!\n"); */ }
#endif

    for (i = 0; i < VM_VOICE_END(pVoiceMgr); i++)
    {
        /* for stolen voices, check new channel */
        if (pVoiceMgr->voices[i].voiceState == eVoiceStateStolen)
        {
            if (GET_VSYNTH(pVoiceMgr->voices[i].nextChannel) == pSynth->vSynthNum)
                VMMuteVoice(pVoiceMgr, i);
        }

        else if (pSynth->vSynthNum == GET_VSYNTH(pVoiceMgr->voices[i].channel))
            VMMuteVoice(pVoiceMgr, i);
    }
}

/*----------------------------------------------------------------------------
 * VMReleaseAllVoices()
 *----------------------------------------------------------------------------
 * Purpose:
 * We call this after we've encountered the end of the Midi file.
 * This ensures all voices are either in release (because we received their
 * note off already) or forces them to mute quickly.
 * We use this as a safety to prevent bad midi files from playing forever.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 * - forces all voices to update their envelope states to release or mute
 *
 *----------------------------------------------------------------------------
*/
void VMReleaseAllVoices (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT i;

    /* MIDIBN local modification (21): no SFZ release trigger for notes held before this */
    EAS_HWMemSet(pSynth->midibnNoteVel, 0, sizeof(pSynth->midibnNoteVel));

    /* release sustain pedal on all channels */
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
    {
        if (pSynth->channels[ i ].channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
        {
            VMReleaseAllDeferredNoteOffs(pVoiceMgr, pSynth, (EAS_U8) i);
            pSynth->channels[i].channelFlags &= ~CHANNEL_FLAG_SUSTAIN_PEDAL;
        }
    }

    /* release all voices */
    for (i = 0; i < VM_VOICE_END(pVoiceMgr); i++)
    {

        switch (pVoiceMgr->voices[i].voiceState)
        {
            case eVoiceStateStart:
            case eVoiceStatePlay:
                /* only release voices on this synth */
                if (GET_VSYNTH(pVoiceMgr->voices[i].channel) == pSynth->vSynthNum)
                    VMReleaseVoice(pVoiceMgr, pSynth, i);
                break;

            case eVoiceStateStolen:
                if (GET_VSYNTH(pVoiceMgr->voices[i].nextChannel) == pSynth->vSynthNum)
                    VMMuteVoice(pVoiceMgr, i);
                break;

            case eVoiceStateFree:
            case eVoiceStateRelease:
            case eVoiceStateMuting:
                break;

            case eVoiceStateInvalid:
            default:
#ifdef _DEBUG_VM
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMReleaseAllVoices: error, %d is an unrecognized state\n",
                    pVoiceMgr->voices[i].voiceState); */ }
#endif
                break;
        }
    }
}

/*----------------------------------------------------------------------------
 * VMAllNotesOff()
 *----------------------------------------------------------------------------
 * Purpose:
 * Quickly mute all notes on the given channel.
 *
 * Inputs:
 * nChannel - quickly turn off all notes on this channel
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 * - forces all voices on this channel to update their envelope states to mute
 *
 *----------------------------------------------------------------------------
*/
void VMAllNotesOff (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel)
{
    EAS_INT voiceNum;
    S_SYNTH_VOICE *pVoice;

    /* MIDIBN local modification (21): all notes off (and all sound off) sound no SFZ release triggers for this channel's notes */
    if (channel < NUM_SYNTH_CHANNELS)
        EAS_HWMemSet(&pSynth->midibnNoteVel[(EAS_INT) channel << 7], 0, 128);

#ifdef _DEBUG_VM
    if (channel >= NUM_SYNTH_CHANNELS)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMAllNotesOff: error, %d invalid channel number\n",
            channel); */ }
        return;
    }
#endif

    /* increment workload */
    pVoiceMgr->workload += WORKLOAD_AMOUNT_SMALL_INCREMENT;

    /* check each voice */
    channel = VSynthToChannel(pSynth, channel);
    for (voiceNum = 0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)
    {
        pVoice = &pVoiceMgr->voices[voiceNum];
        if (pVoice->voiceState != eVoiceStateFree)
        {
            /* MIDIBN local modification (prompt 019): with midibnNotesOffFade set, a sounding note of the channel is
             * let go instead of muted: it enters its own release, as at a note-off (the sustain pedal does not hold it; a note
             * that has not made a sample yet is let go after its first block, as VMStopNote does). A note still waiting in a
             * stolen voice never sounded and is cancelled as before. */
            if (pVoiceMgr->midibnNotesOffFade && (pVoice->voiceState != eVoiceStateStolen) && (channel == pVoice->channel))
            {
                pVoice->voiceFlags &= ~VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF;
                if (pVoice->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                {
                    pVoice->voiceFlags |= VOICE_FLAG_DEFER_MIDI_NOTE_OFF;
                    pVoice->voiceFlags &= ~VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;
                    pSynth->synthFlags |= SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING;
                }
                else
                    VMReleaseVoice(pVoiceMgr, pSynth, voiceNum);   /* does nothing to a voice already releasing or muting */
                continue;
            }
            if (((pVoice->voiceState != eVoiceStateStolen) && (channel == pVoice->channel)) ||
                ((pVoice->voiceState == eVoiceStateStolen) && (channel == pVoice->nextChannel)))
            {
                /* this voice is assigned to the requested channel */
                /* as in the original, it stays in its pool's count, which therefore only grows here. Counting it out changes
                 * the sound: under steal rule 1 a fading voice still counts for "Voices per key", and SP-MIDI's stealing uses the count.
                 * So that the count never comes round to 0 with a voice sounding, it has 32 bits: eas_synth.h, poolCount) */
                GetSynthPtr(voiceNum)->pfMuteVoice(pVoiceMgr, pSynth, pVoice, GetAdjustedVoiceNum(voiceNum));
                pVoice->voiceState = eVoiceStateMuting;
                pVoiceMgr->midibnScoreValid = 0;   /* MIDIBN local modification */
            }
        }
    }
}

/*----------------------------------------------------------------------------
 * VMDeferredStopNote()
 *----------------------------------------------------------------------------
 * Purpose:
 * Stop the notes that had deferred note-off requests.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * None.
 *
 * Side Effects:
 * voices that have had deferred note-off requests are now put into release
 * psSynthObject->m_sVoice[i].m_nFlags has the VOICE_FLAG_DEFER_MIDI_NOTE_OFF
 *  cleared
 *----------------------------------------------------------------------------
*/
void VMDeferredStopNote (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT voiceNum;
    EAS_INT channel;
    EAS_BOOL deferredNoteOff;
    EAS_BOOL offDuringPedal;   /* MIDIBN local modification (prompt 019) */

    deferredNoteOff = EAS_FALSE;

    /* check each voice to see if it requires a deferred note off */
    for (voiceNum=0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)
    {
        if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_DEFER_MIDI_NOTE_OFF)
        {
            /* check if this voice was stolen */
            if (pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateStolen)
            {
                /*
                This voice was stolen, AND it also has a deferred note-off.
                The stolen note must be completely ramped down at this point.
                The note that caused the stealing to occur, however, must
                have received a note-off request before the note that caused
                stealing ever had a chance to even start. We want to give
                the note that caused the stealing a chance to play, so we
                start it on the next update interval, and we defer sending
                the note-off request until the subsequent update interval.
                So do not send the note-off request for this voice because
                this voice was stolen and should have completed ramping down,
                Also, do not clear the global flag nor this voice's flag
                because we must indicate that the subsequent update interval,
                after the note that caused stealing has started, should
                then send the deferred note-off request.
                */
                deferredNoteOff = EAS_TRUE;

#ifdef _DEBUG_VM
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMDeferredStopNote: defer request to stop voice %d (channel=%d note=%d) - voice not started\n",
                    voiceNum,
                    pVoiceMgr->voices[voiceNum].nextChannel,
                    pVoiceMgr->voices[voiceNum].note); */ }

                /* sanity check: this stolen voice better be ramped to zero */
                if (0 != pVoiceMgr->voices[voiceNum].gain)
                {
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMDeferredStopNote: warning, this voice did not complete its ramp to zero\n"); */ }
                }
#endif  // #ifdef _DEBUG_VM

            }
            else
            {
                /* clear the flag using exor */
                pVoiceMgr->voices[voiceNum].voiceFlags ^=
                    VOICE_FLAG_DEFER_MIDI_NOTE_OFF;

#ifdef _DEBUG_VM
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMDeferredStopNote: Stop voice %d (channel=%d note=%d)\n",
                    voiceNum,
                    pVoiceMgr->voices[voiceNum].nextChannel,
                    pVoiceMgr->voices[voiceNum].note); */ }
#endif

                channel = pVoiceMgr->voices[voiceNum].channel & 15;

                /* MIDIBN local modification (prompt 019): was the pedal down when the note-off came? */
                offDuringPedal = (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL) != 0;
                pVoiceMgr->voices[voiceNum].voiceFlags &= ~VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;

                /* check if sustain pedal is on */
                if (pSynth->channels[channel].channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
                {
                    /* MIDIBN local modification (prompt 019): the original called
                     * pfSustainPedal here, which is meant for a note already in its release (pedal pressed again): it
                     * "catches" the voice only when its envelope is at or above the sustain level, and otherwise does
                     * nothing. A note that has just started is still in its attack, below that level, so the deferred
                     * note-off was lost: no release now, and no pedal mark either, so the pedal going up did not end it and
                     * a sustained sound (organ, strings) kept sounding for good. Now, following the message order:
                     * - the note-off came while the pedal was down (only possible for a stolen voice, VMStopNote): the
                     *   voice gets the pedal mark, exactly as VMStopNote does for such a note-off; the pedal going up
                     *   releases it;
                     * - the note-off came before the pedal went down: the voice is released, as it would have been at the
                     *   note-off, and then meets the pedal's normal catch (VMCatchNotesForSustainPedal's rule).
                     * A voice already releasing is handled as before. */
                    pVoiceMgr->midibnPedalDeferredOffs++;
#ifndef MIDIBN_ORIGINAL_DEFERRED_PEDAL_OFF   /* defined only to measure the original behaviour */
                    if (offDuringPedal && (pVoiceMgr->voices[voiceNum].voiceState != eVoiceStateRelease))
                        pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF;
                    else
                    {
                        VMReleaseVoice(pVoiceMgr, pSynth, voiceNum);   /* does nothing to a voice already releasing */
                        if (pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateRelease)
                            GetSynthPtr(voiceNum)->pfSustainPedal(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], &pSynth->channels[channel], GetAdjustedVoiceNum(voiceNum));
                    }
#else
                    (void) offDuringPedal;
                    GetSynthPtr(voiceNum)->pfSustainPedal(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], &pSynth->channels[channel], GetAdjustedVoiceNum(voiceNum));
#endif
                }

                /* release this voice */
                else
                    VMReleaseVoice(pVoiceMgr, pSynth, voiceNum);

            }

        }

    }

    /* clear the deferred note-off flag, unless there's another one pending */
    if (deferredNoteOff == EAS_FALSE)
        pSynth->synthFlags ^= SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING;
}

/*----------------------------------------------------------------------------
 * VMReleaseAllDeferredNoteOffs()
 *----------------------------------------------------------------------------
 * Purpose:
 * Call this functin when the sustain flag is presently set but
 * we are now transitioning from damper pedal on to
 * damper pedal off. This means all notes in this channel
 * that received a note off while the damper pedal was on, and
 * had their note-off requests deferred, should now proceed to
 * the release state.
 *
 * Inputs:
 * nChannel - this channel has its sustain pedal transitioning from on to off
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * Side Effects:
 * any voice with deferred note offs on this channel are updated such that
 * pVoice->m_sEG1.m_eState = eEnvelopeStateRelease
 * pVoice->m_sEG1.m_nIncrement = release increment
 * pVoice->m_nFlags = clear the deferred note off flag
 *----------------------------------------------------------------------------
*/
void VMReleaseAllDeferredNoteOffs (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel)
{
    S_SYNTH_VOICE *pVoice;
    EAS_INT voiceNum;

#ifdef _DEBUG_VM
    if (channel >= NUM_SYNTH_CHANNELS)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMReleaseAllDeferredNoteOffs: error, %d invalid channel number\n",
            channel); */ }
        return;
    }
#endif  /* #ifdef _DEBUG_VM */

    /* increment workload */
    pVoiceMgr->workload += WORKLOAD_AMOUNT_SMALL_INCREMENT;

    /* find all the voices assigned to this channel */
    channel = VSynthToChannel(pSynth, channel);
    for (voiceNum = 0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)
    {

        pVoice = &pVoiceMgr->voices[voiceNum];
        if (channel == pVoice->channel)
        {

            /* does this voice have a deferred note off? */
            if (pVoice->voiceFlags & VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF)
            {
                /* release voice */
                VMReleaseVoice(pVoiceMgr, pSynth, voiceNum);

                /* use exor to flip bit, clear the flag */
                pVoice->voiceFlags &= ~VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF;

            }

        }

        /* MIDIBN local modification (prompt 019): a note waiting in a stolen voice whose note-off came while this
         * pedal was down: the pedal is now up, so that note-off no longer waits for the pedal (VMDeferredStopNote) */
        if ((pVoice->voiceState == eVoiceStateStolen) && (channel == pVoice->nextChannel))
            pVoice->voiceFlags &= ~VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;
    }

    return;
}

/*----------------------------------------------------------------------------
 * VMCatchNotesForSustainPedal()
 *----------------------------------------------------------------------------
 * Purpose:
 * Call this function when the sustain flag is presently clear and
 * the damper pedal is off and we are transitioning from damper pedal OFF to
 * damper pedal ON. Currently sounding notes should be left
 * unchanged. However, we should try to "catch" notes if possible.
 * If any notes are in release and have levels >= sustain level, catch them,
 * otherwise, let them continue to release.
 *
 * Inputs:
 * nChannel - this channel has its sustain pedal transitioning from on to off
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *----------------------------------------------------------------------------
*/
void VMCatchNotesForSustainPedal (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel)
{
    EAS_INT voiceNum;

#ifdef _DEBUG_VM
    if (channel >= NUM_SYNTH_CHANNELS)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMCatchNotesForSustainPedal: error, %d invalid channel number\n",
            channel); */ }
        return;
    }
#endif

    pVoiceMgr->workload += WORKLOAD_AMOUNT_SMALL_INCREMENT;
    channel = VSynthToChannel(pSynth, channel);

    /* find all the voices assigned to this channel */
    for (voiceNum = 0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)
    {
        if (channel == pVoiceMgr->voices[voiceNum].channel)
        {
            if (eVoiceStateRelease == pVoiceMgr->voices[voiceNum].voiceState)
                GetSynthPtr(voiceNum)->pfSustainPedal(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], &pSynth->channels[channel], GetAdjustedVoiceNum(voiceNum));
        }
    }
}

/*----------------------------------------------------------------------------
 * VMUpdateAllNotesAge()
 *----------------------------------------------------------------------------
 * Purpose:
 * Increment the note age for all of the active voices.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 * m_nAge for all voices is incremented
 *----------------------------------------------------------------------------
*/
void VMUpdateAllNotesAge (S_VOICE_MGR *pVoiceMgr, EAS_U16 age)
{
    EAS_INT i;
    const EAS_INT end = VM_VOICE_END(pVoiceMgr);
    EAS_U16 *ages = pVoiceMgr->midibnAge;   /* MIDIBN local modification: the ages are a contiguous array (was voices[i].age) */

    /* same rule as before (age - ages[i] > 0 with both promoted to int: ages[i] < age), written without a branch so that the
     * compiler can run it on several voices at once */
    for (i = 0; i < end; i++)
        ages[i] = (EAS_U16) (ages[i] + (EAS_U16) (ages[i] < age));
}

/*----------------------------------------------------------------------------
 * VMStolenVoice()
 *----------------------------------------------------------------------------
 * Purpose:
 * The selected voice is being stolen. Sets the parameters so that the
 * voice will begin playing the new sound on the next buffer.
 *
 * Inputs:
 * pVoice - pointer to voice to steal
 * nChannel - the channel to start a note on
 * nKeyNumber - the key number to start a note for
 * nNoteVelocity - the key velocity from this note
 *
 * Outputs:
 * None
 *----------------------------------------------------------------------------
*/
static void VMStolenVoice (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_I32 voiceNum, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity, EAS_U32 regionIndex)
{
    S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[voiceNum];

    /* one less voice in old pool */
    DecVoicePoolCount(pVoiceMgr, pVoice);

    /* mute the sound that is currently playing */
    GetSynthPtr(voiceNum)->pfMuteVoice(pVoiceMgr, pVoiceMgr->pSynth[GET_VSYNTH(pVoice->channel)], &pVoiceMgr->voices[voiceNum], GetAdjustedVoiceNum(voiceNum));
    pVoice->voiceState = eVoiceStateStolen;
    pVoiceMgr->midibnScoreValid = 0;   /* MIDIBN local modification */

    /* set new note data */
    pVoice->nextChannel = VSynthToChannel(pSynth, channel);
    pVoice->nextNote = note;
    pVoice->nextVelocity = velocity;
    pVoiceMgr->midibnNextRegion[voiceNum] = regionIndex;   /* MIDIBN local modification (19): was pVoice->nextRegionIndex */

    /* MIDIBN local modification: the voice now belongs to the key list of the new note */
    VMKeyUnlink(pVoiceMgr, voiceNum);
    VMKeyLink(pVoiceMgr, voiceNum, pVoice->nextChannel, pVoice->nextNote);

    /* one more voice in new pool */
    IncVoicePoolCount(pVoiceMgr, pVoice);

    /* clear the deferred flags */
    pVoice->voiceFlags &=
        ~(VOICE_FLAG_DEFER_MIDI_NOTE_OFF |
        VOICE_FLAG_MIDIBN_RELEASE_TRIGGER |   /* a new note is no release sound, even in the voice of one: it kept the mark, its note-off was passed over and it never ended */
        VOICE_FLAG_DEFER_MUTE |
        VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF |
        VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL);   /* MIDIBN local modification: also this flag */

    /* all notes older than this one get "younger" */
    VMUpdateAllNotesAge(pVoiceMgr, pVoiceMgr->midibnAge[voiceNum]);   /* MIDIBN local modification (was pVoice->age) */

    /* assign current age to this note and increment for the next note */
    pVoiceMgr->midibnAge[voiceNum] = pVoiceMgr->age++;   /* MIDIBN local modification (was pVoice->age) */
    pVoiceMgr->midibnStart[voiceNum] = pVoiceMgr->midibnStartCount++;   /* MIDIBN local modification: start order */
    pVoiceMgr->voices[voiceNum].age = 0;   /* MIDIBN local modification: blocks played by the new note */
    MIDIBNQueuePush(pVoiceMgr, voiceNum);   /* MIDIBN local modification */
}

/*----------------------------------------------------------------------------
 * VMFreeVoice()
 *----------------------------------------------------------------------------
 * Purpose:
 * The selected voice is done playing and being returned to the
 * pool of free voices
 *
 * Inputs:
 * pVoice - pointer to voice to free
 *
 * Outputs:
 * None
 *----------------------------------------------------------------------------
*/
static void VMFreeVoice (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, S_SYNTH_VOICE *pVoice)
{

    /* do nothing if voice is already free */
    if (pVoice->voiceState == eVoiceStateFree)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_WARNING, "VMFreeVoice: Attempt to free voice that is already free\n"); */ }
        return;
    }

    /* if we jump directly to free without passing muting stage,
     * we need to adjust the voice count */
    DecVoicePoolCount(pVoiceMgr, pVoice);


#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "VMFreeVoice: Synth=%d\n", pSynth->vSynthNum); */ }
#endif

    /* return to free voice pool */
    pVoiceMgr->activeVoices--;
    pSynth->numActiveVoices--;
    VMInitVoiceAt(pVoiceMgr, (EAS_INT) (pVoice - pVoiceMgr->voices));   /* MIDIBN local modification (was InitVoice(pVoice)) */

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMFreeVoice: free voice %d\n", pVoice - pVoiceMgr->voices); */ }
#endif

    /* all notes older than this one get "younger".
     * MIDIBN local modification: the original called VMUpdateAllNotesAge(pVoiceMgr, pVoice->age) here AFTER InitVoice had reset
     * the age to DEFAULT_AGE (0), and no age is below 0, so the call never changed anything; it only cost a scan of every voice. */
 }

/*----------------------------------------------------------------------------
 * VMRetargetStolenVoice()
 *----------------------------------------------------------------------------
 * Purpose:
 * The selected voice has been stolen and needs to be initalized with
 * the paramters of its new note.
 *
 * Inputs:
 * pVoice - pointer to voice to retarget
 *
 * Outputs:
 * None
 *----------------------------------------------------------------------------
*/
static EAS_BOOL VMRetargetStolenVoice (S_VOICE_MGR *pVoiceMgr, EAS_I32 voiceNum)
{
    EAS_U8 flags;
    S_SYNTH_CHANNEL *pMIDIChannel;
    S_SYNTH_VOICE *pVoice;
    S_SYNTH *pSynth;
    S_SYNTH *pNextSynth;

    /* establish some pointers */
    pVoice = &pVoiceMgr->voices[voiceNum];
    pSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->channel)];
    pMIDIChannel = &pSynth->channels[pVoice->channel & 15];
    pNextSynth = pVoiceMgr->pSynth[GET_VSYNTH(pVoice->nextChannel)];

#ifdef _DEBUG_VM
{ /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMRetargetStolenVoice: retargeting stolen voice %d on channel %d\n",
        voiceNum, pVoice->channel); */ }

    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "\to channel %d note: %d velocity: %d\n",
        pVoice->nextChannel, pVoice->nextNote, pVoice->nextVelocity); */ }
#endif

    /* make sure new channel hasn't been muted by SP-MIDI since the voice was stolen */
    if ((pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON) &&
        (pMIDIChannel->channelFlags & CHANNEL_FLAG_MUTE))
    {
        VMFreeVoice(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum]);
        return EAS_FALSE;
    }

    /* if assigned to a new synth, correct the active voice count */
    if (pVoice->channel != pVoice->nextChannel)
    {
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMRetargetStolenVoice: Note assigned to different virtual synth, adjusting numActiveVoices\n"); */ }
#endif
        pSynth->numActiveVoices--;
        pNextSynth->numActiveVoices++;
    }

    /* assign new channel number, and increase channel voice count */
    pVoice->channel = pVoice->nextChannel;
    pMIDIChannel = &pNextSynth->channels[pVoice->channel & 15];

    /* assign other data */
    pVoice->note = pVoice->nextNote;
    pVoice->velocity = pVoice->nextVelocity;
    pVoice->nextChannel = UNASSIGNED_SYNTH_CHANNEL;
    pVoice->regionIndex = pVoiceMgr->midibnNextRegion[voiceNum];   /* MIDIBN local modification (19): was pVoice->nextRegionIndex */

    /* save the flags, pfStartVoice() will clear them */
    flags = pVoice->voiceFlags;

    /* keep track of the note-start related workload */
    pVoiceMgr->workload += WORKLOAD_AMOUNT_START_NOTE;

    /* setup the voice parameters */
    pVoice->voiceState = eVoiceStateStart;
    pVoice->age = 0;   /* MIDIBN local modification: the new note has played no block yet */

    /*lint -e{522} return not used at this time */
    GetSynthPtr(voiceNum)->pfStartVoice(pVoiceMgr, pNextSynth, &pVoiceMgr->voices[voiceNum], GetAdjustedVoiceNum(voiceNum), pVoice->regionIndex);

    /* did the new note already receive a MIDI note-off request? */
    if (flags & VOICE_FLAG_DEFER_MIDI_NOTE_OFF)
    {
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMRetargetVoice: stolen note note-off request deferred\n"); */ }
#endif
        pVoice->voiceFlags |= VOICE_FLAG_DEFER_MIDI_NOTE_OFF;
        pVoice->voiceFlags |= (EAS_U8) (flags & VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL);   /* MIDIBN local modification */
        pNextSynth->synthFlags |= SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING;
    }

    /* MIDIBN local modification (21): a stolen voice taken for an SFZ release trigger keeps that mark in its new note */
    pVoice->voiceFlags |= (EAS_U8) (flags & VOICE_FLAG_MIDIBN_RELEASE_TRIGGER);

    return EAS_TRUE;
}

/*----------------------------------------------------------------------------
 * VMCheckKeyGroup()
 *----------------------------------------------------------------------------
 * If the note that we've been asked to start is in the same key group as
 * any currently playing notes, then we must shut down the currently playing
 * note in the same key group
 *----------------------------------------------------------------------------
*/
/* MIDIBN local modification: a sound of several layers (a stereo hi-hat: a left and a right region at the same key) in a key
 * group ended its own first layers when the last one started, so only one side went on. The group now ends the notes before, not the
 * layers of the note that is starting. Steal rule 1 "Sonivox original" keeps
 * the original way. The built-in bank has one region per note and never meets this. */
#define MIDIBN_OF_THIS_NOTE(v) ((int) (pVoiceMgr->midibnStart[v] - pVoiceMgr->midibnNoteStart) >= 0)
void VMCheckKeyGroup (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U16 keyGroup, EAS_U8 channel)
{
    const S_REGION *pRegion;
    EAS_INT voiceNum;

    /* increment frame workload */
    pVoiceMgr->workload += WORKLOAD_AMOUNT_KEY_GROUP;

    /* need to check all voices in case this is a layered sound */
    channel = VSynthToChannel(pSynth, channel);
    for (voiceNum = 0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)
    {
        if (pVoiceMgr->midibnStealRule != 1 && MIDIBN_OF_THIS_NOTE(voiceNum) && pVoiceMgr->voices[voiceNum].voiceState != eVoiceStateFree)
            continue;
        if (pVoiceMgr->voices[voiceNum].voiceState != eVoiceStateStolen)
        {
            /* voice must be on the same channel */
            if (channel == pVoiceMgr->voices[voiceNum].channel)
            {
                /* check key group */
                pRegion = GetRegionPtr(pSynth, pVoiceMgr->voices[voiceNum].regionIndex);
                if (keyGroup == (pRegion->keyGroupAndFlags & 0x0f00))
                {
#ifdef _DEBUG_VM
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMCheckKeyGroup: voice %d matches key group %d\n", voiceNum, keyGroup >> 8); */ }
#endif

                    /* if this voice was just started, set it to mute on the next buffer */
                    if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                        pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_DEFER_MUTE;

                    /* mute immediately */
                    else
                        VMMuteVoice(pVoiceMgr, voiceNum);
                }
            }
        }

        /* for stolen voice, check new values */
        else
        {
            /* voice must be on the same channel */
            if (channel == pVoiceMgr->voices[voiceNum].nextChannel)
            {
                /* check key group */
                pRegion = GetRegionPtr(pSynth, pVoiceMgr->midibnNextRegion[voiceNum]);   /* MIDIBN local modification (19) */
                if (keyGroup == (pRegion->keyGroupAndFlags & 0x0f00))
                {
#ifdef _DEBUG_VM
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMCheckKeyGroup: voice %d matches key group %d\n", voiceNum, keyGroup >> 8); */ }
#endif

                    /* if this voice was just started, set it to mute on the next buffer */
                    if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                        pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_DEFER_MUTE;

                    /* mute immediately */
                    else
                        VMMuteVoice(pVoiceMgr, voiceNum);
                }
            }

        }
    }
}

/*----------------------------------------------------------------------------
 * VMCheckPolyphonyLimiting()
 *----------------------------------------------------------------------------
 * Purpose:
 * We only play at most 2 of the same note on a MIDI channel.
 * E.g., if we are asked to start note 36, and there are already two voices
 * that are playing note 36, then we must steal the voice playing
 * the oldest note 36 and use that stolen voice to play the new note 36.
 *
 * Inputs:
 * nChannel - synth channel that wants to start a new note
 * nKeyNumber - new note's midi note number
 * nNoteVelocity - new note's velocity
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * pbVoiceStealingRequired - flag: this routine sets true if we needed to
 *                                 steal a voice
 * *
 * Side Effects:
 * psSynthObject->m_sVoice[free voice num].m_nKeyNumber may be assigned
 * psSynthObject->m_sVoice[free voice num].m_nVelocity may be assigned
 *----------------------------------------------------------------------------
*/
/* MIDIBN local modification: pSpare returns the free voice the new note starts in at once, or -1 when it waits in the
 * replaced voice as in the original (no spare voice). A voice that is only fading out no longer counts, and a voice that itself replaced
 * another in this block counts but is not replaced, exactly as when it still waited there (so both sides of a stereo note stay).
 * none of this under steal rule 1 "Sonivox original": fading voices count and the note waits, as in the original. */
#define MIDIBN_REPLACED_ONE     0xFFFFFFFFu   /* in midibnNextRegion, meaningful until the voice has played its first block */
EAS_BOOL VMCheckPolyphonyLimiting (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity, EAS_U32 regionIndex, EAS_I32 lowVoice, EAS_I32 highVoice, EAS_INT *pSpare)
{
    EAS_INT voiceNum = 0;
    EAS_U16 voiceNode;
    EAS_INT oldestVoiceNum;
    EAS_INT numVoicesPlayingNote;
    EAS_U16 age;
    EAS_U16 oldestNoteAge;
    const EAS_BOOL original = (pVoiceMgr->midibnStealRule == 1);   /* MIDIBN local modification */

    *pSpare = -1;
    pVoiceMgr->workload += WORKLOAD_AMOUNT_POLY_LIMIT;

    numVoicesPlayingNote = 0;
    oldestVoiceNum = MAX_SYNTH_VOICES;
    oldestNoteAge = 0;
    channel = VSynthToChannel(pSynth, channel);

    /* examine each voice on this channel playing this note.
     * MIDIBN local modification: only the voices on the list of this (channel, key) are visited (they are exactly the voices the
     * original scan matched, in the same ascending order), not every voice from lowVoice to highVoice. */
    for (voiceNode = pVoiceMgr->midibnKeyHead[VMKeyOf(channel, note)]; voiceNode != 0; voiceNode = pVoiceMgr->midibnKeyNext[voiceNum])
    {
        voiceNum = (EAS_INT) (voiceNode - 1);
        if (voiceNum < lowVoice || voiceNum > highVoice)
            continue;

        /* MIDIBN local modification: a voice that is only fading out has made way already */
        if (!original && pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateMuting)
            continue;

        /* check stolen notes separately */
        if (pVoiceMgr->voices[voiceNum].voiceState != eVoiceStateStolen)
        {

            /* same channel and note ? */
            if ((channel == pVoiceMgr->voices[voiceNum].channel) && (note == pVoiceMgr->voices[voiceNum].note))
            {
                numVoicesPlayingNote++;
                if (!original && (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                    && pVoiceMgr->midibnNextRegion[voiceNum] == MIDIBN_REPLACED_ONE)   /* MIDIBN local modification */
                    continue;
                age = pVoiceMgr->age - pVoiceMgr->midibnAge[voiceNum];

                /* is this the oldest voice for this note? */
                if (age >= oldestNoteAge)
                {
                    oldestNoteAge = age;
                    oldestVoiceNum = voiceNum;
                }
            }
        }

        /* handle stolen voices */
        else
        {
            /* same channel and note ? */
            if ((channel == pVoiceMgr->voices[voiceNum].nextChannel) && (note == pVoiceMgr->voices[voiceNum].nextNote))
            {
                numVoicesPlayingNote++;
            }
        }
    }

    /* check to see if we exceeded poly limit */
    /* MIDIBN local modification: the limit is the voice manager's midibnSameKeyLimit (2 unless the player changed it); 0 = no limit */
    if (pVoiceMgr->midibnSameKeyLimit == 0 || numVoicesPlayingNote < pVoiceMgr->midibnSameKeyLimit)
        return EAS_FALSE;

    /* make sure we have a voice to steal */
    if (oldestVoiceNum != MAX_SYNTH_VOICES)
    {
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMCheckPolyphonyLimiting: voice %d has the oldest note\n", oldestVoiceNum); */ }
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "VMCheckPolyphonyLimiting: polyphony limiting requires shutting down note %d \n", pVoiceMgr->voices[oldestVoiceNum].note); */ }
#endif
        if (!original)
            *pSpare = MIDIBNSwapIn(pVoiceMgr, pSynth, oldestVoiceNum);   /* MIDIBN local modification */
        if (*pSpare < 0)
            VMStolenVoice(pVoiceMgr, pSynth, oldestVoiceNum, channel, note, velocity, regionIndex);
        return EAS_TRUE;
    }

#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_WARNING, "VMCheckPolyphonyLimiting: No oldest voice to steal\n"); */ }
#endif
    return EAS_FALSE;
}

/*----------------------------------------------------------------------------
 * VMStartVoice()
 *----------------------------------------------------------------------------
 * Starts a voice given a region index
 *----------------------------------------------------------------------------
*/
void VMStartVoice (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity, EAS_U32 regionIndex)
{
    const S_REGION *pRegion;
    S_SYNTH_CHANNEL *pChannel;
    EAS_INT voiceNum;
    EAS_INT maxSynthPoly;
    EAS_I32 lowVoice, highVoice;
    EAS_U16 keyGroup;
    int room = MIDIBN_ROOM_NO;   /* MIDIBN local modification */
    int replacedOne = 0;   /* MIDIBN local modification */

    pChannel = &pSynth->channels[channel];
    pRegion = GetRegionPtr(pSynth, regionIndex);

    /* select correct synth */
#if defined(_SECONDARY_SYNTH) || defined(EAS_SPLIT_WT_SYNTH)
    {
#ifdef EAS_SPLIT_WT_SYNTH
        if ((pRegion->keyGroupAndFlags & REGION_FLAG_OFF_CHIP) == 0)
#else
        if ((regionIndex & FLAG_RGN_IDX_FM_SYNTH) == 0)
#endif
        {
            lowVoice = 0;
            highVoice = NUM_PRIMARY_VOICES - 1;
        }
        else
        {
            lowVoice = NUM_PRIMARY_VOICES;
            highVoice = MAX_SYNTH_VOICES - 1;
        }
    }
#else
    lowVoice = 0;
    /* MIDIBN local modification: scan only up to the first voice that has never been in use (voiceEnd; it is free, so a free
     * voice is always found when there is one), not the whole build maximum */
    highVoice = (VM_VOICE_END(pVoiceMgr) < MAX_SYNTH_VOICES) ? VM_VOICE_END(pVoiceMgr) : MAX_SYNTH_VOICES - 1;
    /* MIDIBN local modification: the scans below look at voice highVoice (free, the first never in use); when that is
     * past the per-voice tables, they grow first (doubling), so the scans and their result are exactly those of the full tables.
     * Only if memory runs out does the scan stop at the last voice the tables hold (then a voice is cut instead). */
    if (highVoice >= pVoiceMgr->midibnVoiceCap)
    {
        if (VMReserveVoices(pVoiceMgr, 2 * pVoiceMgr->midibnVoiceCap) == EAS_SUCCESS)
            pVoiceMgr->midibnVoiceGrows++;
        if (highVoice >= pVoiceMgr->midibnVoiceCap)
            highVoice = pVoiceMgr->midibnVoiceCap - 1;
    }
#endif

    /* keep track of the note-start related workload */
    pVoiceMgr->workload+= WORKLOAD_AMOUNT_START_NOTE;

    /* other voices in pool, check for key group and poly limiting */
    if (pSynth->poolCount[pChannel->pool] != 0)
    {

        /* check for key group exclusivity */
        keyGroup = pRegion->keyGroupAndFlags & 0x0f00;
        if (keyGroup!= 0)
            VMCheckKeyGroup(pVoiceMgr, pSynth, keyGroup, channel);

        /* check polyphony limit and steal a voice if necessary */
        if ((pRegion->keyGroupAndFlags & REGION_FLAG_NON_SELF_EXCLUSIVE) == 0)
        {
            if (VMCheckPolyphonyLimiting(pVoiceMgr, pSynth, channel, note, velocity, regionIndex, lowVoice, highVoice, &voiceNum) == EAS_TRUE)
            {
                if (voiceNum < 0)
                    return;
                room = MIDIBN_ROOM_READY;   /* MIDIBN local modification: starts below, in this block */
                replacedOne = 1;
            }
        }
    }

    /* check max poly allocation */
    if ((pSynth->maxPolyphony == 0) || (pVoiceMgr->maxPolyphony < pSynth->maxPolyphony))
        maxSynthPoly = pVoiceMgr->maxPolyphony;
    else
        maxSynthPoly = pSynth->maxPolyphony;

    /* MIDIBN local modification: every voice busy under rule 0 "Least audible": the quietest voice is cut and a spare
     * voice is found for the new note, which then starts below as with a free voice, in this block; or the new note is refused */
    if (room == MIDIBN_ROOM_NO && pVoiceMgr->midibnStealRule == 0 &&
        (pVoiceMgr->activeVoices >= pVoiceMgr->maxPolyphony || pSynth->numActiveVoices >= maxSynthPoly))
    {
        if (pVoiceMgr->midibnBehind && pVoiceMgr->midibnScoreValid && pVoiceMgr->midibnSounding >= maxSynthPoly &&   /* */
            ((EAS_INT) pVoiceMgr->midibnBehindCuts >= (maxSynthPoly > 64 ? maxSynthPoly / 4 : 16) || pVoiceMgr->midibnBehindCuts > MIDIBN_CUT_LOOKS / (unsigned int) pVoiceMgr->voiceEnd))
            room = MIDIBN_ROOM_REFUSED;
        else
        {
            const EAS_U32 stolen = pVoiceMgr->midibnStolen;
            room = MIDIBNMakeRoom(pVoiceMgr, pSynth, channel, note, velocity, maxSynthPoly, &voiceNum);
            if (pVoiceMgr->midibnStolen != stolen || room == MIDIBN_ROOM_STEAL)
                pVoiceMgr->midibnBehindCuts++;
        }
        if (room == MIDIBN_ROOM_REFUSED)
        {
            pVoiceMgr->midibnNotesDropped++;
            return;
        }
        if (room == MIDIBN_ROOM_STEAL)   /* no spare voice, or the voice to cut still waits to start a note: start late, as rules 1 to 3 */
        {
            pVoiceMgr->midibnStolen++;
            VMStolenVoice(pVoiceMgr, pSynth, voiceNum, channel, note, velocity, regionIndex);
            pVoiceMgr->midibnLastVoice = voiceNum;
            return;
        }
    }

    /* any free voices? */
    if (room == MIDIBN_ROOM_READY || (
        (pVoiceMgr->activeVoices < pVoiceMgr->maxPolyphony) &&
        (pSynth->numActiveVoices < maxSynthPoly) &&
        (EAS_SUCCESS == VMFindAvailableVoice(pVoiceMgr, &voiceNum, lowVoice, highVoice))))
    {
        S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[voiceNum];

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "VMStartVoice: Synth=%d\n", pSynth->vSynthNum); */ }
#endif

        /* bump voice counts */
        pVoiceMgr->activeVoices++;
        pSynth->numActiveVoices++;

#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStartVoice: voice %d assigned to channel %d note %d velocity %d\n",
            voiceNum, channel, note, velocity); */ }
#endif

        /* save parameters */
        pVoiceMgr->voices[voiceNum].channel = VSynthToChannel(pSynth, channel);
        pVoiceMgr->voices[voiceNum].note = note;
        pVoiceMgr->voices[voiceNum].velocity = velocity;

        /* establish note age for voice stealing */
        pVoiceMgr->midibnAge[voiceNum] = pVoiceMgr->age++;   /* MIDIBN local modification (was voices[voiceNum].age) */
        pVoiceMgr->midibnStart[voiceNum] = pVoiceMgr->midibnStartCount++;   /* MIDIBN local modification: start order */
        pVoiceMgr->voices[voiceNum].age = 0;   /* MIDIBN local modification: blocks played by the new note */
        MIDIBNQueuePush(pVoiceMgr, voiceNum);   /* MIDIBN local modification */

        /* MIDIBN local modification: the voice joins the key list of its channel and note */
        VMKeyLink(pVoiceMgr, voiceNum, pVoiceMgr->voices[voiceNum].channel, note);

        /* MIDIBN local modification: keep voiceEnd above every voice in use */
        if (voiceNum >= pVoiceMgr->voiceEnd)
            pVoiceMgr->voiceEnd = voiceNum + 1;

        /* setup the synthesis parameters */
        pVoiceMgr->voices[voiceNum].voiceState = eVoiceStateStart;
        pVoiceMgr->midibnNextRegion[voiceNum] = replacedOne ? MIDIBN_REPLACED_ONE : 0;   /* MIDIBN local modification */

        /* increment voice pool count */
        IncVoicePoolCount(pVoiceMgr, pVoice);

        /* start voice on correct synth */
        /*lint -e{522} return not used at this time */
        GetSynthPtr(voiceNum)->pfStartVoice(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], GetAdjustedVoiceNum(voiceNum), regionIndex);
        pVoiceMgr->midibnLastVoice = voiceNum;   /* MIDIBN local modification (21) */
        if (pVoiceMgr->midibnScoreValid)   /* MIDIBN local modification */
            MIDIBNScoreAdd(pVoiceMgr, pSynth, voiceNum);
        return;
    }

    /* no free voices, we have to steal one using appropriate algorithm */
    pVoiceMgr->midibnNewVelocity = velocity;   /* MIDIBN local modification: read by VMStealVoice's note refusal */
    if (VMStealVoice(pVoiceMgr, pSynth, &voiceNum, channel, note, lowVoice, highVoice) == EAS_SUCCESS)
    {
        pVoiceMgr->midibnStolen++;   /* MIDIBN local modification (live counter) */
        VMStolenVoice(pVoiceMgr, pSynth, voiceNum, channel, note, velocity, regionIndex);
        pVoiceMgr->midibnLastVoice = voiceNum;   /* MIDIBN local modification (21) */
    }
    else
        pVoiceMgr->midibnNotesDropped++;   /* MIDIBN local modification (live counter) */

#ifdef _DEBUG_VM
    else
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStartVoice: Could not steal a voice for channel %d note %d velocity %d\n",
            channel, note, velocity); */ }
    }
#endif

    return;
}

/*----------------------------------------------------------------------------
 * VMStartNote()
 *----------------------------------------------------------------------------
 * Purpose:
 * Update the synth's state to play the requested note on the requested
 * channel if possible.
 *
 * Inputs:
 * nChannel - the channel to start a note on
 * nKeyNumber - the key number to start a note for
 * nNoteVelocity - the key velocity from this note
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * Side Effects:
 * psSynthObject->m_nNumActiveVoices may be incremented
 * psSynthObject->m_sVoice[free voice num].m_nSynthChannel may be assigned
 * psSynthObject->m_sVoice[free voice num].m_nKeyNumber is assigned
 * psSynthObject->m_sVoice[free voice num].m_nVelocity is assigned
 *----------------------------------------------------------------------------
*/
/* MIDIBN local modification (20): SFZ round robin and random selection for one region whose key and velocity ranges match
   (sfizz's reading: the region's own counter, advanced at every such note that reaches it; one random number per note event,
   0-65534, drawn at the first region that needs it, *pRand < 0 = not drawn yet). Returns whether the region plays. */
static EAS_BOOL MIDIBNSelect (S_VOICE_MGR *pVoiceMgr, S_DLS_REGION *pSel, EAS_I32 *pRand)
{
    EAS_BOOL play = EAS_TRUE;
    if (pSel->midibnSeqLength > 1)
    {
        play = (EAS_BOOL) (pSel->midibnSeqCounter + 1 == pSel->midibnSeqPosition);
        if (++pSel->midibnSeqCounter >= pSel->midibnSeqLength)
            pSel->midibnSeqCounter = 0;
    }
    if ((pSel->midibnRandLow != 0) || (pSel->midibnRandHigh != 0xffff))
    {
        if (*pRand < 0)
        {
            pVoiceMgr->midibnRandSeed = pVoiceMgr->midibnRandSeed * 1103515245u + 12345u;
            *pRand = (EAS_I32) (((pVoiceMgr->midibnRandSeed >> 8) & 0xffffffu) % 0xffffu);
        }
        if ((*pRand < (EAS_I32) pSel->midibnRandLow) || (*pRand >= (EAS_I32) pSel->midibnRandHigh))
            play = EAS_FALSE;
    }
    return play;
}

/* MIDIBN local modification (21): SFZ release triggers. Called at a note-off (pedalUp false) after the key's own voices were
   released, and when the sustain pedal goes up (pedalUp true) for each key whose note-off came while it was down. Starts the
   current program's release regions that match the key and the note-on's velocity: trigger=release_key at the note-off itself,
   trigger=release at the note-off when the pedal is up, else when it goes up (sfizz's reading). A key with no note-on recorded
   starts nothing. A non-looped release sound plays to its end; a looped one gets its note-off after its first frame (it has no
   key to be held by). Either way later note-offs and the pedal leave it alone (VOICE_FLAG_MIDIBN_RELEASE_TRIGGER). rt_decay is
   left out (the converter counts it as ignored). */
static void MIDIBNReleaseTrigger (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_BOOL pedalUp)
{
    S_SYNTH_CHANNEL *pChannel = &pSynth->channels[channel];
    EAS_U8 *pVel = &pSynth->midibnNoteVel[((EAS_INT) channel << 7) | (note & 0x7f)];
    EAS_U8 velocity = (EAS_U8) (*pVel & 0x7f);
    EAS_U32 regionIndex = pChannel->regionIndex;
    EAS_U8 want;
    EAS_I16 adjustedNote;
    EAS_I32 midibnRand = -1;

    if (velocity == 0)
        return;
    if (pedalUp)
    {
        if ((*pVel & 0x80) == 0)
            return;
        want = MIDIBN_RGN_RELEASE;
        *pVel = 0;
    }
    else
    {
        if (*pVel & 0x80)
            return;   /* this key's note-off already came (a second note-off) */
        want = MIDIBN_RGN_RELEASE_KEY;
        if (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
            *pVel |= 0x80;
        else
        {
            want |= MIDIBN_RGN_RELEASE;
            *pVel = 0;
        }
    }
    if (((regionIndex & FLAG_RGN_IDX_DLS_SYNTH) == 0) || (pSynth->pDLS == NULL))
        return;

    pVoiceMgr->midibnNoteStart = pVoiceMgr->midibnStartCount;   /* */

    /* the same transposition as VMStartNote */
    adjustedNote = note;
    if (pChannel->channelFlags & CHANNEL_FLAG_RHYTHM_CHANNEL)
        adjustedNote += pChannel->coarsePitch;
    else
        adjustedNote += pChannel->coarsePitch + pSynth->globalTranspose;
    if (adjustedNote < 0)
        adjustedNote = 0;
    else if (adjustedNote > 127)
        adjustedNote = 127;

    for (;;)
    {
        /*lint -e{740,826} cast OK, we know this is actually a DLS region */
        S_DLS_REGION *pDLSRegion = (S_DLS_REGION*) GetRegionPtr(pSynth, regionIndex);
        if ((pDLSRegion->midibnFlags & want) &&
            (adjustedNote >= pDLSRegion->wtRegion.region.rangeLow) && (adjustedNote <= pDLSRegion->wtRegion.region.rangeHigh) &&
            (velocity >= pDLSRegion->velLow) && (velocity <= pDLSRegion->velHigh) &&
            (((pDLSRegion->midibnFlags & MIDIBN_RGN_SELECT) == 0) || MIDIBNSelect(pVoiceMgr, pDLSRegion, &midibnRand)))
        {
            pVoiceMgr->midibnLastVoice = -1;
            VMStartVoice(pVoiceMgr, pSynth, channel, note, velocity, regionIndex);
            if (pVoiceMgr->midibnLastVoice >= 0)
            {
                S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[pVoiceMgr->midibnLastVoice];
                pVoice->voiceFlags |= VOICE_FLAG_MIDIBN_RELEASE_TRIGGER;
                if (pDLSRegion->wtRegion.region.keyGroupAndFlags & REGION_FLAG_IS_LOOPED)
                {
                    /* as VMStopNote does for a voice that has not synthesized yet, or for a stolen one */
                    pVoice->voiceFlags |= VOICE_FLAG_DEFER_MIDI_NOTE_OFF;
                    if (pVoice->voiceState == eVoiceStateStolen)
                        pVoice->voiceFlags &= ~VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;
                    else
                        pSynth->synthFlags |= SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING;
                }
            }
        }
        if (pDLSRegion->wtRegion.region.keyGroupAndFlags & REGION_FLAG_LAST_REGION)
            break;
        regionIndex++;
    }
}

/* MIDIBN local modification (21): the sustain pedal went up (or controllers were reset): trigger=release regions of the keys
   whose note-off came while it was down */
static void MIDIBNPedalUpReleases (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel)
{
    EAS_INT note;
    if ((pSynth->pDLS == NULL) || !pSynth->pDLS->midibnHasRelease)
        return;
    for (note = 0; note < 128; note++)
        if (pSynth->midibnNoteVel[((EAS_INT) channel << 7) | note] & 0x80)
            MIDIBNReleaseTrigger(pVoiceMgr, pSynth, channel, (EAS_U8) note, EAS_TRUE);
}

void VMStartNote (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_U32 regionIndex;
    EAS_I16 adjustedNote;

    /* bump note count */
    pSynth->totalNoteCount++;

    pChannel = &pSynth->channels[channel];

    /* check channel mute */
    if (pChannel->channelFlags & CHANNEL_FLAG_MUTE)
        return;

#ifdef EXTERNAL_AUDIO
    /* pass event to external audio when requested */
    if ((pChannel->channelFlags & CHANNEL_FLAG_EXTERNAL_AUDIO) && (pSynth->cbEventFunc != NULL))
    {
        S_EXT_AUDIO_EVENT event;
        event.channel = channel;
        event.note = note;
        event.velocity = velocity;
        event.noteOn = EAS_TRUE;
        if (pSynth->cbEventFunc(pSynth->pExtAudioInstData, &event))
            return;
    }
#endif

    pVoiceMgr->midibnNoteStart = pVoiceMgr->midibnStartCount;   /* MIDIBN local modification */

    /* start search at first region */
    regionIndex = pChannel->regionIndex;

    /* handle transposition */
    adjustedNote = note;
    if (pChannel->channelFlags & CHANNEL_FLAG_RHYTHM_CHANNEL)
        adjustedNote += pChannel->coarsePitch;
    else
        adjustedNote += pChannel->coarsePitch + pSynth->globalTranspose;

    /* limit adjusted key number so it does not wraparound, over/underflow */
    if (adjustedNote < 0)
    {
        adjustedNote = 0;
    }
    else if (adjustedNote > 127)
    {
        adjustedNote = 127;
    }

#if defined(DLS_SYNTHESIZER)
    if (regionIndex & FLAG_RGN_IDX_DLS_SYNTH)
    {
        /* MIDIBN local modification (20): one random number per note-on (0-65534), drawn at the first region that needs it */
        EAS_I32 midibnRand = -1;

        /* MIDIBN local modification (21): the note-on velocity for this key's SFZ release triggers (a new note-on of a key
           waiting for the pedal replaces the waiting one) */
        pSynth->midibnNoteVel[((EAS_INT) channel << 7) | (note & 0x7f)] = (EAS_U8) (velocity & 0x7f);

        /* DLS voice */
        for (;;)
        {
            /*lint -e{740,826} cast OK, we know this is actually a DLS region */
            const S_DLS_REGION *pDLSRegion = (S_DLS_REGION*) GetRegionPtr(pSynth, regionIndex);

            /* check key against this region's key and velocity range */
            if (((adjustedNote >= pDLSRegion->wtRegion.region.rangeLow) && (adjustedNote <= pDLSRegion->wtRegion.region.rangeHigh)) &&
                ((velocity >= pDLSRegion->velLow) && (velocity <= pDLSRegion->velHigh)))
            {
                /* MIDIBN local modification (20): SFZ round robin and random selection (MIDIBNSelect); (21): release-trigger
                   regions never play at note-on (MIDIBNReleaseTrigger plays them) */
                EAS_BOOL play = EAS_TRUE;
                if (pDLSRegion->midibnFlags & MIDIBN_RGN_RELEASE_ANY)
                    play = EAS_FALSE;
                else if (pDLSRegion->midibnFlags & MIDIBN_RGN_SELECT)
                    play = MIDIBNSelect(pVoiceMgr, (S_DLS_REGION*) pDLSRegion, &midibnRand);
                if (play)
                    VMStartVoice(pVoiceMgr, pSynth, channel, note, velocity, regionIndex);
            }

            /* last region in program? */
            if (pDLSRegion->wtRegion.region.keyGroupAndFlags & REGION_FLAG_LAST_REGION)
                break;

            /* advance to next region */
            regionIndex++;
        }
    }
    else
#endif

    /* braces here for #if clause */
    {
        /* EAS voice */
        for (;;)
        {
            const S_REGION *pRegion = GetRegionPtr(pSynth, regionIndex);

            /* check key against this region's keyrange */
            if ((adjustedNote >= pRegion->rangeLow) && (adjustedNote <= pRegion->rangeHigh))
            {
                VMStartVoice(pVoiceMgr, pSynth, channel, note, velocity, regionIndex);
                break;
            }

            /* last region in program? */
            if (pRegion->keyGroupAndFlags & REGION_FLAG_LAST_REGION)
                break;

            /* advance to next region */
            regionIndex++;
        }
    }
}

/*----------------------------------------------------------------------------
 * VMStopNote()
 *----------------------------------------------------------------------------
 * Purpose:
 * Update the synth's state to end the requested note on the requested
 * channel.
 *
 * Inputs:
 * nChannel - the channel to stop a note on
 * nKeyNumber - the key number for this note off
 * nNoteVelocity - the note-off velocity
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * Side Effects:
 * psSynthObject->m_sVoice[free voice num].m_nSynthChannel may be assigned
 * psSynthObject->m_sVoice[free voice num].m_nKeyNumber is assigned
 * psSynthObject->m_sVoice[free voice num].m_nVelocity is assigned
 *----------------------------------------------------------------------------
*/
/*lint -esym(715, velocity) reserved for future use */
void VMStopNote (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_INT voiceNum;
    EAS_U16 voiceNode;
    EAS_U8 localChannel;

    pChannel = &(pSynth->channels[channel]);

#ifdef EXTERNAL_AUDIO
    if ((pChannel->channelFlags & CHANNEL_FLAG_EXTERNAL_AUDIO) && (pSynth->cbEventFunc != NULL))
    {
        S_EXT_AUDIO_EVENT event;
        event.channel = channel;
        event.note = note;
        event.velocity = velocity;
        event.noteOn = EAS_FALSE;
        if (pSynth->cbEventFunc(pSynth->pExtAudioInstData, &event))
            return;
    }
#endif

    /* keep track of the note-start workload */
    pVoiceMgr->workload += WORKLOAD_AMOUNT_STOP_NOTE;

    localChannel = channel;   /* MIDIBN local modification (21) */
    channel = VSynthToChannel(pSynth, channel);

    /* MIDIBN local modification: visit the voices of this (channel, key) only (the voices the original scan over every voice
     * matched, in the same ascending order) */
    voiceNode = pVoiceMgr->midibnKeyHead[VMKeyOf(channel, note)];
    while (voiceNode != 0)
    {
        voiceNum = (EAS_INT) (voiceNode - 1);
        voiceNode = pVoiceMgr->midibnKeyNext[voiceNum];

        /* stolen notes are handled separately */
        if (eVoiceStateStolen != pVoiceMgr->voices[voiceNum].voiceState)
        {

            /* channel and key number must match */
            if ((channel == pVoiceMgr->voices[voiceNum].channel) && (note == pVoiceMgr->voices[voiceNum].note))
            {
#ifdef _DEBUG_VM
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStopNote: voice %d channel %d note %d\n",
                    voiceNum, channel, note); */ }
#endif

                /* MIDIBN local modification (21): an SFZ release-trigger sound is not ended by note-offs */
                if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_MIDIBN_RELEASE_TRIGGER)
                    continue;

                /* if sustain pedal is down, set deferred note-off flag */
                if (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
                {
                    pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_SUSTAIN_PEDAL_DEFER_NOTE_OFF;
                    continue;
                }

                /* if this note just started, wait before we stop it */
                if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                {
#ifdef _DEBUG_VM
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "\tDeferred: Not started yet\n"); */ }
#endif
                    pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_DEFER_MIDI_NOTE_OFF;
                    pSynth->synthFlags |= SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING;
                }

                /* release voice */
                else
                    VMReleaseVoice(pVoiceMgr, pSynth, voiceNum);

            }
        }

        /* process stolen notes, new channel and key number must match */
        else if ((channel == pVoiceMgr->voices[voiceNum].nextChannel) && (note == pVoiceMgr->voices[voiceNum].nextNote))
        {

#ifdef _DEBUG_VM
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStopNote: voice %d channel %d note %d\n\tDeferred: Stolen voice\n",
                voiceNum, channel, note); */ }
#endif
            pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_DEFER_MIDI_NOTE_OFF;

            /* MIDIBN local modification (prompt 019): remember whether the pedal was down at this note-off, so that
             * VMDeferredStopNote holds the note for the pedal only then (see there) */
            if (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
                pVoiceMgr->voices[voiceNum].voiceFlags |= VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;
            else
                pVoiceMgr->voices[voiceNum].voiceFlags &= ~VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL;
        }
    }

    /* MIDIBN local modification (21): SFZ release triggers, after this key's own voices were released (so the loop above
       does not end them); only collections that have such regions */
    if ((pSynth->pDLS != NULL) && pSynth->pDLS->midibnHasRelease)
        MIDIBNReleaseTrigger(pVoiceMgr, pSynth, localChannel, note, EAS_FALSE);
}

/*----------------------------------------------------------------------------
 * VMFindAvailableVoice()
 *----------------------------------------------------------------------------
 * Purpose:
 * Find an available voice and return the voice number if available.
 *
 * Inputs:
 * pnVoiceNumber - really an output, returns the voice number found
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * success - if there is an available voice
 * failure - otherwise
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMFindAvailableVoice (S_VOICE_MGR *pVoiceMgr, EAS_INT *pVoiceNumber, EAS_I32 lowVoice, EAS_I32 highVoice)
{
    EAS_INT voiceNum;

    /* Check each voice to see if it has been assigned to a synth channel */
    for (voiceNum = lowVoice; voiceNum <= highVoice; voiceNum++)
    {
        /* check if this voice has been assigned to a synth channel */
        if ( pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateFree)
        {
            *pVoiceNumber = voiceNum;       /* this voice is available */
            return EAS_SUCCESS;
        }
    }

    /* if we reach here, we have not found a free voice */
    *pVoiceNumber = UNASSIGNED_SYNTH_VOICE;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMFindAvailableVoice: error, could not find an available voice\n"); */ }
#endif
    return EAS_FAILURE;
}

/* MIDIBN local modification (project decision): the cheaper rule for choosing the voice
 * to cut, used only while every voice is busy and the host says the synth is behind (S_VOICE_MGR.midibnBehind, see eas_synth.h):
 * the voice that started longest ago among the released ones (else the longest-held one), taken from a queue of note starts in
 * start order, instead of comparing all voices (which can be 65,535 of them). In every other case the choice is Sonivox's own and
 * the sound is unchanged. */
static void MIDIBNQueueCompact (S_VOICE_MGR *pVoiceMgr)
{
    unsigned int i, n = 0;
    for (i = pVoiceMgr->midibnQHead; i < pVoiceMgr->midibnQTail; i++)
    {
        const unsigned int v = pVoiceMgr->midibnQ[i].voice;
        if (pVoiceMgr->voices[v].voiceState != eVoiceStateFree && pVoiceMgr->midibnStart[v] == pVoiceMgr->midibnQ[i].start)
            pVoiceMgr->midibnQ[n++] = pVoiceMgr->midibnQ[i];
    }
    pVoiceMgr->midibnQHead = 0;
    pVoiceMgr->midibnQTail = n;
}

static void MIDIBNQueuePush (S_VOICE_MGR *pVoiceMgr, EAS_INT voiceNum)
{
    if (pVoiceMgr->midibnQTail == 2u * (unsigned int) pVoiceMgr->midibnVoiceCap)   /* was 2 * MAX_SYNTH_VOICES */
        MIDIBNQueueCompact(pVoiceMgr);   /* leaves at most one live entry per voice in use (fewer than midibnVoiceCap) */
    pVoiceMgr->midibnQ[pVoiceMgr->midibnQTail].voice = (unsigned int) voiceNum;
    pVoiceMgr->midibnQ[pVoiceMgr->midibnQTail].start = pVoiceMgr->midibnStart[voiceNum];
    pVoiceMgr->midibnQTail++;
}

/* returns MAX_SYNTH_VOICES if the queue has no usable voice (the normal comparison then runs) */
static EAS_INT MIDIBNQueueSteal (S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth, EAS_I32 lowVoice, EAS_I32 highVoice)
{
    EAS_INT firstHeld = MAX_SYNTH_VOICES;
    /* more voices in use than the limit allows (it was lowered, or the notes before were started by MIDIBNMakeRoom, which
     * leaves the voices it cut ending for a block): an ending voice is left to end. Taken over by the new note, as before, it stayed in
     * use, and in a dense passage twice as many voices as the limit went on sounding. */
    const EAS_INT over = pSynth->maxPolyphony != 0 && pSynth->numActiveVoices > pSynth->maxPolyphony;
    while (pVoiceMgr->midibnQHead < pVoiceMgr->midibnQTail)
    {
        const unsigned int ev = pVoiceMgr->midibnQ[pVoiceMgr->midibnQHead].voice;
        const unsigned int es = pVoiceMgr->midibnQ[pVoiceMgr->midibnQHead].start;
        const EAS_U8 st = pVoiceMgr->voices[ev].voiceState;
        pVoiceMgr->midibnQHead++;
        if (st == eVoiceStateFree || pVoiceMgr->midibnStart[ev] != es
            || (EAS_I32) ev < lowVoice || (EAS_I32) ev > highVoice)
            continue;   /* stale entry: the voice ended or was restarted */
        if (over && st == eVoiceStateMuting)
            continue;
        if (st == eVoiceStateRelease || st == eVoiceStateMuting)
            return (EAS_INT) ev;
        /* held (or stolen and waiting): keep it, at the back */
        if ((EAS_INT) ev == firstHeld)
        {
            pVoiceMgr->midibnQHead--;   /* went round once: nothing released; cut the oldest held voice (it stays in the queue) */
            return firstHeld;
        }
        if (firstHeld == MAX_SYNTH_VOICES)
            firstHeld = (EAS_INT) ev;
        if (pVoiceMgr->midibnQTail == 2u * (unsigned int) pVoiceMgr->midibnVoiceCap)   /* was 2 * MAX_SYNTH_VOICES */
        {
            MIDIBNQueueCompact(pVoiceMgr);
            if (pVoiceMgr->midibnQTail == 2u * (unsigned int) pVoiceMgr->midibnVoiceCap)
                return firstHeld;
        }
        pVoiceMgr->midibnQ[pVoiceMgr->midibnQTail].voice = ev;
        pVoiceMgr->midibnQ[pVoiceMgr->midibnQTail].start = es;
        pVoiceMgr->midibnQTail++;
    }
    return firstHeld;
}

/* MIDIBN local modification (the user's 12-20: Sonivox's voice limit "sounds significantly worse than
 * BASSMIDI's"): the score of a sounding voice when every voice is busy and one must be cut for a new note; the highest score is cut.
 * Sonivox's own score ranked voices by a 16-bit start-order number that is reshuffled at every steal (VMUpdateAllNotesAge) and
 * restarts after 65,536 notes, with loudness counting only between notes of nearly equal number, and never looked at whether a note
 * was let go; it cut many notes a few hundredths of a second after they began and many loud ones (sf2/SVXVOICE.md).
 * The new score follows BASSMIDI's documented rule ("the voice with the lowest volume level will be killed, which will usually be one
 * that is already fading out"), in this order (bits 30-29, 28-21, 20-0 of one 31-bit number, so one comparison decides):
 *  1. the kind of voice: 3 = being silenced already (muting), 2 = let go and fading out (release), 1 = held, 0 = a note that has
 *     played fewer than MIDIBN_YOUNG_BLOCKS blocks (4 x 128 frames, 23 ms at 22,050 Hz), has not played yet, or waits in a stolen
 *     voice: taken only when nothing else is left, so a note is not cut right after it begins;
 *  2. quietness: 127 - gain / 256 (gain = the voice's current level, 0..32767; for a note that has not played yet, its velocity),
 *     plus MIDIBN_STEAL_MATCH when the voice plays the new note's own key on its channel (Sonivox's same-key preference, kept);
 *  3. how long ago it started: the number of notes started since (the 32-bit midibnStart), at most 2,097,151; the oldest wins.
 * Exact ties (two voices with the same count, which only happens past 2,097,151) go to the higher voice number, as before.
 * Nothing changes while a voice is free: the score is only used once every voice is busy. */
#define MIDIBN_YOUNG_BLOCKS     4
#define MIDIBN_STEAL_MATCH      64
#define MIDIBN_RANK_MAX         0x1FFFFFu
#define MIDIBN_Q_SHIFT          21
#define MIDIBN_CLS_SHIFT        29

/* MIDIBN local modification (an advanced setting that chooses the voice limiting/stealing mode, the new rule or the
 * original one): the per-engine steal rule
 * S_VOICE_MGR.midibnStealRule (eas_synth.h; 0 after VMInitialize; set by MIDIBN_SetStealRule in sonivox_midi_stream.c):
 *  0 "Least audible" (the default): since an earlier change not this score but loudness alone (MIDIBNLevel and what follows, below);
 *  1 "Sonivox original": Sonivox's own formula on the 16-bit note age, as before an earlier change (VMStealVoice and the ...Old scans);
 *  2 "Oldest note": voices already being silenced first, then the note that started longest ago; loudness and release do not count;
 *  3 "Quietest": voices already being silenced first, then the quietest, held or released alike (BASSMIDI's documented rule taken
 *    literally); a note that has just begun is still kept for last, as in rule 0.
 * Rules 2 and 3 share the score above with these weights: the kind of voice for a muting, released and held voice (a note that
 * has just begun is 0 in every rule) and the mask of the quietness (0 = not counted); the same-key preference stays in both.
 * Rows 0 and 1 are not used (rule 1 has Sonivox's formula). */
typedef struct { EAS_I32 mut, rel, held, qMask; } S_MIDIBN_STEAL_W;
static const S_MIDIBN_STEAL_W midibnStealW[4] = { { 3, 2, 1, 0x7F }, { 3, 2, 1, 0x7F }, { 1, 0, 0, 0 }, { 2, 1, 1, 0x7F } };

static EAS_I32 MIDIBNStealScore (const S_SYNTH_VOICE *pV, unsigned int rank, EAS_U8 channel, EAS_U8 note, const S_MIDIBN_STEAL_W *w)
{
    const EAS_U8 state = pV->voiceState;
    const EAS_BOOL stolen = (state == eVoiceStateStolen);
    const EAS_BOOL useVel = stolen || (pV->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET);
    const EAS_U8 ch = stolen ? pV->nextChannel : pV->channel;
    const EAS_U8 nt = stolen ? pV->nextNote : pV->note;
    EAS_I32 x, q, cls;

    if (useVel)
        x = pV->nextVelocity;
    else
        x = (pV->gain < 0 ? 0 : (EAS_I32) pV->gain) >> 8;
    q = (127 - x) & w->qMask;
    if (ch == channel && nt == note)
        q += MIDIBN_STEAL_MATCH;
    if (state == eVoiceStateMuting)
        cls = w->mut;
    else if (state == eVoiceStateRelease)
        cls = w->rel;
    else if (useVel || pV->age < MIDIBN_YOUNG_BLOCKS)
        cls = 0;
    else
        cls = w->held;
    if (rank > MIDIBN_RANK_MAX)
        rank = MIDIBN_RANK_MAX;
    return (cls << MIDIBN_CLS_SHIFT) | (q << MIDIBN_Q_SHIFT) | (EAS_I32) rank;
}

/* MIDIBN local modification (the user's): the level a note will start at, on the scale of S_SYNTH_VOICE.gain
 * (WT_UpdateGain: velocity squared times the channel's gain; the region's gain and the envelope are not known before the note starts,
 * so they count as full). */
static EAS_I32 MIDIBNExpectedLevel (EAS_U8 velocity, const S_SYNTH_CHANNEL *pChannel)
{
    EAS_I32 t = (EAS_I32) velocity << (NUM_EG1_FRAC_BITS - 7);
    t = MULT_EG1_EG1(t, t);
    return MULT_EG1_EG1(t, pChannel->staticGain);
}

/* MIDIBN local modification: the single-synth steal scan below on 4 (SSE2) or 8 (AVX2) voices at once. Same priority
 * formula, same ">=" rule: the highest-numbered voice of the highest priority wins, as in the scalar loop, so the same voice is chosen and
 * the audio is bit-identical. A voice record is 16 bytes (checked below); 4 records are loaded and transposed into the 4 dwords of each
 * voice: d1 = age (unused) | gain << 16 (MIDIBN local modification (19): was d0 = regionIndex | gain << 16; word 0 is now the 32-bit
 * regionIndex, which the scan does not read), d2 = state | flags << 8 | channel << 16 | note << 24, d3 = velocity | nextChannel << 8 |
 * nextNote << 16 | nextVelocity << 24. AVX2 is chosen at run time (CPUID + XGETBV); MIDIBN_SCALAR=1 in the environment forces the scalar
 * loop. Builds without SSE2 (the XP IA32 build, ARM) use the scalar loop only. */
#if defined(_MSC_VER) && (defined(_M_X64) || (defined(_M_IX86) && defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define MIDIBN_STEAL_SSE2 1
#define MIDIBN_STEAL_AVX2 1
#include <intrin.h>
#include <immintrin.h>
#elif defined(__SSE2__)
#define MIDIBN_STEAL_SSE2 1
#include <emmintrin.h>
#endif
#include <stdlib.h>

#ifdef MIDIBN_STEAL_SSE2
typedef char midibn_voice_record_is_16_bytes[(sizeof(S_SYNTH_VOICE) == 16) ? 1 : -1];
#define MIDIBN_PRI_BASE ((32768 >> (12 - NOTE_GAIN_STEAL_WEIGHT)) + 256)

static int midibnStealMode = -1;   /* 0 scalar, 1 SSE2, 2 AVX2; set at the first steal */
static int MIDIBNStealModeDetect (void)
{
    const char *s = getenv("MIDIBN_SCALAR");
    if (s && s[0] == '2')   /* a test aid: SSE2 even where AVX2 exists */
        return 1;
    if (s && s[0] == '1')
        return 0;
#ifdef MIDIBN_STEAL_AVX2
    {
        int r[4];
        __cpuid(r, 0);
        if (r[0] >= 7)
        {
            __cpuid(r, 1);
            if ((r[2] & (1 << 27)) && (r[2] & (1 << 28)) && ((_xgetbv(0) & 6) == 6))
            {
                __cpuidex(r, 7, 0);
                if (r[1] & (1 << 5))
                    return 2;
            }
        }
    }
#endif
    return 1;
}

/* scans voices [lo, lo + 4 * n4); best priority so far in *pBest (starts at 0), returns the winning voice or -1 */
static EAS_INT MIDIBNStealScanSSE2 (const S_SYNTH_VOICE *voices, const unsigned int *starts, unsigned int count, EAS_INT lo, EAS_INT n4, EAS_U8 channel, EAS_U8 note, EAS_I32 *pBest, const S_MIDIBN_STEAL_W *w)
{
    const __m128i mFF = _mm_set1_epi32(0xFF), kStolen = _mm_set1_epi32(eVoiceStateStolen), kFlag = _mm_set1_epi32(VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET);
    const __m128i kRel = _mm_set1_epi32(eVoiceStateRelease), kMut = _mm_set1_epi32(eVoiceStateMuting), mFFFF = _mm_set1_epi32(0xFFFF);
    /* the rule's weights (midibnStealW) */
    const __m128i k127 = _mm_set1_epi32(127), m7F = _mm_set1_epi32((int) w->qMask), kMatch = _mm_set1_epi32(MIDIBN_STEAL_MATCH), kYoung = _mm_set1_epi32(MIDIBN_YOUNG_BLOCKS);
    const __m128i k1 = _mm_set1_epi32((int) w->held), k2 = _mm_set1_epi32((int) w->rel), k3 = _mm_set1_epi32((int) w->mut), kCount = _mm_set1_epi32((int) count);
    const __m128i kSign = _mm_set1_epi32((int) 0x80000000u), kRankMax = _mm_set1_epi32((int) MIDIBN_RANK_MAX), kRankMaxS = _mm_set1_epi32((int) (MIDIBN_RANK_MAX ^ 0x80000000u));
    const __m128i kCh = _mm_set1_epi32(channel), kNote = _mm_set1_epi32(note);
    const __m128i zero = _mm_setzero_si128(), four = _mm_set1_epi32(4);
    __m128i best = zero, bestIdx = _mm_set1_epi32(-1), idx = _mm_add_epi32(_mm_set1_epi32(lo), _mm_setr_epi32(0, 1, 2, 3));
    EAS_INT k, i = lo;
    for (k = 0; k < n4; k++, i += 4, idx = _mm_add_epi32(idx, four))
    {
        const __m128i r0 = _mm_loadu_si128((const __m128i *) &voices[i]), r1 = _mm_loadu_si128((const __m128i *) &voices[i + 1]);
        const __m128i r2 = _mm_loadu_si128((const __m128i *) &voices[i + 2]), r3 = _mm_loadu_si128((const __m128i *) &voices[i + 3]);
        const __m128i t0 = _mm_unpacklo_epi32(r0, r1), t1 = _mm_unpacklo_epi32(r2, r3), t2 = _mm_unpackhi_epi32(r0, r1), t3 = _mm_unpackhi_epi32(r2, r3);
        const __m128i d1 = _mm_unpackhi_epi64(t0, t1), d2 = _mm_unpacklo_epi64(t2, t3), d3 = _mm_unpackhi_epi64(t2, t3);
        const __m128i state = _mm_and_si128(d2, mFF);
        const __m128i isFree = _mm_cmpeq_epi32(state, zero), isStolen = _mm_cmpeq_epi32(state, kStolen);
        const __m128i noSamples = _mm_cmpeq_epi32(_mm_and_si128(_mm_srli_epi32(d2, 8), kFlag), kFlag);
        const __m128i useVel = _mm_or_si128(isStolen, noSamples);
        /* the same score as MIDIBNStealScore, lane by lane */
        const __m128i isRel = _mm_cmpeq_epi32(state, kRel), isMut = _mm_cmpeq_epi32(state, kMut);
        const __m128i age = _mm_and_si128(d1, mFFFF);   /* blocks played (S_SYNTH_VOICE.age, the low half of the second word) */
        const __m128i young = _mm_or_si128(useVel, _mm_cmpgt_epi32(kYoung, age));
        const __m128i g = _mm_srai_epi32(d1, 16);
        const __m128i gain = _mm_andnot_si128(_mm_cmpgt_epi32(zero, g), g);
        const __m128i x = _mm_or_si128(_mm_and_si128(useVel, _mm_srli_epi32(d3, 24)), _mm_andnot_si128(useVel, _mm_srli_epi32(gain, 8)));
        const __m128i ch = _mm_or_si128(_mm_and_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d3, 8), mFF)), _mm_andnot_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d2, 16), mFF)));
        const __m128i nt = _mm_or_si128(_mm_and_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d3, 16), mFF)), _mm_andnot_si128(isStolen, _mm_srli_epi32(d2, 24)));
        const __m128i match = _mm_and_si128(_mm_cmpeq_epi32(ch, kCh), _mm_cmpeq_epi32(nt, kNote));
        const __m128i q = _mm_add_epi32(_mm_and_si128(_mm_sub_epi32(k127, x), m7F), _mm_and_si128(match, kMatch));
        const __m128i cls = _mm_or_si128(_mm_or_si128(_mm_and_si128(isMut, k3), _mm_and_si128(isRel, k2)),
                                         _mm_andnot_si128(_mm_or_si128(young, _mm_or_si128(isMut, isRel)), k1));
        const __m128i rank0 = _mm_sub_epi32(kCount, _mm_loadu_si128((const __m128i *) &starts[i]));
        const __m128i over = _mm_cmpgt_epi32(_mm_xor_si128(rank0, kSign), kRankMaxS);   /* unsigned rank0 > MIDIBN_RANK_MAX */
        const __m128i rank = _mm_or_si128(_mm_and_si128(over, kRankMax), _mm_andnot_si128(over, rank0));
        __m128i pri = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(cls, MIDIBN_CLS_SHIFT), _mm_slli_epi32(q, MIDIBN_Q_SHIFT)), rank);
        __m128i take;
        pri = _mm_or_si128(pri, isFree);   /* a free voice: -1, never chosen */
        take = _mm_andnot_si128(_mm_cmpgt_epi32(best, pri), _mm_cmpeq_epi32(zero, zero));   /* pri >= best */
        best = _mm_or_si128(_mm_and_si128(take, pri), _mm_andnot_si128(take, best));
        bestIdx = _mm_or_si128(_mm_and_si128(take, idx), _mm_andnot_si128(take, bestIdx));
    }
    {
        int b[4], v[4];   /* 32-bit lanes (EAS_I32 is 64 bits in the x64 build) */
        EAS_INT j, win = -1;
        EAS_I32 bp = *pBest;
        _mm_storeu_si128((__m128i *) b, best);
        _mm_storeu_si128((__m128i *) v, bestIdx);
        for (j = 0; j < 4; j++)
            if (v[j] >= 0 && (b[j] > bp || (b[j] == bp && v[j] > win))) { bp = b[j]; win = v[j]; }
        if (win >= 0)
            *pBest = bp;
        return win;
    }
}

/* MIDIBN local modification: the steal rule "Sonivox original" (midibnStealRule 1): this scan exactly as it
 * was before an earlier change, on the 16-bit note ages midibnAge, so that rule gives the old sound bit for bit */
static EAS_INT MIDIBNStealScanSSE2Old (const S_SYNTH_VOICE *voices, const EAS_U16 *ages, EAS_INT lo, EAS_INT n4, EAS_U8 channel, EAS_U8 note, EAS_I32 *pBest)
{
    const __m128i mFF = _mm_set1_epi32(0xFF), kStolen = _mm_set1_epi32(eVoiceStateStolen), kFlag = _mm_set1_epi32(VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET);
    const __m128i k128 = _mm_set1_epi32(128), kBase = _mm_set1_epi32(MIDIBN_PRI_BASE), kCh = _mm_set1_epi32(channel), kNote = _mm_set1_epi32(note);
    const __m128i zero = _mm_setzero_si128(), four = _mm_set1_epi32(4);
    __m128i best = zero, bestIdx = _mm_set1_epi32(-1), idx = _mm_add_epi32(_mm_set1_epi32(lo), _mm_setr_epi32(0, 1, 2, 3));
    EAS_INT k, i = lo;
    for (k = 0; k < n4; k++, i += 4, idx = _mm_add_epi32(idx, four))
    {
        const __m128i r0 = _mm_loadu_si128((const __m128i *) &voices[i]), r1 = _mm_loadu_si128((const __m128i *) &voices[i + 1]);
        const __m128i r2 = _mm_loadu_si128((const __m128i *) &voices[i + 2]), r3 = _mm_loadu_si128((const __m128i *) &voices[i + 3]);
        const __m128i t0 = _mm_unpacklo_epi32(r0, r1), t1 = _mm_unpacklo_epi32(r2, r3), t2 = _mm_unpackhi_epi32(r0, r1), t3 = _mm_unpackhi_epi32(r2, r3);
        const __m128i d1 = _mm_unpackhi_epi64(t0, t1), d2 = _mm_unpacklo_epi64(t2, t3), d3 = _mm_unpackhi_epi64(t2, t3);
        const __m128i state = _mm_and_si128(d2, mFF);
        const __m128i isFree = _mm_cmpeq_epi32(state, zero), isStolen = _mm_cmpeq_epi32(state, kStolen);
        const __m128i noSamples = _mm_cmpeq_epi32(_mm_and_si128(_mm_srli_epi32(d2, 8), kFlag), kFlag);
        const __m128i useVel = _mm_or_si128(isStolen, noSamples);
        const __m128i age = _mm_unpacklo_epi16(_mm_loadl_epi64((const __m128i *) &ages[i]), zero);
        const __m128i pVel = _mm_sub_epi32(k128, _mm_srli_epi32(d3, 24));
        const __m128i pAge = _mm_sub_epi32(_mm_add_epi32(_mm_slli_epi32(age, NOTE_AGE_STEAL_WEIGHT), kBase), _mm_srai_epi32(d1, 16 + (12 - NOTE_GAIN_STEAL_WEIGHT)));
        const __m128i ch = _mm_or_si128(_mm_and_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d3, 8), mFF)), _mm_andnot_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d2, 16), mFF)));
        const __m128i nt = _mm_or_si128(_mm_and_si128(isStolen, _mm_and_si128(_mm_srli_epi32(d3, 16), mFF)), _mm_andnot_si128(isStolen, _mm_srli_epi32(d2, 24)));
        const __m128i match = _mm_and_si128(_mm_cmpeq_epi32(ch, kCh), _mm_cmpeq_epi32(nt, kNote));
        __m128i pri = _mm_or_si128(_mm_and_si128(useVel, pVel), _mm_andnot_si128(useVel, pAge));
        __m128i take;
        pri = _mm_or_si128(_mm_add_epi32(pri, _mm_and_si128(match, k128)), isFree);   /* a free voice: -1, never chosen */
        take = _mm_andnot_si128(_mm_cmpgt_epi32(best, pri), _mm_cmpeq_epi32(zero, zero));   /* pri >= best */
        best = _mm_or_si128(_mm_and_si128(take, pri), _mm_andnot_si128(take, best));
        bestIdx = _mm_or_si128(_mm_and_si128(take, idx), _mm_andnot_si128(take, bestIdx));
    }
    {
        int b[4], v[4];   /* 32-bit lanes (EAS_I32 is 64 bits in the x64 build) */
        EAS_INT j, win = -1;
        EAS_I32 bp = *pBest;
        _mm_storeu_si128((__m128i *) b, best);
        _mm_storeu_si128((__m128i *) v, bestIdx);
        for (j = 0; j < 4; j++)
            if (v[j] >= 0 && (b[j] > bp || (b[j] == bp && v[j] > win))) { bp = b[j]; win = v[j]; }
        if (win >= 0)
            *pBest = bp;
        return win;
    }
}

#ifdef MIDIBN_STEAL_AVX2
static __m256i MIDIBNLoad2 (const S_SYNTH_VOICE *a, const S_SYNTH_VOICE *b)
{
    return _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i *) a)), _mm_loadu_si128((const __m128i *) b), 1);
}

/* as MIDIBNStealScanSSE2 on [lo, lo + 8 * n8) */
static EAS_INT MIDIBNStealScanAVX2 (const S_SYNTH_VOICE *voices, const unsigned int *starts, unsigned int count, EAS_INT lo, EAS_INT n8, EAS_U8 channel, EAS_U8 note, EAS_I32 *pBest, const S_MIDIBN_STEAL_W *w)
{
    const __m256i mFF = _mm256_set1_epi32(0xFF), kStolen = _mm256_set1_epi32(eVoiceStateStolen), kFlag = _mm256_set1_epi32(VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET);
    const __m256i kRel = _mm256_set1_epi32(eVoiceStateRelease), kMut = _mm256_set1_epi32(eVoiceStateMuting), mFFFF = _mm256_set1_epi32(0xFFFF);
    /* the rule's weights (midibnStealW) */
    const __m256i k127 = _mm256_set1_epi32(127), m7F = _mm256_set1_epi32((int) w->qMask), kMatch = _mm256_set1_epi32(MIDIBN_STEAL_MATCH), kYoung = _mm256_set1_epi32(MIDIBN_YOUNG_BLOCKS);
    const __m256i k1 = _mm256_set1_epi32((int) w->held), k2 = _mm256_set1_epi32((int) w->rel), k3 = _mm256_set1_epi32((int) w->mut), kCount = _mm256_set1_epi32((int) count);
    const __m256i kRankMax = _mm256_set1_epi32((int) MIDIBN_RANK_MAX), kCh = _mm256_set1_epi32(channel), kNote = _mm256_set1_epi32(note);
    const __m256i zero = _mm256_setzero_si256(), eight = _mm256_set1_epi32(8);
    __m256i best = zero, bestIdx = _mm256_set1_epi32(-1), idx = _mm256_add_epi32(_mm256_set1_epi32(lo), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    EAS_INT k, i = lo;
    for (k = 0; k < n8; k++, i += 8, idx = _mm256_add_epi32(idx, eight))
    {
        /* lanes: (v0|v4) (v1|v5) (v2|v6) (v3|v7); after the transpose each dword vector is v0..v3 | v4..v7 */
        const __m256i r0 = MIDIBNLoad2(&voices[i], &voices[i + 4]), r1 = MIDIBNLoad2(&voices[i + 1], &voices[i + 5]);
        const __m256i r2 = MIDIBNLoad2(&voices[i + 2], &voices[i + 6]), r3 = MIDIBNLoad2(&voices[i + 3], &voices[i + 7]);
        const __m256i t0 = _mm256_unpacklo_epi32(r0, r1), t1 = _mm256_unpacklo_epi32(r2, r3), t2 = _mm256_unpackhi_epi32(r0, r1), t3 = _mm256_unpackhi_epi32(r2, r3);
        const __m256i d1 = _mm256_unpackhi_epi64(t0, t1), d2 = _mm256_unpacklo_epi64(t2, t3), d3 = _mm256_unpackhi_epi64(t2, t3);
        const __m256i state = _mm256_and_si256(d2, mFF);
        const __m256i isFree = _mm256_cmpeq_epi32(state, zero), isStolen = _mm256_cmpeq_epi32(state, kStolen);
        const __m256i noSamples = _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_srli_epi32(d2, 8), kFlag), kFlag);
        const __m256i useVel = _mm256_or_si256(isStolen, noSamples);
        /* the same score as MIDIBNStealScore, lane by lane */
        const __m256i isRel = _mm256_cmpeq_epi32(state, kRel), isMut = _mm256_cmpeq_epi32(state, kMut);
        const __m256i age = _mm256_and_si256(d1, mFFFF);   /* blocks played (S_SYNTH_VOICE.age) */
        const __m256i young = _mm256_or_si256(useVel, _mm256_cmpgt_epi32(kYoung, age));
        const __m256i gain = _mm256_max_epi32(_mm256_srai_epi32(d1, 16), zero);
        const __m256i x = _mm256_blendv_epi8(_mm256_srli_epi32(gain, 8), _mm256_srli_epi32(d3, 24), useVel);
        const __m256i ch = _mm256_blendv_epi8(_mm256_and_si256(_mm256_srli_epi32(d2, 16), mFF), _mm256_and_si256(_mm256_srli_epi32(d3, 8), mFF), isStolen);
        const __m256i nt = _mm256_blendv_epi8(_mm256_srli_epi32(d2, 24), _mm256_and_si256(_mm256_srli_epi32(d3, 16), mFF), isStolen);
        const __m256i match = _mm256_and_si256(_mm256_cmpeq_epi32(ch, kCh), _mm256_cmpeq_epi32(nt, kNote));
        const __m256i q = _mm256_add_epi32(_mm256_and_si256(_mm256_sub_epi32(k127, x), m7F), _mm256_and_si256(match, kMatch));
        const __m256i cls = _mm256_or_si256(_mm256_or_si256(_mm256_and_si256(isMut, k3), _mm256_and_si256(isRel, k2)),
                                            _mm256_andnot_si256(_mm256_or_si256(young, _mm256_or_si256(isMut, isRel)), k1));
        const __m256i rank = _mm256_min_epu32(_mm256_sub_epi32(kCount, _mm256_loadu_si256((const __m256i *) &starts[i])), kRankMax);
        __m256i pri = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(cls, MIDIBN_CLS_SHIFT), _mm256_slli_epi32(q, MIDIBN_Q_SHIFT)), rank);
        __m256i keep;
        pri = _mm256_or_si256(pri, isFree);   /* a free voice: -1, never chosen */
        keep = _mm256_cmpgt_epi32(best, pri);   /* pri < best: keep the old */
        best = _mm256_blendv_epi8(pri, best, keep);
        bestIdx = _mm256_blendv_epi8(idx, bestIdx, keep);
    }
    {
        int b[8], v[8];   /* 32-bit lanes (EAS_I32 is 64 bits in the x64 build) */
        EAS_INT j, win = -1;
        EAS_I32 bp = *pBest;
        _mm256_storeu_si256((__m256i *) b, best);
        _mm256_storeu_si256((__m256i *) v, bestIdx);
        for (j = 0; j < 8; j++)
            if (v[j] >= 0 && (b[j] > bp || (b[j] == bp && v[j] > win))) { bp = b[j]; win = v[j]; }
        if (win >= 0)
            *pBest = bp;
        return win;
    }
}

/* MIDIBN local modification: the steal rule "Sonivox original" (midibnStealRule 1): this scan exactly as it
 * was before an earlier change, on the 16-bit note ages midibnAge, so that rule gives the old sound bit for bit */
static EAS_INT MIDIBNStealScanAVX2Old (const S_SYNTH_VOICE *voices, const EAS_U16 *ages, EAS_INT lo, EAS_INT n8, EAS_U8 channel, EAS_U8 note, EAS_I32 *pBest)
{
    const __m256i mFF = _mm256_set1_epi32(0xFF), kStolen = _mm256_set1_epi32(eVoiceStateStolen), kFlag = _mm256_set1_epi32(VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET);
    const __m256i k128 = _mm256_set1_epi32(128), kBase = _mm256_set1_epi32(MIDIBN_PRI_BASE), kCh = _mm256_set1_epi32(channel), kNote = _mm256_set1_epi32(note);
    const __m256i zero = _mm256_setzero_si256(), eight = _mm256_set1_epi32(8);
    __m256i best = zero, bestIdx = _mm256_set1_epi32(-1), idx = _mm256_add_epi32(_mm256_set1_epi32(lo), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    EAS_INT k, i = lo;
    for (k = 0; k < n8; k++, i += 8, idx = _mm256_add_epi32(idx, eight))
    {
        /* lanes: (v0|v4) (v1|v5) (v2|v6) (v3|v7); after the transpose each dword vector is v0..v3 | v4..v7 */
        const __m256i r0 = MIDIBNLoad2(&voices[i], &voices[i + 4]), r1 = MIDIBNLoad2(&voices[i + 1], &voices[i + 5]);
        const __m256i r2 = MIDIBNLoad2(&voices[i + 2], &voices[i + 6]), r3 = MIDIBNLoad2(&voices[i + 3], &voices[i + 7]);
        const __m256i t0 = _mm256_unpacklo_epi32(r0, r1), t1 = _mm256_unpacklo_epi32(r2, r3), t2 = _mm256_unpackhi_epi32(r0, r1), t3 = _mm256_unpackhi_epi32(r2, r3);
        const __m256i d1 = _mm256_unpackhi_epi64(t0, t1), d2 = _mm256_unpacklo_epi64(t2, t3), d3 = _mm256_unpackhi_epi64(t2, t3);
        const __m256i state = _mm256_and_si256(d2, mFF);
        const __m256i isFree = _mm256_cmpeq_epi32(state, zero), isStolen = _mm256_cmpeq_epi32(state, kStolen);
        const __m256i noSamples = _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_srli_epi32(d2, 8), kFlag), kFlag);
        const __m256i useVel = _mm256_or_si256(isStolen, noSamples);
        const __m256i age = _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i *) &ages[i]));
        const __m256i pVel = _mm256_sub_epi32(k128, _mm256_srli_epi32(d3, 24));
        const __m256i pAge = _mm256_sub_epi32(_mm256_add_epi32(_mm256_slli_epi32(age, NOTE_AGE_STEAL_WEIGHT), kBase), _mm256_srai_epi32(d1, 16 + (12 - NOTE_GAIN_STEAL_WEIGHT)));
        const __m256i ch = _mm256_blendv_epi8(_mm256_and_si256(_mm256_srli_epi32(d2, 16), mFF), _mm256_and_si256(_mm256_srli_epi32(d3, 8), mFF), isStolen);
        const __m256i nt = _mm256_blendv_epi8(_mm256_srli_epi32(d2, 24), _mm256_and_si256(_mm256_srli_epi32(d3, 16), mFF), isStolen);
        const __m256i match = _mm256_and_si256(_mm256_cmpeq_epi32(ch, kCh), _mm256_cmpeq_epi32(nt, kNote));
        __m256i pri = _mm256_blendv_epi8(pAge, pVel, useVel);
        __m256i keep;
        pri = _mm256_or_si256(_mm256_add_epi32(pri, _mm256_and_si256(match, k128)), isFree);   /* a free voice: -1, never chosen */
        keep = _mm256_cmpgt_epi32(best, pri);   /* pri < best: keep the old */
        best = _mm256_blendv_epi8(pri, best, keep);
        bestIdx = _mm256_blendv_epi8(idx, bestIdx, keep);
    }
    {
        int b[8], v[8];   /* 32-bit lanes (EAS_I32 is 64 bits in the x64 build) */
        EAS_INT j, win = -1;
        EAS_I32 bp = *pBest;
        _mm256_storeu_si256((__m256i *) b, best);
        _mm256_storeu_si256((__m256i *) v, bestIdx);
        for (j = 0; j < 8; j++)
            if (v[j] >= 0 && (b[j] > bp || (b[j] == bp && v[j] > win))) { bp = b[j]; win = v[j]; }
        if (win >= 0)
            *pBest = bp;
        return win;
    }
}
#endif
#endif

/* MIDIBN local modification (the voice cutting is what is heard): steal rule 0 "Least
 * audible". (sf2/SVFULL.md) measured two faults against no limit and against BASSMIDI: a new note started
 * one block (5.8 ms) late, because it waited in the voice it cut until that voice had faded out; and the choice also weighed how a voice
 * was held and how long ago it began, so audible sound was cut before inaudible sound. Now, when every voice is busy:
 *  - only loudness decides (MIDIBNLevel): the voice's gain; for a note that has played fewer than MIDIBN_YOUNG_BLOCKS blocks at least
 *    half the level its velocity and channel volume promise, because its gain is still the rising start of its envelope;
 *  - a voice that is not the loudest on its channel and key counts half: the louder copy covers it;
 *  - the new note is measured the same way and is refused when it would be no louder than the quietest voice; among equal voices the
 *    one that started last goes, so a burst of equal notes keeps the notes that already sound;
 *  - the cut voice fades out over the coming block in its own place (VMMuteVoice) while the new note starts in a spare voice in that
 *    same block. Muting voices do not count towards the limit, so for one block there can be up to twice the limit; a cut voice that has
 *    not sounded yet is simply freed. Only when the tables have no spare voice (limits near MAX_SYNTH_VOICES) does the note start late.
 * The levels are kept in midibnScore, built once per render at most, so a note costs one pass over an array of numbers, or no pass at all
 * while the quietest voice is still known (every refused note). */
#define MIDIBN_SCORE_NONE   0x7FFFFFFF
#define MIDIBN_LEVEL_MAX    32766   /* so that no level reaches MIDIBN_SCORE_NONE */

static int MIDIBNLevel (const S_SYNTH_VOICE *pV, const S_SYNTH *pSynth)
{
    const EAS_BOOL stolen = (pV->voiceState == eVoiceStateStolen);   /* judged by the note that waits in it */
    int level = (stolen || pV->gain < 0) ? 0 : (int) pV->gain;

    if (stolen || (pV->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET) || pV->age < MIDIBN_YOUNG_BLOCKS)
    {
        const EAS_U8 ch = stolen ? pV->nextChannel : pV->channel;
        const int promised = (int) MIDIBNExpectedLevel(stolen ? pV->nextVelocity : pV->velocity, &pSynth->channels[GET_CHANNEL(ch)]) / 2;
        if (promised > level)
            level = promised;
    }
    return (level > MIDIBN_LEVEL_MAX) ? MIDIBN_LEVEL_MAX : level;
}

/* the (channel, key) of a voice as an index into midibnKeyTop (as VMKeyOf; a stolen voice counts for the note that waits in it) */
static unsigned int MIDIBNScoreKey (const S_SYNTH_VOICE *pV)
{
    return (pV->voiceState == eVoiceStateStolen) ? VMKeyOf(pV->nextChannel, pV->nextNote) : VMKeyOf(pV->channel, pV->note);
}

/* builds the table unless it is up to date */
static void MIDIBNScoresReady (S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth)
{
    const S_SYNTH_VOICE *voices = pVoiceMgr->voices;
    const EAS_INT end = pVoiceMgr->voiceEnd;
    int *score = pVoiceMgr->midibnScore;
    EAS_U16 *top = pVoiceMgr->midibnKeyTop;
    int sounding = 0;
    EAS_INT v;

    if (pVoiceMgr->midibnScoreValid)
        return;
    EAS_HWMemSet(top, 0, (EAS_I32) sizeof(pVoiceMgr->midibnKeyTop));
    for (v = 0; v < end; v++)
    {
        const S_SYNTH_VOICE *pV = &voices[v];
        unsigned int key;
        int level;
        score[v] = MIDIBN_SCORE_NONE;
        if (pV->voiceState == eVoiceStateFree || pV->voiceState == eVoiceStateMuting)
            continue;
        level = MIDIBNLevel(pV, pSynth);
        key = MIDIBNScoreKey(pV);
        if (level > top[key])
            top[key] = (EAS_U16) level;
        score[v] = level;
        sounding++;
    }
    for (v = 0; v < end; v++)
    {
        unsigned int order;
        int level = score[v];
        if (level == MIDIBN_SCORE_NONE)
            continue;
        if (level < top[MIDIBNScoreKey(&voices[v])])
            level >>= 1;
        order = pVoiceMgr->midibnStartCount - pVoiceMgr->midibnStart[v];
        score[v] = (level << 16) | (int) (0x8000u + (order > 0x7FFFu ? 0x7FFFu : order));   /* of equal levels the older is kept */
    }
    pVoiceMgr->midibnScoreBase = pVoiceMgr->midibnStartCount;
    pVoiceMgr->midibnSounding = sounding;
    pVoiceMgr->midibnScoreMin = -1;
    pVoiceMgr->midibnSpareHint = 0;
    pVoiceMgr->midibnScoreValid = 1;
}

/* voice voiceNum has just started a note while the table is up to date: its entry, and the copies on its key it now covers */
static void MIDIBNScoreAdd (S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth, EAS_INT voiceNum)
{
    int *score = pVoiceMgr->midibnScore;
    const S_SYNTH_VOICE *pV = &pVoiceMgr->voices[voiceNum];
    const unsigned int key = MIDIBNScoreKey(pV);
    const unsigned int since = pVoiceMgr->midibnStartCount - pVoiceMgr->midibnScoreBase;   /* 1 or more */
    const int top = pVoiceMgr->midibnKeyTop[key];
    int level = MIDIBNLevel(pV, pSynth);

    if (level > top)
    {
        EAS_U16 node;
        pVoiceMgr->midibnKeyTop[key] = (EAS_U16) level;
        if (top > 0)
            for (node = pVoiceMgr->midibnKeyHead[key]; node != 0; node = pVoiceMgr->midibnKeyNext[node - 1])
            {
                const EAS_INT v = (EAS_INT) (node - 1);
                /* only the loudest until now: the others already count half (at most (top - 1) / 2) */
                if (v != voiceNum && score[v] != MIDIBN_SCORE_NONE && (score[v] >> 16) == top)
                {
                    score[v] = ((top >> 1) << 16) | (score[v] & 0xFFFF);
                    if (pVoiceMgr->midibnScoreMin >= 0 && score[v] < score[pVoiceMgr->midibnScoreMin])
                        pVoiceMgr->midibnScoreMin = (int) v;
                }
            }
    }
    else if (level < top)
        level >>= 1;
    score[voiceNum] = (level << 16) | (int) (since >= 0x8000u ? 0u : 0x8000u - since);
    pVoiceMgr->midibnSounding++;
    if (pVoiceMgr->midibnScoreMin >= 0 && score[voiceNum] < score[pVoiceMgr->midibnScoreMin])
        pVoiceMgr->midibnScoreMin = (int) voiceNum;
}

#ifdef MIDIBN_STEAL_AVX2
/* the whole groups of 8 of MIDIBNScoreLowest; returns how many scores it has looked at */
static EAS_INT MIDIBNLowestAVX2 (const int *score, EAS_INT n, int *pLow)
{
    __m256i best = _mm256_set1_epi32(MIDIBN_SCORE_NONE);
    int b[8], j;
    EAS_INT i;
    for (i = 0; i + 8 <= n; i += 8)
        best = _mm256_min_epi32(best, _mm256_loadu_si256((const __m256i *) (const void *) &score[i]));
    _mm256_storeu_si256((__m256i *) (void *) b, best);
    for (j = 0; j < 8; j++)
        if (b[j] < *pLow)
            *pLow = b[j];
    return i;
}
#endif

/* the lowest of n scores (n >= 1); every version gives the same number */
static int MIDIBNScoreLowest (const int *score, EAS_INT n)
{
    int low = MIDIBN_SCORE_NONE;
    EAS_INT i = 0;
#ifdef MIDIBN_STEAL_SSE2
    if (midibnStealMode < 0)
        midibnStealMode = MIDIBNStealModeDetect();
#ifdef MIDIBN_STEAL_AVX2
    if (midibnStealMode == 2)
        i = MIDIBNLowestAVX2(score, n, &low);
    else
#endif
    if (midibnStealMode == 1)
    {
        __m128i best = _mm_set1_epi32(MIDIBN_SCORE_NONE);
        int b[4], j;
        for (; i + 4 <= n; i += 4)
        {
            const __m128i x = _mm_loadu_si128((const __m128i *) (const void *) &score[i]);
            const __m128i less = _mm_cmpgt_epi32(best, x);
            best = _mm_or_si128(_mm_and_si128(less, x), _mm_andnot_si128(less, best));
        }
        _mm_storeu_si128((__m128i *) (void *) b, best);
        for (j = 0; j < 4; j++)
            if (b[j] < low)
                low = b[j];
    }
#endif
    for (; i < n; i++)
        if (score[i] < low)
            low = score[i];
    return low;
}

/* the voice to cut for a new note, or -1: the note would be no louder than the quietest voice and is refused */
static int MIDIBNChooseQuietest (S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity)
{
    const int *score = pVoiceMgr->midibnScore;
    int level = (int) MIDIBNExpectedLevel(velocity, &pSynth->channels[GET_CHANNEL(channel)]) / 2;

    MIDIBNScoresReady(pVoiceMgr, pSynth);
    if (pVoiceMgr->midibnScoreMin < 0)
    {
        const int low = MIDIBNScoreLowest(score, pVoiceMgr->voiceEnd);
        int v = 0;
        if (low == MIDIBN_SCORE_NONE)
            return -1;   /* nothing sounds: only with a limit of 0 voices */
        while (score[v] != low)
            v++;
        pVoiceMgr->midibnScoreMin = v;
    }
    if (level < pVoiceMgr->midibnKeyTop[VMKeyOf(VSynthToChannel(pSynth, channel), note)])
        level >>= 1;
    return (level <= (score[pVoiceMgr->midibnScoreMin] >> 16)) ? -1 : pVoiceMgr->midibnScoreMin;
}

/* one virtual synth, SP-MIDI off (all this player uses): the case VMStealVoice's short loop handles */
static EAS_BOOL MIDIBNOneSynth (const S_VOICE_MGR *pVoiceMgr, const S_SYNTH *pSynth)
{
    return !(pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON) && MAX_VIRTUAL_SYNTHESIZERS == 4
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 1) % MAX_VIRTUAL_SYNTHESIZERS] == NULL
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 2) % MAX_VIRTUAL_SYNTHESIZERS] == NULL
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 3) % MAX_VIRTUAL_SYNTHESIZERS] == NULL;
}

/* the lowest free voice, or -1 when the tables are full (no voice below midibnSpareHint is free: VMInitVoiceAt lowers it) */
static EAS_INT MIDIBNSpareVoice (S_VOICE_MGR *pVoiceMgr)
{
    EAS_INT spare = pVoiceMgr->midibnSpareHint;
    while (spare < pVoiceMgr->voiceEnd && pVoiceMgr->voices[spare].voiceState != eVoiceStateFree)
        spare++;
    pVoiceMgr->midibnSpareHint = (int) spare;
    return (spare < pVoiceMgr->midibnVoiceCap) ? spare : -1;
}

/* voice victim makes way for a new note that starts at once: it fades out over the coming block in its own place, and the free voice
 * for the note is returned; a victim that has not sounded yet is freed and returned itself. -1 = no free voice, or the victim still
 * waits to start a note: nothing has changed and the note has to wait in it (VMStolenVoice). Muting voices do not count towards
 * the limit. The score table stays right. */
static EAS_INT MIDIBNSwapIn (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_INT victim)
{
    S_SYNTH_VOICE *pV = &pVoiceMgr->voices[victim];
    const int scored = pVoiceMgr->midibnScoreValid;
    const EAS_BOOL sounding = (pV->voiceState != eVoiceStateMuting);
    EAS_INT spare = victim;

    if (pV->voiceState == eVoiceStateStolen)
        return -1;
    if (sounding && (pV->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET))
        VMFreeVoice(pVoiceMgr, pSynth, pV);   /* never heard: nothing to fade out, its place is free */
    else
    {
        spare = MIDIBNSpareVoice(pVoiceMgr);
        if (spare < 0)
            return -1;
        VMMuteVoice(pVoiceMgr, victim);
    }
    if (scored && sounding)
    {
        pVoiceMgr->midibnScore[victim] = MIDIBN_SCORE_NONE;
        if (pVoiceMgr->midibnScoreMin == (int) victim)
            pVoiceMgr->midibnScoreMin = -1;
        pVoiceMgr->midibnSounding--;
        pVoiceMgr->midibnScoreValid = 1;   /* the table is right again: the cut voice was the only change */
    }
    return spare;
}

/* called by VMStartVoice under rule 0 when no voice may be added (see MIDIBN_ROOM_NO and the rest) */
static int MIDIBNMakeRoom (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 note, EAS_U8 velocity, EAS_INT limit, EAS_INT *pVoiceNumber)
{
    EAS_INT spare;
    int victim = -1;

    if (!MIDIBNOneSynth(pVoiceMgr, pSynth))
        return MIDIBN_ROOM_NO;

    MIDIBNScoresReady(pVoiceMgr, pSynth);
    if (pVoiceMgr->midibnSounding < limit)   /* some of the busy voices are only fading out, so nothing needs cutting */
    {
        spare = MIDIBNSpareVoice(pVoiceMgr);
        if (spare >= 0)
        {
            *pVoiceNumber = spare;
            return MIDIBN_ROOM_READY;
        }
        /* the tables are full (VMStartVoice has already tried to grow them) */
    }
    victim = MIDIBNChooseQuietest(pVoiceMgr, pSynth, channel, note, velocity);
    if (victim < 0)
        return MIDIBN_ROOM_REFUSED;
    spare = MIDIBNSwapIn(pVoiceMgr, pSynth, victim);
    *pVoiceNumber = (spare < 0) ? victim : spare;
    if (spare < 0)
        return MIDIBN_ROOM_STEAL;
    pVoiceMgr->midibnStolen++;
    return MIDIBN_ROOM_READY;
}

/*----------------------------------------------------------------------------
 * VMStealVoice()
 *----------------------------------------------------------------------------
 * Purpose:
 * Steal a voice and return the voice number
 *
 * Stealing algorithm: steal the best choice with minimal work, taking into
 * account SP-Midi channel priorities and polyphony allocation.
 *
 * In one pass through all the voices, figure out which voice to steal
 * taking into account a number of different factors:
 * Priority of the voice's MIDI channel
 * Number of voices over the polyphony allocation for voice's MIDI channel
 * Amplitude of the voice
 * Note age
 * Key velocity (for voices that haven't been started yet)
 * If any matching notes are found
 *
 * Inputs:
 * pnVoiceNumber - really an output, see below
 * nChannel - the channel that this voice wants to be started on
 * nKeyNumber - the key number for this new voice
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * pnVoiceNumber - voice number of the voice that was stolen
 * EAS_RESULT EAS_SUCCESS - always successful
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMStealVoice (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_INT *pVoiceNumber, EAS_U8 channel, EAS_U8 note, EAS_I32 lowVoice, EAS_I32 highVoice)
{
    S_SYNTH_VOICE *pCurrVoice;
    S_SYNTH *pCurrSynth;
    EAS_INT voiceNum;
    EAS_INT bestCandidate;
    EAS_U8 currChannel;
    EAS_U8 currNote;
    EAS_I32 bestPriority;
    EAS_I32 currentPriority;

    /* determine which voice to steal */
    bestPriority = 0;
    bestCandidate = MAX_SYNTH_VOICES;

    /* MIDIBN local modification (prompt 014): the same choice, computed by a shorter loop when only one virtual
     * synth exists (the requesting one) and SP-MIDI is off, which is the only case this player uses. Then the checks that depend on
     * the synth of each voice (priority of the other synth, SP-MIDI pool terms) cannot change anything and are left out; the
     * priority formula, the order of the scan and the ">=" tie rule (the highest voice number wins a tie) are the original's. */
    if (!(pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON)
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 1) % MAX_VIRTUAL_SYNTHESIZERS] == NULL
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 2) % MAX_VIRTUAL_SYNTHESIZERS] == NULL
        && pVoiceMgr->pSynth[(pSynth->vSynthNum + 3) % MAX_VIRTUAL_SYNTHESIZERS] == NULL
        && MAX_VIRTUAL_SYNTHESIZERS == 4)
    {
        const S_SYNTH_VOICE *voices = pVoiceMgr->voices;
        const unsigned int *starts = pVoiceMgr->midibnStart;   /* the score's start order (MIDIBNStealScore) */
        const unsigned int startCount = pVoiceMgr->midibnStartCount;
        const EAS_U8 rule = pVoiceMgr->midibnStealRule;   /* 1 = Sonivox original; 2, 3 = the score with midibnStealW; 0 = MIDIBNChooseQuietest */
        const S_MIDIBN_STEAL_W *w = &midibnStealW[rule & 3];   /* the rule is 0..3 (MIDIBN_SetStealRule) */
        const EAS_U16 *ages = pVoiceMgr->midibnAge;   /* rule 1 only (Sonivox's 16-bit note age) */

        /* only while the host says the synth is behind (and the caller found no free voice, which is why this runs) */
        if (pVoiceMgr->midibnBehind)
        {
            const EAS_INT v = MIDIBNQueueSteal(pVoiceMgr, pSynth, lowVoice, highVoice);
            if (v != MAX_SYNTH_VOICES)
            {
                *pVoiceNumber = v;
                return EAS_SUCCESS;
            }
        }

        /* rule 0 chooses by loudness alone, or refuses the new note (reached only while midibnBehind is set and its queue gave
         * no voice; otherwise VMStartVoice has already asked MIDIBNMakeRoom) */
        if (rule == 0)
        {
            const int v = MIDIBNChooseQuietest(pVoiceMgr, pSynth, channel, note, pVoiceMgr->midibnNewVelocity);
            if (v < 0)
                return EAS_ERROR_NO_VOICE_ALLOCATED;
            *pVoiceNumber = v;
            return EAS_SUCCESS;
        }

        voiceNum = lowVoice;
#ifdef MIDIBN_STEAL_SSE2
        /* whole groups of 4 or 8 voices by the vector scan, the rest (higher numbers) by the loop below */
        if (midibnStealMode < 0)
            midibnStealMode = MIDIBNStealModeDetect();
        if (midibnStealMode > 0 && highVoice >= lowVoice)
        {
            const EAS_INT count = highVoice - lowVoice + 1;
            EAS_INT win, n;
#ifdef MIDIBN_STEAL_AVX2
            if (midibnStealMode == 2)
            {
                n = count / 8;
                win = (rule == 1) ? MIDIBNStealScanAVX2Old(voices, ages, lowVoice, n, channel, note, &bestPriority)
                                  : MIDIBNStealScanAVX2(voices, starts, startCount, lowVoice, n, channel, note, &bestPriority, w);
                voiceNum = lowVoice + n * 8;
            }
            else
#endif
            {
                n = count / 4;
                win = (rule == 1) ? MIDIBNStealScanSSE2Old(voices, ages, lowVoice, n, channel, note, &bestPriority)
                                  : MIDIBNStealScanSSE2(voices, starts, startCount, lowVoice, n, channel, note, &bestPriority, w);
                voiceNum = lowVoice + n * 4;
            }
            if (win >= 0)
                bestCandidate = win;
        }
#endif
        for (; voiceNum <= highVoice; voiceNum++)
        {
            const S_SYNTH_VOICE *pV = &voices[voiceNum];
            const EAS_U8 state = pV->voiceState;

            if (state == eVoiceStateFree)
                continue;
            if (rule != 1)
                currentPriority = MIDIBNStealScore(pV, startCount - starts[voiceNum], channel, note, w);   /* */
            else if (state == eVoiceStateStolen)
            {
                /* rule 1 "Sonivox original": this branch and the next exactly as before an earlier change */
                currentPriority = 128 - pV->nextVelocity;
                if (pV->nextNote == note && pV->nextChannel == channel)
                    currentPriority += NOTE_MATCH_PENALTY;
            }
            else
            {
                if (pV->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET)
                    currentPriority = 128 - pV->nextVelocity;
                else
                    currentPriority = ((EAS_I32) ages[voiceNum] << NOTE_AGE_STEAL_WEIGHT)
                        + (((32768 >> (12 - NOTE_GAIN_STEAL_WEIGHT)) + 256) - ((EAS_I32) pV->gain >> (12 - NOTE_GAIN_STEAL_WEIGHT)));
                if (pV->note == note && pV->channel == channel)
                    currentPriority += NOTE_MATCH_PENALTY;
            }
            if (currentPriority >= bestPriority)
            {
                bestPriority = currentPriority;
                bestCandidate = voiceNum;
            }
        }
        highVoice = lowVoice - 1;   /* the general loop below has nothing left to do */
    }

    for (voiceNum = lowVoice; voiceNum <= highVoice; voiceNum++)
    {
        pCurrVoice = &pVoiceMgr->voices[voiceNum];

        /* ignore free voices */
        if (pCurrVoice->voiceState == eVoiceStateFree)
            continue;

        /* for stolen voices, use the new parameters, not the old */
        if (pCurrVoice->voiceState == eVoiceStateStolen)
        {
            pCurrSynth = pVoiceMgr->pSynth[GET_VSYNTH(pCurrVoice->nextChannel)];
            currChannel = pCurrVoice->nextChannel;
            currNote = pCurrVoice->nextNote;
        }
        else
        {
            pCurrSynth = pVoiceMgr->pSynth[GET_VSYNTH(pCurrVoice->channel)];
            currChannel = pCurrVoice->channel;
            currNote = pCurrVoice->note;
        }

        /* ignore voices that are higher priority */
        if (pSynth->priority > pCurrSynth->priority)
            continue;
#ifdef _DEBUG_VM
//      { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStealVoice: New priority = %d exceeds old priority = %d\n", pSynth->priority, pCurrSynth->priority); */ }
#endif

        /* MIDIBN local modification: with SP-MIDI off, the same score as the single-synth loop above
         * (MIDIBNStealScore); SP-MIDI's channel priorities (never used by this player) keep Sonivox's own formula below */
        if (!(pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON) && pVoiceMgr->midibnStealRule != 1)   /* rule 1 = below */
        {
            if (pVoiceMgr->midibnStealRule == 0)   /* loudness alone (this player never gets here: one virtual synth) */
                currentPriority = (pCurrVoice->voiceState == eVoiceStateMuting) ? 0x7FFF : 0x7FFF - MIDIBNLevel(pCurrVoice, pCurrSynth);
            else
                currentPriority = MIDIBNStealScore(pCurrVoice, pVoiceMgr->midibnStartCount - pVoiceMgr->midibnStart[voiceNum], channel, note,
                                                   &midibnStealW[pVoiceMgr->midibnStealRule & 3]);
            if (currentPriority >= bestPriority)
            {
                bestPriority = currentPriority;
                bestCandidate = voiceNum;
            }
            continue;
        }

        /* if voice is stolen or just started, reduce the likelihood it will be stolen */
        if (( pCurrVoice->voiceState == eVoiceStateStolen) || (pCurrVoice->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET))
        {
            currentPriority = 128 - pCurrVoice->nextVelocity;
        }
        else
        {
            /* compute the priority of this voice, higher means better for stealing */
            /* use not age */
            currentPriority = (EAS_I32) pVoiceMgr->midibnAge[voiceNum] << NOTE_AGE_STEAL_WEIGHT;   /* MIDIBN local modification (was pCurrVoice->age) */

            /* include note gain -higher gain is lower steal value */
            /*lint -e{704} use shift for performance */
            currentPriority += ((32768 >> (12 - NOTE_GAIN_STEAL_WEIGHT)) + 256) -
                ((EAS_I32) pCurrVoice->gain >> (12 - NOTE_GAIN_STEAL_WEIGHT));
        }

        /* in SP-MIDI mode, include over poly allocation and channel priority */
        if (pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON)
        {
            S_SYNTH_CHANNEL *pChannel = &pCurrSynth->channels[GET_CHANNEL(currChannel)];
            /*lint -e{701} use shift for performance */
            if (pSynth->poolCount[pChannel->pool] >= pSynth->poolAlloc[pChannel->pool])
            {
                /* MIDIBN local modification: the count may pass 65535 now; its weight here does not */
                const EAS_I32 counted = (pSynth->poolCount[pChannel->pool] > 65535u) ? 65535 : (EAS_I32) pSynth->poolCount[pChannel->pool];
                currentPriority += (counted - (EAS_I32) pSynth->poolAlloc[pChannel->pool] + 1) << CHANNEL_POLY_STEAL_WEIGHT;
            }

            /* include channel priority */
            currentPriority += (EAS_I32)(pChannel->pool << CHANNEL_PRIORITY_STEAL_WEIGHT);
        }

        /* if a note is already playing that matches this note, consider stealing it more readily */
        if ((note == currNote) && (channel == currChannel))
            currentPriority += NOTE_MATCH_PENALTY;

        /* is this the best choice so far? */
        if (currentPriority >= bestPriority)
        {
            bestPriority = currentPriority;
            bestCandidate = voiceNum;
        }
    }

    /* may happen if all voices are allocated to a higher priority virtual synth */
    if (bestCandidate == MAX_SYNTH_VOICES)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStealVoice: Unable to allocate a voice\n"); */ }
        return EAS_ERROR_NO_VOICE_ALLOCATED;
    }

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMStealVoice: Voice %d stolen\n", bestCandidate); */ }

    /* are we stealing a stolen voice? */
    if (pVoiceMgr->voices[bestCandidate].voiceState == eVoiceStateStolen)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_WARNING, "VMStealVoice: Voice %d is already marked as stolen and was scheduled to play ch: %d note: %d vel: %d\n",
            bestCandidate,
            pVoiceMgr->voices[bestCandidate].nextChannel,
            pVoiceMgr->voices[bestCandidate].nextNote,
            pVoiceMgr->voices[bestCandidate].nextVelocity); */ }
    }
#endif

    *pVoiceNumber = (EAS_U16) bestCandidate;
    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMChannelPressure()
 *----------------------------------------------------------------------------
 * Purpose:
 * Change the channel pressure for the given channel
 *
 * Inputs:
 * nChannel - the MIDI channel
 * nVelocity - the channel pressure value
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * Side Effects:
 * psSynthObject->m_sChannel[nChannel].m_nChannelPressure is updated
 *----------------------------------------------------------------------------
*/
void VMChannelPressure (S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 value)
{
    S_SYNTH_CHANNEL *pChannel;

    pChannel = &(pSynth->channels[channel]);
    pChannel->channelPressure = value;

    /*
    set a channel flag to request parameter updates
    for all the voices associated with this channel
    */
    pChannel->channelFlags |= CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;
}

/*----------------------------------------------------------------------------
 * VMPitchBend()
 *----------------------------------------------------------------------------
 * Purpose:
 * Change the pitch wheel value for the given channel.
 * This routine constructs the proper 14-bit argument when the calling routine
 * passes the pitch LSB and MSB.
 *
 * Note: some midi disassemblers display a bipolar pitch bend value.
 * We can display the bipolar value using
 * if m_nPitchBend >= 0x2000
 *      bipolar pitch bend = postive (m_nPitchBend - 0x2000)
 * else
 *      bipolar pitch bend = negative (0x2000 - m_nPitchBend)
 *
 * Inputs:
 * nChannel - the MIDI channel
 * nPitchLSB - the LSB byte of the pitch bend message
 * nPitchMSB - the MSB byte of the pitch bend message
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 * Side Effects:
 * psSynthObject->m_sChannel[nChannel].m_nPitchBend is changed
 *
 *----------------------------------------------------------------------------
*/
void VMPitchBend (S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 nPitchLSB, EAS_U8 nPitchMSB)
{
    S_SYNTH_CHANNEL *pChannel;

    pChannel = &(pSynth->channels[channel]);
    pChannel->pitchBend = (EAS_I16) ((nPitchMSB << 7) | nPitchLSB);

    /*
    set a channel flag to request parameter updates
    for all the voices associated with this channel
    */
    pChannel->channelFlags |= CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;
}

/*----------------------------------------------------------------------------
 * VMControlChange()
 *----------------------------------------------------------------------------
 * Purpose:
 * Change the controller (or mode) for the given channel.
 *
 * Inputs:
 * nChannel - the MIDI channel
 * nControllerNumber - the MIDI controller number
 * nControlValue - the value for this controller message
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * Side Effects:
 * psSynthObject->m_sChannel[nChannel] controller is changed
 *
 *----------------------------------------------------------------------------
*/
void VMControlChange (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 controller, EAS_U8 value)
{
    S_SYNTH_CHANNEL *pChannel;

    pChannel = &(pSynth->channels[channel]);

    /*
    set a channel flag to request parameter updates
    for all the voices associated with this channel
    */
    pChannel->channelFlags |= CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;

    switch ( controller )
    {
    case MIDI_CONTROLLER_BANK_SELECT_MSB:
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMControlChange: Bank Select MSB: msb 0x%X\n", value); */ }
#endif
        /* use this MSB with a zero LSB, until we get an LSB message */
        pChannel->bankNum = value << 8;
        break;

    case MIDI_CONTROLLER_MOD_WHEEL:
        /* we treat mod wheel as a 7-bit controller and only use the MSB */
        pChannel->modWheel = value;
        break;

    case MIDI_CONTROLLER_VOLUME:
        /* we treat volume as a 7-bit controller and only use the MSB */
        pChannel->volume = value;
        break;

    case MIDI_CONTROLLER_PAN:
        /* we treat pan as a 7-bit controller and only use the MSB */
        pChannel->pan = value;
        break;

    case MIDI_CONTROLLER_EXPRESSION:
        /* we treat expression as a 7-bit controller and only use the MSB */
        pChannel->expression = value;
        break;

    case MIDI_CONTROLLER_BANK_SELECT_LSB:
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMControlChange: Bank Select LSB: lsb 0x%X\n", value); */ }
#endif
        /*
        construct bank number as 7-bits (stored as 8) of existing MSB
        and 7-bits of new LSB (also stored as 8(
        */
        pChannel->bankNum =
            (pChannel->bankNum & 0xFF00) | value;

        break;

    case MIDI_CONTROLLER_SUSTAIN_PEDAL:
        /* we treat sustain pedal as a boolean on/off bit flag */
        if (value < 64)
        {
            /*
            we are requested to turn the pedal off, but first check
            if the pedal is already on
            */
            if (0 !=
                (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
               )
            {
                /*
                The sustain flag is presently set and the damper pedal is on.
                We are therefore transitioning from damper pedal ON to
                damper pedal OFF. This means all notes in this channel
                that received a note off while the damper pedal was on, and
                had their note-off requests deferred, should now proceed to
                the release state.
                */
                VMReleaseAllDeferredNoteOffs(pVoiceMgr, pSynth, channel);

                /* turn the sustain pedal off first: MIDIBN local modification (21), SFZ release triggers of the keys
                   that waited for the pedal */
                pChannel->channelFlags &= ~CHANNEL_FLAG_SUSTAIN_PEDAL;
                MIDIBNPedalUpReleases(pVoiceMgr, pSynth, channel);
            }   /* end if sustain pedal is already on */

            /* turn the sustain pedal off */
            pChannel->channelFlags &= ~CHANNEL_FLAG_SUSTAIN_PEDAL;
        }
        else
        {
            /*
            we are requested to turn the pedal on, but first check
            if the pedal is already off
            */
            if (0 ==
                (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
               )
            {
                /*
                The sustain flag is presently clear and the damper pedal is off.
                We are therefore transitioning from damper pedal OFF to
                damper pedal ON. Currently sounding notes should be left
                unchanged. However, we should try to "catch" notes if possible.
                If any notes have levels >= sustain level, catch them,
                otherwise, let them continue to release.
                */
                VMCatchNotesForSustainPedal(pVoiceMgr, pSynth, channel);
            }

            /* turn the sustain pedal on */
            pChannel->channelFlags |= CHANNEL_FLAG_SUSTAIN_PEDAL;
        }

        break;
#ifdef _REVERB
    case MIDI_CONTROLLER_REVERB_SEND:
        /* we treat send as a 7-bit controller and only use the MSB */
        pSynth->channels[channel].reverbSend = value;
        break;
#endif
#ifdef _CHORUS
    case MIDI_CONTROLLER_CHORUS_SEND:
        /* we treat send as a 7-bit controller and only use the MSB */
        pSynth->channels[channel].chorusSend = value;
        break;
#endif
    case MIDI_CONTROLLER_RESET_CONTROLLERS:
        /* despite the Midi message name, not ALL controllers are reset */
        pChannel->modWheel = DEFAULT_MOD_WHEEL;
        pChannel->expression = DEFAULT_EXPRESSION;

        /* MIDIBN local modification (prompt 019): the original turned the pedal off without releasing the notes
         * that waited for it (note-offs that came while it was down), so they kept sounding until a later note-off of the same
         * key, a pedal down and up, all notes off or stop. Release them first, as the sustain pedal controller does. */
        if (pChannel->channelFlags & CHANNEL_FLAG_SUSTAIN_PEDAL)
        {
            VMReleaseAllDeferredNoteOffs(pVoiceMgr, pSynth, channel);
            pChannel->channelFlags &= ~CHANNEL_FLAG_SUSTAIN_PEDAL;   /* MIDIBN local modification (21): as the pedal going up */
            MIDIBNPedalUpReleases(pVoiceMgr, pSynth, channel);
        }

        /* turn the sustain pedal off as default/reset */
        pChannel->channelFlags &= ~CHANNEL_FLAG_SUSTAIN_PEDAL;
        pChannel->pitchBend = DEFAULT_PITCH_BEND;

        /* reset channel pressure */
        pChannel->channelPressure = DEFAULT_CHANNEL_PRESSURE;

        /* reset RPN values */
        pChannel->registeredParam = DEFAULT_REGISTERED_PARAM;
        pChannel->pitchBendSensitivity = DEFAULT_PITCH_BEND_SENSITIVITY;
        pChannel->finePitch = DEFAULT_FINE_PITCH;
        pChannel->coarsePitch = DEFAULT_COARSE_PITCH;

        /*
        program change, bank select, channel volume CC7, pan CC10
        are NOT reset
        */
        break;

    /*
    For logical reasons, the RPN data entry are grouped together.
    However, keep in mind that these cases are not necessarily in
    ascending order.
    e.g., MIDI_CONTROLLER_DATA_ENTRY_MSB == 6,
    whereas MIDI_CONTROLLER_SUSTAIN_PEDAL == 64.
    So arrange these case statements in whatever manner is more efficient for
    the processor / compiler.
    */
    case MIDI_CONTROLLER_ENTER_DATA_MSB:
    case MIDI_CONTROLLER_ENTER_DATA_LSB:
    case MIDI_CONTROLLER_SELECT_RPN_LSB:
    case MIDI_CONTROLLER_SELECT_RPN_MSB:
    case MIDI_CONTROLLER_SELECT_NRPN_MSB:
    case MIDI_CONTROLLER_SELECT_NRPN_LSB:
        VMUpdateRPNStateMachine(pSynth, channel, controller, value);
        break;

    case MIDI_CONTROLLER_ALL_SOUND_OFF:
    case MIDI_CONTROLLER_ALL_NOTES_OFF:
    case MIDI_CONTROLLER_OMNI_OFF:
    case MIDI_CONTROLLER_OMNI_ON:
    case MIDI_CONTROLLER_MONO_ON_POLY_OFF:
    case MIDI_CONTROLLER_POLY_ON_MONO_OFF:
        /* NOTE: we treat all sounds off the same as all notes off */
        VMAllNotesOff(pVoiceMgr, pSynth, channel);
        break;

    default:
#ifdef _DEBUG_VM
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMControlChange: controller %d not yet implemented\n", controller); */ }
#endif
        break;

    }

    return;
}

/*----------------------------------------------------------------------------
 * VMUpdateRPNStateMachine()
 *----------------------------------------------------------------------------
 * Purpose:
 * Call this function when we want to parse RPN related controller messages.
 * We only support RPN0 (pitch bend sensitivity), RPN1 (fine tuning) and
 * RPN2 (coarse tuning). Any other RPNs or NRPNs are ignored for now.
 *.
 * Supports any order, so not a state machine anymore. This function was
 * rewritten to work correctly regardless of order.
 *
 * Inputs:
 * nChannel - the channel this controller message is coming from
 * nControllerNumber - which RPN related controller
 * nControlValue - the value of the RPN related controller
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * returns EAS_RESULT, which is typically EAS_SUCCESS, since there are
 * few possible errors
 *
 * Side Effects:
 * gsSynthObject.m_sChannel[nChannel].m_nPitchBendSensitivity
 * (or m_nFinePitch or m_nCoarsePitch)
 * will be updated if the proper RPN message is received.
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMUpdateRPNStateMachine (S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 controller, EAS_U8 value)
{
    S_SYNTH_CHANNEL *pChannel;

#ifdef _DEBUG_VM
    if (channel >= NUM_SYNTH_CHANNELS)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMUpdateRPNStateMachines: error, %d invalid channel number\n",
            channel); */ }
        return EAS_FAILURE;
    }
#endif

    pChannel = &(pSynth->channels[channel]);

    switch (controller)
    {
    case MIDI_CONTROLLER_SELECT_NRPN_MSB:
    case MIDI_CONTROLLER_SELECT_NRPN_LSB:
        pChannel->registeredParam = DEFAULT_REGISTERED_PARAM;
        break;
    case MIDI_CONTROLLER_SELECT_RPN_MSB:
        pChannel->registeredParam =
            (pChannel->registeredParam & 0x7F) | (value<<7);
        break;
    case MIDI_CONTROLLER_SELECT_RPN_LSB:
        pChannel->registeredParam =
            (pChannel->registeredParam & 0x7F00) | value;
        break;
    case MIDI_CONTROLLER_ENTER_DATA_MSB:
        switch (pChannel->registeredParam)
        {
        case 0:
            pChannel->pitchBendSensitivity = value * 100;
            break;
        case 1:
            /*lint -e{702} <avoid division for performance reasons>*/
            pChannel->finePitch = (EAS_I8)((((value << 7) - 8192) * 100) >> 13);
            break;
        case 2:
            pChannel->coarsePitch = (EAS_I8)(value - 64);
            break;
        default:
            break;
        }
        break;
    case MIDI_CONTROLLER_ENTER_DATA_LSB:
        switch (pChannel->registeredParam)
        {
        case 0:
            //ignore lsb
            break;
        case 1:
            //ignore lsb
            break;
        case 2:
            //ignore lsb
            break;
        default:
            break;
        }
        break;
    default:
        return EAS_FAILURE; //not a RPN related controller
    }

    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMUpdateStaticChannelParameters()
 *----------------------------------------------------------------------------
 * Purpose:
 * Update all of the static channel parameters for channels that have had
 * a controller change values
 * Or if the synth has signalled that all channels must forcibly
 * be updated
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * none
 *
 * Side Effects:
 * - psSynthObject->m_sChannel[].m_nStaticGain and m_nStaticPitch
 * are updated for channels whose controller values have changed
 * or if the synth has signalled that all channels must forcibly
 * be updated
 *----------------------------------------------------------------------------
*/
void VMUpdateStaticChannelParameters (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth)
{
    EAS_INT channel;

    if (pSynth->synthFlags & SYNTH_FLAG_UPDATE_ALL_CHANNEL_PARAMETERS)
    {
        /*
        the synth wants us to forcibly update all channel
        parameters. This event occurs when we are about to
        finish resetting the synth
        */
        for (channel = 0; channel < NUM_SYNTH_CHANNELS; channel++)
        {
#ifdef _HYBRID_SYNTH
            if (pSynth->channels[channel].regionIndex & FLAG_RGN_IDX_FM_SYNTH)
                pSecondarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
            else
                pPrimarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
#else
            pPrimarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
#endif
        }

        /*
        clear the flag to indicates we have now forcibly
        updated all channel parameters
        */
        pSynth->synthFlags &= ~SYNTH_FLAG_UPDATE_ALL_CHANNEL_PARAMETERS;
    }
    else
    {

        /* only update channel params if signalled by a channel flag */
        for (channel = 0; channel < NUM_SYNTH_CHANNELS; channel++)
        {
            if ( 0 != (pSynth->channels[channel].channelFlags & CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS))
            {
#ifdef _HYBRID_SYNTH
                if (pSynth->channels[channel].regionIndex & FLAG_RGN_IDX_FM_SYNTH)
                    pSecondarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
                else
                    pPrimarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
#else
                pPrimarySynth->pfUpdateChannel(pVoiceMgr, pSynth, (EAS_U8) channel);
#endif
            }
        }

    }

    return;
}

/*----------------------------------------------------------------------------
 * VMFindProgram()
 *----------------------------------------------------------------------------
 * Purpose:
 * Look up an individual program in sound library. This function
 * searches the bank list for a program, then the individual program
 * list.
 *
 * Inputs:
 *
 * Outputs:
 *----------------------------------------------------------------------------
*/
static EAS_RESULT VMFindProgram (const S_EAS *pEAS, EAS_U32 bank, EAS_U8 programNum, EAS_U32 *pRegionIndex)
{
    EAS_U32 locale;
    const S_PROGRAM *p;
    EAS_U16 i;
    EAS_U32 regionIndex;

    /* make sure we have a valid sound library */
    if (pEAS == NULL)
        return EAS_FAILURE;

    /* search the banks */
    for (i = 0; i <  pEAS->numBanks; i++)
    {
        if (bank == (EAS_U32) pEAS->pBanks[i].locale)
        {
            regionIndex = pEAS->pBanks[i].regionIndex[programNum];
            if (regionIndex != INVALID_REGION_INDEX)
            {
                *pRegionIndex = regionIndex;
                return EAS_SUCCESS;
            }
            break;
        }
    }

    /* establish locale */
    locale = ( bank << 8) | programNum;

    /* search for program */
    for (i = 0, p = pEAS->pPrograms; i < pEAS->numPrograms; i++, p++)
    {
        if (p->locale == locale)
        {
            *pRegionIndex = p->regionIndex;
            return EAS_SUCCESS;
        }
    }

    return EAS_FAILURE;
}

#ifdef DLS_SYNTHESIZER
/*----------------------------------------------------------------------------
 * VMFindDLSProgram()
 *----------------------------------------------------------------------------
 * Purpose:
 * Look up an individual program in sound library. This function
 * searches the bank list for a program, then the individual program
 * list.
 *
 * Inputs:
 *
 * Outputs:
 *----------------------------------------------------------------------------
*/
static EAS_RESULT VMFindDLSProgram (const S_DLS *pDLS, EAS_U32 bank, EAS_U8 programNum, EAS_U32 *pRegionIndex)
{
    EAS_U32 locale;
    const S_PROGRAM *p;
    EAS_U16 i;

    /* make sure we have a valid sound library */
    if (pDLS == NULL)
        return EAS_FAILURE;

    /* establish locale */
    locale = (bank << 8) | programNum;

    /* search for program */
    for (i = 0, p = pDLS->pDLSPrograms; i < pDLS->numDLSPrograms; i++, p++)
    {
        if (p->locale == locale)
        {
            *pRegionIndex = p->regionIndex;
            return EAS_SUCCESS;
        }
    }

    return EAS_FAILURE;
}

/* MIDIBN local modification (listed in README.txt, "Local changes"). Second DLS lookup for VMProgramChange, used only after
 * the exact-bank lookup failed. The player moves a DLS file's General MIDI bank 0 to the default melodic bank (0x79) and its
 * drum kits to the default rhythm bank (0x78) (sonivox_midi_stream.c, MIDIBN_RemapPrograms), but a MIDI file often selects
 * bank 0 (Bank Select MSB 0) or a bank the DLS lacks; the exact-bank lookup then failed and the built-in sound played
 * instead of the DLS one. Order: the default bank with the same LSB variation (only when the MSB is 0), then the default
 * bank's plain program. The default bank is the one the ROM fallback below uses (rhythm or melodic channel). */
static EAS_RESULT VMFindDLSDefaultBank (const S_SYNTH *pSynth, const S_SYNTH_CHANNEL *pChannel, EAS_U32 bank, EAS_U8 programNum, EAS_U32 *pRegionIndex)
{
    EAS_U32 base = (pChannel->channelFlags & CHANNEL_FLAG_RHYTHM_CHANNEL) ? DEFAULT_RHYTHM_BANK_NUMBER : DEFAULT_MELODY_BANK_NUMBER;

    if ((bank & 0xFF00) == 0 && (bank & 0x00FF) != 0 && VMFindDLSProgram(pSynth->pDLS, base | (bank & 0x00FF), programNum, pRegionIndex) == EAS_SUCCESS)
        return EAS_SUCCESS;
    if (bank != base && VMFindDLSProgram(pSynth->pDLS, base, programNum, pRegionIndex) == EAS_SUCCESS)
        return EAS_SUCCESS;
    return EAS_FAILURE;
}
#endif

/*----------------------------------------------------------------------------
 * VMProgramChange()
 *----------------------------------------------------------------------------
 * Purpose:
 * Change the instrument (program) for the given channel.
 *
 * Depending on the program number, and the bank selected for this channel, the
 * program may be in ROM, RAM (from SMAF or CMX related RAM wavetable), or
 * Alternate wavetable (from mobile DLS or other DLS file)
 *
 * This function figures out what wavetable should be used, and sets it up as the
 * wavetable to use for this channel. Also the channel may switch from a melodic
 * channel to a rhythm channel, or vice versa.
 *
 * Inputs:
 *
 * Outputs:
 * Side Effects:
 * gsSynthObject.m_sChannel[nChannel].m_nProgramNumber is likely changed
 * gsSynthObject.m_sChannel[nChannel].m_psEAS may be changed
 * gsSynthObject.m_sChannel[nChannel].m_bRhythmChannel may be changed
 *
 *----------------------------------------------------------------------------
*/
/*lint -esym(715, pVoiceMgr) reserved for future use */
void VMProgramChange (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_U8 channel, EAS_U8 program)
{
    S_SYNTH_CHANNEL *pChannel;
    EAS_U32 bank;
    EAS_U32 regionIndex;

#ifdef _DEBUG_VM
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "VMProgramChange: vSynthNum=%d, channel=%d, program=%d\n", pSynth->vSynthNum, channel, program); */ }
#endif

    /* setup pointer to MIDI channel data */
    pChannel = &pSynth->channels[channel];
    bank = pChannel->bankNum;

    /* allow channels to switch between being melodic or rhythm channels, using GM2 CC values */
    if ((bank & 0xFF00) == DEFAULT_RHYTHM_BANK_NUMBER)
    {
        /* make it a rhythm channel */
        pChannel->channelFlags |= CHANNEL_FLAG_RHYTHM_CHANNEL;
    }
    else if ((bank & 0xFF00) == DEFAULT_MELODY_BANK_NUMBER)
    {
        /* make it a melody channel */
        pChannel->channelFlags &= ~CHANNEL_FLAG_RHYTHM_CHANNEL;
    }

    regionIndex = DEFAULT_REGION_INDEX;

#ifdef EXTERNAL_AUDIO
    /* give the external audio interface a chance to handle it */
    if (pSynth->cbProgChgFunc != NULL)
    {
        S_EXT_AUDIO_PRG_CHG prgChg;
        prgChg.channel = channel;
        prgChg.bank = (EAS_U16) bank;
        prgChg.program = program;
        if (pSynth->cbProgChgFunc(pSynth->pExtAudioInstData, &prgChg))
            pChannel->channelFlags |= CHANNEL_FLAG_EXTERNAL_AUDIO;
    }

#endif


#ifdef DLS_SYNTHESIZER
    /* first check for DLS program that may overlay the internal instrument */
    if (VMFindDLSProgram(pSynth->pDLS, bank, program, &regionIndex) != EAS_SUCCESS
        && VMFindDLSDefaultBank(pSynth, pChannel, bank, program, &regionIndex) != EAS_SUCCESS)   /* MIDIBN local modification */
#endif

    /* braces to support 'if' clause above */
    {
#ifdef DLS_SYNTHESIZER
        if (pSynth->pDLS != NULL)
            pVoiceMgr->midibnDlsMissing++;   /* MIDIBN local modification (live counter): not in the loaded bank, the built-in sound is used */
#endif

        /* look in the internal banks */
        if (VMFindProgram(pSynth->pEAS, bank, program, &regionIndex) != EAS_SUCCESS)

        /* fall back to default bank */
        {
            pVoiceMgr->midibnBankFallback++;   /* MIDIBN local modification (live counter) */
            if (pSynth->channels[channel].channelFlags & CHANNEL_FLAG_RHYTHM_CHANNEL)
                bank = DEFAULT_RHYTHM_BANK_NUMBER;
            else
                bank = DEFAULT_MELODY_BANK_NUMBER;

            if (VMFindProgram(pSynth->pEAS, bank, program, &regionIndex) != EAS_SUCCESS)

            /* switch to program 0 in the default bank */
            {
                pVoiceMgr->midibnNoInstrument++;   /* MIDIBN local modification (live counter) */
                if (VMFindProgram(pSynth->pEAS, bank, 0, &regionIndex) != EAS_SUCCESS)
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_WARNING, "VMProgramChange: No program @ %03d:%03d:%03d\n",
                        (bank >> 8) & 0x7f, bank & 0x7f, program); */ }
            }
        }
    }

    /* we have our new program change for this channel */
    pChannel->programNum = program;
    pChannel->regionIndex = regionIndex;

    /*
    set a channel flag to request parameter updates
    for all the voices associated with this channel
    */
    pChannel->channelFlags |= CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;

    return;
}

/*----------------------------------------------------------------------------
 * VMAddSamples()
 *----------------------------------------------------------------------------
 * Purpose:
 * Synthesize the requested number of samples (block based processing)
 *
 * Inputs:
 * nNumSamplesToAdd - number of samples to write to buffer
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * number of voices rendered
 *
 * Side Effects:
 * - samples are added to the presently free buffer
 *
 *----------------------------------------------------------------------------
*/
EAS_I32 VMAddSamples (S_VOICE_MGR *pVoiceMgr, EAS_I32 *pMixBuffer, EAS_I32 numSamples)
{
    S_SYNTH *pSynth;
    EAS_INT voicesRendered;
    EAS_INT voiceNum;
    EAS_BOOL done;

#ifdef  _REVERB
    EAS_PCM *pReverbSendBuffer;
#endif  // ifdef    _REVERB

#ifdef  _CHORUS
    EAS_PCM *pChorusSendBuffer;
#endif  // ifdef    _CHORUS

    voicesRendered = 0;
    pVoiceMgr->midibnScoreValid = 0;   /* MIDIBN local modification: every level changes and the muting voices end */
    pVoiceMgr->midibnBehindCuts = 0;   /* */
    for (voiceNum = 0; voiceNum < VM_VOICE_END(pVoiceMgr); voiceNum++)   /* MIDIBN local modification (was MAX_SYNTH_VOICES) */
    {

        /* retarget stolen voices */
        if ((pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateStolen) && (pVoiceMgr->voices[voiceNum].gain <= 0))
            VMRetargetStolenVoice(pVoiceMgr, voiceNum);

        /* get pointer to virtual synth */
        pSynth = pVoiceMgr->pSynth[pVoiceMgr->voices[voiceNum].channel >> 4];

        /* synthesize active voices */
        if (pVoiceMgr->voices[voiceNum].voiceState != eVoiceStateFree)
        {
            done = GetSynthPtr(voiceNum)->pfUpdateVoice(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum], GetAdjustedVoiceNum(voiceNum), pMixBuffer, numSamples);
            voicesRendered++;
            /* MIDIBN local modification: count the blocks this note has played, up to MIDIBN_YOUNG_BLOCKS (the
             * steal score keeps a note that has played fewer blocks for last); a freed voice is reset to 0 by InitVoice */
            if (pVoiceMgr->voices[voiceNum].age < MIDIBN_YOUNG_BLOCKS)
                pVoiceMgr->voices[voiceNum].age++;

            /* voice is finished */
            if (done == EAS_TRUE)
            {
                /* set gain of stolen voice to zero so it will be restarted */
                if (pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateStolen)
                    pVoiceMgr->voices[voiceNum].gain = 0;

                /* or return it to the free voice pool */
                else
                    VMFreeVoice(pVoiceMgr, pSynth, &pVoiceMgr->voices[voiceNum]);
            }

            /* if this voice is scheduled to be muted, set the mute flag */
            if (pVoiceMgr->voices[voiceNum].voiceFlags & VOICE_FLAG_DEFER_MUTE)
            {
                pVoiceMgr->voices[voiceNum].voiceFlags &= ~(VOICE_FLAG_DEFER_MUTE | VOICE_FLAG_DEFER_MIDI_NOTE_OFF |
                    VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL);   /* MIDIBN local modification: also this flag */
                VMMuteVoice(pVoiceMgr, voiceNum);
            }

            /* if voice just started, advance state to play */
            if (pVoiceMgr->voices[voiceNum].voiceState == eVoiceStateStart)
                pVoiceMgr->voices[voiceNum].voiceState = eVoiceStatePlay;
        }
    }

    /* MIDIBN local modification: let voiceEnd fall back below the voices that have ended */
    while (pVoiceMgr->voiceEnd > 0 && pVoiceMgr->voices[pVoiceMgr->voiceEnd - 1].voiceState == eVoiceStateFree)
        pVoiceMgr->voiceEnd--;

    return voicesRendered;
}

/*----------------------------------------------------------------------------
 * VMRender()
 *----------------------------------------------------------------------------
 * Purpose:
 * This routine renders a frame of audio
 *
 * Inputs:
 * psEASData        - pointer to overall EAS data structure
 *
 * Outputs:
 * pVoicesRendered  - number of voices rendered this frame
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMRender (S_VOICE_MGR *pVoiceMgr, EAS_I32 numSamples, EAS_I32 *pMixBuffer, EAS_I32 *pVoicesRendered)
{
    S_SYNTH *pSynth;
    EAS_INT i;
    EAS_INT channel;

#ifdef _CHECKED_BUILD
    SanityCheck(pVoiceMgr);
#endif

    /* update MIDI channel parameters */
    *pVoicesRendered = 0;
    for (i = 0; i < MAX_VIRTUAL_SYNTHESIZERS; i++)
    {
        if (pVoiceMgr->pSynth[i] != NULL)
            VMUpdateStaticChannelParameters(pVoiceMgr, pVoiceMgr->pSynth[i]);
    }

    /* synthesize a buffer of audio */
    *pVoicesRendered = VMAddSamples(pVoiceMgr, pMixBuffer, numSamples);

    /*
     * check for deferred note-off messages
     * If flag is set, that means one or more voices are expecting deferred
     * midi note-off messages because the midi note-on and corresponding midi
     * note-off requests occurred during the same update interval. The goal
     * is the defer the note-off request so that the note can at least start.
    */
    for (i = 0; i < MAX_VIRTUAL_SYNTHESIZERS; i++)
    {
        pSynth = pVoiceMgr->pSynth[i];

        if (pSynth== NULL)
            continue;

        if (pSynth->synthFlags & SYNTH_FLAG_DEFERRED_MIDI_NOTE_OFF_PENDING)
            VMDeferredStopNote(pVoiceMgr, pSynth);

        /* check if we need to reset the synth */
        if ((pSynth->synthFlags & SYNTH_FLAG_RESET_IS_REQUESTED) &&
            (pSynth->numActiveVoices == 0))
        {
            /*
            complete the process of resetting the synth now that
            all voices have muted
            */
#ifdef _DEBUG_VM
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_INFO, "VMAddSamples: complete the reset process\n"); */ }
#endif

            VMInitializeAllChannels(pVoiceMgr, pSynth);
            VMInitializeAllVoices(pVoiceMgr, pSynth->vSynthNum);

            /* clear the reset flag */
            pSynth->synthFlags &= ~SYNTH_FLAG_RESET_IS_REQUESTED;
        }

        /* clear channel update flags */
        for (channel = 0; channel < NUM_SYNTH_CHANNELS; channel++)
            pSynth->channels[channel].channelFlags &= ~CHANNEL_FLAG_UPDATE_CHANNEL_PARAMETERS;

        }

#ifdef _CHECKED_BUILD
    SanityCheck(pVoiceMgr);
#endif

    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMInitWorkload()
 *----------------------------------------------------------------------------
 * Purpose:
 * Clears the workload counter
 *
 * Inputs:
 * pVoiceMgr            - pointer to instance data
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void VMInitWorkload (S_VOICE_MGR *pVoiceMgr)
{
    pVoiceMgr->workload = 0;
}

/*----------------------------------------------------------------------------
 * VMSetWorkload()
 *----------------------------------------------------------------------------
 * Purpose:
 * Sets the max workload for a single frame.
 *
 * Inputs:
 * pVoiceMgr            - pointer to instance data
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void VMSetWorkload (S_VOICE_MGR *pVoiceMgr, EAS_I32 maxWorkLoad)
{
    pVoiceMgr->maxWorkLoad = maxWorkLoad;
}

/*----------------------------------------------------------------------------
 * VMCheckWorkload()
 *----------------------------------------------------------------------------
 * Purpose:
 * Checks to see if work load has been exceeded on this frame.
 *
 * Inputs:
 * pVoiceMgr            - pointer to instance data
 *
 * Outputs:
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_BOOL VMCheckWorkload (S_VOICE_MGR *pVoiceMgr)
{
    if (pVoiceMgr->maxWorkLoad > 0)
        return (EAS_BOOL) (pVoiceMgr->workload >= pVoiceMgr->maxWorkLoad);
    return EAS_FALSE;
}

/*----------------------------------------------------------------------------
 * VMActiveVoices()
 *----------------------------------------------------------------------------
 * Purpose:
 * Returns the number of active voices in the synthesizer.
 *
 * Inputs:
 * pEASData         - pointer to instance data
 *
 * Outputs:
 * Returns the number of active voices
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_I32 VMActiveVoices (S_SYNTH *pSynth)
{
    return pSynth->numActiveVoices;
}

/*----------------------------------------------------------------------------
 * VMSetPolyphony()
 *----------------------------------------------------------------------------
 * Purpose:
 * Set the virtual synth polyphony. 0 = no limit (i.e. can use
 * all available voices).
 *
 * Inputs:
 * pVoiceMgr        pointer to synthesizer data
 * polyphonyCount   desired polyphony count
 * pSynth           pointer to virtual synth
 *
 * Outputs:
 * Returns error code
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMSetPolyphony (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_I32 polyphonyCount)
{
    EAS_INT i;
    EAS_INT activeVoices;

    /* check limits */
    if (polyphonyCount < 0)
        return EAS_ERROR_PARAMETER_RANGE;

    /* zero is max polyphony */
    if ((polyphonyCount == 0) || (polyphonyCount > MAX_SYNTH_VOICES))
    {
        pSynth->maxPolyphony = 0;
        return EAS_SUCCESS;
    }

    /* set new polyphony */
    pSynth->maxPolyphony = (EAS_U16) polyphonyCount;

    /* max polyphony is minimum of virtual synth and actual synth */
    if (polyphonyCount > pVoiceMgr->maxPolyphony)
        polyphonyCount = pVoiceMgr->maxPolyphony;

    /* if SP-MIDI mode, update the channel muting */
    if (pSynth->synthFlags & SYNTH_FLAG_SP_MIDI_ON)
        VMMIPUpdateChannelMuting(pVoiceMgr, pSynth);
    else
        pSynth->poolAlloc[0] = (EAS_U16) polyphonyCount;

    /* are we under polyphony limit? */
    if (pSynth->numActiveVoices <= polyphonyCount)
        return EAS_SUCCESS;

    /* count the number of active voices */
    activeVoices = 0;
    for (i = 0; i < pVoiceMgr->midibnVoiceCap; i++)   /* MIDIBN: was MAX_SYNTH_VOICES */
    {
        /* this synth? */
        if (GET_VSYNTH(pVoiceMgr->voices[i].nextChannel) != pSynth->vSynthNum)
            continue;

        /* is voice active? */
        if ((pVoiceMgr->voices[i].voiceState != eVoiceStateFree) && (pVoiceMgr->voices[i].voiceState != eVoiceStateMuting))
            activeVoices++;
    }

    /* we may have to mute voices to reach new target */
    while (activeVoices > polyphonyCount)
    {
        S_SYNTH_VOICE *pVoice;
        EAS_I32 currentPriority, bestPriority;
        EAS_INT bestCandidate;

        /* find the lowest priority voice */
        bestPriority = bestCandidate = -1;
        for (i = 0; i < pVoiceMgr->midibnVoiceCap; i++)   /* MIDIBN: was MAX_SYNTH_VOICES */
        {
            pVoice = &pVoiceMgr->voices[i];

            /* this synth? */
            if (GET_VSYNTH(pVoice->nextChannel) != pSynth->vSynthNum)
                continue;

            /* if voice is stolen or just started, reduce the likelihood it will be stolen */
            if (( pVoice->voiceState == eVoiceStateStolen) || (pVoice->voiceFlags & VOICE_FLAG_NO_SAMPLES_SYNTHESIZED_YET))
            {
                /* include velocity */
                currentPriority = 128 - pVoice->nextVelocity;

                /* include channel priority */
                currentPriority += pSynth->channels[GET_CHANNEL(pVoice->nextChannel)].pool << CHANNEL_PRIORITY_STEAL_WEIGHT;
            }
            else
            {
                /* include age */
                currentPriority = (EAS_I32) pVoiceMgr->midibnAge[i] << NOTE_AGE_STEAL_WEIGHT;   /* MIDIBN local modification (was pVoice->age) */

                /* include note gain -higher gain is lower steal value */
                /*lint -e{704} use shift for performance */
                currentPriority += ((32768 >> (12 - NOTE_GAIN_STEAL_WEIGHT)) + 256) -
                    ((EAS_I32) pVoice->gain >> (12 - NOTE_GAIN_STEAL_WEIGHT));

                /* include channel priority */
                currentPriority += pSynth->channels[GET_CHANNEL(pVoice->nextChannel)].pool << CHANNEL_PRIORITY_STEAL_WEIGHT;
            }

            /* is this the best choice so far? */
            if (currentPriority > bestPriority)
            {
                bestPriority = currentPriority;
                bestCandidate = i;
            }
        }

        /* shutdown best candidate */
        if (bestCandidate < 0)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_WARNING, "VMSetPolyphony: Unable to reduce polyphony\n"); */ }
            break;
        }

        /* shut down this voice */
        VMMuteVoice(pVoiceMgr, bestCandidate);
        activeVoices--;
    }

    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMSetPriority()
 *----------------------------------------------------------------------------
 * Purpose:
 * Set the virtual synth priority
 *
 * Inputs:
 * pVoiceMgr        pointer to synthesizer data
 * priority         new priority
 * pSynth           pointer to virtual synth
 *
 * Outputs:
 * Returns error code
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
/*lint -esym(715, pVoiceMgr) reserved for future use */
EAS_RESULT VMSetPriority (S_VOICE_MGR *pVoiceMgr, S_SYNTH *pSynth, EAS_I32 priority)
{
    pSynth->priority = (EAS_U8) priority ;
    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMSetVolume()
 *----------------------------------------------------------------------------
 * Purpose:
 * Set the master volume for this synthesizer for this sequence.
 *
 * Inputs:
 * nSynthVolume - the desired master volume
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *
 * Side Effects:
 * overrides any previously set master volume from sysex
 *
 *----------------------------------------------------------------------------
*/
void VMSetVolume (S_SYNTH *pSynth, EAS_U16 masterVolume)
{
    pSynth->masterVolume = masterVolume;
    pSynth->synthFlags |= SYNTH_FLAG_UPDATE_ALL_CHANNEL_PARAMETERS;
}

/*----------------------------------------------------------------------------
 * VMSetPitchBendRange()
 *----------------------------------------------------------------------------
 * Set the pitch bend range for the given channel.
 *----------------------------------------------------------------------------
*/
void VMSetPitchBendRange (S_SYNTH *pSynth, EAS_INT channel, EAS_I16 pitchBendRange)
{
    pSynth->channels[channel].pitchBendSensitivity = pitchBendRange;
}

/*----------------------------------------------------------------------------
 * VMValidateEASLib()
 *----------------------------------------------------------------------------
 * Validates an EAS library
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMValidateEASLib (EAS_SNDLIB_HANDLE pEAS)
{
    /* validate the sound library */
    if (pEAS)
    {
        if (pEAS->identifier != _EAS_LIBRARY_VERSION)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMValidateEASLib: Sound library mismatch in sound library: Read 0x%08x, expected 0x%08x\n",
                pEAS->identifier, _EAS_LIBRARY_VERSION); */ }
            return EAS_ERROR_SOUND_LIBRARY;
        }

        /* check sample rate */
#if defined (MIDIBN_SV_MULTI_RATE)   /* MIDIBN: the built-in bank's 22,050; another row plays it rescaled */
        if ((pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK) != 22050)
#elif defined (MIDIBN_SONIVOX_FOREIGN_RATE_BANK)   /* MIDIBN local modification, Trial 20 measurement variant only (see eas_wtsynth.c) */
        if (((pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK) != _OUTPUT_SAMPLE_RATE) && ((pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK) != 22050))
#else
        if ((pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK) != _OUTPUT_SAMPLE_RATE)
#endif
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMValidateEASLib: Sample rate mismatch in sound library: Read %lu, expected %lu\n",
                pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK, _OUTPUT_SAMPLE_RATE); */ }
            return EAS_ERROR_SOUND_LIBRARY;
        }

#ifdef _WT_SYNTH
        /* check sample bit depth */
#ifdef _8_BIT_SAMPLES
        if (pEAS->libAttr & LIB_FORMAT_16_BIT_SAMPLES)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMValidateEASLib: Expected 8-bit samples and found 16-bit\n",
                pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK, _OUTPUT_SAMPLE_RATE); */ }
            return EAS_ERROR_SOUND_LIBRARY;
        }
#endif
#ifdef _16_BIT_SAMPLES
        if ((pEAS->libAttr & LIB_FORMAT_16_BIT_SAMPLES) == 0)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMValidateEASLib: Expected 16-bit samples and found 8-bit\n",
                pEAS->libAttr & LIBFORMAT_SAMPLE_RATE_MASK, _OUTPUT_SAMPLE_RATE); */ }
            return EAS_ERROR_SOUND_LIBRARY;
        }
#endif
#endif
    }

    return EAS_SUCCESS;
}

/*----------------------------------------------------------------------------
 * VMSetEASLib()
 *----------------------------------------------------------------------------
 * Purpose:
 * Sets the EAS library to be used by the synthesizer
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMSetEASLib (S_SYNTH *pSynth, EAS_SNDLIB_HANDLE pEAS)
{
    EAS_RESULT result;

    result = VMValidateEASLib(pEAS);
    if (result != EAS_SUCCESS)
        return result;

    pSynth->pEAS = pEAS;
    return EAS_SUCCESS;
}

#ifdef DLS_SYNTHESIZER
/*----------------------------------------------------------------------------
 * VMSetDLSLib()
 *----------------------------------------------------------------------------
 * Purpose:
 * Sets the DLS library to be used by the synthesizer
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMSetDLSLib (S_SYNTH *pSynth, EAS_DLSLIB_HANDLE pDLS)
{
    pSynth->pDLS = pDLS;
    return EAS_SUCCESS;
}
#endif

/*----------------------------------------------------------------------------
 * VMSetTranposition()
 *----------------------------------------------------------------------------
 * Purpose:
 * Sets the global key transposition used by the synthesizer.
 * Transposes all melodic instruments up or down by the specified
 * amount. Range is limited to +/-12 semitones.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 *
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void VMSetTranposition (S_SYNTH *pSynth, EAS_I32 transposition)
{
    pSynth->globalTranspose = (EAS_I8) transposition;
}

/*----------------------------------------------------------------------------
 * VMMIDIShutdown()
 *----------------------------------------------------------------------------
 * Purpose:
 * Clean up any Synth related system issues.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * None
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void VMMIDIShutdown (S_EAS_DATA *pEASData, S_SYNTH *pSynth)
{
    EAS_INT vSynthNum;

    /* decrement reference count, free if all references are gone */
    if (--pSynth->refCount > 0)
        return;

    vSynthNum = pSynth->vSynthNum;

    /* cleanup DLS load */
#ifdef DLS_SYNTHESIZER
    /*lint -e{550} result used only in debugging code */
    if (pSynth->pDLS != NULL)
    {
        EAS_RESULT result;
        if ((result = DLSCleanup(pEASData->hwInstData, pSynth->pDLS)) != EAS_SUCCESS)
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMMIDIShutdown: Error %ld cleaning up DLS collection\n", result); */ }
        pSynth->pDLS = NULL;
    }
#endif

    VMReset(pEASData->pVoiceMgr, pSynth, EAS_TRUE);

    /* check Configuration Module for static memory allocation */
    if (!pEASData->staticMemoryModel)
        EAS_HWFree(pEASData->hwInstData, pSynth);

    /* clear pointer to MIDI state */
    pEASData->pVoiceMgr->pSynth[vSynthNum] = NULL;
}

/*----------------------------------------------------------------------------
 * VMShutdown()
 *----------------------------------------------------------------------------
 * Purpose:
 * Clean up any Synth related system issues.
 *
 * Inputs:
 * psEASData - pointer to overall EAS data structure
 *
 * Outputs:
 * None
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
void VMShutdown (S_EAS_DATA *pEASData)
{

    /* don't free a NULL pointer */
    if (pEASData->pVoiceMgr == NULL)
        return;

#ifdef DLS_SYNTHESIZER
    /* if we have a global DLS collection, clean it up */
    if (pEASData->pVoiceMgr->pGlobalDLS)
    {
        DLSCleanup(pEASData->hwInstData, pEASData->pVoiceMgr->pGlobalDLS);
        pEASData->pVoiceMgr->pGlobalDLS = NULL;
    }
#endif

    /* MIDIBN local modification: the per-voice tables */
    if (pEASData->pVoiceMgr->midibnVoiceBlock != NULL)
        EAS_HWFree(pEASData->hwInstData, pEASData->pVoiceMgr->midibnVoiceBlock);
    pEASData->pVoiceMgr->midibnVoiceBlock = NULL;

    /* check Configuration Module for static memory allocation */
    if (!pEASData->staticMemoryModel)
        EAS_HWFree(pEASData->hwInstData, pEASData->pVoiceMgr);
    pEASData->pVoiceMgr = NULL;
}

#ifdef EXTERNAL_AUDIO
/*----------------------------------------------------------------------------
 * EAS_RegExtAudioCallback()
 *----------------------------------------------------------------------------
 * Register a callback for external audio processing
 *----------------------------------------------------------------------------
*/
void VMRegExtAudioCallback (S_SYNTH *pSynth, EAS_VOID_PTR pInstData, EAS_EXT_PRG_CHG_FUNC cbProgChgFunc, EAS_EXT_EVENT_FUNC cbEventFunc)
{
    pSynth->pExtAudioInstData = pInstData;
    pSynth->cbProgChgFunc = cbProgChgFunc;
    pSynth->cbEventFunc = cbEventFunc;
}

/*----------------------------------------------------------------------------
 * VMGetMIDIControllers()
 *----------------------------------------------------------------------------
 * Returns the MIDI controller values on the specified channel
 *----------------------------------------------------------------------------
*/
void VMGetMIDIControllers (S_SYNTH *pSynth, EAS_U8 channel, S_MIDI_CONTROLLERS *pControl)
{
    pControl->modWheel = pSynth->channels[channel].modWheel;
    pControl->volume = pSynth->channels[channel].volume;
    pControl->pan = pSynth->channels[channel].pan;
    pControl->expression = pSynth->channels[channel].expression;
    pControl->channelPressure = pSynth->channels[channel].channelPressure;

#ifdef _REVERB
    pControl->reverbSend = pSynth->channels[channel].reverbSend;
#endif

#ifdef _CHORUSE
    pControl->chorusSend = pSynth->channels[channel].chorusSend;
#endif
}
#endif

#ifdef _SPLIT_ARCHITECTURE
/*----------------------------------------------------------------------------
 * VMStartFrame()
 *----------------------------------------------------------------------------
 * Purpose:
 * Starts an audio frame
 *
 * Inputs:
 *
 * Outputs:
 * Returns true if EAS_MixEnginePrep should be called (onboard mixing)
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_BOOL VMStartFrame (S_EAS_DATA *pEASData)
{

    /* init counter for voices starts in split architecture */
#ifdef MAX_VOICE_STARTS
    pVoiceMgr->numVoiceStarts = 0;
#endif

    return pFrameInterface->pfStartFrame(pEASData->pVoiceMgr->pFrameBuffer);
}

/*----------------------------------------------------------------------------
 * VMEndFrame()
 *----------------------------------------------------------------------------
 * Purpose:
 * Stops an audio frame
 *
 * Inputs:
 *
 * Outputs:
 * Returns true if EAS_MixEnginePost should be called (onboard mixing)
 *
 * Side Effects:
 *
 *----------------------------------------------------------------------------
*/
EAS_BOOL VMEndFrame (S_EAS_DATA *pEASData)
{

    return pFrameInterface->pfEndFrame(pEASData->pVoiceMgr->pFrameBuffer, pEASData->pMixBuffer, pEASData->masterGain);
}
#endif

#ifdef TEST_HARNESS
/*----------------------------------------------------------------------------
 * SanityCheck()
 *----------------------------------------------------------------------------
*/
EAS_RESULT VMSanityCheck (EAS_DATA_HANDLE pEASData)
{
    S_SYNTH_VOICE *pVoice;
    S_SYNTH *pSynth;
    EAS_INT i;
    EAS_INT j;
    EAS_INT freeVoices;
    EAS_INT activeVoices;
    EAS_INT playingVoices;
    EAS_INT stolenVoices;
    EAS_INT releasingVoices;
    EAS_INT mutingVoices;
    EAS_INT poolCount[MAX_VIRTUAL_SYNTHESIZERS][NUM_SYNTH_CHANNELS];
    EAS_INT vSynthNum;
    EAS_RESULT result = EAS_SUCCESS;

    /* initialize counts */
    EAS_HWMemSet(poolCount, 0, sizeof(poolCount));
    freeVoices = activeVoices = playingVoices = stolenVoices = releasingVoices = mutingVoices = 0;

    /* iterate through all voices */
    for (i = 0; i < pEASData->pVoiceMgr->midibnVoiceCap; i++)   /* MIDIBN: was MAX_SYNTH_VOICES */
    {
        pVoice = &pEASData->pVoiceMgr->voices[i];
        if (pVoice->voiceState != eVoiceStateFree)
        {
            vSynthNum = GET_VSYNTH(pVoice->channel);
            if (vSynthNum >= MAX_VIRTUAL_SYNTHESIZERS)
            {
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMSanityCheck: Voice %d has invalid virtual synth number %d\n", i, vSynthNum); */ }
                result = EAS_FAILURE;
                continue;
            }
            pSynth = pEASData->pVoiceMgr->pSynth[vSynthNum];

            switch (pVoice->voiceState)
            {
                case eVoiceStateMuting:
                    activeVoices++;
                    mutingVoices++;
                    break;

                case eVoiceStateStolen:
                    vSynthNum = GET_VSYNTH(pVoice->nextChannel);
                    if (vSynthNum >= MAX_VIRTUAL_SYNTHESIZERS)
                    {
                        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMSanityCheck: Voice %d has invalid virtual synth number %d\n", i, vSynthNum); */ }
                        result = EAS_FAILURE;
                        continue;
                    }
                    pSynth = pEASData->pVoiceMgr->pSynth[vSynthNum];
                    activeVoices++;
                    stolenVoices++;
                    poolCount[vSynthNum][pSynth->channels[GET_CHANNEL(pVoice->nextChannel)].pool]++;
                    break;

                case eVoiceStateStart:
                case eVoiceStatePlay:
                    activeVoices++;
                    playingVoices++;
                    poolCount[vSynthNum][pSynth->channels[GET_CHANNEL(pVoice->channel)].pool]++;
                    break;

                case eVoiceStateRelease:
                    activeVoices++;
                    releasingVoices++;
                    poolCount[vSynthNum][pSynth->channels[GET_CHANNEL(pVoice->channel)].pool]++;
                    break;

                default:
                    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMSanityCheck : voice %d in invalid state\n", i); */ }
                    result = EAS_FAILURE;
                    break;
            }
        }

        /* count free voices */
        else
            freeVoices++;
    }

    /* dump state info */
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d free\n", freeVoices); */ }
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d active\n", activeVoices); */ }
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d playing\n", playingVoices); */ }
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d releasing\n", releasingVoices); */ }
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d muting\n", mutingVoices); */ }
    { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "%d stolen\n", stolenVoices); */ }

    if (pEASData->pVoiceMgr->activeVoices != activeVoices)
    {
        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "Active voice mismatch was %d should be %d\n",
            pEASData->pVoiceMgr->activeVoices, activeVoices); */ }
        result = EAS_FAILURE;
    }

    /* check virtual synth status */
    for (i = 0; i < MAX_VIRTUAL_SYNTHESIZERS; i++)
    {
        if (pEASData->pVoiceMgr->pSynth[i] == NULL)
            continue;

        { /* dpp: EAS_ReportEx(_EAS_SEVERITY_DETAIL, "Synth %d numActiveVoices: %d\n", i, pEASData->pVoiceMgr->pSynth[i]->numActiveVoices); */ }
        if (pEASData->pVoiceMgr->pSynth[i]->numActiveVoices > MAX_SYNTH_VOICES)
        {
            { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "VMSanityCheck: Synth %d illegal count for numActiveVoices: %d\n", i, pEASData->pVoiceMgr->pSynth[i]->numActiveVoices); */ }
            result = EAS_FAILURE;
        }
        for (j = 0; j < NUM_SYNTH_CHANNELS; j++)
        {
            if (poolCount[i][j] != pEASData->pVoiceMgr->pSynth[i]->poolCount[j])
            {
                { /* dpp: EAS_ReportEx(_EAS_SEVERITY_ERROR, "Pool count mismatch synth %d pool %d, was %d, should be %d\n",
                    i, j, pEASData->pVoiceMgr->pSynth[i]->poolCount[j], poolCount[i][j]); */ }
                result = EAS_FAILURE;
            }
        }
    }

    return result;
}
#endif


