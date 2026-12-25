/* see relief_voices.h. Compiled with the library's own definitions, so the structures match. */
#include <stdlib.h>
#include "eas.h"
#include "eas_data.h"
#include "eas_vm_protos.h"
#include "relief_voices.h"

int relief_voices(void* eas, ReliefVoice* out, int room)
{
    const S_VOICE_MGR* vm = ((EAS_DATA_HANDLE) eas)->pVoiceMgr;
    int i;
    for (i = 0; i < (int) vm->voiceEnd && i < room; i++) {
        const S_SYNTH_VOICE* v = &vm->voices[i];
        out[i].state = v->voiceState == eVoiceStateRelease ? RV_RELEASE : v->voiceState == eVoiceStateMuting ? RV_MUTING
            : v->voiceState == eVoiceStateFree ? RV_FREE : RV_OTHER;
        out[i].gain = v->gain < 0 ? 0 : v->gain;
        out[i].channel = v->channel & 15;
        out[i].note = v->note;
    }
    return i;
}

int relief_counted(void* eas)
{
    const S_VOICE_MGR* vm = ((EAS_DATA_HANDLE) eas)->pVoiceMgr;
    int n = 0, s;
    for (s = 0; s < MAX_VIRTUAL_SYNTHESIZERS; s++)
        if (vm->pSynth[s] != NULL) n += (int) vm->pSynth[s]->poolCount[0];   /* without SP-MIDI every channel is in pool 0 */
    return n;
}

int relief_sp_midi_on(void* eas)
{
    const S_VOICE_MGR* vm = ((EAS_DATA_HANDLE) eas)->pVoiceMgr;
    int s;
    for (s = 0; s < MAX_VIRTUAL_SYNTHESIZERS; s++)
        if (vm->pSynth[s] != NULL && (vm->pSynth[s]->synthFlags & SYNTH_FLAG_SP_MIDI_ON)) return 1;
    return 0;
}

void relief_set_stolen(void* eas, unsigned value) { ((EAS_DATA_HANDLE) eas)->pVoiceMgr->midibnStolen = value; }
