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
/* evq_drain.c - drain, per-block budget and timing of the event queue (blueprint 8.5, 8.7,
 * 8.8; WP-08-7). Own code.
 *
 * Runs in AUDIO only (step 3 of the block pipeline, and the start of step 5a for steady
 * timing). All state below is AUDIO's own. Every time is a hal_ticks24() value or a
 * difference of two: unsigned 32-bit subtraction stays right across the wrap of the counter
 * (every 178.9 s). "a is before b" is tested as (a - b) >= 2^31, never with a signed cast.
 * No 64-bit arithmetic (R7), no allocation (R2).
 *
 * Budget (8.7): one budget per block, shared by every drain of that block (local queue, then
 * external queue at step 3, then the steady-timing drains of the later 64-sample steps).
 *   mix_prev = tele_prev_block_ticks() - (MIDI time of the previous block)
 *   budget   = clamp(AUDIO_BLOCK_TICKS24 - mix_prev - EVQ_BUDGET_MARGIN, MIN, MAX)
 * A drain reads the clock at its start, after every note-on and after every 4th other event,
 * and stops at a check that finds the time used reaching its budget. The first q->min_events
 * events (16 for the local queue) are handled whatever the budget says.
 *
 * Steady timing (8.8, external queue only, q->steady_delay_t24 != 0): an event stamped t is
 * due at t + D. Step 3 handles events due before the end of the block's first 64-sample step;
 * evq_drain_quantum(k) handles those due before the end of step k. An event due before the
 * start of the step being drained is late: it is applied at once and counted in TELE_EVQ_LATE,
 * the worst lateness in TELE_EVQ_LATE_MAX_T24. Due times rise with queue order, so only the
 * oldest event is ever looked at.
 *
 * Processing time per event (R92, user 24/25 Nov; external queue only, s_dr.pt_t24 != 0; off by
 * default, and then nothing below runs): a model of a slower instrument, as in MIDIBottleneck. Each
 * message takes pt_t24 ticks to "process"; the next one starts when the previous one is done, or at
 * its own arrival (stamp, plus the steady delay) if that is later. A message is played once its
 * processing is done by `limit` (the drain's start time, or the end of the 64-sample step with
 * steady timing); otherwise it and everything behind it wait (nothing is dropped here). The first
 * hold of each message counts TELE_EVQ_PT_HELD once. Safety: while the queue holds normal_cap
 * events or more (only releases still fit), the model steps aside and the queue drains at full
 * speed, so it can never use up the room kept for note-offs; only while PROCESS PROTECT is on (R110;
 * off by default since R113, project decision of 25 Nov: then the model keeps pacing a full queue). While dropping is event-based
 * (a drop mode with note-off protection off; R110, N28, T15; q->push_cap = all slots, or no limit in DROP OLD)
 * there is no such room and the model never steps aside. Quiet time builds no credit: an empty
 * queue moves the model's clock up to `limit` (this also keeps it from going stale across the wrap).
 *
 * DROP OLD, note-based (T15, project decision of 12-24; external queue only): while more than g_evq_skim events wait, the oldest one
 * is left out unless it is a release; a release goes the normal way, so timing and the model still hold for it. No
 * searching: each event is left out at most once, so the cost per message is constant. What this and an overrun
 * (evq_front) lost is counted in TELE_EVQ_DROP_OLD at the end of the drain.
 *
 * ALL NOTES OFF by the user (R249): evq_stop_waiting() only marks how far the queue reached. The drain takes the marked
 * events first, in order and inside the block's budget, so 256 of them cannot make a block late; the steady delay, the
 * model of a slow instrument and DROP OLD do not apply to them. Left out: notes, note-offs, the sustain pedal and
 * controllers 120 and 123-125. The stop has already silenced every voice, lifted the pedals and forgotten the held
 * keys, so these could only undo it (a pedal going down again) or cut a note played after it. Every other event is a
 * setting (volume, bend, bank, program, mono): it is applied as usual, because the song goes on from it. Order holds:
 * nothing sent after the stop is handled before them. Dropped notes count in TELE_EVQ_FLUSHED.
 */
#define EVQ_INTERNAL
#include "event_queue.h"
#include "../core/fmx_config.h"
#include "../hal/hal.h"
#include "../telemetry/telemetry.h"
#include "../parts/parts.h"

#define EVQ_QUANTUM_TICKS24  FMX_QUANTUM_TICKS24   /* 34,816 ticks, 1.451 ms */
#define EVQ_BEFORE(a, b)     (((uint32_t)(a) - (uint32_t)(b)) >= 0x80000000u)

/* AUDIO's private state. All zero is a valid start: next-block timing, default maximum. */
typedef struct {
    uint32_t budget;      /* this block's budget, from evq_block_budget() */
    uint32_t used;        /* MIDI time used so far in this block (all drains) */
    uint32_t midi_prev;   /* the previous block's MIDI time */
    uint8_t  max_pct;     /* SET_MIDI_BUDGET_MAX_PCT; 0 = the default */
    uint8_t  mode;        /* MIDI_TIMING_* */
    uint8_t  held;        /* 1 once this block counted TELE_EVQ_HELD_BLOCKS */
    uint8_t  pt_held;     /* R92: 1 while the oldest external event is held by the model (counted once) */
    uint32_t pt_t24;      /* R92: processing time per event in ticks; 0 = model off (default) */
    uint32_t pt_next;     /* R92: when the model's processing of the previous event ends */
    uint8_t  pt_prot;     /* R110: 1 = SET_MIDI_PROC_PROTECT on (step aside); 0 (default since R113) = off */
    uint32_t over_seen;   /* T15: g_evq_overrun_n up to which TELE_EVQ_DROP_OLD has counted */
#ifdef FMX_LOAD_CLOCK
    uint32_t lused;      /* MIDI time used so far in this block on the load clock (hal.h) */
    uint32_t lmidi_prev;  /* the previous block's MIDI time on the load clock: what the governor is given */
#endif
} evq_drain_state_t;

static evq_drain_state_t s_dr;

/* Time stamp of the oldest waiting event. 0 = there is one, -1 = empty. AUDIO only. The merge keeps a slot's
   stamp (8.5), so the stamp read here is the one of the event evq_pop() hands over next; only while the queue runs
   over (T15) may that be a later event. */
static FMX_RAMCODE int oldest_t24(evq_t *q, uint32_t *t24)
{
    uint32_t w;
    return evq_front(q, &w, t24);
}

/* 1 = the event at counter value `at` is older than the last evq_stop_waiting(). drain_core() pulls a passed mark along,
   so the difference never gets near 2^31. */
static inline FMX_ALWAYS_INLINE uint32_t before_stop(const evq_t *q, uint32_t at)
{
    return (q->stop_at - at) - 1u < 0x7FFFFFFFu;
}

/* 1 = an event older than the stop that must not act any more: it starts or ends notes, or moves the sustain pedal. */
static FMX_RAMCODE uint32_t stop_voids(const midi_ev_t *ev)
{
    const uint8_t st = (uint8_t)(ev->status & 0xF0u), cc = ev->data1;
    if (st == 0x80u || st == 0x90u) return 1u;
    return (uint32_t)(st == 0xB0u && (cc == 64u || cc == 120u || (cc >= 123u && cc <= 125u)));
}

FMX_RAMCODE void evq_stop_waiting(void)
{
    g_evq_local.stop_at = EVQ_LOAD_ACQUIRE(&g_evq_local.head);
    g_evq_ext.stop_at = EVQ_LOAD_ACQUIRE(&g_evq_ext.head);
}

/* One drain of q. step0 = start of the 64-sample step being drained (steady timing only);
   events due before step0 + one step are handled. Returns the events handled. */
static FMX_RAMCODE uint32_t drain_core(evq_t *q, uint32_t budget, uint32_t step0)
{
    const uint32_t t_start = hal_ticks24();
#ifdef FMX_LOAD_CLOCK
    const uint32_t l_start = hal_load_ticks24();
#endif
    const uint32_t delay = q->steady_delay_t24;
    const uint32_t step_end = step0 + EVQ_QUANTUM_TICKS24;
    const uint32_t pt = (q == &g_evq_ext) ? s_dr.pt_t24 : 0u;   /* R92: the keys never wait for the model */
    const uint32_t limit = (delay != 0u) ? step_end : t_start;
    const uint32_t cap = q->push_cap;                 /* R110: read once per drain */
    const uint32_t aside = (cap <= q->mask && s_dr.pt_prot) ? cap : 0xFFFFFFFFu;   /* either protection off: never step aside */
    const uint32_t skim = (q == &g_evq_ext) ? g_evq_skim : 0xFFFFFFFFu;   /* T15: DROP OLD, note-based */
    uint32_t elapsed = 0u, n = 0u, since_check = 0u, lost = 0u, handled = 0u, flushed = 0u;
    midi_ev_t ev;

    if (!before_stop(q, q->tail)) q->stop_at = q->tail;   /* a passed mark is pulled along */

    if (pt != 0u && EVQ_LOAD_ACQUIRE(&q->head) == q->tail && EVQ_BEFORE(s_dr.pt_next, limit))
        s_dr.pt_next = limit;                         /* R92: idle, no credit builds up */
    {   /* the longest wait, looked at once per drain; an event PUMP stamped after t_start has not waited */
        uint32_t t_old;
        if (oldest_t24(q, &t_old) == 0 && EVQ_BEFORE(t_old, t_start))
            tele_max(TELE_EVQ_AGE_MAX_T24, t_start - t_old);
    }
    for (;;) {
        if (n >= q->min_events && elapsed >= budget) {
            if (EVQ_LOAD_ACQUIRE(&q->head) != q->tail && !s_dr.held) {   /* events wait */
                s_dr.held = 1u;
                tele_count(TELE_EVQ_HELD_BLOCKS, 1u);
            }
            break;
        }
        if (before_stop(q, q->tail)) {                /* R249: older than the user's ALL NOTES OFF */
            uint32_t w, t24;
            if (evq_front(q, &w, &t24) != 0)
                break;
            if (before_stop(q, q->tail)) {            /* an overrun may have passed the mark */
                if (evq_pop(q, &ev) != 0)
                    break;
                s_dr.pt_held = 0u;
                if (before_stop(q, q->tail - 1u) && stop_voids(&ev))
                    flushed += (uint32_t)(((ev.src & EV_CLASS_MASK) >> EV_CLASS_SHIFT) == (uint8_t)EVC_NOTE_ON);
                else {
                    part_handle_event(&ev);
                    handled++;
                }
                n++;
                if (++since_check >= EVQ_TIME_CHECK_EVERY) {
                    since_check = 0u;
                    elapsed = hal_ticks24() - t_start;
                }
                continue;
            }
        }
        if (skim != 0xFFFFFFFFu && EVQ_LOAD_ACQUIRE(&q->head) - q->tail > skim) {
            uint32_t w, t24;
            if (evq_front(q, &w, &t24) != 0)
                break;
            if ((((w >> 24) & EV_CLASS_MASK) >> EV_CLASS_SHIFT) != (uint32_t)EVC_RELEASE) {   /* w: src is the top byte */
                EVQ_STORE_RELEASE(&q->tail, q->tail + 1u);
                s_dr.pt_held = 0u;                    /* the next one is another event */
                lost++;
                if (++since_check >= EVQ_TIME_CHECK_EVERY) {
                    since_check = 0u;
                    elapsed = hal_ticks24() - t_start;
                }
                continue;
            }
        }
        if (delay != 0u) {
            uint32_t t24, due;
            if (oldest_t24(q, &t24) != 0)
                break;
            due = t24 + delay;
            if (!EVQ_BEFORE(due, step_end))
                break;                                /* not due in this step: it waits */
            if (EVQ_BEFORE(due, step0)) {
                tele_count(TELE_EVQ_LATE, 1u);
                tele_max(TELE_EVQ_LATE_MAX_T24, step0 - due);
            }
        }
        if (pt != 0u) {                               /* R92: processing time per event */
            uint32_t t24, start, done;
            if (oldest_t24(q, &t24) != 0)
                break;
            if (EVQ_LOAD_ACQUIRE(&q->head) - q->tail >= aside) {
                s_dr.pt_next = limit;                 /* safety: full speed while only releases fit */
            } else {
                t24 += delay;                         /* its arrival on the (steady) timeline */
                start = EVQ_BEFORE(s_dr.pt_next, t24) ? t24 : s_dr.pt_next;
                done = start + pt;
                if (EVQ_BEFORE(limit, done)) {        /* still being processed: it waits */
                    if (!s_dr.pt_held) {
                        s_dr.pt_held = 1u;
                        tele_count(TELE_EVQ_PT_HELD, 1u);
                    }
                    break;
                }
                s_dr.pt_next = done;
            }
            s_dr.pt_held = 0u;
        }
        if (evq_pop(q, &ev) != 0)
            break;
        part_handle_event(&ev);
        handled++;
        n++;
        if (((ev.src & EV_CLASS_MASK) >> EV_CLASS_SHIFT) == (uint8_t)EVC_NOTE_ON
            || ++since_check >= EVQ_TIME_CHECK_EVERY) {
            since_check = 0u;
            elapsed = hal_ticks24() - t_start;
        }
    }
    if (q == &g_evq_ext) {                            /* T15: what DROP OLD lost */
        const uint32_t over = g_evq_overrun_n;
        lost += over - s_dr.over_seen;
        s_dr.over_seen = over;
        if (lost != 0u) tele_count(TELE_EVQ_DROP_OLD, lost);
    }
    s_dr.used += hal_ticks24() - t_start;             /* the end stamp of 8.7 */
#ifdef FMX_LOAD_CLOCK
    s_dr.lused += hal_load_ticks24() - l_start;       /* the same span on the load clock: only measured, it never cuts a drain short */
#endif
    if (flushed != 0u) tele_count(TELE_EVQ_FLUSHED, flushed);
    tele_count(TELE_EVQ_HANDLED, handled);
    return handled;
}

FMX_RAMCODE uint32_t evq_block_budget(void)
{
    const uint32_t prev = tele_prev_block_ticks();
    const uint32_t midi_last = s_dr.used;
    const uint32_t mix = (prev > midi_last) ? prev - midi_last : 0u;
    const uint32_t pct = (s_dr.max_pct != 0u) ? s_dr.max_pct : EVQ_BUDGET_MAX_PCT_DEFAULT;
    const uint32_t max = AUDIO_BLOCK_TICKS24 * pct / 100u;   /* at most 69,632 * 60: 32 bits */
    uint32_t b;

    if (mix >= AUDIO_BLOCK_TICKS24 - EVQ_BUDGET_MARGIN)
        b = EVQ_BUDGET_MIN;
    else
        b = AUDIO_BLOCK_TICKS24 - EVQ_BUDGET_MARGIN - mix;
    if (b < EVQ_BUDGET_MIN)
        b = EVQ_BUDGET_MIN;
    if (b > max)
        b = max;

    s_dr.midi_prev = midi_last;
#ifdef FMX_LOAD_CLOCK
    s_dr.lmidi_prev = s_dr.lused;
    s_dr.lused = 0u;
#endif
    s_dr.used = 0u;
    s_dr.held = 0u;
    s_dr.budget = b;
    return b;
}

FMX_RAMCODE uint32_t evq_budget_left(void)
{
    return (s_dr.used < s_dr.budget) ? s_dr.budget - s_dr.used : 0u;
}

FMX_RAMCODE uint32_t evq_prev_midi_ticks(void)
{
#ifdef FMX_LOAD_CLOCK
    return s_dr.lmidi_prev;                           /* the governor's input: a load measurement */
#else
    return s_dr.midi_prev;
#endif
}

FMX_RAMCODE uint32_t evq_drain(evq_t *q, uint32_t budget_ticks24)
{
    return drain_core(q, budget_ticks24, tele_block_t0());
}

FMX_RAMCODE void evq_drain_quantum(uint32_t quantum_index)
{
    if (s_dr.mode != (uint8_t)MIDI_TIMING_STEADY || quantum_index == 0u)
        return;                                       /* step 3 already drained step 0 */
    (void)drain_core(&g_evq_ext, evq_budget_left(),
                     tele_block_t0() + quantum_index * EVQ_QUANTUM_TICKS24);
}

FMX_RAMCODE void evq_set_timing(uint8_t mode, uint32_t delay_t24)
{
    if (mode == (uint8_t)MIDI_TIMING_NEXT_BLOCK) {
        s_dr.mode = mode;
        g_evq_ext.steady_delay_t24 = 0u;
    } else if (mode == (uint8_t)MIDI_TIMING_STEADY) {
        if (delay_t24 < EVQ_STEADY_DELAY_MIN)
            delay_t24 = EVQ_STEADY_DELAY_MIN;
        if (delay_t24 > EVQ_STEADY_DELAY_MAX)
            delay_t24 = EVQ_STEADY_DELAY_MAX;
        s_dr.mode = mode;
        g_evq_ext.steady_delay_t24 = delay_t24;
    }                                                 /* other values are ignored */
    g_evq_local.steady_delay_t24 = 0u;                /* the keys always use next-block timing */
}

FMX_RAMCODE void evq_set_budget_max_pct(uint8_t pct)
{
    if (pct < EVQ_BUDGET_MAX_PCT_MIN)
        pct = EVQ_BUDGET_MAX_PCT_MIN;
    if (pct > EVQ_BUDGET_MAX_PCT_MAX)
        pct = EVQ_BUDGET_MAX_PCT_MAX;
    s_dr.max_pct = pct;
}

FMX_RAMCODE void evq_set_proc_time(uint32_t t24)
{
    if (t24 > EVQ_PROC_TIME_MAX)
        t24 = EVQ_PROC_TIME_MAX;
    s_dr.pt_t24 = t24;
    s_dr.pt_next = hal_ticks24();                     /* a fresh start: no stale clock, no credit */
    s_dr.pt_held = 0u;
}

FMX_RAMCODE void evq_set_proc_protect(uint8_t on)     /* R110 */
{
    s_dr.pt_prot = (uint8_t)(on != 0u);
}
