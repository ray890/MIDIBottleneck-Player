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
/* vpool_render.c - WP-09-5: the render loop, step 5a of the block pipeline (section 9.5). Own code.
 *
 * Order inside one quantum (9.5 steps 1..5): the steady-timing drain of this step, the per-part
 * controller tick, mixer_begin(), the pending notes whose fade has ended (so a stolen note starts in
 * the same quantum its fade ended, not one later), then the voices grouped by part: bus->part is
 * cleared, every voice of the part adds its 64 samples, mixer_add_part() once. Parts with no voice
 * are skipped entirely. After rendering the faded and the finished released voices are freed, so a
 * voice that went silent in this quantum is free before the next one.
 *
 * The real voice array g_fm_voice and vp_voice() live here; test builds that link the stub engine
 * (tests/unit/voice_pool/fm_stub.c) define VPOOL_STUB_ENGINE and get them from the stub instead. */
#include "voice_pool.h"
#include "../fm_engine/fm_engine.h"
#include "../event_queue/event_queue.h"
#include "../hal/hal.h"
#include "../gm/gm_hooks.h"
#include "../core/fmx_opsteps.h"
#if VP_ONTIME
#include "vpool_vtype.h"
#include "../telemetry/telemetry.h"
#endif

#ifndef VPOOL_STUB_ENGINE
#include "../hyb_engine/hyb_voice.h"
#include "../hyb_engine/hyb_xvoice.h"
#include "../hyb_engine/hyb_xpatch.h"

/* Hybrid step 6: one slot holds any voice type (g_vpool.vtype[v]). Step 9 piece D: the extended voice is the
 * largest, 440 bytes (its fm_voice_t first, so dx and xv.fm share the address); 32 slots grow by 384 bytes. */
/* GM drum vibrato (project decision of 1 Dec 2026): a DX7 voice of a GM drum part whose drum patch uses the LFO
 * runs its own LFO with the patch's speed, delay and wave, keyed at the hit (phase as DX7 key sync, delay from 0),
 * instead of the part's. Its 12 bytes of state sit in the slot bytes a DX7 voice leaves unused (428 of 440), so
 * the pool needs no extra RAM. fm_voice_t.own_lfo (cleared by every fm_voice_start) says the state is valid. */
typedef struct { uint32_t phase, delaystate; uint8_t speed, delay, wave, rand; } vp_dlfo_t;   /* 12 bytes */
typedef struct { fm_voice_t fm; vp_dlfo_t lfo; } vp_dvoice_t;
typedef union { fm_voice_t dx; hyb_voice_t hy; hyb_xvoice_t xv; vp_dvoice_t dd; } vp_slot_t;
typedef char vp_slot_size_check_t[(sizeof(vp_slot_t) == sizeof(hyb_xvoice_t) && sizeof(hyb_voice_t) <= sizeof(fm_voice_t)) ? 1 : -1];
typedef char vp_dvoice_size_check_t[(sizeof(vp_dvoice_t) <= sizeof(hyb_xvoice_t)) ? 1 : -1];
#if VP_WIDE
vp_slot_t *g_vp_slot;                  /* bigpool (b), wide PC pool: VP_SLOTS slots reserved by port/fmsynth.c */
uint32_t vp_slot_bytes(void) { return (uint32_t)sizeof(vp_slot_t); }   /* ctx: PC sound thread. for the reserving */
void *vp_slot_get(void) { return g_vp_slot; }                           /* ctx: PC sound thread, between renders */
void vp_slot_set(void *mem) { g_vp_slot = (vp_slot_t *)mem; }           /* ctx: PC sound thread, between renders */
#else
vp_slot_t g_vp_slot[VOICE_MAX];       /* one engine voice per pool slot; only AUDIO touches it */
#endif
#ifdef VPOOL_XV_COUNT
uint32_t g_vpool_xv_entries;
#endif
/* The chip-wide OPL LFOs, starting in the hyb_lfo_init() state (vibrato phase 0x40000000 = vibrato 0;
 * all zero would start the vibrato a quarter cycle late). test_hyb_pool_fm checks it against hyb_lfo_init(). */
static hyb_lfo_t s_hyb_lfo = { 0u, 0x40000000u, 0, 0, 0, 0 };
FMX_RAMCODE const hyb_lfo_t *vp_hyb_lfo(void) { return &s_hyb_lfo; }   /* ctx: ANY. for the tests */

FMX_RAMCODE struct fm_voice *vp_voice(vp_idx_t v)    /* ctx: AUDIO */
{
    return &g_vp_slot[v].dx;
}

/* Starts a DX7 voice (= fm_voice_start with the part's controllers). A GM drum part's voice whose patch has pitch
 * vibrato (depth and sensitivity) or amplitude modulation depth also gets its own LFO, keyed now. */
FMX_RAMCODE uint8_t vp_dx_start(vp_idx_t v, uint8_t part, const fm_patch_t *patch, uint8_t note, uint8_t vel)    /* ctx: AUDIO */
{
    vp_dvoice_t *d = &g_vp_slot[v].dd;
    const uint8_t *b;
    if (!fm_voice_start(&d->fm, patch, vp_part_ctrl(part), note, vel)) return 0u;
    b = patch->b;
    if (!((b[139] != 0u && (b[143] & 7u) != 0u) || b[140] != 0u) || !GM_DRUM(part)) return 1u;
    d->fm.own_lfo = 1u;
    d->lfo.phase = (1u << 31) - 1u;                   /* = fm_lfo_keydown with sync */
    d->lfo.delaystate = 0u;
    d->lfo.speed = b[137];
    d->lfo.delay = b[138];
    d->lfo.wave = b[142];
    d->lfo.rand = 0u;
    return 1u;
}

/* The controllers for a voice with its own LFO: the part's, with lfo_val and lfo_delay from the voice's LFO
 * (advanced one quantum, as fm_ctrl_tick does for the part). */
FMX_RAMCODE static void vp_dlfo_ctrl(vp_dlfo_t *s, const fm_ctrl_t *c, fm_ctrl_t *cc)
{
    fm_lfo_t l;
    fm_lfo_params(&l, s->speed, s->delay, 0u, s->wave);
    l.phase = s->phase;
    l.delaystate = s->delaystate;
    l.randstate = s->rand;
    l.pad = 0u;
    *cc = *c;
    cc->lfo_val = fm_lfo_sample(&l);
    cc->lfo_delay = fm_lfo_delay(&l);
    s->phase = l.phase;
    s->delaystate = l.delaystate;
    s->rand = l.randstate;
}

/* Renders a DX7 voice (= fm_voice_render), with its own LFO when it has one. */
FMX_RAMCODE void vp_dx_render(vp_idx_t v, const struct fm_ctrl *c, int32_t *out)    /* ctx: AUDIO */
{
    vp_dvoice_t *d = &g_vp_slot[v].dd;
    fm_ctrl_t cc;
    if (!d->fm.own_lfo) { fm_voice_render(&d->fm, c, out); return; }
    vp_dlfo_ctrl(&d->lfo, c, &cc);
    fm_voice_render(&d->fm, &cc, out);
}

FMX_RAMCODE struct hyb_voice *vp_hyb(vp_idx_t v)    /* ctx: AUDIO */
{
    return &g_vp_slot[v].hy;
}

FMX_RAMCODE void vp_hyb_tick(void)    /* ctx: AUDIO */
{
    hyb_lfo_tick(&s_hyb_lfo);
}

FMX_RAMCODE void vp_hyb_render(vp_idx_t v,const struct fm_ctrl *c, int32_t *out)    /* ctx: AUDIO */
{
    hyb_voice_render(&g_vp_slot[v].hy, c, &s_hyb_lfo, out);
}

/* Cost units [ESTIMATE, engine plan Part C table; 1 unit = about 3 cycles per sample at 240 MHz]:
 * DX7 voice 9 per operator computed + 6 (6 operators: 60 = 180 cycles, 2: 24 = 72); hybrid voice 8 per
 * operator + 3 (4 operators: 35 = 105 cycles, 2: 19 = 57). Step 8 replaces them by device measurements. */
#define VP_UNITS_DX7_OP   9u
#define VP_UNITS_DX7_BASE 6u
#define VP_UNITS_HYB_OP   8u
#define VP_UNITS_HYB_BASE 3u
/* Extended voice (step 9 piece D, decided by delegation 25 Nov 2026) [ESTIMATE until step 8 measures it]: an
 * all-sine voice counts exactly as a DX7 voice; an operator with a non-sine shape (1..8) counts 1.4 x a DX7
 * operator, rounded up: 9 x 1.4 = 12.6 -> 13. Shapes above 8 play as sine and count as sine. */
#define VP_UNITS_XDX_OP   13u

FMX_RAMCODE uint16_t vp_units(vp_idx_t v)    /* ctx: AUDIO */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_HYB)
        return (uint16_t)(VP_UNITS_HYB_OP * hyb_voice_cost(&g_vp_slot[v].hy) + VP_UNITS_HYB_BASE);
    if (t == VP_T_XDX) {
        const hyb_xvoice_t *x = &g_vp_slot[v].xv;
        uint32_t u = VP_UNITS_DX7_BASE, op;
        for (op = 0u; op < (uint32_t)HYB_K6_OPS; op++) {
            if (!(x->fm.opmask & (1u << op))) continue;           /* bit n of the mask = op[n], as fm_voice_cost counts */
            u += (x->shape.wave[op] >= 1u && x->shape.wave[op] <= 8u) ? VP_UNITS_XDX_OP : VP_UNITS_DX7_OP;
        }
        return (uint16_t)u;
    }
    return (uint16_t)(VP_UNITS_DX7_OP * fm_voice_cost(&g_vp_slot[v].dx) + VP_UNITS_DX7_BASE);
}

/* Engine step 9 piece D: the extended voice in the pool. */
FMX_RAMCODE struct hyb_xvoice *vp_xv(vp_idx_t v)    /* ctx: AUDIO */
{
    return &g_vp_slot[v].xv;
}

FMX_RAMCODE uint8_t vp_part_xdx(uint8_t part)    /* ctx: AUDIO */
{
    return (uint8_t)(hyb_xpart_plain(part) ? 0u : 1u);
}

FMX_RAMCODE uint8_t vp_xv_start(vp_idx_t v,uint8_t part, const fm_patch_t *patch, uint8_t note, uint8_t vel)    /* ctx: AUDIO */
{
    uint8_t sh[HYB_K6_OPS];
    uint8_t op;
    VP_XV_COUNT();
    for (op = 0u; op < (uint8_t)HYB_K6_OPS; op++) sh[op] = (uint8_t)hyb_xpart_shape(part, op);
    if (!hyb_xvoice_start(&g_vp_slot[v].xv, patch, sh, vp_part_ctrl(part), note, vel)) return 0u;
    for (op = 0u; op < (uint8_t)HYB_K6_OPS; op++)     /* its DX7 part counted every operator as a sine (fmx_opsteps.h) */
        if ((g_vp_slot[v].xv.fm.opmask & (1u << op)) && g_vp_slot[v].xv.shape.wave[op] >= 1u && g_vp_slot[v].xv.shape.wave[op] <= 8u)
            fmx_ops_more(VP_UNITS_XDX_OP - VP_UNITS_DX7_OP);
    return 1u;
}

FMX_RAMCODE void vp_xv_render(vp_idx_t v,const struct fm_ctrl *c, int32_t *out)    /* ctx: AUDIO */
{
    VP_XV_COUNT();
    hyb_xvoice_render(&g_vp_slot[v].xv, c, out);
}

FMX_RAMCODE void vp_render_c1(vp_idx_t v,const struct fm_ctrl *c, int32_t *out)    /* ctx: CORE1 */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_DX7) {
        vp_dvoice_t *d = &g_vp_slot[v].dd;
        fm_ctrl_t cc;
        if (!d->fm.own_lfo) fm_voice_render_c1(&d->fm, c, out);
        else { vp_dlfo_ctrl(&d->lfo, c, &cc); fm_voice_render_c1(&d->fm, &cc, out); }
    }
    else if (t == VP_T_HYB) hyb_voice_render_c1(&g_vp_slot[v].hy, c, &s_hyb_lfo, out);
    else { VP_XV_COUNT(); hyb_xvoice_render_c1(&g_vp_slot[v].xv, c, out); }
}
#endif

FMX_RAMCODE void vpool_block_begin(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    p->q_index = 0u;
    p->render_ticks_prev = p->render_ticks_cur;
    p->rendered_prev = p->rendered_cur;
    p->render_ticks_cur = 0u;
    p->rendered_cur = 0u;
}

FMX_RAMCODE uint32_t vpool_render_ticks_prev(void) { return g_vpool.render_ticks_prev; }   /* ctx: AUDIO. RAM code: the governor calls it */
FMX_RAMCODE uint32_t vpool_rendered_prev(void)     { return g_vpool.rendered_prev; }       /* ctx: AUDIO. RAM code: the governor calls it */

#if VP_ONTIME
/* KEEP AUDIO BLOCK ON TIME (SET_VOICE_ON_TIME; project decision of 24 Dec 2026).
 * At the start of each quantum the time left until ot_end, less the measured time of what follows the voices
 * (ot_post per quantum), is shared between the quanta still to come. While even the dearest voices would fit twice,
 * nothing more is done. Otherwise the clock is read before every voice, and while the voices not yet rendered would
 * take longer than the time left, one of them is given up, cheapest loss first:
 *   1. a voice already fading out;  2. a released note, the quietest first;
 *   3. a note kept by the pedal;    4. a held note; in 3 and 4 the oldest first, protected keys and GM drums last
 *   (a drum above -48 dB counts as held, although it is released at once).
 * A fading voice that a new note waits for goes with step 1, but only its sound: the slot stays, and the note starts when
 * it would have (s_ot_mute). When a chord takes every voice's place at once there is nothing else to leave out: such blocks
 * were late although the governor had foreseen their length exactly (handover/opsteps-1224.md). One voice always stays.
 * No click: the last sample a given-up voice made runs down to zero over one quantum in its part's sound.
 * What it cannot prevent: effects, equalizer and speaker correction that alone take longer than the block, a delay
 * after the last voice, and time with all interrupts off (saving to flash). */
#define OT_UNITS_MAX 84u                              /* the dearest voice: 6 + 6 x 13 cost units (vp_units) */
static int32_t  s_ot_last[VOICE_MAX];                 /* the last sample each voice added to its part */
static int32_t  s_ot_cut[PART_MAX];                   /* sum of the last samples of the voices given up, per part */
static uint32_t s_ot_done;                            /* bit v: voice v is rendered in this quantum */
static uint32_t s_ot_left;                            /* cost units not yet rendered in this quantum */
static uint32_t s_ot_t0, s_ot_units;                  /* when this quantum's voices began, and the cost units rendered since */
static uint32_t s_ot_stop;                           /* the voices of this quantum must be done by then */
static uint32_t s_ot_heard;                           /* a voice with a higher age has made no sound yet */
static uint8_t  s_ot_watch;                           /* 1 = the clock is read before every voice */
static uint32_t s_ot_mute;                            /* bit v: fading voice v is no longer rendered; a note waits for its slot */
#define OT_MUTED(v) ((s_ot_mute >> (v)) & 1u)

/* Once per quantum, after the waiting notes have started: forgets the silenced voices whose note now sounds, and frees
 * those whose note was ended while it waited (never rendered again, they would never report themselves finished). */
static FMX_RAMCODE void ot_unmute(void)    /* ctx: AUDIO */
{
    vp_idx_t v;
    for (v = 0u; v < VOICE_MAX; v++) {
        const vp_meta_t *m = &g_vpool.meta[v];
        if (!OT_MUTED(v)) continue;
        if (m->state == VS_FADING) {
            if (m->pend_part != VP_NONE8) continue;
            vp_unlink(v);
            vp_free(v);
        }
        s_ot_mute &= ~(1u << v);
    }
}

static FMX_RAMCODE void ot_begin(uint32_t now)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    int32_t left;
    vp_idx_t v;
    if (p->ot_on == 2u) {
        for (v = 0u; v < VOICE_MAX; v++) s_ot_last[v] = 0;
        p->ot_on = 1u;
    }
    if (p->q_index != 0u) {                           /* the last quantum's effects, equalizer and output, just measured */
        const uint32_t d = now - p->ot_tq;
        p->ot_post = (d > p->ot_post) ? d : (3u * p->ot_post + d) >> 2;
    }
    s_ot_done = 0u;
    left = (int32_t)(p->ot_end - now) - (int32_t)p->ot_post;
    if (p->q_index + 1u < AUDIO_BLOCK_FRAMES / FM_QUANTUM_FRAMES) left = (left - (int32_t)p->ot_post) >> 1;   /* the block has at most two quanta */
    s_ot_stop = now + (uint32_t)left;
    s_ot_t0 = now;
    s_ot_units = 0u;
    if (left > 0 && p->ot_cost_q8 != 0u && ((((uint32_t)p->active * OT_UNITS_MAX * p->ot_cost_q8) >> 8) << 1) <= (uint32_t)left) return;
    s_ot_left = 0u;
    for (v = 0u; v < VP_HI(); v++) if (p->meta[v].state != VS_FREE && !OT_MUTED(v)) s_ot_left += vp_units(v);
    s_ot_watch = 1u;
}

/* The next voice to give up among those not yet rendered in this quantum; VP_NONE = none may go. */
static FMX_RAMCODE vp_idx_t ot_pick(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, best = VP_NONE;
    uint32_t bc = 0u, bk = 0u;
    for (v = 0u; v < VP_HI(); v++) {
        const vp_meta_t *m = &p->meta[v];
        uint32_t c, k;
        if (m->state == VS_FREE || (s_ot_done & (1u << v)) || OT_MUTED(v)) continue;
        if (m->state == VS_FADING)         { c = 0u; k = (m->pend_part != VP_NONE8) ? 1u : 0u; }
        else if (m->state == VS_RELEASING && !vp_loud_drum(v)) { c = 1u; k = vp_tail_level(v); }
        else {                                        /* a drum hit is released at once: while loud it goes last (T17) */
            c = (m->state == VS_SUSTAINED) ? 2u : 4u;
            if ((p->part_flags[m->part] & VP_PF_PROTECT) || GM_DRUM(m->part)) c++;
            k = m->age - (p->note_counter - 0x7FFFFFFFu);   /* the lower the older, also across the counter's wrap */
        }
        if (best == VP_NONE || c < bc || (c == bc && k < bk)) { best = v; bc = c; bk = k; }
    }
    return best;
}

/* Before a voice: gives up voices while those not yet rendered would end too late. */
static FMX_RAMCODE void ot_check(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    while (p->active > VP_OT_MIN_VOICES) {
        const uint32_t now = hal_load_ticks24();
        const int32_t left = (int32_t)(s_ot_stop - now);
        uint32_t u;
        vp_idx_t v;
        if (p->ot_cost_q8 != 0u) {
            if (left >= 0 && ((s_ot_left * p->ot_cost_q8) >> 8) <= (uint32_t)left) return;
        } else {                                      /* cost not learnt yet: the pace of this quantum's voices so far */
            if (s_ot_units == 0u) return;
            if (left >= 0 && s_ot_left * (now - s_ot_t0) <= (uint32_t)left * s_ot_units) return;   /* 2,700 x 35,000 at most */
        }
        v = ot_pick();
        if (v == VP_NONE) return;
        u = vp_units(v);
        s_ot_left = (s_ot_left > u) ? s_ot_left - u : 0u;
        if ((int32_t)(p->meta[v].age - s_ot_heard) <= 0) s_ot_cut[p->meta[v].part] += s_ot_last[v];
        if (p->meta[v].state == VS_FADING && p->meta[v].pend_part != VP_NONE8) { s_ot_mute |= 1u << v; continue; }   /* no note is lost */
        vp_unlink(v);
        vp_free(v);
        p->ot_given++;
        p->ot_given_units += u;
        tele_count(TELE_VOICE_STOLEN, 1u);
    }
}

/* After voice v; `was` = the part's last sample before it. */
static FMX_RAMCODE void ot_done(vp_idx_t v, const mix_bus_t *bus, int32_t was)    /* ctx: AUDIO */
{
    s_ot_last[v] = bus->part[FM_QUANTUM_FRAMES - 1u] - was;
    s_ot_done |= 1u << v;
    if (s_ot_watch) {
        const uint32_t u = vp_units(v);
        s_ot_units += u;
        s_ot_left =(s_ot_left > u) ? s_ot_left - u : 0u;
    }
}

static FMX_RAMCODE void ot_ramp(mix_bus_t *bus, uint8_t part)    /* ctx: AUDIO. the given-up voices' last sample runs down to zero */
{
    int32_t s = s_ot_cut[part];
    const int32_t d = s >> 6;
    uint32_t i;
    s_ot_cut[part] = 0;
    for (i = 0u; i < FM_QUANTUM_FRAMES; i++) { s -= d; bus->part[i] += s; }
}
#define OT_CUT(part) (s_ot_cut[part] != 0)
#else
#define OT_CUT(part) 0
#endif

FMX_RAMCODE void vpool_render_quantum(mix_bus_t *bus)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    const uint32_t t0 = hal_load_ticks24();
    uint32_t n_units = 0u;                            /* hybrid step 6: cost units, not voices */
    uint8_t part;

    evq_drain_quantum((uint32_t)p->q_index);          /* 1: steady timing only; does nothing for step 0 */
    part_quantum_tick();                              /* 1a */
    vp_hyb_tick();                                    /* 1a: the hybrid voices' chip-wide LFOs */
    if (gm_quantum_tick != 0) gm_quantum_tick();      /* 1a: GM drum notes' automatic releases (10.5.1); any GM part, not only GM mode; returns at once when none wait */
    mixer_begin(bus);                                 /* 1b */
    vpool_start_pending();                            /* 2 */
#if VP_ONTIME
    s_ot_heard = p->heard_age;                        /* before this quantum's new notes */
    s_ot_watch = 0u;
    if (s_ot_mute != 0u) ot_unmute();
    if (p->ot_on) ot_begin(hal_load_ticks24());
#endif
    p->heard_age = p->note_counter;                  /* every voice linked now renders below (vp_nosteal_room() reads it) */
    vp_nf_reset();                                    /* msg-speed 2: heard_age and (below) every voice change */

    for (part = 0u; part < PART_MAX; part++) {        /* 3 */
        const fm_ctrl_t *c;
        vp_idx_t v;
        uint8_t npan;
        uint32_t i;
#if VP_ONTIME
        vp_idx_t prev = VP_NONE;                      /* the last voice of this part that stays in the list */
#endif
        if (p->part_count[part] == 0u && !OT_CUT(part)) { mixer_settle(part); continue; }
        for (i = 0u; i < FM_QUANTUM_FRAMES; i++) bus->part[i] = 0;
        c = vp_part_ctrl(part);
        npan = 0u;
        for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) {
#if VP_ONTIME
            const int32_t was = bus->part[FM_QUANTUM_FRAMES - 1u];
            if (s_ot_watch) {
                ot_check();                               /* may take v and any voice after it out of the list */
                v = (prev == VP_NONE) ? p->part_head[part] : p->meta[prev].next;
                if (v == VP_NONE) break;
            }
            prev = v;
            if (OT_MUTED(v)) continue;
#endif
            const uint8_t t = p->vtype[v];
            if (t == VP_T_DX7) {                         /* DX7 first: plain parts take no other branch */
#ifdef VPOOL_STUB_ENGINE
                fm_voice_render(vp_voice(v), c, bus->part);   /* the stub tests' own render */
#else
                vp_dx_render(v, c, bus->part);            /* 1 Dec 2026: a GM drum voice's own LFO */
#endif
            } else if (t == VP_T_HYB) {                   /* hybrid step 6 */
                if (p->hpan[v] != 0) npan++;              /* step 7: an off-centre drum voice, mixed on its own below */
                else vp_hyb_render(v, c, bus->part);
            } else {
                vp_xv_render(v, c, bus->part);            /* step 9 piece D: the extended voice */
            }
            n_units += vp_units(v);
#if VP_ONTIME
            if (p->ot_on && !(t == VP_T_HYB && p->hpan[v] != 0)) ot_done(v, bus, was);   /* an off-centre drum: below */
#endif
        }
#if VP_ONTIME
        if (s_ot_cut[part] != 0) ot_ramp(bus, part);
#endif
        mixer_add_part(bus, part);
        if (npan != 0u) {                                 /* step 7: stereo GM drums (never on a part without them) */
#if VP_ONTIME
            prev = VP_NONE;
#endif
            for (v = p->part_head[part]; v != VP_NONE; v = p->meta[v].next) {
#if VP_ONTIME
                if (s_ot_watch && p->vtype[v] == VP_T_HYB && p->hpan[v] != 0) {
                    ot_check();                           /* only voices not yet rendered go: v or later ones */
                    v = (prev == VP_NONE) ? p->part_head[part] : p->meta[prev].next;
                    if (v == VP_NONE) break;
                }
                prev = v;
                if (OT_MUTED(v)) continue;
#endif
                if (p->vtype[v] != VP_T_HYB || p->hpan[v] == 0) continue;
                for (i = 0u; i < FM_QUANTUM_FRAMES; i++) bus->part[i] = 0;
                vp_hyb_render(v, c, bus->part);
#if VP_ONTIME
                if (p->ot_on) ot_done(v, bus, 0);
#endif
                mixer_add_part_pan(bus, part, p->hpan[v]);
            }
#if VP_ONTIME
            if (s_ot_cut[part] != 0) {
                for (i = 0u; i < FM_QUANTUM_FRAMES; i++) bus->part[i] = 0;
                ot_ramp(bus, part);
                mixer_add_part_pan(bus, part, 0);
            }
#endif
        }
    }

    vpool_fade_step();                                /* 4: fading voices */
    vpool_reap_done();                                /* 4: finished released voices */

#if VP_ONTIME
    p->ot_tq = hal_load_ticks24();
    p->render_ticks_cur += p->ot_tq - t0;                 /* 5 */
#else
    p->render_ticks_cur += hal_load_ticks24() - t0;       /* 5 */
#endif
    p->rendered_cur += n_units;
    p->q_index++;
}
