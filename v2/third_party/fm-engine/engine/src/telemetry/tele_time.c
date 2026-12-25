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
/* tele_time.c - block and PUMP timing, overruns and processor load (WP-16-2, section 16.2).
   Every interval is an unsigned 32-bit subtraction of hal_ticks24() values: right across one
   timer wrap. No 64-bit arithmetic, no division. Correct for either interrupt order:
   - PUMP inside AUDIO: the block's dt contains those PUMP calls; nested says how much.
   - AUDIO inside PUMP: the whole block's dt lands in TELE_AUDIO_BUSY_T24 during the PUMP
     call, and PUMP subtracts it. Each side only reads the other side's total. */
#include "telemetry.h"
#include "../core/fmx_config.h"
#include "../hal/hal.h"

/* Private state of the AUDIO context (read by no other context). The test-load fields of
   16.8 (prev_burn, slow_target, slow_left) belong to WP-16-8 and are not here yet. */
typedef struct {
    uint32_t t0;            /* hal_ticks24() at this block's start */
    uint32_t prev_ticks;    /* the previous block's dt */
    uint32_t pump_busy0;    /* TELE_PUMP_BUSY_T24 at this block's start */
    uint32_t pump_busy_end; /* TELE_PUMP_BUSY_T24 at the last block's end */
    uint32_t outside;       /* PUMP time between the last block's end and this block's start */
    uint32_t reset_seen;    /* last g_tele.reset_gen seen */
    uint8_t  started;       /* 1 after the first block start */
#ifdef FMX_LOAD_CLOCK
    uint32_t lt0;           /* hal_load_ticks24() at this block's start */
    uint32_t lprev;         /* the previous block's dt on the load clock */
#endif
    uint32_t used;          /* the previous block's dt and its start delay: from when it was due to its end */
#ifndef FMX_LOAD_CLOCK
    uint32_t due;           /* when this block's half became free (due_look) */
    uint32_t delay;         /* this block's start less due */
    uint32_t unseen;        /* time a block loses where this clock cannot see it, learnt from blocks missed */
    uint32_t dmin;          /* smallest delay of the present window of DUE_WINDOW blocks */
    uint8_t  dcount;        /* blocks in that window */
#endif
    uint8_t  missed;        /* 1 = the previous block missed its half although this clock had it in time */
} tele_audio_t;
/* Load clock (hal.h): the times counted here are load measurements and read hal_load_ticks24(). t0 and
   prev_ticks stay hal_ticks24() values: the event queue uses them for due times and its budget (evq_drain.c).
   Without FMX_LOAD_CLOCK both clocks are one and TELE_LT0 is t0: the code is the same as before. */
#ifdef FMX_LOAD_CLOCK
#define TELE_LT0 s_audio.lt0
#else
#define TELE_LT0 s_audio.t0
#endif

/* Private state of the PUMP context. */
typedef struct {
    uint32_t t0;            /* hal_ticks24() at this call's start */
    uint32_t audio0;        /* TELE_AUDIO_BUSY_T24 at this call's start */
    uint32_t reset_seen;    /* last g_tele.reset_gen seen */
} tele_pump_t;

static tele_audio_t s_audio;
static tele_pump_t  s_pump;

/* Clears the max words 0x70..0x7F that `writer` owns (after tele_reset(), 16.4). */
static FMX_RAMCODE void clear_own_max(uint8_t writer)
{
    for (uint8_t i = 0; i < TELE_MAX_COUNT; i++)
        if (tele_max_writer[i] == writer)
            g_tele.c[TELE_MAX_FIRST + i] = 0u;
}

#ifndef FMX_LOAD_CLOCK
/* When was this block due? (T17/T18, 24 Dec 2026.) The board gives no stamp, but the audio hardware runs from the timer's
 * own 24 MHz: a half lasts exactly AUDIO_BLOCK_TICKS24 (24 MHz / 544 a frame). So the due time is carried on from block to
 * block, and a start earlier than expected corrects it. A start that comes later was held up (the timer interrupt, a lock
 * in the main loop), and that time counts as used. The 10 kHz timer moves by 32 ticks against the blocks, so within 75
 * blocks it leaves a start free; the smallest delay of 128 blocks is therefore taken as "on time". RAM only, no interrupt.
 * A half skipped = the last block came too late for the hardware. Did this clock have it in time, then the difference
 * was lost unseen: that much (at most 1/8 block) is kept free from now on and given back by one tick every 8 blocks. */
#define DUE_WINDOW 128u
static FMX_RAMCODE void due_look(uint32_t t)    /* ctx: AUDIO */
{
    tele_audio_t *a = &s_audio;
    const uint32_t blk = AUDIO_BLOCK_TICKS24;
    uint32_t e = t - a->due, n = 0u;
    a->missed = 0u;
    if (a->started) while (e >= blk && n < 64u) { e -= blk; n++; }
    if (e >= blk - blk / 4u) { e = 0u; n++; a->due = t; }         /* earlier than expected */
    else if (n == 0u || n >= 64u) { e = 0u; a->due = t; }         /* the first block, or after a long stop */
    else a->due = t - e;
    if (a->unseen != 0u && (g_tele.block_seq & 7u) == 0u) a->unseen--;
    if (n == 2u && a->used <= blk && a->used > blk - blk / 4u) {
        uint32_t lost = blk - a->used;
        a->missed = 1u;
        tele_count(TELE_AUDIO_MISSED_UNSEEN, 1u);
        if (lost > blk / 8u) lost = blk / 8u;
        if (lost > a->unseen) a->unseen = lost;
    }
    a->delay = e;
    tele_count(TELE_AUDIO_START_T24, e);
    tele_max(TELE_AUDIO_START_MAX_T24, e);
    tele_max(TELE_AUDIO_UNSEEN_MAX_T24, a->unseen);
    if (a->dcount == 0u || e < a->dmin) a->dmin = e;
    if (++a->dcount >= DUE_WINDOW) { a->due += a->dmin; a->dcount = 0u; }
}
#define TELE_DELAY s_audio.delay
FMX_RAMCODE uint32_t tele_block_lead(void) { return s_audio.delay + s_audio.unseen; }
#else
#define TELE_DELAY 0u                             /* a port with its own load clock: no audio hardware to follow */
FMX_RAMCODE uint32_t tele_block_lead(void) { return 0u; }
#endif
FMX_RAMCODE uint8_t tele_prev_block_late(void) { return (uint8_t)(s_audio.missed || s_audio.used > AUDIO_BLOCK_TICKS24); }

FMX_RAMCODE void tele_block_begin(void)
{
    const uint32_t t = hal_ticks24();
#ifdef FMX_LOAD_CLOCK
    const uint32_t lt = hal_load_ticks24();
#else
    const uint32_t lt = t;
#endif
    if (s_audio.started) {
        const uint32_t period = lt - TELE_LT0;
        tele_max(TELE_AUDIO_PERIOD_MAX_T24, period);
        if (period > AUDIO_BLOCK_TICKS24 * 3u / 2u)
            tele_count(TELE_AUDIO_GAP, 1u);       /* a block start came late or one was skipped */
    }
    /* Housekeeping. */
    if (g_tele.reset_gen != s_audio.reset_seen) {
        s_audio.reset_seen = g_tele.reset_gen;
        clear_own_max(TELE_W_AUDIO);
        g_tele.reset_ack[TELE_W_AUDIO] = (uint8_t)s_audio.reset_seen;   /* 16.4 */
    }
    tele_win_enter(TELE_W_AUDIO);                 /* the bank change of 16.3 */
    {
        const uint32_t pb = g_tele.c[TELE_PUMP_BUSY_T24];
        s_audio.outside = pb - s_audio.pump_busy_end;
        s_audio.pump_busy0 = pb;
    }
    s_audio.t0 = t;
#ifdef FMX_LOAD_CLOCK
    s_audio.lt0 = lt;
#else
    due_look(t);
#endif
    s_audio.started = 1u;
}

FMX_RAMCODE void tele_block_end(void)
{
    uint32_t dt;
    tele_load_burn(TELE_LT0);                 /* step 1: the test load of 16.8 (a no-op while off) */
    dt = hal_load_ticks24() - TELE_LT0;
    const uint32_t pb = g_tele.c[TELE_PUMP_BUSY_T24];
    const uint32_t nested = pb - s_audio.pump_busy0;

    tele_count(TELE_AUDIO_BLOCKS, 1u);
    tele_count(TELE_AUDIO_BUSY_T24, dt);
    tele_count(TELE_AUDIO_NESTED_T24, nested);
    s_audio.used = dt + TELE_DELAY;
    if (s_audio.used > AUDIO_BLOCK_TICKS24)       /* late = ended after the half it was due for, a late start included */
        tele_count(TELE_AUDIO_OVERRUN, 1u);

    tele_max(TELE_AUDIO_BLOCK_MAX_T24, dt);
    tele_max(TELE_AUDIO_LOAD_MAX_T24, dt + s_audio.outside);

#ifdef FMX_LOAD_CLOCK
    s_audio.lprev = dt;
    s_audio.prev_ticks = hal_ticks24() - s_audio.t0;   /* the event queue's budget input stays on hal_ticks24() */
#else
    s_audio.prev_ticks = dt;
#endif
    s_audio.pump_busy_end = pb;
    g_tele.block_seq++;
}

FMX_RAMCODE uint32_t tele_block_t0(void) { return s_audio.t0; }

FMX_RAMCODE uint32_t tele_prev_block_ticks(void) { return s_audio.prev_ticks; }

#ifdef FMX_LOAD_CLOCK
FMX_RAMCODE uint32_t tele_load_block_t0(void) { return s_audio.lt0; }

FMX_RAMCODE uint32_t tele_load_prev_block_ticks(void) { return s_audio.lprev; }

void tele_load_restart(void) { s_audio.lprev = 0u; }    /* ctx: INIT. else the governor's first block after a restart sees the last run's final block */
#endif

FMX_RAMCODE void tele_pump_begin(void)
{
    s_pump.t0 = hal_load_ticks24();
    s_pump.audio0 = g_tele.c[TELE_AUDIO_BUSY_T24];
    if (g_tele.reset_gen != s_pump.reset_seen) {
        s_pump.reset_seen = g_tele.reset_gen;
        clear_own_max(TELE_W_PUMP);
        g_tele.reset_ack[TELE_W_PUMP] = (uint8_t)s_pump.reset_seen;     /* 16.4 */
    }
    tele_win_enter(TELE_W_PUMP);                  /* PUMP's bank change of 16.3 */
}

FMX_RAMCODE void tele_pump_end(void)
{
    const uint32_t wall = hal_load_ticks24() - s_pump.t0;
    const uint32_t d = wall - (g_tele.c[TELE_AUDIO_BUSY_T24] - s_pump.audio0);
    tele_count(TELE_PUMP_CALLS, 1u);
    tele_count(TELE_PUMP_BUSY_T24, d);
    tele_max(TELE_PUMP_MAX_T24, d);
    if (d > TELE_PUMP_LIMIT_T24)
        tele_count(TELE_PUMP_OVER, 1u);
}
