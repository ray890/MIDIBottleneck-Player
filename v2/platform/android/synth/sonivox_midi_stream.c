/* The raw MIDI stream entry points of Sonivox (EAS_OpenMIDIStream, EAS_WriteMIDIStream, EAS_CloseMIDIStream).
 *
 * They are declared in the public header (host_src/eas.h) but their source is not part of the open-source release in
 * Android's external/sonivox (only the prebuilt libraries of the original vendor contain them; Android itself only plays
 * MIDI files through this library). This file is MIDIBottleneck Player's own implementation of those three functions
 * on top of Sonivox's internal MIDI parser, written for this player (it is the player's own code, not part of the
 * vendored Sonivox files), following how Sonivox's own SMF reader feeds the synth
 * (lib_src/eas_smf.c: VMInitMIDI, EAS_ParseMIDIStream, VMMIDIShutdown). It is compiled with the Sonivox library
 * (v2/android/native/CMakeLists.txt) because it needs Sonivox's internal headers.
 *
 * The player uses two streams per EAS instance: the song's and the live MIDI In one. The second is opened with
 * the first as its "streamHandle" and shares its synthesizer (the same 16 channels, voices, controllers and sounds) but has
 * its own byte parser (running status, System Exclusive state), so a live key in the middle of a long song System Exclusive
 * message cannot corrupt either. A stream does not occupy one of Sonivox's four file/parser slots, so Sonivox's own
 * bookkeeping (EAS_Render, EAS_Shutdown) never sees it. Not thread-safe, like the rest of Sonivox.
 */
#include "eas.h"
#include "eas_data.h"
#include "eas_host.h"
#include "eas_miditypes.h"
#include "eas_midi.h"
#include "eas_mdls.h"
#include "eas_report.h"
#include "eas_vm_protos.h"
#include <string.h>

typedef struct
{
    S_SYNTH         *pSynth;
    S_MIDI_STREAM   midiStream;
} MIDIBN_MIDI_STREAM;

EAS_PUBLIC EAS_RESULT EAS_OpenMIDIStream (EAS_DATA_HANDLE pEASData, EAS_HANDLE *pStreamHandle, EAS_HANDLE streamHandle)
{
    MIDIBN_MIDI_STREAM *pStream;
    EAS_RESULT result;

    if (pEASData == NULL || pStreamHandle == NULL)
        return EAS_ERROR_PARAMETER_RANGE;
    *pStreamHandle = NULL;

    pStream = (MIDIBN_MIDI_STREAM *) EAS_HWMalloc(pEASData->hwInstData, (EAS_I32) sizeof(MIDIBN_MIDI_STREAM));
    if (pStream == NULL)
        return EAS_ERROR_MALLOC_FAILED;
    EAS_HWMemSet(pStream, 0, (EAS_I32) sizeof(MIDIBN_MIDI_STREAM));

    if (streamHandle != NULL)
    {
        /* "open stream or NULL for new synthesizer instance": share the synthesizer of the given stream (reference counted) */
        MIDIBN_MIDI_STREAM *pOther = (MIDIBN_MIDI_STREAM *) streamHandle;
        if (pOther->pSynth == NULL)
        {
            EAS_HWFree(pEASData->hwInstData, pStream);
            return EAS_ERROR_PARAMETER_RANGE;
        }
        pStream->pSynth = pOther->pSynth;
        pStream->pSynth->refCount++;
        EAS_InitMIDIStream(&pStream->midiStream);
        *pStreamHandle = (EAS_HANDLE) pStream;
        return EAS_SUCCESS;
    }

    if ((result = VMInitMIDI(pEASData, &pStream->pSynth)) != EAS_SUCCESS)
    {
        EAS_HWFree(pEASData->hwInstData, pStream);
        return result;
    }
    EAS_InitMIDIStream(&pStream->midiStream);
    *pStreamHandle = (EAS_HANDLE) pStream;
    return EAS_SUCCESS;
}

EAS_PUBLIC EAS_RESULT EAS_WriteMIDIStream (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_U8 *pBuffer, EAS_I32 count)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;
    EAS_RESULT result = EAS_SUCCESS;
    EAS_I32 i;

    if (pEASData == NULL || pStream == NULL || pStream->pSynth == NULL || (pBuffer == NULL && count > 0))
        return EAS_ERROR_PARAMETER_RANGE;

    for (i = 0; i < count; i++)
    {
        EAS_RESULT one = EAS_ParseMIDIStream(pEASData, pStream->pSynth, &pStream->midiStream, pBuffer[i], eParserModePlay);
        if (one != EAS_SUCCESS)
            result = one;   /* keep feeding: one bad message must not swallow the rest of the burst */
    }
    return result;
}

EAS_PUBLIC EAS_RESULT EAS_CloseMIDIStream (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;

    if (pEASData == NULL || pStream == NULL)
        return EAS_ERROR_PARAMETER_RANGE;
    if (pStream->pSynth != NULL)
        VMMIDIShutdown(pEASData, pStream->pSynth);
    EAS_HWFree(pEASData->hwInstData, pStream);
    return EAS_SUCCESS;
}

/* ---- Settings that Sonivox's public header does not reach for a raw MIDI stream (render thread only, like everything here) ---- */

/* voice i is sounding (not free, not already muting) and belongs to the virtual synth vSynth. */
static EAS_BOOL MIDIBN_VoiceSoundsIn (const S_VOICE_MGR *pVoiceMgr, EAS_INT i, EAS_INT vSynth)
{
    const S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[i];
    if (pVoice->voiceState == eVoiceStateFree || pVoice->voiceState == eVoiceStateMuting)
        return EAS_FALSE;
    return (EAS_INT) GET_VSYNTH(pVoice->channel) == vSynth ? EAS_TRUE : EAS_FALSE;
}

/* The order in which MIDIBN_SetStreamPolyphony mutes voices: a larger key is an OLDER voice.
 * (project decision of 11-20: lowering the limit cuts the oldest voices, not the newest): the key is how many
 * notes have started since this voice started its own (S_VOICE_MGR.midibnStart, a 32-bit start count; unsigned subtraction, so it
 * stays right when the count passes 2^32). Every start gets its own count, so no two sounding voices have the same key.
 * Before, the key was Sonivox's 16-bit midibnAge, which is a start stamp (a LARGER value is a NEWER note, despite the comment in
 * eas_synth.h) and repeats every 65,536 notes, so the newest voices were muted. */
static unsigned int MIDIBN_VoiceAgeKey (const S_VOICE_MGR *pVoiceMgr, EAS_INT i)
{
    return pVoiceMgr->midibnStartCount - pVoiceMgr->midibnStart[i];   /* unsigned int: 32 bits on every target */
}

/* Voice limit of the stream (1 up to the build's maximum, MAX_SYNTH_VOICES); voices above a new, lower limit are stolen at once. */
EAS_RESULT MIDIBN_SetStreamPolyphonyKeepRoom (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices);   /* below */
EAS_RESULT MIDIBN_SetStreamPolyphony (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;

    if (pEASData == NULL || pStream == NULL || pStream->pSynth == NULL)
        return EAS_ERROR_PARAMETER_RANGE;
    if (voices < 1 || voices > MAX_SYNTH_VOICES)
        return EAS_ERROR_PARAMETER_RANGE;
    /* (the user's): room in the per-voice tables for twice the limit (voices that fade out still hold theirs
     * for a moment), so notes seldom need to grow them while they play. A failure here changes nothing: VMStartVoice grows the
     * tables itself when a note needs it. Grow-only: lowering the limit keeps the tables. */
    (void) VMReserveVoices(pEASData->pVoiceMgr, 2 * voices);
    return MIDIBN_SetStreamPolyphonyKeepRoom(pEASData, streamHandle, voices);
}

/* the same voice limit, in force at once, without growing the per-voice tables here: for the render thread,
 * where the room is made on another thread (MIDIBN_PrepareVoiceRoom) and adopted later. Until then a note that needs a voice past the
 * room grows the tables itself (VMStartVoice), so the sound is the same as with MIDIBN_SetStreamPolyphony. */
EAS_RESULT MIDIBN_SetStreamPolyphonyKeepRoom (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 voices)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;
    EAS_RESULT result;

    if (pEASData == NULL || pStream == NULL || pStream->pSynth == NULL)
        return EAS_ERROR_PARAMETER_RANGE;
    if (voices < 1 || voices > MAX_SYNTH_VOICES)
        return EAS_ERROR_PARAMETER_RANGE;
    result = VMSetPolyphony(pEASData->pVoiceMgr, pStream->pSynth, voices);
    if (result != EAS_SUCCESS)
        return result;

    /* VMSetPolyphony is meant to also mute the voices above a new, lower limit, but it looks for them by "nextChannel", which
     * Sonivox clears once a voice has started, so it never finds one that is already sounding. Do that here: mute the oldest
     * sounding voices of this stream until the limit is met (truly the oldest, by start order; until then the
     * 16-bit age picked the newest; the key described below is now the start-order key of MIDIBN_VoiceAgeKey, still unique).
     * the scan stops at voiceEnd (every voice from there on is free, as in Sonivox's own scans), not at the build
     * maximum: with 16384 it took 65 ms to lower the limit to 64 while 2,724 voices sounded (11.5 ms with 4096); same result.
     * (review P2-4): in a few passes instead of one full scan per muted voice (which grew with the square of the voices).
     * The choice is the same: the (active - limit) voices with the highest age, ties to the lowest voice number, as the earlier
     * one-at-a-time loop picked them (muting a voice changes neither the ages nor the state of the others, so picking them all
     * first gives the same set). Each voice gets a key, age * 65536 + (65535 - voice number): a larger key is an older voice
     * (a lower number on equal ages), and no two keys are equal. The key of the newest voice to mute is found byte by byte from
     * the top (a count of each byte value among the keys that match so far, 4 passes), then every voice with a key at or above
     * it is muted (1 pass). */
    {
        S_VOICE_MGR *pVoiceMgr = pEASData->pVoiceMgr;
        const EAS_INT end = (pVoiceMgr->voiceEnd < MAX_SYNTH_VOICES) ? (EAS_INT) pVoiceMgr->voiceEnd : MAX_SYNTH_VOICES;
        EAS_INT i, active = 0, remaining, shift, b;
        unsigned int counts[256];
        unsigned int prefix = 0, mask = 0;

        for (i = 0; i < end; i++)
            if (MIDIBN_VoiceSoundsIn(pVoiceMgr, i, pStream->pSynth->vSynthNum))
                active++;
        if (active <= voices)
            return EAS_SUCCESS;
        remaining = active - (EAS_INT) voices;   /* how many to mute: the oldest */
        for (shift = 24; shift >= 0; shift -= 8)
        {
            memset(counts, 0, sizeof(counts));
            for (i = 0; i < end; i++)
            {
                unsigned int key;
                if (!MIDIBN_VoiceSoundsIn(pVoiceMgr, i, pStream->pSynth->vSynthNum))
                    continue;
                key = MIDIBN_VoiceAgeKey(pVoiceMgr, i);
                if ((key & mask) == prefix)
                    counts[(key >> shift) & 0xFFu]++;
            }
            for (b = 255; b > 0; b--)   /* the byte value that holds the remaining-th largest key (b = 0 if none above it) */
            {
                if ((EAS_INT) counts[b] >= remaining)
                    break;
                remaining -= (EAS_INT) counts[b];
            }
            prefix |= (unsigned int) b << shift;
            mask |= 0xFFu << shift;
        }
        for (i = 0; i < end; i++)
            if (MIDIBN_VoiceSoundsIn(pVoiceMgr, i, pStream->pSynth->vSynthNum) && MIDIBN_VoiceAgeKey(pVoiceMgr, i) >= prefix)
                VMMuteVoice(pVoiceMgr, i);
    }
    return EAS_SUCCESS;
}

/* Voices sounding right now (including the ones in their release). */
EAS_I32 MIDIBN_StreamActiveVoices (EAS_HANDLE streamHandle)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;

    if (pStream == NULL || pStream->pSynth == NULL)
        return 0;
    return (EAS_I32) pStream->pSynth->numActiveVoices;
}

/* The voice maximum this library was built with. */
EAS_I32 MIDIBN_MaxVoices (void)
{
    return (EAS_I32) MAX_SYNTH_VOICES;
}

/* ---- DLS sound banks --------------------------------------------------------------------------------------------------
 * The open-source Sonivox has the DLS parser (DLSParser, eas_mdls.c) but not the public calls that load a collection
 * (EAS_LoadDLSCollection). These functions are the player's own version for a raw MIDI stream.
 *
 *  - MIDIBN_ParseDLS reads a whole bank into memory through two read callbacks. It touches nothing but its own temporary
 *    host data (EAS_HWInit), so it may run on any thread while another thread renders. The result has one reference.
 *  - MIDIBN_SetStreamDLS hands a parsed bank to the stream (NULL = the built-in sounds again). Render thread only, and
 *    reference counts are not atomic in Sonivox: the C++ side calls Add/Release/SetStreamDLS under one mutex.
 */

static EAS_U32 MIDIBN_ReadLE32 (const EAS_U8 *p)
{
    return (EAS_U32) p[0] | ((EAS_U32) p[1] << 8) | ((EAS_U32) p[2] << 16) | ((EAS_U32) p[3] << 24);
}

/* where a chunk ends (pad = 1: where the next one starts), never past the end of the file: the length is the file's word, and
 * added up in 32 bits a wrong one could pass 2^31 (undefined in C). pos + 8 is inside the file. */
static EAS_I32 MIDIBN_ChunkEnd (EAS_I32 pos, EAS_U32 size, int pad, EAS_I32 fileSize)
{
    const EAS_U32 room = (EAS_U32) (fileSize - pos - 8);
    if (size >= room) return fileSize;
    return pos + 8 + (EAS_I32) size + (pad ? (EAS_I32) (size & 1) : 0);
}

/* Walks RIFF DLS > LIST lins > LIST ins > insh and moves each instrument to where a MIDI player looks for it. A channel
 * starts in bank 0x79 (melodic) or 0x78 (rhythm) and Sonivox finds a DLS sound by the exact bank number, so a General MIDI
 * bank (bank 0, drums marked by bit 31 of the bank number, which Sonivox's own parser drops) would never be used. */
static void MIDIBN_RemapPrograms (S_DLS *pDLS, int (*readAt)(void *, void *, int, int), int (*sizeOf)(void *), void *handle)
{
    EAS_U8 head[12], hdr[12];
    EAS_I32 fileSize = sizeOf(handle), pos, linsEnd;
    int index = 0;

    if (fileSize < 12 || readAt(handle, head, 0, 12) != 12 || memcmp(head, "RIFF", 4) != 0 || memcmp(head + 8, "DLS ", 4) != 0)
        return;
    pos = 12;
    /* find LIST lins */
    for (;;)
    {
        EAS_U32 size;
        if (fileSize - pos < 12 || readAt(handle, hdr, pos, 12) != 12) return;
        size = MIDIBN_ReadLE32(hdr + 4);
        if (memcmp(hdr, "LIST", 4) == 0 && memcmp(hdr + 8, "lins", 4) == 0)
        {
            linsEnd = MIDIBN_ChunkEnd(pos, size, 0, fileSize);
            pos += 12;
            break;
        }
        pos = MIDIBN_ChunkEnd(pos, size, 1, fileSize);
    }
    while (linsEnd - pos >= 12 && index < (int) pDLS->numDLSPrograms)
    {
        EAS_U32 size;
        if (readAt(handle, hdr, pos, 12) != 12) return;
        size = MIDIBN_ReadLE32(hdr + 4);
        if (memcmp(hdr, "LIST", 4) == 0 && memcmp(hdr + 8, "ins ", 4) == 0)
        {
            EAS_I32 q = pos + 12, insEnd = MIDIBN_ChunkEnd(pos, size, 0, fileSize);
            EAS_U8 ih[8], insh[12];
            while (insEnd - q >= 8)
            {
                EAS_U32 csize;
                if (readAt(handle, ih, q, 8) != 8) return;
                csize = MIDIBN_ReadLE32(ih + 4);
                if (memcmp(ih, "insh", 4) == 0 && csize >= 12)
                {
                    EAS_U32 bank, program, msb, lsb;
                    S_PROGRAM *pProgram = &pDLS->pDLSPrograms[index];
                    if (readAt(handle, insh, q + 8, 12) != 12) return;
                    bank = MIDIBN_ReadLE32(insh + 4);
                    program = MIDIBN_ReadLE32(insh + 8) & 0x7f;
                    msb = (bank >> 8) & 0x7f;
                    lsb = bank & 0x7f;
                    if (bank & 0x80000000u)
                        pProgram->locale = ((EAS_U32) 0x78 << 16) | program;                       /* drum kit: the rhythm bank */
                    else if (msb == 0)
                        pProgram->locale = ((EAS_U32) 0x79 << 16) | (lsb << 8) | program;          /* melodic bank 0 = the default bank */
                    break;
                }
                q = MIDIBN_ChunkEnd(q, csize, 1, fileSize);
            }
            index++;
        }
        pos = MIDIBN_ChunkEnd(pos, size, 1, fileSize);
    }
}

/* Reads a DLS bank. readAt(handle, buf, offset, size) returns the bytes read; sizeOf(handle) is the size of the bank in bytes.
 * Returns the bank (one reference) or NULL with *pResult set to the Sonivox error number.
 * the bank's envelope, LFO and tuning values are converted for one rate row (eas_rate.h); a bank read
 * for one row is not played by an engine of another row (dls_bank.cpp reads it again when the library table entry changes). */
const S_EAS_RATE *MIDIBN_RateRow (EAS_I32 sampleRate);
void *MIDIBN_ParseDLSRate (int (*readAt)(void *, void *, int, int), int (*sizeOf)(void *), void *handle, EAS_RESULT *pResult,
    const S_EAS_RATE *pRate);
void *MIDIBN_ParseDLS (int (*readAt)(void *, void *, int, int), int (*sizeOf)(void *), void *handle, EAS_RESULT *pResult)
{
    return MIDIBN_ParseDLSRate(readAt, sizeOf, handle, pResult, MIDIBN_RateRow(0));
}

void *MIDIBN_ParseDLSRate (int (*readAt)(void *, void *, int, int), int (*sizeOf)(void *), void *handle, EAS_RESULT *pResult,
    const S_EAS_RATE *pRate)
{
    EAS_FILE locator;
    EAS_HW_DATA_HANDLE hw = NULL;
    EAS_FILE_HANDLE file = NULL;
    S_DLS *pDLS = NULL;
    EAS_RESULT result;

    locator.handle = handle;
    locator.readAt = readAt;
    locator.size = sizeOf;
    if ((result = EAS_HWInit(&hw)) != EAS_SUCCESS) { *pResult = result; return NULL; }
    result = EAS_HWOpenFile(hw, &locator, &file, EAS_FILE_READ);
    if (result == EAS_SUCCESS)
    {
        result = (pRate != NULL) ? DLSParser(hw, file, 0, &pDLS, pRate) : EAS_ERROR_PARAMETER_RANGE;
        EAS_HWCloseFile(hw, file);
    }
    EAS_HWShutdown(hw);
    if (result != EAS_SUCCESS || pDLS == NULL)
    {
        if (pDLS != NULL) DLSCleanup(NULL, pDLS);
        *pResult = (result != EAS_SUCCESS) ? result : EAS_FAILURE;
        return NULL;
    }
    MIDIBN_RemapPrograms(pDLS, readAt, sizeOf, handle);
    *pResult = EAS_SUCCESS;
    return pDLS;
}

void MIDIBN_AddRefDLS (void *dls) { DLSAddRef((S_DLS *) dls); }

void MIDIBN_ReleaseDLS (void *dls) { if (dls != NULL) DLSCleanup(NULL, (S_DLS *) dls); }

/* Gives the stream a bank (the stream keeps one reference: the caller has already added it) or, with NULL, the built-in
 * sounds. The sounding notes are cut (they point into the old bank); the channels keep their programs, volumes and so on. */
EAS_RESULT MIDIBN_SetStreamDLS (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, void *dls)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;
    S_VOICE_MGR *pVoiceMgr;
    S_SYNTH *pSynth;
    S_DLS *pOld;
    EAS_INT i;

    if (pEASData == NULL || pStream == NULL || pStream->pSynth == NULL)
        return EAS_ERROR_PARAMETER_RANGE;
    pVoiceMgr = pEASData->pVoiceMgr;
    pSynth = pStream->pSynth;

    /* free every voice of this stream (the way VMReset(force) does) */
    pVoiceMgr->activeVoices = (EAS_U16) (pVoiceMgr->activeVoices - pSynth->numActiveVoices);
    pSynth->numActiveVoices = 0;
    VMInitializeAllVoices(pVoiceMgr, pSynth->vSynthNum);
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
        pSynth->poolCount[i] = 0;

    pOld = pSynth->pDLS;
    pSynth->pDLS = (S_DLS *) dls;
    if (pOld != NULL)
        DLSCleanup(pEASData->hwInstData, pOld);

    /* look the instruments of every channel up again, in the new bank */
    for (i = 0; i < NUM_SYNTH_CHANNELS; i++)
        VMProgramChange(pVoiceMgr, pSynth, (EAS_U8) i, pSynth->channels[i].programNum);
    return EAS_SUCCESS;
}

/* Sonivox's master volume (1 dB steps, 0 to 100; the library starts at 90), applied before the final saturation. */
EAS_RESULT MIDIBN_SetMasterVolume (EAS_DATA_HANDLE pEASData, EAS_I32 volume)
{
    return EAS_SetVolume(pEASData, NULL, volume);
}

/* ---- Output limiter and live counters (MIDIBN local modifications in eas_mixer.c, eas_voicemgt.c; render thread only) ---- */

/* Turns the limiter on or off. On, it is the last stage of the signal (after the volume and the reverb; see eas_mixer.c). Off is
 * the library's original saturation, unchanged. */
void MIDIBN_SetLimiter (EAS_DATA_HANDLE pEASData, EAS_I32 on)
{
    if (pEASData == NULL)
        return;
    pEASData->midibnLimiterOn = on ? 1 : 0;
    pEASData->midibnLimiterGain = 65536;   /* start at unity: switching on or off makes no jump */
    pEASData->midibnLimiterGain2 = 65536;
    pEASData->midibnLimiterHold = pEASData->midibnLimiterHold2 = 0;
}

/* the output samples the limiter put at its ceiling (+-32766) and the smallest ratio lowest / highest gain within one
 * block (16.16; 65536 = the gain did not move) since the last call, and starts both again. Render thread only. */
void MIDIBN_TakeLimiterStats (EAS_DATA_HANDLE pEASData, EAS_U32 *pCeilingHits, EAS_I32 *pSwingRatio)
{
    if (pCeilingHits != NULL)
        *pCeilingHits = pEASData == NULL ? 0 : pEASData->midibnCeilingHits;
    if (pSwingRatio != NULL)
        *pSwingRatio = (pEASData == NULL || pEASData->midibnSwingRatio <= 0) ? 65536 : pEASData->midibnSwingRatio;
    if (pEASData != NULL)
    {
        pEASData->midibnCeilingHits = 0;
        pEASData->midibnSwingRatio = 0;
    }
}

/* The part of the volume finer than the master volume's 1 dB steps, used while the limiter is on (it is then applied before the
 * limiter, ramped across each block). target and current are gains in 16.16 fixed point (65536 = unity); current < 0 keeps the
 * ramp where it is. */
void MIDIBN_SetFineGain (EAS_DATA_HANDLE pEASData, EAS_I32 target, EAS_I32 current)
{
    if (pEASData == NULL)
        return;
    if (target < 0) target = 0;
    if (target > 1048576) target = 1048576;
    if (current >= 0 || !pEASData->midibnFineGainSet)
        pEASData->midibnFineGain = current >= 0 ? (current > 1048576 ? 1048576 : current) : 65536;
    pEASData->midibnFineGainTarget = target;
    pEASData->midibnFineGainSet = 1;
}

/* The fine gain reached so far (16.16), 65536 if never set. */
EAS_I32 MIDIBN_FineGain (EAS_DATA_HANDLE pEASData)
{
    return (pEASData == NULL || !pEASData->midibnFineGainSet) ? 65536 : pEASData->midibnFineGain;
}

/* the highest absolute sample of the mix before any saturation or limiting since the last call (16-bit scale: 32768 is full
 * scale; it can be far above that), and starts again from zero. Render thread only. */
EAS_U32 MIDIBN_TakePrePeak (EAS_DATA_HANDLE pEASData)
{
    EAS_U32 v;
    if (pEASData == NULL)
        return 0;
    v = pEASData->midibnPrePeak;
    pEASData->midibnPrePeak = 0;
    return v;
}

/* Render blocks (128 frames) in which the limiter was holding the level down, since the synth opened. */
EAS_U32 MIDIBN_LimiterBlocks (EAS_DATA_HANDLE pEASData)
{
    return pEASData == NULL ? 0 : pEASData->midibnLimiterBlocks;
}

/* out[0] notes that took over a sounding voice, out[1] notes that could not start, out[2] program changes whose instrument was
 * missing in the loaded DLS bank, out[3] program changes whose bank was missing (default bank used), out[4] program changes with
 * no instrument at all (program 0 used). Counted since the synth opened. */
void MIDIBN_VoiceCounters (EAS_DATA_HANDLE pEASData, EAS_U32 *out)
{
    S_VOICE_MGR *pVoiceMgr;

    if (pEASData == NULL || out == NULL || pEASData->pVoiceMgr == NULL)
        return;
    pVoiceMgr = pEASData->pVoiceMgr;
    out[0] = pVoiceMgr->midibnStolen;
    out[1] = pVoiceMgr->midibnNotesDropped;
    out[2] = pVoiceMgr->midibnDlsMissing;
    out[3] = pVoiceMgr->midibnBankFallback;
    out[4] = pVoiceMgr->midibnNoInstrument;
}

/* the room in the per-voice tables (voices) and how many times a note start had to double them (for the
 * bench and tests; reads only). */
void MIDIBN_VoiceTables (EAS_DATA_HANDLE pEASData, EAS_I32 *cap, EAS_U32 *grows)
{
    if (cap != NULL)
        *cap = (pEASData == NULL || pEASData->pVoiceMgr == NULL) ? 0 : pEASData->pVoiceMgr->midibnVoiceCap;
    if (grows != NULL)
        *grows = (pEASData == NULL || pEASData->pVoiceMgr == NULL) ? 0 : pEASData->pVoiceMgr->midibnVoiceGrows;
}

/* the per-voice tables grown off the render thread (VMPrepareVoiceRoom and its partners in eas_voicemgt.c).
 * Prepare: any thread, no synth needed (allocates and sets up room for voices voices; NULL if memory runs out). Adopt: the render
 * thread (or under its lock): 1 if the synth now uses the room (the tables in use were copied into it and the old ones are now in
 * the room), 0 if the room was not larger and nothing changed. Free: any thread, every room, adopted or not. */
void *MIDIBN_PrepareVoiceRoom (EAS_I32 voices)
{
    return (void *) VMPrepareVoiceRoom(NULL, voices);   /* EAS_HWMalloc ignores its handle (eas_hostmm.c) */
}

EAS_I32 MIDIBN_AdoptVoiceRoom (EAS_DATA_HANDLE pEASData, void *room)
{
    if (pEASData == NULL || pEASData->pVoiceMgr == NULL)
        return 0;
    return VMAdoptVoiceRoom(pEASData->pVoiceMgr, (S_MIDIBN_VOICE_ROOM *) room) ? 1 : 0;
}

void MIDIBN_FreeVoiceRoom (void *room)
{
    VMFreeVoiceRoom((S_MIDIBN_VOICE_ROOM *) room);
}

/* (render thread only): the host's "the synth is behind" flag (set once per audio block). While it is on AND every voice
 * is busy, the voice to cut is chosen by the cheaper rule (S_VOICE_MGR.midibnBehind in eas_synth.h, MIDIBNQueueSteal in
 * eas_voicemgt.c); otherwise nothing changes. Also the test hook that forces the rule on or off. */
void MIDIBN_SetBehind (EAS_DATA_HANDLE pEASData, EAS_I32 behind)
{
    if (pEASData != NULL && pEASData->pVoiceMgr != NULL)
        pEASData->pVoiceMgr->midibnBehind = (unsigned char) (behind ? 1 : 0);
}

/* note-offs that waited for their note to start and found the sustain pedal down then, since the synth opened. */
EAS_U32 MIDIBN_PedalDeferredNoteOffs (EAS_DATA_HANDLE pEASData)
{
    return (pEASData == NULL || pEASData->pVoiceMgr == NULL) ? 0 : pEASData->pVoiceMgr->midibnPedalDeferredOffs;
}

/* "Stop and jump" (render thread only): on = "Let notes fade out": "all notes off" (controller 123) and "all sound
 * off" (controller 120) let the channel's notes go, each with its own release; off (the default, Sonivox's own behaviour) = they
 * end the notes at once, each voice fading out over one 128-frame block (5.8 ms) so there is no click. The reverb's tail is not
 * touched either way. See S_VOICE_MGR.midibnNotesOffFade (eas_synth.h) and VMAllNotesOff (eas_voicemgt.c). */
void MIDIBN_SetNotesOffFade (EAS_DATA_HANDLE pEASData, EAS_I32 fade)
{
    if (pEASData != NULL && pEASData->pVoiceMgr != NULL)
        pEASData->pVoiceMgr->midibnNotesOffFade = (EAS_U8) (fade ? 1 : 0);
}

/* "Faster release fade" (render thread only): on = released notes fade 4 times faster, so they free their voice
 * sooner (less mixing work in dense passages, shorter tails); off (the default) = Sonivox's own release. See
 * S_VOICE_MGR.midibnFastRelease (eas_synth.h). */
void MIDIBN_SetFastRelease (EAS_DATA_HANDLE pEASData, EAS_I32 on)
{
    if (pEASData != NULL && pEASData->pVoiceMgr != NULL)
        pEASData->pVoiceMgr->midibnFastRelease = (EAS_U8) (on ? 1 : 0);
}

/* "Voice cutting" (render thread only): which voice a new note cuts when every voice is busy. 0 = least
 * audible (the default), 1 = Sonivox original, 2 = oldest note, 3 = quietest; any other value = 0. Takes effect at the next cut. See
 * S_VOICE_MGR.midibnStealRule (eas_synth.h) and VMStealVoice (eas_voicemgt.c). */
void MIDIBN_SetStealRule (EAS_DATA_HANDLE pEASData, EAS_I32 rule)
{
    if (pEASData != NULL && pEASData->pVoiceMgr != NULL)
        pEASData->pVoiceMgr->midibnStealRule = (EAS_U8) ((rule >= 0 && rule <= 3) ? rule : 0);
}

/* "Voices per key" (render thread only): how many voices one key (channel and note) may use at once before a new note on it
 * takes over the oldest of them. 2 = Sonivox's own limit (the default), 1 = a repeated key cuts the previous one, 0 = no limit (every
 * repeat gets its own voice; a note-off still releases all of them). Applies to notes that start from now on. 0 to 65535. See
 * S_VOICE_MGR.midibnSameKeyLimit (eas_synth.h) and VMCheckPolyphonyLimiting (eas_voicemgt.c). */
void MIDIBN_SetSameKeyLimit (EAS_DATA_HANDLE pEASData, EAS_I32 limit)
{
    if (pEASData != NULL && pEASData->pVoiceMgr != NULL)
        pEASData->pVoiceMgr->midibnSameKeyLimit = (EAS_U16) (limit < 0 ? 0 : (limit > 65535 ? 65535 : limit));
}

/* The overload governor's one action (render thread only): when the synth cannot keep up with real time, mute up to
 * maxCount of the voices of this stream that are already in their release (the note was let go, only the fade-out is left), the
 * quietest first, because they are the cheapest audio to lose. A muted voice fades out within the next block, as a stolen voice
 * does. Returns how many were muted; *releasing (if not NULL) gets how many voices were in release before. Nothing else changes:
 * sounding notes are never touched here. */
EAS_I32 MIDIBN_ShedReleasingVoices (EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 maxCount, EAS_I32 *releasing)
{
    MIDIBN_MIDI_STREAM *pStream = (MIDIBN_MIDI_STREAM *) streamHandle;
    S_VOICE_MGR *pVoiceMgr;
    EAS_I32 histogram[64];
    EAS_I32 count = 0, below = 0, base = 0, muted = 0, left;
    EAS_INT i, end, shift;

    if (releasing != NULL)
        *releasing = 0;
    if (pEASData == NULL || pStream == NULL || pStream->pSynth == NULL || pEASData->pVoiceMgr == NULL || maxCount <= 0)
        return 0;
    pVoiceMgr = pEASData->pVoiceMgr;
    end = pVoiceMgr->voiceEnd;

    /* the gain up to which all voices fit in maxCount, the quietest first: found in 64 steps of 512, then, when a step fits only in part,
     * inside that step in 64 steps of 8, then in single values. before, the voices of that one step of 512 were taken in
     * voice order; the lowest step holds everything under 1/64 of full level, so a fade still heard went while a silent one stayed. */
    for (shift = 9; ; shift = (shift == 9) ? 3 : 0)
    {
        EAS_I32 step;

        memset(histogram, 0, sizeof(histogram));
        for (i = 0; i < end; i++)
        {
            const S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[i];
            EAS_I32 g;

            if (pVoice->voiceState != eVoiceStateRelease || GET_VSYNTH(pVoice->channel) != pStream->pSynth->vSynthNum)
                continue;
            if (shift == 9)
                count++;
            g = (pVoice->gain < 0 ? 0 : pVoice->gain) - base;   /* gain is a signed 16-bit value: 0..32767 -> 0..63 at the first look */
            if (g >= 0 && (g >> shift) < 64)
                histogram[g >> shift]++;
        }
        if (count == 0)
            return 0;
        for (step = 0; step < 64 && below + histogram[step] <= maxCount; step++)
            below += histogram[step];
        base += step << shift;
        if (shift == 0 || below == maxCount || step == 64)   /* step 64 comes only at the first look: every voice fits */
            break;
    }
    if (releasing != NULL)
        *releasing = count;

    /* mute the voices under that gain, and of the voices at exactly that gain as many as still fit */
    left = maxCount - below;
    for (i = 0; i < end && muted < maxCount; i++)
    {
        const S_SYNTH_VOICE *pVoice = &pVoiceMgr->voices[i];
        EAS_I32 g;

        if (pVoice->voiceState != eVoiceStateRelease || GET_VSYNTH(pVoice->channel) != pStream->pSynth->vSynthNum)
            continue;
        g = pVoice->gain < 0 ? 0 : pVoice->gain;
        if (g < base || (g == base && left-- > 0))
        {
            VMMuteVoice(pVoiceMgr, i);
            muted++;
        }
    }
    return muted;
}

#ifdef MIDIBN_WIN98_BUILD
/* Windows 98 trial 13 (answer 2 "C"): tells the player which Sonivox it was linked with. "MIDIBottleneck Player 9x
   lean" links a Sonivox built with MIDIBN_SONIVOX_NO_FILTER (per-voice low-pass filter off); the title bar and midibn9x-boot.txt
   say so. 2 = "lean 2" (MIDIBN_SONIVOX_LEAN2_MIX as well; see eas_mixer.c). */
#if defined(MIDIBN_SONIVOX_NO_FILTER) && defined(MIDIBN_SONIVOX_LEAN2_MIX)
const int midibn_sonivox_lean_build = 2;
#elif defined(MIDIBN_SONIVOX_NO_FILTER)
const int midibn_sonivox_lean_build = 1;
#else
const int midibn_sonivox_lean_build = 0;
#endif
#endif
