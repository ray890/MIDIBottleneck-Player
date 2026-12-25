/* fm_voice_keep.h - keeps the player's FM voice limit in force (private test builds only, like all FM files).
 * The engine's voice-limit setting (SET_VOICE_CAP, settings/settings.h 0x0400) starts at its table default, 32, on every engine start
 * (fmsynth_init) and every settings reset (fmsynth_reset, or a settings reset inside the engine). The player's limit is 64 by
 * default, up to 254 (project decision of 11-28), so the sound
 * thread calls fm_voice_keep() at each engine block's start: one settings read, and the limit is put back only if something reset
 * it. Engine thread only (the PC profile's one-thread rule). Used by fm_win_output.cpp and tests/fm_voices_test.c. */
#ifndef MIDIBN_FM_VOICE_KEEP_H
#define MIDIBN_FM_VOICE_KEEP_H
#include "fmsynth.h"

#define MIDIBN_FM_SET_VOICE_CAP 0x0400u   /* SET_VOICE_CAP */

/* The engine hands its settings to the voice pool 12 per pass (SET_APPLY_PER_PASS, one pass per block), so after a start or a
 * reset the setting's value (fmsynth_get) is right at once but the pool gets it only some blocks later; until then the pool is at
 * its full size (vpool_init: 254) or the old value. So the pool's limit is also set directly, at every block start: the same
 * call the engine's own CTL_SETTING handler makes (set_wire.c), on the engine's thread, cheap (two stores), no FM1 file changed.
 * A later delivery of the same setting carries the same value (the engine delivers the value it holds then). */
/* the engine's vp_cnt_t (vp_idx.h) is two bytes in a wide pool (VOICE_MAX above 254: fm.cmake sets MIDIBN_FM_WIDE_POOL=1) */
#if defined(MIDIBN_FM_WIDE_POOL) && MIDIBN_FM_WIDE_POOL
typedef uint16_t midibn_fm_vp_cnt;
#else
typedef uint8_t midibn_fm_vp_cnt;
#endif
#ifdef __cplusplus
extern "C" void vpool_set_cap(midibn_fm_vp_cnt n);   /* engine voice_pool.h, ctx: AUDIO */
#else
void vpool_set_cap(midibn_fm_vp_cnt n);
#endif

/* returns 1 when the setting had been reset and was put back, else 0 */
static inline int fm_voice_keep(int want)
{
    int restored = 0;
    if (fmsynth_get((uint16_t)MIDIBN_FM_SET_VOICE_CAP, -1) != (int32_t)want)
        restored = fmsynth_set_voice_limit((uint32_t)want) == 0 ? 1 : 0;
    vpool_set_cap((midibn_fm_vp_cnt)want);
    return restored;
}

/* the same with the automatic voice limit's cap in force (cap < want lowers only the pool's limit in force; the engine's
 * setting and the pool's reserved size stay want). cap >= want is exactly fm_voice_keep(want). The two calls are in
 * win-integrated/fm_gm_hyb_private.c, built with the engine. */
#ifdef __cplusplus
extern "C" void midibn_fm_pool_cap(uint32_t keep, uint32_t cap);
extern "C" uint32_t midibn_fm_pool_active(void);
extern "C" void midibn_fm_pool_shed(uint32_t cap, uint32_t most);
extern "C" void midibn_fm_settle(void);   /* the settings given so far reach the sound now, not over the next blocks */
extern "C" void midibn_fm_parts_own(int on);  /* 1 = General MIDI mode off: the extra bank picked for the parts, 0 = the one picked for the mode */
#else
void midibn_fm_parts_own(int on);
void midibn_fm_pool_cap(uint32_t keep, uint32_t cap);
uint32_t midibn_fm_pool_active(void);
void midibn_fm_pool_shed(uint32_t cap, uint32_t most);
void midibn_fm_settle(void);
#endif
static inline int fm_voice_keep_cap(int want, int cap)
{
    int restored;
    if (cap >= want) return fm_voice_keep(want);
    restored = 0;
    if (fmsynth_get((uint16_t)MIDIBN_FM_SET_VOICE_CAP, -1) != (int32_t)want)
        restored = fmsynth_set_voice_limit((uint32_t)want) == 0 ? 1 : 0;
    midibn_fm_pool_cap((uint32_t)want, (uint32_t)(cap < 1 ? 1 : cap));
    return restored;
}
#endif
