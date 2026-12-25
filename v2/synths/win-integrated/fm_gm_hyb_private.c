/* fm_gm_hyb_private.c - FM1's gm/gm_hyb.c (compiled unchanged, its record lookup renamed) behind a small selector for extra General MIDI
 * banks: the Apogee Sound System bank (engine-gen/hyb_banks_apogee.c, GPL-2.0-or-later) in every build; private builds add their own.
 * In every Windows build since an earlier change (project decision of 11-30: FM is public). With the selector off the sound equals FM1's gm_hyb.c. */
#define gm_hyb_rec fm1_gm_hyb_rec
#define gm_hyb_drum_keyoff fm1_gm_hyb_drum_keyoff
#define gm_hyb_drum_pan fm1_gm_hyb_drum_pan
#include "../../third_party/fm-engine/engine/src/gm/gm_hyb.c"
#undef gm_hyb_rec
#undef gm_hyb_drum_keyoff
#undef gm_hyb_drum_pan
#include "../fm-common/fm_bank_tables.h"

/* selector 5 = the set read from a file (fm_bank_file.cpp). Set and read on the sound thread only; the caller keeps it alive. */
static const fm_bank_tables_t *s_file;
void fm_altbank_file(const fm_bank_tables_t *t) { s_file = t; }

/* the unmodified bank's array names come from its file (fm.cmake MIDIBN_FM_DMX_ORIG_PREFIX, default g_hyb_dmo), so FM1's
 * own unmodified-DMXOPL file can replace our converted one as a file drop. */
#ifndef FM_DMO_PREFIX
#define FM_DMO_PREFIX g_hyb_dmo
#endif
#define FM_DMO_CAT2(a, b) a##b
#define FM_DMO_CAT(a, b) FM_DMO_CAT2(a, b)
#define g_hyb_dmo_data  FM_DMO_CAT(FM_DMO_PREFIX, _data)
#define g_hyb_dmo_prog  FM_DMO_CAT(FM_DMO_PREFIX, _prog)
#define g_hyb_dmo_drum  FM_DMO_CAT(FM_DMO_PREFIX, _drum)
#define g_hyb_dmo_bytes FM_DMO_CAT(FM_DMO_PREFIX, _bytes)

/* a third bank, FM1's DMXOPL with the 13 changed sounds at DMXOPL's own pitches (prefix g_hyb_dnp, fm.cmake
 * MIDIBN_FM_DMX_NEW_PREFIX), laid out like the other two. Either extra bank is optional (FM_HAVE_DMO / FM_HAVE_DNP). The selector
 * value is 0 = FM1's DMXOPL, 1 = the unmodified bank, 2 = the DMXOPL-pitches bank. */

/* the Apogee bank (always built in) and the Freedoom bank (FM_HAVE_FRD), own tables */
extern const uint8_t  g_hyb_apg_data[];
extern const uint16_t g_hyb_apg_prog[128];
extern const uint16_t g_hyb_apg_drum[HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1];

static volatile uint8_t s_orig_gm, s_orig_parts;   /* 0 = FM1's DMXOPL, 1 = the unmodified DMXOPL, 2 = the DMXOPL-pitches bank (GM mode / the parts outside it) */

static uint8_t bank_tables_match(const uint16_t *prog, const uint16_t *drum, uint32_t bytes)
{
    uint32_t i;
    if (bytes != (uint32_t)HYB_DMX_BYTES) return 0u;
    for (i = 0u; i < 128u; i++) if (prog[i] != g_hyb_dmx_prog[i]) return 0u;
    for (i = 0u; i < (uint32_t)(HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1); i++) if (drum[i] != g_hyb_dmx_drum[i]) return 0u;
    return 1u;
}

/* 1 = General MIDI mode is off: every part uses the extra bank picked for the parts (s_orig_parts). A part's own General MIDI
 * state does not tell it: a part that plays the DMXOPL slot is always a General MIDI part to the engine, so the pick made for the mode
 * was used and Apogee with the mode off played DMXOPL. Set with the mode, by the player's FM output (sound thread). */
static volatile uint8_t s_parts_own;
void midibn_fm_parts_own(int on) { s_parts_own = (uint8_t)(on != 0); }

static uint8_t s_ok1, s_ok2;   /* the tables of bank 1 / 2 line up with FM1's (checked once) */

/* the bank's selector value, or 0 when it is not built in or does not line up */
static uint8_t clean_sel(int v)
{
    static int checked;
    if (!checked) {
        checked = 1;
    }
    if (v == 1) return s_ok1 ? 1u : 0u;
    if (v == 2) return s_ok2 ? 2u : 0u;
    if (v == 3 || v == 5) return (uint8_t)v;   /* 5: with no file given, every sound is the default set's */
    return 0u;
}

/* 1 = the sound set number is built into this program (3 = Apogee always, 4 = Freedoom when its file was present) */
int fm_altbank_have(int sel)
{
    return sel == 0 || clean_sel(sel) != 0u;
}

/* gm / parts: 0 = FM1's DMXOPL, 1 = the unmodified bank, 2 = the DMXOPL-pitches bank (any other non-zero = 1, as before).
 * 0 = ok; -1 = a chosen bank is not built in or does not line up with FM1's (then FM1's bank keeps playing for that choice) */
int fm_altbank_select(int gm, int parts)
{
    const uint8_t g = clean_sel(gm == 0 ? 0 : (gm >= 2 && gm <= 5 ? gm : 1)), p = clean_sel(parts == 0 ? 0 : (parts >= 2 && parts <= 5 ? parts : 1));
    s_orig_gm = g;
    s_orig_parts = p;
    return ((gm != 0 && g == 0u) || (parts != 0 && p == 0u)) ? -1 : 0;
}

/* 1 = the part plays the DMXOPL bank now (the engine's bank 2); *drum and *idx = the table index as gm_hyb_rec makes it */
static uint8_t dmx_index(uint8_t part, uint8_t note, uint8_t *drum, uint8_t *idx)
{
    uint8_t bank;
    if (part >= (uint8_t)PART_MAX || s_ready == 0u) return 0u;
    bank = s_part_bank[part];   /* as gm_hyb_rec since General MIDI became a property of each part: the part's own bank, drums by GM_DRUM */
    if (GM_DRUM(part)) {
        if (bank != (uint8_t)GM_BANK_DMXOPL || note < (uint8_t)HYB_DRUM_NOTE_LO || note > (uint8_t)HYB_DRUM_NOTE_HI) return 0u;
        *drum = 1u; *idx = (uint8_t)(note - (uint8_t)HYB_DRUM_NOTE_LO);
        return 1u;
    }
    if (bank != (uint8_t)GM_BANK_DMXOPL) return 0u;
    *drum = 0u; *idx = (uint8_t)(part_get(part)->prog & 0x7Fu);
    return 1u;
}

/* 1 = the part plays the set from the file now */
static uint8_t file_part(uint8_t part)
{
    if (part >= (uint8_t)PART_MAX || s_part_bank[part] != (uint8_t)GM_BANK_DMXOPL) return 0u;
    return (uint8_t)((s_parts_own == 0u && part_get(part)->gm_set != 0u ? s_orig_gm : s_orig_parts) == 5u);
}

/* A drum of the file (as DMXOPL's) ends at its note-off; one the default set fills in keeps that set's fixed length and place in the stereo picture. */
FMX_RAMCODE uint8_t gm_hyb_drum_keyoff(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    if (file_part(part) && GM_DRUM(part)) {
        if (s_file != 0 && note <= 127u && s_file->has_drum[note] != 0u) return 1u;
        if (gm_hyb_bank_rec((uint8_t)GM_BANK_SONIVOX, 1u, note) != (const uint8_t *)0) return 0u;
    }
    return fm1_gm_hyb_drum_keyoff(part, note);
}
FMX_RAMCODE uint8_t gm_hyb_drum_pan(uint8_t part)    /* ctx: AUDIO */
{
    if (file_part(part)) return (uint8_t)(s_drum_mono == 0u && GM_DRUM(part));   /* the file's own records are in the middle */
    return fm1_gm_hyb_drum_pan(part);
}

FMX_RAMCODE const uint8_t *gm_hyb_rec(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    uint8_t drum = 0u, idx = 0u;
    /* the part's own General MIDI state picks the selector (GM_ON() is true only while all 16 parts are GM) */
    const uint8_t part_gm = (uint8_t)(s_parts_own == 0u && part < (uint8_t)PART_MAX && part_get(part)->gm_set != 0u);
    const uint8_t sel3 = part_gm ? s_orig_gm : s_orig_parts;
    const uint8_t *r;
    if (sel3 == 5u && s_ready != 0u && file_part(part)) {   /* what the file lacks: the default set (Sonivox), else DMXOPL */
        const uint8_t dr = (uint8_t)(GM_DRUM(part) != 0), i = (uint8_t)((dr ? note : part_get(part)->prog) & 0x7Fu);
        if (s_file != 0 && (dr ? s_file->has_drum[i] : s_file->has_prog[i]) != 0u) return dr ? s_file->drum[i] : s_file->prog[i];
        r = gm_hyb_bank_rec((uint8_t)GM_BANK_SONIVOX, dr, i);
        return r != (const uint8_t *)0 ? r : fm1_gm_hyb_rec(part, note);
    }
    if (sel3 >= 3u && dmx_index(part, note, &drum, &idx)) {
        uint16_t off = (uint16_t)HYB_REC_NONE;
        const uint8_t *data = (const uint8_t *)0;
        if (sel3 == 3u) { data = g_hyb_apg_data; off = drum ? g_hyb_apg_drum[idx] : g_hyb_apg_prog[idx]; }
        if (data != (const uint8_t *)0 && off != (uint16_t)HYB_REC_NONE) return data + off;
        r = fm1_gm_hyb_rec(part, note);   /* the new bank lacks this sound: DMXOPL's, else Sonivox's */
        return r != (const uint8_t *)0 ? r : gm_hyb_bank_rec((uint8_t)GM_BANK_SONIVOX, drum, drum ? (uint8_t)(idx + (uint8_t)HYB_DRUM_NOTE_LO) : idx);
    }
    r = fm1_gm_hyb_rec(part, note);
    if (r != (const uint8_t *)0 && r >= s_dmx_data && r < s_dmx_data + HYB_DMX_BYTES) {
        const uint8_t sel = part_gm ? s_orig_gm : s_orig_parts;
        (void)sel;
    }
    return r;
}

/* the player's automatic voice limit (midibn::AutoVoiceCap, the rule every synth shares; design autovox-design-1210.md
 * section 3, "FmCore") lowers the voice pool's limit in force without the engine's own governor (setting 0x0401, kept off) and
 * without reserving or freeing memory. vpool_set_cap() is the call the engine's own CTL_SETTING handler makes; in a wide pool it
 * also records the size to reserve (want), which must stay the user's limit, else the next block would shrink the pool to the
 * lowered limit and grow it again on every raise. This file is always compiled with the engine (fm.cmake, fm_engine_portable.cmake,
 * build-fm-i586.sh), so these two calls need no other build change; no FM1 file is changed. Engine (sound) thread only. */
#include "../../third_party/fm-engine/engine/src/voice_pool/voice_pool.h"
void midibn_fm_pool_cap(uint32_t keep, uint32_t cap)
{
    vpool_set_cap((vp_cnt_t)cap);
#if VP_WIDE
    g_vpool.want = (vp_cnt_t)keep;   /* exactly what vpool_set_cap(keep) left there before */
#else
    (void)keep;
#endif
}
uint32_t midibn_fm_pool_active(void) { return (uint32_t)vpool_active(); }

/* a lowered limit alone ends no voice: each new note only takes the place of one, so in a dense passage all of them go on
 * (917 voices at a limit of 298 for 15 s on an LG G6, 6.6 s of sound missing). This takes at most "most" voices over the limit out per
 * call, with the engine's own shedding: the quietest let go first, held keys last, each faded in 3 ms. At an engine block's start only. */
void midibn_fm_pool_shed(uint32_t cap, uint32_t most)
{
    uint32_t left = 0u, v;
    if ((uint32_t)vpool_active() <= cap) return;
    for (v = 0u; v < (uint32_t)VP_HI(); v++) {
        const vp_meta_t *m = &g_vpool.meta[v];
        if (m->state != VS_FREE && !(m->state == VS_FADING && m->pend_part == VP_NONE8)) left++;   /* those already fading out do not count */
    }
    if (left <= cap) return;
    left -= cap;
    (void)vpool_shed((vp_cnt_t)(left < most ? left : most), 1u);
}

/* every setting given so far reaches the sound now. By itself the engine takes 12 settings per block, General MIDI mode
 * among the last, and the mode silences every voice and resets every channel: a song's first notes, instruments and volumes in those
 * blocks were lost. The same loop as at the end of the engine's own start (port/fmsynth.c fmsynth_init): MAIN's pass and AUDIO's
 * command step, without sound; the bound only guards against a row that never goes. Engine (sound) thread, between two blocks. */
#include "../../third_party/fm-engine/engine/src/control/control.h"
#include "../../third_party/fm-engine/engine/src/settings/settings.h"
void midibn_fm_settle(void)
{
    uint32_t k;
    for (k = 0u; k < 4096u && (set_pending_count() != 0u || ctl_room() < (uint8_t)CTLQ_SLOTS); k++) {
        ctl_main_loop();
        ctlq_apply();
    }
}

