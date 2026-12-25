/* Sonivox's voices and its limiter in one look, for hole_replay.cpp (test only). Compiled with the library's own definitions. */
#include "eas.h"
#include "eas_data.h"
#include "eas_vm_protos.h"
#include "hole_look.h"

void hole_look(void* eas, HoleLook* o)
{
    const EAS_DATA_HANDLE d = (EAS_DATA_HANDLE) eas;
    const S_VOICE_MGR* vm = d->pVoiceMgr;
    int i;
    o->held = o->release = o->muting = o->waiting = o->fresh = 0; o->gain_sum = 0;
    for (i = 0; i < (int) vm->voiceEnd; i++) {
        const S_SYNTH_VOICE* v = &vm->voices[i];
        if (v->voiceState == eVoiceStateFree) continue;
        if (v->voiceState == eVoiceStateMuting) { o->muting++; continue; }
        if (v->voiceState == eVoiceStateStolen) o->waiting++;
        else if (v->voiceState == eVoiceStateRelease) o->release++;
        else o->held++;
        if (vm->voices[i].age < 2) o->fresh++;
        o->gain_sum += v->gain < 0 ? 0 : v->gain;
    }
    o->limiter = d->midibnLimiterGain2;
    o->started = vm->midibnStartCount; o->stolen = vm->midibnStolen; o->refused = vm->midibnNotesDropped; o->behind = vm->midibnBehind;
}
