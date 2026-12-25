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
/* evq.c - the event queue core (blueprint 8.5, WP-08-2). Own code.
 *
 * One writer (PUMP) and one reader (AUDIO) per queue, no locks (rule R3). PUMP writes only
 * head and peak; AUDIO writes only tail. Both counters run freely over 32 bits; the slot of a
 * counter is (counter & mask), the count is (head - tail). Unsigned subtraction keeps that
 * right across the wrap at 2^32 (tested from 0xFFFFFF00).
 *
 * Ordering: push writes the slot, then publishes head + 1 with a release store; pop reads
 * head with an acquire load, copies the slot, then releases the slot with a release store of
 * tail + 1. The counters are 32-bit, so the 16-bit SPSC_LOAD_ACQUIRE / SPSC_STORE_RELEASE of
 * core/spsc.h cannot be used as they are; the two macros below are their 32-bit twins, built
 * on the same SPSC_FENCE() (device) and the same GCC __atomic builtins (host); they live in
 * event_queue.h under EVQ_INTERNAL since WP-08-3. One aligned 32-bit store per counter update
 * (rule R4).
 *
 * Merging (WP-08-3, evq_merge.c) may overwrite the event of a waiting slot while AUDIO pops, so
 * pop reads the event as one 32-bit word and starts with a full barrier (see evq_pop).
 *
 * Overrun (T15, 12-24: DROP OLD, event-based; push_cap = EVQ_CAP_OVERRUN): PUMP makes no room check, so it may write
 * over slots AUDIO has not read. AUDIO alone moves tail (evq_front): when more than mask events wait, it jumps to the
 * newest mask of them and counts the rest. A copied slot counts only if a second look at head, after the copy, still
 * shows it inside those mask events: PUMP writes slot n + slots only after head = n + slots is published (barrier in
 * evq_push_plain), so whoever has read a new word of the slot also sees that head and throws the copy away. This holds
 * whichever side interrupts the other, on one core or two. The event is stored as one word, never half written.
 *
 * No allocation (R2): storage is static. No 64-bit arithmetic (R7).
 */
#define EVQ_INTERNAL
#include <string.h>
#include "event_queue.h"
#include "../hal/hal.h"

int (*g_evq_merge_push)(evq_t *q, const midi_ev_t *ev, uint32_t t24);   /* ctx: PUMP */
#ifdef EVQ_TEST_HOOKS
void (*volatile g_evq_pop_hook)(void);   /* ctx: AUDIO */
#endif

/* Size checks (typedef arrays: check_rules R1 misreads _Static_assert). */
typedef char evq_slot_is_8_bytes[(sizeof(evq_slot_t) == 8u) ? 1 : -1];
#if UINTPTR_MAX == 0xFFFFFFFFu
typedef char evq_is_44_bytes[(sizeof(evq_t) == 44u) ? 1 : -1];
#endif

static evq_slot_t s_ext_slots[EVQ_EXT_SLOTS];
static evq_slot_t s_local_slots[EVQ_LOCAL_SLOTS];
static uint8_t    s_rel_protect = 1u;   /* R110: SET_MIDI_NOTEOFF_PROT; MAIN only; kept across evq_init() */

static uint8_t    s_overrun_on;         /* DROP OLD, event-based (MAIN only; kept across evq_init()) */
volatile uint32_t g_evq_overrun_n;      /* events lost to an overrun; written by AUDIO only */
volatile uint32_t g_evq_skim = 0xFFFFFFFFu;   /* DROP OLD, note-based: the drain's limit (off) */

evq_t g_evq_ext, g_evq_local;

/* ctx: MAIN/INIT (private). One aligned store of the external queue's limit. */
static void cap_sync(void)
{
    g_evq_ext.push_cap = s_overrun_on ? EVQ_CAP_OVERRUN : s_rel_protect ? g_evq_ext.normal_cap : g_evq_ext.mask + 1u;
}

static void setup(evq_t *q, evq_slot_t *slots, uint32_t n, uint32_t normal, uint32_t min_events)
{
    q->slot = slots;
    q->merge_slot = 0;
    q->mask = n - 1u;
    q->normal_cap = normal;
    q->head = 0u;
    q->tail = 0u;
    q->peak = 0u;
    q->steady_delay_t24 = 0u;
    q->min_events = min_events;
    q->push_cap = normal;
    q->stop_at = 0u;
}

void evq_init(void)
{
    setup(&g_evq_ext, s_ext_slots, EVQ_EXT_SLOTS, EVQ_EXT_NORMAL, 0u);
    setup(&g_evq_local, s_local_slots, EVQ_LOCAL_SLOTS, EVQ_LOCAL_NORMAL, 16u);
    evq_set_release_protect(s_rel_protect);
}

/* R110: only the external queue changes; the keys' queue keeps its reserve (local_keys pushes a press
   only after every waiting release fitted, so its order rule depends on it). */
void evq_set_release_protect(uint8_t on)
{
    s_rel_protect = (uint8_t)(on != 0u);
    cap_sync();
}

void evq_set_overrun(uint8_t on) { s_overrun_on = (uint8_t)(on != 0u); cap_sync(); }

uint32_t evq_overrun_total(void) { return g_evq_overrun_n; }

void evq_set_skim(uint8_t on) { g_evq_skim = on ? EVQ_SKIM_AT : 0xFFFFFFFFu; }

/* Most events of class cls the queue may hold (no limit while it may run over). */
static inline FMX_ALWAYS_INLINE uint32_t limit_for(const evq_t *q, uint8_t cls)
{
    const uint32_t cap = q->push_cap;
    return (cls == (uint8_t)EVC_RELEASE && cap <= q->mask) ? q->mask + 1u : cap;
}

/* Most waiting events AUDIO may trust: all slots, or one less while the queue may run over (the slot at head may be
   half written). In the other modes a full queue of 256 is genuine: its oldest may be a note-off. */
static inline FMX_ALWAYS_INLINE uint32_t trust_for(const evq_t *q)
{
    return (q->push_cap == EVQ_CAP_OVERRUN) ? q->mask : q->mask + 1u;
}

FMX_RAMCODE int evq_push_t(evq_t *q, const midi_ev_t *ev, uint32_t t24)
{
    int (*merge)(evq_t *, const midi_ev_t *, uint32_t) = g_evq_merge_push;
    if (q->merge_slot != 0 && merge != 0
        && ((ev->src & EV_CLASS_MASK) >> EV_CLASS_SHIFT) == (uint8_t)EVC_MERGE)
        return merge(q, ev, t24);
    return evq_push_plain(q, ev, t24);
}

FMX_RAMCODE int evq_push_plain(evq_t *q, const midi_ev_t *ev, uint32_t t24)
{
    const uint32_t head = q->head;                    /* PUMP's own counter */
    uint32_t tail, count;
    uint8_t cls;
    evq_slot_t *s = &q->slot[head & q->mask];

    if (q->push_cap == EVQ_CAP_OVERRUN) {             /* no look at tail, no class, no refusal; q->peak is not kept */
        const uint32_t w = (uint32_t)ev->status | ((uint32_t)ev->data1 << 8) | ((uint32_t)ev->data2 << 16)
                         | ((uint32_t)ev->src << 24); /* little-endian, as every target of this code */
        EVQ_FENCE();                                  /* the previous head store before this slot's words */
        EVQ_WORD_STORE(&s->ev, w);
        EVQ_WORD_STORE(&s->t24, t24);
        EVQ_STORE_RELEASE(&q->head, head + 1u);
        return 0;
    }
    tail = EVQ_LOAD_ACQUIRE(&q->tail);                /* slots up to here are free again */
    count = head - tail;
    cls = (uint8_t)((ev->src & EV_CLASS_MASK) >> EV_CLASS_SHIFT);
    if (count >= limit_for(q, cls))
        return -1;
    s->ev.status = ev->status;                        /* field by field: no struct copy in RAM code */
    s->ev.data1 = ev->data1;
    s->ev.data2 = ev->data2;
    s->ev.src = ev->src;
    s->t24 = t24;
    EVQ_STORE_RELEASE(&q->head, head + 1u);
    if (count + 1u > q->peak)
        q->peak = count + 1u;
    return 0;
}

FMX_RAMCODE int evq_push(evq_t *q, const midi_ev_t *ev)
{
    return evq_push_t(q, ev, hal_ticks24());
}

int evq_room(const evq_t *q, uint8_t cls)
{
    const uint32_t count = q->head - EVQ_LOAD_ACQUIRE(&q->tail);
    const uint32_t limit = limit_for(q, cls);
    if (limit == EVQ_CAP_OVERRUN) return (int)(q->mask + 1u);   /* never refuses */
    return (count >= limit) ? 0 : (int)(limit - count);
}

/* ctx: AUDIO. The oldest valid event (as one word) and its stamp, left in the queue; tail moves only over events that
   were overrun. 0 ok, -1 empty (or, after 4 copies in a row that PUMP overtook, "nothing now": the caller comes back). */
FMX_RAMCODE int evq_front(evq_t *q, uint32_t *w, uint32_t *t24)
{
    uint32_t tail = q->tail;                          /* AUDIO's own counter */
    uint32_t tries;
    for (tries = 0u; tries < 4u; tries++) {
        uint32_t head, trust;
        /* Full barrier: the previous pop's tail store comes before this slot read. With the
           merge's barrier between its slot store and its tail re-read, either the merge sees the
           slot as taken (and pushes again) or this read sees the merged value (WP-08-3). */
        EVQ_FENCE();
        head = EVQ_LOAD_ACQUIRE(&q->head);            /* slots before here are written */
        if (head == tail)
            return -1;
        trust = trust_for(q);
        if (head - tail > trust) {                    /* overrun: one step, however many were lost */
            g_evq_overrun_n += head - tail - trust;
            tail = head - trust;
            EVQ_STORE_RELEASE(&q->tail, tail);
            EVQ_FENCE();
        }
        *w = EVQ_WORD_LOAD(&q->slot[tail & q->mask].ev);   /* one 32-bit read: never half merged */
        *t24 = EVQ_WORD_LOAD(&q->slot[tail & q->mask].t24);
        EVQ_HOOK(g_evq_pop_hook);
        EVQ_FENCE();                                  /* the copy before the second look at head */
        if (EVQ_LOAD_ACQUIRE(&q->head) - tail <= trust_for(q))
            return 0;
    }
    return -1;
}

FMX_RAMCODE int evq_pop(evq_t *q, midi_ev_t *ev)
{
    uint32_t w, t24;
    if (evq_front(q, &w, &t24) != 0)
        return -1;
    {   /* a 4-byte copy loop: no libc call from RAM code */
        const uint8_t *wb = (const uint8_t *)&w;
        uint8_t *eb = (uint8_t *)ev;
        for (uint32_t i = 0; i < sizeof *ev; i++) eb[i] = wb[i];
    }
    EVQ_STORE_RELEASE(&q->tail, q->tail + 1u);        /* AUDIO's own counter */
    return 0;
}

FMX_RAMCODE uint32_t evq_count(const evq_t *q)    /* RAM code: part_dx7_block_tick() calls it every block */
{
    /* tail first, then head: the difference is never negative. From a third context both can
       move between the two reads, so the result is limited to the number of slots. */
    const uint32_t tail = EVQ_LOAD_ACQUIRE(&q->tail);
    const uint32_t head = EVQ_LOAD_ACQUIRE(&q->head);
    const uint32_t count = head - tail;
    return (count > q->mask + 1u) ? q->mask + 1u : count;
}

uint32_t evq_peak(const evq_t *q)
{
    return q->peak;   /* one aligned 32-bit read; may lag PUMP's latest store */
}
