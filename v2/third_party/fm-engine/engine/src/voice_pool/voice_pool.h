/* FM engine package: the FM synthesis engine of the FM-1 custom firmware, for PC players.
 * Copyright (C) 2026 Ray890
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, version 3 of the License.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along with this program (the file COPYING).
 * If not, see <https://www.gnu.org/licenses/>. Third-party parts: THIRD-PARTY-LICENSES.md. */
/* voice_pool.h - the shared voice pool (section 9). WP-09-1: structures and lists. */
#ifndef VOICE_POOL_H
#define VOICE_POOL_H
#include "../core/fmx_types.h"
#include "../mixer/mixer.h"
#include "../parts/parts.h"            /* PART_MAX */
#include "../fm_engine/fm_patch.h"     /* fm_patch_t */
#include "vp_idx.h"                    /* VOICE_MAX, vp_idx_t, vp_cnt_t, VP_NONE (bigpool 11-30) */
#define VP_NONE8             0xFFu     /* "none" in the 8-bit part and DX7-slot fields (dx_slot, pend_part, pend_slot) */
#define VPOOL_FADE_QUANTA    2u        /* a steal fade lasts 2 * 64 samples = 2.9 ms */
#define VPOOL_DX7_VOICES     16u
/* KEEP AUDIO BLOCK ON TIME (project decision of 24 Dec 2026; vpool_render.c has the rule): only the 32-voice pool, not the PC's. */
#ifndef VP_ONTIME
#define VP_ONTIME            (VOICE_MAX <= 32u)
#endif
#define VP_OT_MARGIN(block)  ((block) >> 5)   /* PROVISIONAL [estimate]: 3 % of the block kept for the board's work after the render */
#define VP_OT_LEARN_UNITS    720u             /* cost units in a block (six 6-operator voices, two quanta) before its cost is learnt */
#define VP_OT_MIN_VOICES    1u               /* one voice always stays, so the music never stops altogether */

/* part_flags bits */
#define VP_PF_PEDAL          1u
#define VP_PF_DX7            2u
#define VP_PF_PROTECT        4u

enum { VS_FREE = 0, VS_HELD = 1, VS_SUSTAINED = 2, VS_RELEASING = 3, VS_FADING = 4 };
/* msg-speed (1 Dec 2026): the releasing/fading bit maps pay off only in a big pool (1,024 voices: +116 % messages
 * per second with stealing on); at 32 and 254 voices their upkeep cost more than the full searches they replace.
 * So they exist only in the wide PC pool; the FM-1 and the narrow PC builds compile the plain searches, unchanged.
 * The host tests set VP_MAPS=1 in extra builds of the pool tests to check the map code at 32 voices. */
#ifndef VP_MAPS
#define VP_MAPS              VP_WIDE
#endif
#if VP_MAPS && defined(FMX_DEVICE_BUILD)
#error "voice_pool.h: the state bit maps (VP_MAPS) are for the PC package only"
#endif
/* wide64 (2 Dec 2026): with stealing on, the maps measured 10.6 % (32 voices) and 4.4 % (64) slower than the plain
 * searches on the quiet PC, and faster above. So with stealing on and a voice limit (cap_user) of VP_MAPS_MIN or
 * less, the wide pool switches the maps off at run time (maps_on = 0: not kept, the plain searches run); switching
 * them on rebuilds them from the slot states (vp_maps_pick). Both ways visit the same voices in the same order, so
 * every result is the same. The *_maps tests set VP_MAPS_MIN=0 (maps always on), test_property_mapsw 16. */
#if VP_MAPS && !defined(VP_MAPS_MIN)
#define VP_MAPS_MIN          64u
#endif
#define VP_BMW               (((uint32_t)VOICE_MAX + 31u) / 32u)   /* words of a one-bit-per-slot map (bm_rel, bm_fade) */
#define VP_NF_MAX            16u     /* msg-speed 2: slots vp_nosteal_room()'s memo can list as changed before it gives up */
/* msg-speed 3 (1 Dec 2026): vp_nosteal_room()'s memo exists only in the wide PC pool, like the bit maps: the FM-1
 * and the narrow PC builds compile the plain search, unchanged. The *_nfv host test builds (VP_NF_CHECK) switch it
 * on at 32 voices to check it. */
#ifndef VP_NF
#ifdef VP_NF_CHECK
#define VP_NF                1
#else
#define VP_NF                VP_WIDE
#endif
#endif
#if VP_NF && defined(FMX_DEVICE_BUILD)
#error "voice_pool.h: vp_nosteal_room()'s memo (VP_NF) is for the PC package only"
#endif
#if defined(VP_NF_CHECK) && !VP_NF
#error "voice_pool.h: VP_NF_CHECK needs VP_NF"
#endif
enum { VPOOL_OFF_NOTES = 0, VPOOL_OFF_SOUND = 1 };

typedef struct {
    uint8_t  state;      /* VS_* */
    uint8_t  part;       /* 0..15 */
    uint8_t  note;       /* 0..127 */
    uint8_t  vel;        /* 1..127 */
    vp_idx_t next;       /* next voice in this part's list (or free list), VP_NONE */
    vp_idx_t prev;       /* previous voice in this part's list (or free list), VP_NONE */
    uint8_t  fade_left;  /* quanta of fade still to render; valid in VS_FADING */
    uint8_t  dx_slot;    /* 0..15 in DX7 mode, else VP_NONE8 */
    uint8_t  pend_part;  /* a note waiting for this voice's fade to end; VP_NONE8 = none */
    uint8_t  pend_note;
    uint8_t  pend_vel;
    uint8_t  pend_slot;  /* DX7 mode: the dx_slot the pending note will take; else VP_NONE8 */
    uint32_t age;        /* value of the pool's note counter at note start */
} vp_meta_t;             /* 16 bytes (20 with 16-bit voice numbers); 32 voices = 512 bytes */

typedef struct { uint8_t part, note, state, level; } vpool_info_t;   /* for vpool_snapshot() */

typedef struct {
    VP_ARR(vp_meta_t, meta);         /* VP_ARR (vp_idx.h): [VOICE_MAX] on the FM-1, reserved at run time in a wide PC pool */
    VP_ARR(const fm_patch_t *, pend_patch);   /* patch captured at the vpool_note_on() call for a pending note */
    vp_idx_t  part_head[PART_MAX];   /* first voice of each part, newest first */
    vp_cnt_t  part_count[PART_MAX];  /* voices of each part, all states but FREE */
    vp_cnt_t  part_held[PART_MAX];   /* voices in VS_HELD (DX7 rule) */
    uint8_t   part_flags[PART_MAX];  /* VP_PF_* */
    uint8_t   dx_next[PART_MAX];     /* DX7 rotating start slot */
    vp_cnt_t  part_pend[PART_MAX];   /* pending notes per part */
    vp_idx_t  part_tail[PART_MAX];   /* last (oldest) voice of each part */
    vp_idx_t  free_head;
    vp_cnt_t  active;                /* voices not VS_FREE */
    vp_cnt_t  cap_user;              /* the setting, 1..VOICE_MAX */
    vp_cnt_t  cap_now;               /* min(cap_user, governor's cap) */
    uint8_t   q_index;               /* quantum number within the block */
    vp_cnt_t  gov_cap;               /* the load governor's cap (9.7), VOICE_MAX when it is not limiting */
    vp_idx_t  last_victim;           /* the voice vp_steal() last gave a pending note (vpool_dx7.c reads it) */
    vp_cnt_t  hiwat;                 /* bigpool 11-30: every slot from hiwat up is VS_FREE (the pool's searches stop there; was pad) */
    uint32_t  note_counter;
    uint32_t  heard_age;             /* note_counter when the last render pass began: a voice whose age is higher has made no sample yet */
    uint32_t  render_ticks_prev;
    uint32_t  rendered_prev;
    uint32_t  render_ticks_cur;
    uint32_t  rendered_cur;
#if VP_ONTIME
    uint32_t  ot_end;                /* load-clock time by which this block's work must be done (gov_block_plan) */
    uint32_t  ot_cost_q8;            /* average ticks per cost unit per quantum, Q8 (gov_block_plan); 0 = not known yet */
    uint32_t  ot_post;               /* measured ticks from the voices' end to the quantum's end: effects, equalizer, output */
    uint32_t  ot_tq;                 /* when the voices of the last quantum ended */
    uint32_t  ot_given;              /* running total: voices given up to keep a block on time */
    uint32_t  ot_given_units;        /* the same in cost units (vp_units: a DX7 operator is 9) */
    uint8_t   ot_on;                 /* 0 off, 1 on, 2 = just switched on */
#endif
    /* Hybrid engine step 6 (handover/hyb6.md): the voice type of each slot and of each pending note. */
    VP_ARR(uint8_t, vtype);          /* VP_T_*: which engine the slot's voice belongs to */
    VP_ARR(uint8_t, pend_type);      /* VP_T_* of the pending note on a fading voice */
    VP_ARR(const uint8_t *, pend_rec);    /* VP_T_HYB pending note: its hybrid patch record */
    VP_ARR(int8_t, hpan);            /* hybrid step 7: a VP_T_HYB voice's pan offset (stereo GM drums); 0 = the part's pan */
    /* msg-speed 2 (1 Dec 2026): vp_nosteal_room()'s memo (vpool_steal.c has the proof). nf_ok = 1: every slot NOT in
     * nf_list[0..nf_n-1] is known not freeable by vp_nosteal_room(); 0 = unknown (the next call searches every slot).
     * Kept by vp_nf_touch() (from vp_mark(), the pending-note drops) and vp_nf_reset() (render, fade step, settings).
     * Only when VP_NF (the wide PC pool and the *_nfv test builds); the FM-1 has none of it (0 bytes). */
#if VP_NF
    uint8_t   nf_ok;
    uint8_t   nf_n;
    vp_idx_t  nf_list[VP_NF_MAX];
#endif
#if VP_WIDE
    vp_cnt_t  nslots;                /* bigpool (b): slots reserved now (VP_SLOTS); every array above has nslots entries */
    vp_cnt_t  want;                  /* the size the voice-limit setting asks for; the port reserves it outside the render */
#endif
#if VP_MAPS
    /* msg-speed (1 Dec 2026), wide PC pool only (VP_MAPS): one bit per slot, bit v%32 of word v/32, set exactly
     * when meta[v].state is VS_RELEASING (bm_rel) or VS_FADING (bm_fade); vp_mark() after every state change keeps
     * them so. The steal, the pending-note searches and the fade steps visit only these voices, in the same rising
     * slot order as a search of every slot, so every result is the same. The FM-1 has none of this (0 bytes). */
    uint32_t  bm_rel[VP_BMW];
    uint32_t  bm_fade[VP_BMW];
    uint8_t   maps_on;               /* wide64: 1 = bm_rel/bm_fade are kept and searched; 0 = stale, plain searches */
    uint8_t   maps_ns;               /* wide64: copy of the stealing setting (1 = stealing off), kept by vpool_init() */
#endif
} vpool_t;                           /* 972 + VOICE_MAX bytes where pointers are 32 bits (narrow pool) */
/* bigpool (b), wide PC pool only: the pool side of a resize (no allocation here; port/fmsynth.c owns the memory).
 * vpool_slots_grown(n): the arrays already hold n > nslots entries; slots nslots..n-1 become free (appended to the
 * free list, which stays in ascending order) and nslots = n. vpool_slots_shrink(n): 1 if every slot from n up is free
 * (they leave the free list and nslots = n; the port may then shrink the arrays), else 0 and nothing changes. */
#if VP_WIDE
void     vpool_slots_grown(vp_cnt_t n);       /* ctx: PC sound thread, between renders */
int      vpool_slots_shrink(vp_cnt_t n);      /* ctx: PC sound thread, between renders */
#endif

/* Voice types (hybrid engine step 6). A slot holds a DX7 voice (fm_voice_t, 428 bytes), a hybrid voice
 * (hyb_voice_t, 328 bytes) or, since step 9, an extended voice (hyb_xvoice_t, 440 bytes) in one union;
 * 0 = DX7, so a cleared pool is all DX7. */
#define VP_T_DX7             0u
#define VP_T_HYB             1u
/* Engine step 9 piece D: the extended DX7 voice (hyb_xvoice_t, 440 bytes, PROVISIONAL name). A part takes it
 * only when its extension block (hyb_xpart, piece A) is not "plain DX7"; a plain part starts VP_T_DX7 as before. */
#define VP_T_XDX             2u

extern vpool_t g_vpool;              /* only AUDIO reads or writes it (cross-context: vpool_active, vpool_part_count) */
void     vpool_set_on_time(uint8_t on);       /* ctx: AUDIO. SET_VOICE_ON_TIME (vpool_steal.c); the wide PC pool ignores it */

void     vpool_init(void);                    /* ctx: INIT */
int      vpool_note_on(uint8_t part, uint8_t note, uint8_t vel);   /* ctx: AUDIO. voice index, -1 pending, -2 ignored (section 9.2) */
void     vpool_note_off(uint8_t part, uint8_t note);               /* ctx: AUDIO */
void     vpool_choke(uint8_t part, uint8_t note);                  /* ctx: AUDIO. WP-10-8 (10.9 row 9b): the part's voice on this note, held or releasing, gets the normal fast fade (an exclusive-group drum); a pending note of it is cancelled */
void     vpool_all_off(uint8_t part, uint8_t mode);                /* ctx: AUDIO */
void     vpool_render_quantum(mix_bus_t *bus);                     /* ctx: AUDIO */
void     vpool_set_cap(vp_cnt_t n);           /* ctx: AUDIO */
void     vpool_set_steal(uint8_t on);         /* ctx: AUDIO. R112 STEAL VOICES: 0 = a note at the cap is refused (counted), never steals */
#if VP_MAPS
void     vp_maps_pick(void);                  /* ctx: AUDIO. wide64: maps_on from stealing and cap_user; rebuilds the maps when they come on */
#endif
vp_cnt_t vpool_active(void);                  /* ctx: ANY */

/* WP-09-2 additions */
void     vpool_sustain(uint8_t part, uint8_t down);   /* ctx: AUDIO. pedal down/up for a part */
vp_cnt_t vpool_part_count(uint8_t part);            /* ctx: ANY. voices of the part, all states but FREE */
void     vpool_reap_done(void);                       /* ctx: AUDIO. frees every VS_RELEASING voice that fm_voice_done() reports finished; the render step calls it after each quantum */

/* WP-09-3 additions (section 9.4, vpool_steal.c) */
#define VP_PEND_SUSTAIN      0x80u     /* bit 7 of pend_vel: the pending note had its note-off with the pedal down; it starts VS_SUSTAINED */
void     vpool_all_off_keep(uint8_t part, uint8_t mode, const uint32_t keep[4]);  /* ctx: AUDIO. WP-07-5 (7.5 case 5): as vpool_all_off() for one part, but VS_HELD and VS_SUSTAINED voices whose note has its bit set in keep[] stay as they are */
void     vpool_set_part_protect(uint8_t part, uint8_t on);  /* ctx: AUDIO. sets or clears VP_PF_PROTECT; only writes that flag */
void     vpool_set_gov_cap(vp_cnt_t n);              /* ctx: AUDIO. the governor's cap (1..VOICE_MAX); cap_now = min(cap_user, n) */
uint8_t  vpool_shed_happened(void);                   /* ctx: AUDIO. 1 if vpool_shed() freed a voice since the governor's last block start; for spk_defer() (9.2) */
void     vpool_shed_clear(void);                      /* ctx: AUDIO. governor only: called at the start of gov_block_plan() */
int      vpool_shed(vp_cnt_t n, uint8_t allow_held);   /* ctx: AUDIO. governor only (9.7): takes up to n voices out, returns how many; never below GOV_MIN_VOICES left */
void     vpool_start_pending(void);                  /* ctx: AUDIO. render step 2 (9.5): starts every pending note whose fade has ended */
void     vpool_fade_step(void);                       /* ctx: AUDIO. render step 4 (9.5), after rendering: counts fade_left down, frees finished fading voices with no pending note */
/* WP-09-4 (vpool_alloff.c): vpool_all_off() is declared above; part 0xFF = all parts in one walk.
 * Test builds define VPOOL_VISIT_COUNT to count the voices vpool_all_off() visits. */
#ifdef VPOOL_VISIT_COUNT
extern uint32_t g_vpool_visits;
#endif
/* WP-09-5 additions (section 9.5, vpool_render.c). vpool_render_quantum() is declared above. Per quantum it
 * runs: evq_drain_quantum(q_index), part_quantum_tick(), mixer_begin(bus), vpool_start_pending(), each
 * sounding part rendered into bus->part and mixer_add_part() once, vpool_fade_step(), vpool_reap_done(),
 * then adds its hal_ticks24() time and voice count to render_ticks_cur / rendered_cur. */
void     vpool_block_begin(void);                     /* ctx: AUDIO. once per block before step 5: q_index = 0, cur sums -> prev */
uint32_t vpool_render_ticks_prev(void);               /* ctx: AUDIO. render time of the previous block, 24 MHz ticks */
uint32_t vpool_rendered_prev(void);                   /* ctx: AUDIO. cost units rendered in the previous block (hybrid step 6: was voice-quanta; vp_units() per voice per quantum) */
/* Section 6 glue (parts.c): fm_ctrl_tick() for every active part, once per quantum, before any voice
 * renders. Tests that do not link parts.c supply their own. */
void     part_quantum_tick(void);                     /* ctx: AUDIO */

/* WP-09-7 (vpool_dx7.c): DX7 behaviour mode, section 9.8. WP-06-7 (vpool_legato.c, real engine): mono legato. */
void     vpool_set_part_dx7(uint8_t part, uint8_t on);    /* ctx: AUDIO. parts call it when the mode changes; release the part's notes first (6.3) */
int      vpool_legato(uint8_t part, uint8_t from_note, uint8_t to_note, uint8_t vel, uint8_t with_env);  /* ctx: AUDIO. 0, or -1 if no VS_HELD voice on from_note */
int      vp_dx7_note_on(uint8_t part, uint8_t note, uint8_t vel, const fm_patch_t *patch);   /* ctx: AUDIO. internal: voice index, -1 pending, -2 ignored */
void     vp_dx7_note_off(uint8_t part, uint8_t note);     /* ctx: AUDIO. internal */

/* internal to the pool (vpool_notes.c and vpool_steal.c) */
void     vp_begin_release(vp_idx_t v);                /* ctx: AUDIO. a HELD or SUSTAINED voice becomes VS_RELEASING */
uint32_t vp_tail_level(vp_idx_t v);                   /* ctx: AUDIO. the level by which released notes are compared (GM drums louder) */
uint8_t  vp_loud_drum(vp_idx_t v);                    /* ctx: AUDIO. 1 = a GM drum still above -48 dB: goes last */
int      vp_steal(uint8_t part, uint8_t note, uint8_t vel, const fm_patch_t *patch);  /* ctx: AUDIO. note-on at the cap: -1 = pending on a victim, -2 = refused (counted) */
int      vp_nosteal_room(void);                       /* ctx: AUDIO. stealing off only: frees soundless slots at the cap; 1 = a note may start. Stealing on: 0, nothing done */
uint8_t  vp_pend_cancel(uint8_t part, uint8_t note);  /* ctx: AUDIO. cancels a pending note of that part and key; 1 if one was found */
uint8_t  vp_pend_note_off(uint8_t part, uint8_t note); /* ctx: AUDIO. note-off for a pending note: cancel, or mark VP_PEND_SUSTAIN when the pedal is down; 1 if found */

/* Glue the pool needs from other sections (WP-09-2 uses these accessors because fm_voice_t and part_t
 * are opaque here). The real ones come with sections 4/6; fm_stub.c supplies them for tests. */
struct fm_voice;
struct fm_ctrl;
struct fm_voice   *vp_voice(vp_idx_t v);             /* ctx: AUDIO. &g_fm_voice[v] */
const fm_patch_t  *vp_part_patch(uint8_t part);       /* ctx: AUDIO. part_get(part)->patch */
const struct fm_ctrl *vp_part_ctrl(uint8_t part);     /* ctx: AUDIO. the part's controller state */
/* 1 Dec 2026: a DX7 voice's start and render (= fm_voice_start with the part's controllers, fm_voice_render); a
 * GM drum part's voice whose patch uses the LFO runs its own LFO (vpool_render.c; fm_stub.c in the stub tests). */
uint8_t  vp_dx_start(vp_idx_t v, uint8_t part, const fm_patch_t *patch, uint8_t note, uint8_t vel);   /* ctx: AUDIO */
void     vp_dx_render(vp_idx_t v, const struct fm_ctrl *c, int32_t *out);   /* ctx: AUDIO */

/* Hybrid engine step 6: the second voice type in the same slots. vpool_render.c has the real ones,
 * fm_stub.c the test ones (the stub engine). */
struct hyb_voice;
struct hyb_voice  *vp_hyb(vp_idx_t v);             /* ctx: AUDIO. the slot's hybrid voice (same storage as vp_voice(v)) */
void     vp_hyb_tick(void);                           /* ctx: AUDIO. the chip-wide OPL LFOs, once per quantum */
void     vp_hyb_render(vp_idx_t v,const struct fm_ctrl *c, int32_t *out);   /* ctx: AUDIO */
int8_t   vp_hyb_pan(uint8_t part, const uint8_t *rec);  /* ctx: AUDIO. hybrid step 7: the pan offset a new hybrid voice gets (stereo GM drums), else 0 */
/* Cost units of slot v's voice for one quantum, by its type [ESTIMATE weights, vpool_render.c];
 * the governor learns ticks per unit. */
uint16_t vp_units(vp_idx_t v);                       /* ctx: AUDIO */
uint32_t vpool_ending(uint32_t *units);               /* ctx: AUDIO. voices gone after this block; adds their units to *units */
uint32_t vpool_active_units(void);                   /* ctx: AUDIO. vp_units() summed over every voice not VS_FREE */
/* As vpool_shed(), but sheds until the freed units reach `units` (each voice counted with vp_units()
 * before it goes); *freed = the units freed. Returns the voices shed. Governor only. */
int      vpool_shed_units(uint32_t units, uint8_t allow_held, uint32_t *freed);   /* ctx: AUDIO */
/* Entry point for a hybrid note (step 7 wires MIDI to it; for now the tests): as vpool_note_on() in normal
 * mode, but the voice plays the hybrid patch record rec (tools/hybconv/HYBRID_PATCH.md); the record must
 * stay in memory while the note may still be pending. DX7 mode (VP_PF_DX7) is not used for it. */
int      vpool_note_on_hyb(uint8_t part, uint8_t note, uint8_t vel, const uint8_t *rec);   /* ctx: AUDIO */
/* Engine calls of the second type (hyb_voice.h declares them with hyb_voice_t = struct hyb_voice). */
uint8_t  hyb_voice_start(struct hyb_voice *v, const uint8_t *rec, uint8_t note, uint8_t vel);   /* ctx: AUDIO */
void     hyb_voice_release(struct hyb_voice *v);      /* ctx: AUDIO */
void     hyb_voice_fade_out(struct hyb_voice *v);     /* ctx: AUDIO */
uint32_t hyb_voice_level(const struct hyb_voice *v);  /* ctx: ANY */
uint8_t  hyb_voice_done(const struct hyb_voice *v);   /* ctx: ANY */

/* Engine step 9 piece D: the third voice type (VP_T_XDX). vpool_render.c has the real ones, fm_stub.c the test ones. */
struct hyb_xvoice;
struct hyb_xvoice *vp_xv(vp_idx_t v);                /* ctx: AUDIO. the slot's extended voice (same storage; its embedded fm_voice_t is vp_voice(v)) */
uint8_t  vp_part_xdx(uint8_t part);                   /* ctx: AUDIO. 1 = the part's store is not plain DX7 (hyb_xpart_plain), so its notes take VP_T_XDX */
/* Starts the extended voice in slot v for the part (patch and controllers as fm_voice_start, the six shapes read
 * from the part's store now). 0 = refused (nothing changed), as fm_voice_start. */
uint8_t  vp_xv_start(vp_idx_t v, uint8_t part, const fm_patch_t *patch, uint8_t note, uint8_t vel);   /* ctx: AUDIO */
void     vp_xv_render(vp_idx_t v,const struct fm_ctrl *c, int32_t *out);   /* ctx: AUDIO */
/* Core 1 render of slot v, any type (DX7, hybrid, extended), with that core's work areas. The pool renders on
 * core 0 only so far; this is the dispatch the core split will call (tests compare it with core 0). */
void     vp_render_c1(vp_idx_t v,const struct fm_ctrl *c, int32_t *out);   /* ctx: CORE1 */
void     hyb_xvoice_release(struct hyb_xvoice *v);    /* ctx: AUDIO */
void     hyb_xvoice_fade_out(struct hyb_xvoice *v);   /* ctx: AUDIO */
uint32_t hyb_xvoice_level(const struct hyb_xvoice *v);   /* ctx: ANY */
uint8_t  hyb_xvoice_done(const struct hyb_xvoice *v);    /* ctx: ANY */
/* Test builds define VPOOL_XV_COUNT: every entry into the extended voice's code through the pool (start, render,
 * legato) is counted, so the E1 guard can prove a pool with only plain parts never enters it. */
#ifdef VPOOL_XV_COUNT
extern uint32_t g_vpool_xv_entries;
#define VP_XV_COUNT() (g_vpool_xv_entries++)
#else
#define VP_XV_COUNT() ((void)0)
#endif

/* WP-09-1 list primitives. Every voice is in exactly one list: the free list (state VS_FREE) or its
 * part's list. Free list: doubly linked through next/prev from free_head. Part list: newest at
 * part_head, oldest at part_tail. All constant time. */
vp_idx_t vp_alloc(void);                      /* ctx: AUDIO. takes free_head out of the free list (it is then in no list; state stays VS_FREE until vp_link); VP_NONE if none free */
void     vp_unlink(vp_idx_t v);               /* ctx: AUDIO. v must be in a list: removes it and fixes active/part_count/part_held; v is then in no list, so vp_link or vp_free it at once */
void     vp_link(uint8_t part, vp_idx_t v);   /* ctx: AUDIO. v must be in no list: it becomes the newest voice of part, state VS_HELD; raises hiwat to v + 1 if needed */
void     vp_free(vp_idx_t v);                 /* ctx: AUDIO. v must be in no list: it is inserted into the free list in ascending voice number (so vp_alloc takes the lowest free slot first), state VS_FREE; lowers hiwat past free top slots; at most hiwat steps */
/* bigpool (11-30): every search over all slots covers only 0..hiwat-1. vp_alloc() takes the lowest free slot, so the
 * slots in use stay packed low and a big pool with few voices playing costs about what a small one does. Only
 * VS_FREE slots are skipped and the order is unchanged, so the results are the same as a search of every slot. */
#define VP_HI()  (g_vpool.hiwat)

/* msg-speed (1 Dec 2026): bm_rel / bm_fade follow meta[v].state; vp_mark() is called after every write of it
 * (and by vp_link / vp_free). Without VP_MAPS (the FM-1, narrow PC builds) it is empty and compiles to nothing.
 * Words to visit: VP_BMN() covers every slot below hiwat. */
/* msg-speed 2 (1 Dec 2026): vp_nosteal_room()'s memo (vpool_steal.c). vp_nf_touch(v): slot v may have become
 * freeable; it is listed, or the memo is dropped when the list is full. Nothing to do while the memo is off
 * (always, with stealing on). vp_nf_reset(): every slot may have changed (render, fade step, settings).
 * Without VP_NF (the FM-1, narrow PC builds) both are empty macros: no code at all. */
#if VP_NF
FMX_RAMCODE static inline void vp_nf_touch(vp_idx_t v)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    if (p->nf_ok) {
        if (p->nf_n < VP_NF_MAX) p->nf_list[p->nf_n++] = v;
        else p->nf_ok = 0u;
    }
}
FMX_RAMCODE static inline void vp_nf_reset(void)    /* ctx: AUDIO */
{
    g_vpool.nf_ok = 0u;
}
#else
#define vp_nf_touch(v)       ((void)0)
#define vp_nf_reset()        ((void)0)
#endif
#if VP_MAPS
#define VP_BMN() (((uint32_t)g_vpool.hiwat + 31u) >> 5)
FMX_RAMCODE static inline void vp_mark_bits(vp_idx_t v)    /* ctx: AUDIO. v's two map bits from its state */
{
    const uint8_t s = g_vpool.meta[v].state;
    const uint32_t w = (uint32_t)v >> 5, b = (uint32_t)1u << ((uint32_t)v & 31u);
    g_vpool.bm_rel[w]  = (g_vpool.bm_rel[w]  & ~b) | ((s == VS_RELEASING) ? b : 0u);
    g_vpool.bm_fade[w] = (g_vpool.bm_fade[w] & ~b) | ((s == VS_FADING) ? b : 0u);
}
FMX_RAMCODE static inline void vp_mark(vp_idx_t v)    /* ctx: AUDIO */
{
    vp_nf_touch(v);
    if (g_vpool.maps_on) vp_mark_bits(v);            /* wide64: maps off = not kept (rebuilt when they come on) */
}
/* the lowest set bit's number (bits != 0). PC only (VP_MAPS never builds for the FM-1), so the compiler's
 * one-instruction count-trailing-zeros is used instead of a branchy plain loop. */
static inline uint32_t vp_bit0(uint32_t bits)    /* ctx: ANY */
{
    return (uint32_t)__builtin_ctz(bits);
}
#elif VP_NF
FMX_RAMCODE static inline void vp_mark(vp_idx_t v)    /* ctx: AUDIO. No maps: only the memo above (*_nfv tests) */
{
    vp_nf_touch(v);
}
#else
static inline void vp_mark(vp_idx_t v)    /* ctx: ANY. No maps, no memo: nothing to keep */
{
    (void)v;
}
#endif
#endif
