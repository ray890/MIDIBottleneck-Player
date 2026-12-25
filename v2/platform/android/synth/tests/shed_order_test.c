/* the overload relief mutes the quietest released voices first. Host test with the real Sonivox; the voices are set by hand,
 * nothing is played. Run by reader_tests.bat. */
#include <stdio.h>
#include "eas.h"
#include "eas_data.h"
#include "eas_vm_protos.h"

EAS_PUBLIC EAS_RESULT EAS_OpenMIDIStream(EAS_DATA_HANDLE pEASData, EAS_HANDLE* pStreamHandle, EAS_HANDLE streamHandle);
EAS_I32 MIDIBN_ShedReleasingVoices(EAS_DATA_HANDLE pEASData, EAS_HANDLE streamHandle, EAS_I32 maxCount, EAS_I32* releasing);

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

/* steps: the loudness step (0 to 63) of each voice, -1 = a held note. Returns a bit for each muted voice. */
static unsigned shed(const int* steps, int n, int max, int* told, int* releasing)
{
    EAS_DATA_HANDLE eas = NULL; EAS_HANDLE stream = NULL;
    S_VOICE_MGR* vm; unsigned muted = 0; int i; EAS_I32 rel = -1;
    if (EAS_Init(&eas) != EAS_SUCCESS || EAS_OpenMIDIStream(eas, &stream, NULL) != EAS_SUCCESS) { printf("RESULT: ERROR no synth\n"); return ~0u; }
    vm = eas->pVoiceMgr;
    if (VMReserveVoices(vm, n) != EAS_SUCCESS) { printf("RESULT: ERROR no voices\n"); return ~0u; }
    for (i = 0; i < n; i++) {
        vm->voices[i].channel = 0;
        vm->voices[i].voiceState = steps[i] < 0 ? eVoiceStatePlay : eVoiceStateRelease;
        vm->voices[i].gain = (EAS_I16) (steps[i] < 0 ? 0 : steps[i] * 512 + 100);
    }
    vm->voiceEnd = n;
    *told = (int) MIDIBN_ShedReleasingVoices(eas, stream, max, &rel);
    *releasing = (int) rel;
    for (i = 0; i < n; i++) if (vm->voices[i].voiceState == eVoiceStateMuting) muted |= 1u << i;
    return muted;   /* the synth is left open: the voices are not real ones, and the program ends */
}

int main(void)
{
    static const int mixed[] = {10, 10, -1, 1, 2}, same[] = {5, 5, 5, 5}, loud[] = {63, 0, 63};
    int told, rel; unsigned m;
    m = shed(mixed, 5, 3, &told, &rel);   /* the two quiet ones and one of the two louder ones */
    printf("  three of four: voices %x\n", m);
    CHECK(rel == 4 && told == 3 && (m & 0x18) == 0x18 && ((m & 3) == 1 || (m & 3) == 2) && !(m & 4));
    m = shed(mixed, 5, 1, &told, &rel); CHECK(told == 1 && m == 0x08);
    m = shed(mixed, 5, 9, &told, &rel); CHECK(told == 4 && m == 0x1B);   /* room for all: never the held note */
    m = shed(same, 4, 2, &told, &rel);  CHECK(told == 2 && rel == 4);
    m = shed(loud, 3, 2, &told, &rel);  CHECK(told == 2 && (m & 2));
    printf("%d checks, %d failures\n%s\n", checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
