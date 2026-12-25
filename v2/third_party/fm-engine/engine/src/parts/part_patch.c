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
/* part_patch.c - WP-06-6, AUDIO side (blueprint 6.7): program change, patch swap, holding notes
 * back while a patch loads (the deferral ring), time-out and overflow. MAIN side: part_main.c.
 *
 * Choices the blueprint leaves open (WP-06-6 report):
 *  - pend_block is set when a part becomes pending, not again on a second program change while it
 *    is pending, so a held-back note is never more than PART_DEFER_MS late.
 *  - Ring full: every entry is replayed in order, every pending part stops holding back (counted
 *    once in TELE_PART_DEFER_OVERFLOW), and the new event is applied at once after them. A swap
 *    that arrives later is still applied.
 *  - TELE_PART_SWAP_BLOCKS_MAX counts a swap only while its part still waits for it; one that comes
 *    after the time-out is in TELE_PART_DEFER_TIMEOUT instead.
 *  - GM mode (gm_program_patch, section 10) is not built: every part takes the FM path; HOOK below.
 */
#include "parts.h"
#include "../event_queue/event_queue.h"
#include "../fm_engine/fm_lfo.h"
#include "../voice_pool/voice_pool.h"
#include "../telemetry/telemetry.h"
#include "../gm/gm_hooks.h"
#ifndef FMX_COUNT
#define FMX_COUNT(what) ((void)0)                /* the PC package's statistics hook (port/fmx_port.h); none on the FM-1 */
#endif

/* Step 9 review fix (finding 1): the part's extension block (wave shapes) staged by MAIN with the patch is switched
 * on in the swap, in the same step as the DX7 patch (hyb_xpatch.h). Weak: nothing without hyb_xpatch.c. */
FMX_RAMCODE void hyb_xpart_commit(uint8_t part) __attribute__((weak));   /* ctx: AUDIO */

volatile uint32_t g_part_prog_req[PART_MAX];
volatile uint32_t g_part_swap_gen[PART_MAX];
volatile uint8_t  g_part_live_bank[PART_MAX];
volatile uint8_t  g_part_act_vel[PART_MAX];
volatile uint8_t  g_part_act_end[PART_MAX];
static uint8_t    s_act_lv[PART_MAX], s_act_held[PART_MAX], s_act_seen[PART_MAX];   /* MAIN only (part_live_activity) */
static uint32_t   s_act_t[PART_MAX];

/* The ring shared by all parts: 64 events plus a part index (PART_NONE = dead), 320 bytes.
 * s_head and s_tail run freely; the slot is the low 6 bits. AUDIO only. */
static midi_ev_t s_ev[PART_DEFER_SLOTS];
static uint8_t   s_evp[PART_DEFER_SLOTS];
static uint32_t  s_head, s_tail;
static uint32_t  s_blk;     /* the block number part_block_tick() last saw */

typedef char part_defer_slots_pow2[((PART_DEFER_SLOTS & (PART_DEFER_SLOTS - 1u)) == 0u) ? 1 : -1];

void part_patch_reset(void)    /* ctx: INIT */
{
    uint32_t i;
    for (i = 0u; i < PART_MAX; i++) {
        g_part_prog_req[i] = 0u; g_part_swap_gen[i] = 0u;
        g_part_live_bank[i] = 0u;                         /* the start-up bank is 0 (factory), as part_t's bank_msb/lsb */
        g_part_act_vel[i] = 0u; g_part_act_end[i] = 0u;
        s_act_lv[i] = 0u; s_act_held[i] = 0u; s_act_seen[i] = 0u; s_act_t[i] = 0u;
    }
    for (i = 0u; i < PART_MAX; i++) {
        part_t *p = FMX_FAR(part_mut)((uint8_t)i);
        if (p != (part_t *)0) p->gm_set = 0u;            /* no GM part at start-up (channel states do not carry over boots) */
    }
    {   /* the drum flag sits on the part for MIDI channel 10 from the start; it acts only while the part is GM (plan section 1) */
        part_t *d = FMX_FAR(part_mut)((uint8_t)GM_DRUM_PART);
        if (d != (part_t *)0) d->flags = (uint8_t)(d->flags | PART_F_DRUM);
    }
    for (i = 0u; i < PART_DEFER_SLOTS; i++) s_evp[i] = (uint8_t)PART_NONE;
    s_head = 0u; s_tail = 0u;
    s_blk = 0xFFFFFFFFu;   /* no block yet: an event before block 0 counts as one block earlier */
}

FMX_RAMCODE uint8_t part_live_bank(uint8_t part)    /* ctx: MAIN. RAM code: GM_ON() calls RAM functions (rule R8b) */
{
    if (part >= (uint8_t)PART_MAX) return (uint8_t)PART_BANK_NONE;
    return g_part_live_bank[part];                        /* step 5: per part; part_gm_class() keeps it equal to gm_set on a GM part */
}

/* The screen task's side of the activity bar. A start raises g_part_act_vel (cleared here); an end count that
 * changed means notes ended, and the bar then fades. Simplification: one end event releases the bar, even if
 * other notes of the part are still held (the sound path keeps no count, to cost one byte store). */
uint8_t part_live_activity(uint8_t part, uint32_t now_ms)    /* ctx: MAIN */
{
    uint8_t v, e;
    uint32_t lv;
    if (part >= (uint8_t)PART_MAX) return 0u;
    v = g_part_act_vel[part];
    e = g_part_act_end[part];
    if (v != 0u) {
        g_part_act_vel[part] = 0u;
        if (v > s_act_lv[part] || s_act_held[part] == 0u) s_act_lv[part] = v;
        s_act_held[part] = 1u;
    }
    if (e != s_act_seen[part]) {                          /* a note that started and ended between two looks still shows, fading */
        s_act_seen[part] = e;
        if (s_act_held[part] != 0u) { s_act_held[part] = 0u; s_act_t[part] = now_ms; }
    }
    if (s_act_held[part] != 0u) lv = s_act_lv[part];
    else {
        uint32_t dt = now_ms - s_act_t[part];
        if (s_act_lv[part] == 0u || dt >= PART_ACT_FADE_MS) { s_act_lv[part] = 0u; return 0u; }
        lv = ((uint32_t)s_act_lv[part] * (PART_ACT_FADE_MS - dt)) / PART_ACT_FADE_MS;
    }
    return (uint8_t)((lv + 15u) >> 4);                   /* 1..127 -> 1..8 */
}

static FMX_RAMCODE void ring_trim(void)    /* ctx: AUDIO. advance the tail over dead entries */
{
    while (s_tail != s_head && s_evp[s_tail & (PART_DEFER_SLOTS - 1u)] == (uint8_t)PART_NONE) s_tail++;
}

static FMX_RAMCODE uint8_t owner_of(uint8_t src)    /* ctx: AUDIO. R-07-a: replay keeps the source */
{
    return ((src & EV_SRC_MASK) == (uint8_t)SRC_LOCAL) ? (uint8_t)PART_OWN_LOCAL : (uint8_t)PART_OWN_EXT;
}

/* Replay the part's entries in order (PART_NONE: every entry). The parts concerned are no longer
 * pending, so part_apply() does not hold them back again. */
static FMX_RAMCODE void ring_replay(uint8_t idx)    /* ctx: AUDIO */
{
    uint32_t i;
    for (i = s_tail; i != s_head; i++) {
        uint32_t k = i & (PART_DEFER_SLOTS - 1u);
        uint8_t  q = s_evp[k];
        midi_ev_t ev;
        if (q == (uint8_t)PART_NONE || (idx != (uint8_t)PART_NONE && q != idx)) continue;
        ev.status = s_ev[k].status;                      /* field by field: no struct copy in RAM code */
        ev.data1 = s_ev[k].data1;
        ev.data2 = s_ev[k].data2;
        ev.src = s_ev[k].src;
        s_evp[k] = (uint8_t)PART_NONE;
        part_apply(q, &ev, owner_of(ev.src));
    }
    ring_trim();
}

static FMX_RAMCODE void stop_holding(part_t *p, uint8_t idx)    /* ctx: AUDIO */
{
    p->flags = (uint8_t)(p->flags & ~PART_F_PENDING);
    ring_replay(idx);
}

static FMX_RAMCODE void request(part_t *p, uint8_t idx, uint32_t word)    /* ctx: AUDIO */
{
    uint32_t gen = p->pend_gen + 1u;
    if (gen > 255u) gen = 1u;
    p->pend_gen = gen;
    g_part_prog_req[idx] = (gen << 24) | word;
    if (!p->gm_set) g_part_live_bank[idx] = (uint8_t)PART_REQ_BANK5(word);   /* a GM part stays on its set until the load lands (part_patch_swap commits) */
    if (!(p->flags & PART_F_PENDING)) {
        p->flags |= PART_F_PENDING;
        p->pend_block = s_blk;
    }
    tele_count(TELE_PART_PROG_CHANGES, 1u);
}

/* Per-part General MIDI, the one place where gm_set changes (plan section 1). newset 0 = not GM, 1..4 = the GM bank.
 * Also tells the native bank table (gm_hyb.c) which bank the part plays, so it is called on every program change
 * onto a GM bank, even when the class stays. The part's patch pointer and the request word are the callers' job
 * (gm_apply on entry, part_patch_swap on leaving: the leave is committed when the load lands). */
FMX_RAMCODE void part_dx7_sync(uint8_t idx) __attribute__((weak));   /* ctx: AUDIO. part_dx7.c (piece A2): the global DX7 mode applies to this part again */
FMX_RAMCODE void hyb_xpart_to_plain(uint8_t part) __attribute__((weak));   /* ctx: AUDIO. hyb_xpatch.c (piece A2): plan risk R5 */

FMX_RAMCODE void part_gm_class(uint8_t idx, uint8_t newset)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    uint8_t was, drum_was, drum_now;
    if (p == (part_t *)0) return;
    if (gm_hyb_part_bank != 0) (void)gm_hyb_part_bank(idx, newset);   /* bank 1 and 0 are not native: the table says 0 */
    was = p->gm_set;
    if (was == newset) return;
    drum_was = (uint8_t)(was != 0u && (p->flags & PART_F_DRUM) != 0u);
    drum_now = (uint8_t)(newset != 0u && (p->flags & PART_F_DRUM) != 0u);
    if (drum_was != drum_now) {   /* a drum voice waits for no note-off, a melodic one must not meet the auto release */
        vpool_all_off(idx, (uint8_t)VPOOL_OFF_SOUND);
        if (gm_pend_purge != 0) gm_pend_purge(idx);
        p->pedal = 0u;
        vpool_sustain(idx, 0u);
    }
    p->gm_set = newset;
    if (newset != 0u) {
        g_part_live_bank[idx] = newset;                   /* the live bank equals gm_set whenever gm_set changes */
        if (was == 0u) {                                  /* 12-06: new generation, so an older load landing later is not taken as leaving GM */
            uint32_t gen = p->pend_gen + 1u;
            if (gen > 255u) gen = 1u;
            p->pend_gen = gen;
        }
        if (was == 0u && hyb_xpart_to_plain != 0) hyb_xpart_to_plain(idx);   /* R5: no stale extended shapes under a GM sound */
        if (p->flags & (uint8_t)(PART_F_DX7 | PART_F_COARSE)) {   /* GM parts have no DX7 behaviour mode */
            p->flags = (uint8_t)(p->flags & ~(uint8_t)(PART_F_DX7 | PART_F_COARSE));
            vpool_set_part_dx7(idx, 0u);
        }
    } else if (part_dx7_sync != 0) {
        part_dx7_sync(idx);
    }
    if (gm_part_class_hook != 0) gm_part_class_hook(idx, was, newset);
}

/* review F3: the built-in GM data exists and passed its check (a build without gm_ready counts as ready). */
static FMX_RAMCODE int gm_usable(void)    /* ctx: AUDIO */
{
    return gm_program_patch != 0 && (gm_ready == 0 || gm_ready() != 0u);
}

/* A GM bank asked for (bank5 1..4, word = the request word, MIDI or direct form): no load. The part is a GM part
 * from now, plays the GM program through the patch pointer (a drum part has no pointer, it plays the drum kit), and
 * the request word is still written with a new generation (wire_voice() compares with it; part_main.c serves it
 * without loading). A load still pending for the part is let go. */
static FMX_RAMCODE void gm_apply(part_t *p, uint8_t idx, uint32_t bank5, uint32_t word)    /* ctx: AUDIO */
{
    uint32_t gen;
    part_gm_class(idx, (uint8_t)bank5);
    if (!(p->flags & PART_F_DRUM)) part_set_patch_ptr(idx, gm_program_patch(p->prog));
    gen = p->pend_gen + 1u;
    if (gen > 255u) gen = 1u;
    p->pend_gen = gen;
    g_part_prog_req[idx] = (gen << 24) | word;
    g_part_live_bank[idx] = (uint8_t)bank5;
    if (p->flags & PART_F_PENDING) stop_holding(p, idx);
    tele_count(TELE_PART_PROG_CHANGES, 1u);
}

FMX_RAMCODE void part_program_change(uint8_t idx, uint8_t prog)    /* ctx: AUDIO */
{
    uint32_t word, b;
    part_t *p = part_mut(idx);
    if (p == (part_t *)0 || !(p->flags & PART_F_RX_PC)) return;
    FMX_COUNT(PROG_CHANGE);                      /* PC package statistics only; nothing on the FM-1 */
    p->prog = (uint8_t)(prog & 0x7Fu);
    word = ((uint32_t)(p->bank_msb & 0x7Fu) << 14) | ((uint32_t)(p->bank_lsb & 0x7Fu) << 7) | p->prog;
    b = part_bank_from_midi(p->bank_msb, p->bank_lsb);
    if (p->gm_set != 0u && (b == 0u || (PART_GM_OTHER_BANKS_KEEP_SET && b == (uint32_t)PART_BANK_NONE))) {
        b = p->gm_set;                           /* R201 (5): "standard" bank 0 on a GM part keeps its set; U1: other GS/XG numbers too */
        word = (1u << 21) | (b << 7) | p->prog;  /* direct form, or MAIN would decode MSB 0 as the factory bank */
    }
    if (part_bank_is_gm(b) && gm_usable()) { gm_apply(p, idx, b, word); FMX_COUNT(PROG_REUSED); return; }
    request(p, idx, word);
}

FMX_RAMCODE void part_program_direct(uint8_t idx, int32_t value)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    uint32_t v = (uint32_t)value;
    uint32_t word, b;
    if (p == (part_t *)0 || value < 0) return;
    p->prog = (uint8_t)(v & 0x7Fu);
    b = (v >> 7) & 0x3FFFu;
    word = (1u << 21) | (b << 7) | (v & 0x7Fu);
    if (part_bank_is_gm(b) && gm_usable()) { gm_apply(p, idx, b, word); return; }
    request(p, idx, word);
}

FMX_RAMCODE int part_defer_note(uint8_t idx, const midi_ev_t *ev)    /* ctx: AUDIO */
{
    const part_t *p = part_get(idx);
    uint32_t k, i;
    if (p == (const part_t *)0 || !(p->flags & PART_F_PENDING)) return 0;
    if (s_head - s_tail >= PART_DEFER_SLOTS) {          /* ring full: let everything go, in order */
        tele_count(TELE_PART_DEFER_OVERFLOW, 1u);
        for (i = 0u; i < PART_MAX; i++) {
            part_t *q = part_mut((uint8_t)i);
            q->flags = (uint8_t)(q->flags & ~PART_F_PENDING);
        }
        ring_replay((uint8_t)PART_NONE);
        return 0;                                        /* the caller applies this event now */
    }
    k = s_head & (PART_DEFER_SLOTS - 1u);
    s_ev[k].status = ev->status;                         /* field by field: no struct copy in RAM code */
    s_ev[k].data1 = ev->data1;
    s_ev[k].data2 = ev->data2;
    s_ev[k].src = ev->src;
    s_evp[k] = idx;
    s_head++;
    tele_count(TELE_PART_DEFERRED, 1u);
    return 1;
}

FMX_RAMCODE void part_defer_drop(uint8_t idx)    /* ctx: AUDIO */
{
    uint32_t i;
    for (i = s_tail; i != s_head; i++) {
        uint32_t k = i & (PART_DEFER_SLOTS - 1u);
        if (idx == (uint8_t)PART_NONE || s_evp[k] == idx) s_evp[k] = (uint8_t)PART_NONE;
    }
    ring_trim();
}

FMX_RAMCODE void part_patch_swap(uint8_t idx, uint32_t value)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    const fm_patch_t *was;
    if (p == (part_t *)0) return;
    was = p->patch;
    p->active = (uint8_t)(p->active ^ 1u);
    /* Commit at the swap: a GM part asked for a non-GM bank leaves GM only now, when that load lands (the matching
       generation). A failed load (part_prog_failed) leaves it GM with its sound. */
    if (p->gm_set != 0u && value == p->pend_gen && !part_bank_is_gm(PART_REQ_BANK5(g_part_prog_req[idx]))) {
        g_part_live_bank[idx] = (uint8_t)PART_REQ_BANK5(g_part_prog_req[idx]);
        part_gm_class(idx, 0u);
    }
    /* WP-10-8: a swap that lands on a GM part or in the GM MODE shortcut (a load asked for just before entry) fills the
       part's own FM patch but leaves the GM bank pointer in place; it comes back with part_set_patch_ptr(NULL) on
       leaving GM. */
    if (p->gm_set == 0u || was == p->buf[p->active ^ 1u]) {
        p->patch = p->buf[p->active];
        fm_lfo_set(&p->lfo, p->patch);
    }
    if (p->gm_set != 0u) {
        /* review F1: a late load finished after the part went to a GM set; its staged shapes are stale, drop them */
        if (hyb_xpart_to_plain != 0) hyb_xpart_to_plain(idx);
    } else if (hyb_xpart_commit != 0) {
        hyb_xpart_commit(idx);                           /* the shapes with the patch, before held notes replay */
    }
    g_part_swap_gen[idx] = value;
    if (value == p->pend_gen && (p->flags & PART_F_PENDING)) {
        tele_max(TELE_PART_SWAP_BLOCKS_MAX, s_blk - p->pend_block);   /* 6.10 */
        stop_holding(p, idx);
    }
}

FMX_RAMCODE void part_prog_failed(uint8_t idx, uint32_t value)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    if (p == (part_t *)0) return;
    g_part_swap_gen[idx] = value;
    if (value == p->pend_gen && (p->flags & PART_F_PENDING)) stop_holding(p, idx);
}

FMX_RAMCODE void part_block_tick(uint32_t block_no)    /* ctx: AUDIO */
{
    uint32_t i;
    s_blk = block_no;
    for (i = 0u; i < PART_MAX; i++) {
        part_t *p = part_mut((uint8_t)i);
        if ((p->flags & PART_F_PENDING) && block_no - p->pend_block >= PART_DEFER_BLOCKS) {
            tele_count(TELE_PART_DEFER_TIMEOUT, 1u);
            stop_holding(p, (uint8_t)i);                 /* replay with the old patch */
        }
    }
    part_dx7_block_tick();   /* WP-06-8: strict overflow (6.9); nothing unless the mode and the setting are on */
}

FMX_RAMCODE void part_ctl_swap(const ctl_cmd_t *cmd)    /* ctx: AUDIO */
{
    part_patch_swap(cmd->part, (uint32_t)cmd->value);
}

FMX_RAMCODE void part_ctl_param(const ctl_cmd_t *cmd)    /* ctx: AUDIO */
{
    if (cmd->id == (uint16_t)PART_P_PROG_FAILED)       part_prog_failed(cmd->part, (uint32_t)cmd->value);
    else if (cmd->id == (uint16_t)PART_P_PROGRAM_REQ)  part_program_direct(cmd->part, cmd->value);
    else part_set_param(cmd->part, (uint8_t)cmd->id, cmd->value);
}
