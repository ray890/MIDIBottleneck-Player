/* fm_preset_factory_file.c (project decision): FM1's presets/preset_factory.c (compiled unchanged, its voice call renamed) behind
 * the DX7 voices of a file (fm_bank_file.cpp). Built INSTEAD of the engine's preset_factory.c in every build (fm.cmake,
 * fm_engine_portable.cmake, build-fm-i586.sh). With no file given every voice equals FM1's.
 * The engine asks for a voice in its MAIN pass (parts/part_main.c, port_stubs.c port_load) when a part gets another program, and copies its
 * 128 bytes at once. In the player that pass runs inside the render call, on the sound thread, which also gives the file (fm_core.cpp
 * apply_sets): no lock, and no sounding note ever looks into the file's memory. */
#define preset_factory_voice fm1_preset_factory_voice
#include "../../third_party/fm-engine/engine/src/presets/preset_factory.c"
#undef preset_factory_voice
#include "../../third_party/fm-engine/engine/src/parts/parts.h"
#include "fm_bank_tables.h"
#include <string.h>

static const uint8_t *s_dx7;   /* sound thread only; the caller keeps it alive */
static uint32_t s_dx7_voices;

void fm_dx7_file(const uint8_t *voices, unsigned n)
{
    s_dx7 = n != 0u ? voices : (const uint8_t *)0;
    s_dx7_voices = s_dx7 != (const uint8_t *)0 ? n : 0u;
}

/* a program above the file's last voice plays the factory voice of that number */
int32_t preset_factory_voice(uint8_t v, uint8_t *out)    /* ctx: MAIN */
{
    if (v < s_dx7_voices) { memcpy(out, s_dx7 + 128u * (uint32_t)v, 128u); return 128; }
    return fm1_preset_factory_voice(v, out);
}

/* Every part that plays a factory voice (bank 0) asks for its program once more: the engine skips a program the part has already. As at any
 * program change, the part's messages wait until the voice is in place, and notes that sound keep their old voice. */
void fm_dx7_reload(void)
{
    uint32_t p;
    for (p = 0u; p < (uint32_t)PART_MAX; p++) {
        const uint32_t w = g_part_prog_req[p];
        const part_t *t = part_get((uint8_t)p);
        uint32_t bank, prog;
        if (t == (const part_t *)0 || t->gm_set != 0u) continue;
        if (PART_REQ_GEN(w) != 0u) { bank = PART_REQ_BANK5(w); prog = PART_REQ_PROG(w); }
        else { bank = part_bank_from_midi(t->bank_msb, t->bank_lsb); prog = t->prog; }
        if (bank == 0u) part_program_direct((uint8_t)p, (int32_t)(prog & 0x7Fu));
    }
}

/* the tests only: 1 = the part's next note plays this packed voice */
int fm_dx7_test_part(unsigned part, const uint8_t *voice)
{
    fm_patch_t t;
    const part_t *p = part < (unsigned)PART_MAX ? part_get((uint8_t)part) : (const part_t *)0;
    if (p == (const part_t *)0 || p->patch == (const fm_patch_t *)0) return 0;
    memset(&t, 0, sizeof t);
    (void)fm_patch_unpack(voice, &t);
    return memcmp(p->patch->b, t.b, 155u) == 0;
}
