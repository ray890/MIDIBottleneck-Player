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
/* evq_merge.c - merging repeated controllers in place (blueprint 8.5, WP-08-3). Own code.
 *
 * merge_slot[channel * 16 + key] holds the slot index of the last pushed event of that key
 * (key 0 pitch bend, 1 channel pressure, 2..15 the controllers of EVQ_CC_MERGE_KEY). It is
 * written on every successful push of a mergeable event, whether merging is active or not, so
 * it never points at an older event of the key while a newer one waits.
 *
 * A merge, while active (mode 2, or mode 1 with count >= normal_cap / 2):
 *   1. the entry i is usable if d = (i - tail) & mask has 1 <= d < count (never the slot at
 *      tail, which AUDIO may be copying) and the slot still holds the same key;
 *   2. the new event, with EV_FLAG_MERGED, is stored into slot i as one 32-bit word (the old
 *      time stamp stays); a full barrier; tail is read again;
 *   3. if slot i is still strictly behind tail (1 <= d < head - tail), done: TELE_EVQ_MERGED.
 *      Otherwise AUDIO has taken the slot, or is copying it right now (d == 0: it may hold the
 *      old value between its copy and its tail store), so the event is pushed normally too.
 *      A value applied twice is harmless; a lost latest value is not.
 * The re-check treats d == 0 as taken. The blueprint's formula ((i - tail) & mask >= head -
 * tail) alone would miss a consumer paused between copy and tail store; test_merge.c's
 * "paused consumer" case shows the difference.
 *
 * Ordering: PUMP stores the slot word, then EVQ_FENCE(), then loads tail. AUDIO's evq_pop()
 * stores tail, then (next pop) EVQ_FENCE(), then loads the slot word. With both barriers the
 * two cannot both miss each other: either the re-check sees the slot taken, or AUDIO reads the
 * merged word.
 *
 * Only g_evq_ext has a table (256 slots, 8-bit indexes). No allocation, no 64-bit types.
 */
#define EVQ_INTERNAL
#include <string.h>
#include "event_queue.h"
#include "../telemetry/telemetry.h"
#include "../core/fmx_mem.h"

/* 8-bit slot indexes: the queue that has a table holds at most 256 slots. */
typedef char evq_merge_index_fits[(EVQ_EXT_SLOTS <= 256u) ? 1 : -1];
typedef char evq_merge_word_is_event[(sizeof(evq_word_t) == sizeof(midi_ev_t)) ? 1 : -1];

static uint8_t s_merge_slot[16u * EVQ_MERGE_KEYS];
static volatile uint8_t s_mode = (uint8_t)EVQ_MERGE_UNDER_PRESSURE;

#ifdef EVQ_TEST_HOOKS
void (*volatile g_evq_merge_hook)(void);   /* ctx: PUMP */
#endif

/* Merge key 0..15 of the event, or EVQ_MERGE_KEY_NONE. */
static FMX_RAMCODE uint8_t key_of(const midi_ev_t *e)
{
    switch (e->status >> 4) {
    case 0xE: return 0u;
    case 0xD: return 1u;
    case 0xB: return (e->data1 < 128u) ? EVQ_CC_MERGE_KEY[e->data1] : (uint8_t)EVQ_MERGE_KEY_NONE;
    default:  return (uint8_t)EVQ_MERGE_KEY_NONE;
    }
}

/* Same key: same status (type and channel), and for a controller the same number. For pitch
   bend data1 is the low half of the value and for pressure the value, so it is not compared. */
static FMX_RAMCODE int same_key(const midi_ev_t *a, const midi_ev_t *b)
{
    if (a->status != b->status)
        return 0;
    return ((a->status & 0xF0u) != 0xB0u) || (a->data1 == b->data1);
}

/* The oldest event that still counts: tail, or while the queue runs over (T15) the oldest not written over. */
static inline FMX_ALWAYS_INLINE uint32_t live_tail(const evq_t *q, uint32_t head)
{
    const uint32_t tail = EVQ_LOAD_ACQUIRE(&q->tail);
    return (head - tail > q->mask + 1u) ? head - q->mask : tail;
}

/* 1 if slot i is strictly behind tail and before head. */
static FMX_RAMCODE int behind_tail(const evq_t *q, uint32_t i, uint32_t head, uint32_t tail)
{
    const uint32_t d = (i - tail) & q->mask;
    return d >= 1u && d < head - tail;
}

static FMX_RAMCODE int merge_push(evq_t *q, const midi_ev_t *ev, uint32_t t24)
{
    const uint8_t key = key_of(ev);
    const uint32_t head = q->head;                    /* PUMP's own counter */
    uint8_t *ent;
    uint8_t mode;
    uint32_t tail, count;
    int r;

    if (key == (uint8_t)EVQ_MERGE_KEY_NONE)
        return evq_push_plain(q, ev, t24);
    ent = &q->merge_slot[(uint32_t)(ev->status & 0x0Fu) * EVQ_MERGE_KEYS + key];
    tail = live_tail(q, head);
    count = head - tail;
    mode = s_mode;
    if (mode == (uint8_t)EVQ_MERGE_ALWAYS
        || (mode == (uint8_t)EVQ_MERGE_UNDER_PRESSURE && count >= q->normal_cap / 2u)) {
        const uint32_t i = *ent;
        if (behind_tail(q, i, head, tail) && same_key(&q->slot[i].ev, ev)) {
            midi_ev_t m;
            evq_word_t w;
            m.status = ev->status;                    /* field by field: no struct copy in RAM code */
            m.data1 = ev->data1;
            m.data2 = ev->data2;
            m.src = ev->src;
            m.src = (uint8_t)(m.src | EV_FLAG_MERGED);
            fmx_copy_ram(&w, &m, (uint32_t)sizeof w);
            EVQ_HOOK(g_evq_merge_hook);
            EVQ_WORD_STORE(&q->slot[i].ev, w);        /* one 32-bit store; t24 stays */
            EVQ_FENCE();                              /* the store before the tail re-read */
            tail = live_tail(q, head);
            if (behind_tail(q, i, head, tail)) {
                tele_count(TELE_EVQ_MERGED, 1u);
                return 0;
            }
            /* taken or being copied: push it normally as well (below) */
        }
    }
    r = evq_push_plain(q, ev, t24);
    if (r == 0)
        *ent = (uint8_t)(head & q->mask);             /* the slot the plain push just filled */
    return r;
}

void evq_merge_init(void)
{
    memset(s_merge_slot, 0, sizeof s_merge_slot);     /* any value is safe: every use re-checks */
    g_evq_merge_push = merge_push;
    g_evq_ext.merge_slot = s_merge_slot;
}

void evq_set_merge_mode(uint8_t m)
{
    if (m <= (uint8_t)EVQ_MERGE_ALWAYS)
        s_mode = m;
}

uint8_t evq_merge_mode(void)
{
    return s_mode;
}
