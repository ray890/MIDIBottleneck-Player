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
/* governor.c - the load governor (section 9.7), step 4 of the audio block. Own code.
 * It predicts this block's length from the previous block's measured cost per unit and sheds voices only
 * when the block would be late. Hybrid engine step 6: the model counts cost units (vp_units(): a DX7 and a
 * hybrid voice differ about 3 to 1), learns ticks per unit, predicts ticks per unit x active units, and
 * sheds voices in the old victim order until the freed units cover the excess. The cap stays a voice cap. All thresholds are the blueprint's PROVISIONAL numbers (governor.h) until
 * gate G-09-3 measures them on the device. RAM code: it calls only RAM code, and no variable division
 * (a division by a variable may call a flash routine), so gov_div() is a shift-and-subtract helper. */
#include "governor.h"
#include "../core/fmx_attrs.h"
#include "../core/fmx_config.h"
#include "gov_ops.h"
#include "../voice_pool/voice_pool.h"
#include "../event_queue/event_queue.h"
#include "../telemetry/telemetry.h"
#include "../hal/hal.h"

#define GOV_QUANTA_PER_BLOCK (AUDIO_BLOCK_FRAMES / FM_QUANTUM_FRAMES)

gov_t g_gov = { 0u, 0u, 0u, 0u, 0u, 1u, (vp_cnt_t)VOICE_MAX, (uint8_t)GOV_HIGH_PCT_DEFAULT, 0u, 0u, 0u, 0u };

/* MIDIBottleneck local change (25 Dec 2026): simpler new notes without the governor, for a player with a voice limit of its own.
 * 0 = off (the engine as delivered), else the mark in percent of the block. Set by fmsynth_simpler_notes(). ctx: AUDIO */
uint8_t g_gov_simpler_pct;

/* a / b for b > 0, by shift and subtract (32 steps; called at most three times per block) */
static FMX_RAMCODE uint32_t gov_div(uint32_t a, uint32_t b)    /* ctx: AUDIO */
{
    uint32_t q = 0u, r = 0u;
    int8_t i;
    if (b == 0u) return 0xFFFFFFFFu;
    for (i = 31; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1u);
        if (r >= b) { r -= b; q |= (1u << i); }
    }
    return q;
}

/* smoothing of 9.7 step 1: a fall is taken as (3 old + new) / 4. A rise is taken at once, but only as far as the last
 * two samples agree (T17, 24 Dec 2026: one slow block, for example an interrupt, took notes out of a slow song). */
static FMX_RAMCODE uint32_t gov_smooth(uint32_t old, uint32_t sample, uint32_t *last)    /* ctx: AUDIO */
{
    const uint32_t both = (sample < *last) ? sample : *last;
    *last = sample;
    if (old == 0u) return sample;                /* nothing learned yet */
    if (sample > old) return (both > old) ? both : old;
    return (3u * old + sample) >> 2;
}

FMX_RAMCODE void gov_set_enabled(uint8_t on)    /* ctx: AUDIO */
{
    g_gov.enabled = (uint8_t)(on ? 1u : 0u);
    if (!g_gov.enabled) {                        /* off: release the cap; overruns are only counted */
        g_gov.cap = (vp_cnt_t)VOICE_MAX;         /* bigpool (b): VOICE_MAX = "no governor limit" (the voice limit already */
        g_gov.calm_blocks = 0u;                  /* stays within the slots reserved; a wide pool that grows needs no new cap) */
        vpool_set_gov_cap((vp_cnt_t)VOICE_MAX);
        tele_set(TELE_GOV_CAP, VOICE_MAX);
    }
}

FMX_RAMCODE uint32_t gov_block_used(void)    /* ctx: AUDIO */
{
    return hal_load_ticks24() - tele_load_block_t0() + tele_block_lead();
}

FMX_RAMCODE void gov_block_plan(void)    /* ctx: AUDIO */
{
    gov_t *g = &g_gov;
    const uint32_t block = AUDIO_BLOCK_TICKS24;
    const uint32_t prev_block = tele_load_prev_block_ticks();   /* every time here is on the load clock (hal.h) */
    const uint32_t render_prev = vpool_render_ticks_prev();
    const uint32_t rendered_prev = vpool_rendered_prev();
    const uint32_t midi_prev = evq_prev_midi_ticks();
    const vp_cnt_t active = vpool_active();
    const uint32_t units = vpool_active_units();      /* hybrid step 6: the model counts cost units */
    uint32_t pred, used, per_unit_q8, voices_ticks, high, pct, fixed, one, live, next;
    uint8_t overran;

    vpool_shed_clear();                                                    /* new block: no shedding yet (for spk_defer) */

    /* 1: update the model from the previous block */
    /* The render also does work that no voice causes (per quantum and per part). Counted as the cost of one or two notes, it
     * made a voice look far too dear, and the next chord lost notes that had room (24 Dec 2026, handover/chord-1224.md).
     * A block without voices shows it alone. A fall counts at once, a rise by a quarter (one slow block). */
    if (rendered_prev == 0u) g->idle_ticks = (render_prev > g->idle_ticks) ? (3u * g->idle_ticks + render_prev) >> 2 : render_prev;
    if (rendered_prev >= 4u) {
        const uint32_t own = (render_prev > g->idle_ticks) ? render_prev - g->idle_ticks : 0u;
        const uint32_t now_q8 = gov_div(own << 8, rendered_prev);
        g->cost_q8 = gov_smooth(g->cost_q8, now_q8, &g->last_cost_q8);
#if VP_ONTIME
        /* KEEP AUDIO BLOCK ON TIME: a plain average (it looks at the clock again before every voice, so one slow
           block need not count in full); capped so that units x cost stays in 32 bits. Only a block with enough
           voices counts: with one or two, the work done once per quantum would make a voice look far too dear and
           the next big chord would lose notes for nothing. */
        if (rendered_prev >= VP_OT_LEARN_UNITS) {
            const uint32_t s = now_q8 > 0xFFFFFu ? 0xFFFFFu : now_q8;
            g_vpool.ot_cost_q8 = (g_vpool.ot_cost_q8 == 0u) ? s : (3u * g_vpool.ot_cost_q8 + s) >> 2;
        }
#endif
    }
#if VP_ONTIME
    g_vpool.ot_end = tele_load_block_t0() + block - VP_OT_MARGIN(block) - tele_block_lead();
#endif
    fixed = (prev_block > render_prev + midi_prev) ? prev_block - render_prev - midi_prev : 0u;
    g->fixed_ticks = gov_smooth(g->fixed_ticks, fixed, &g->last_fixed);
    overran = tele_prev_block_late();
    if (!overran) g->late_run = 0u;
    else if (g->late_run < 255u) g->late_run++;

    /* 2: predict this block */
    per_unit_q8 = g->cost_q8 * GOV_QUANTA_PER_BLOCK;                     /* one unit, one whole block, Q8 */
    if (units != 0u && per_unit_q8 > 0xFFFFFFFFu / units) voices_ticks = 0x00FFFFFFu;   /* saturate */
    else voices_ticks = (per_unit_q8 * units) >> 8;
    used = gov_block_used();
    pred = used + g->fixed_ticks + g->idle_ticks + voices_ticks;
    g->pred_ticks = pred;
    {
        const uint32_t cap_ticks = block * 10u;                           /* keeps the x1000 below in 32 bits */
        tele_set(TELE_GOV_PRED_PCT_X10, gov_div((pred > cap_ticks ? cap_ticks : pred) * 1000u, block));
    }

    /* 3: act, only when enabled */
    high = g->high_pct;
#if VP_ONTIME
    if (g_vpool.ot_on == 0u)                                              /* read here, so either setting counts from the next block */
#endif
    { if (high > GOV_ALONE_PCT) high = GOV_ALONE_PCT; }
    pct = high;
    high = gov_div(block * high, 100u);
    /* What is taken out now is missing from the NEXT block (a loud voice fades for this one), so the measure is the load
     * without the voices that are already on their way out. No lower mark any more: only what stands above high_pct goes.
     * The room of 4 % and one voice below it took five notes for every one that had to go (24 Dec 2026,
     * handover/needless-1224.md); a block that grows after this plan is kept in time by KEEP AUDIO BLOCK ON TIME. */
    one = active ? gov_div(voices_ticks, active) : 0u;
    {
        uint32_t eu = 0u, et;
        live = active - vpool_ending(&eu);
        et = (per_unit_q8 != 0u && eu > 0xFFFFFFFFu / per_unit_q8) ? voices_ticks : (per_unit_q8 * eu) >> 8;
        next = pred - (et < voices_ticks ? et : voices_ticks);
    }
    gov_ops_plan(pred, used, per_unit_q8, g_gov_simpler_pct ? g_gov_simpler_pct + GOV_OPS_BELOW : pct, active, (uint8_t)(g->enabled || g_gov_simpler_pct)); /* simpler new notes before any note goes (gov_ops.h) */
    if (g->enabled && (next > high || g->late_run >= 2u)) {               /* T17: one late block alone is only counted */
        const uint8_t held = (uint8_t)(overran || next > gov_div(block * GOV_LATE_PCT, 100u));
        uint32_t n = 1u, freed = 0u, freed2 = 0u;                         /* n: units to free */
        int shed;
        if (per_unit_q8 != 0u && next > high) {
            uint32_t ex = next - high;
            if (ex > 0x00FFFFFFu) ex = 0x00FFFFFFu;                       /* keeps ex << 8 in 32 bits */
            n = gov_div(ex << 8, per_unit_q8);
            if (n * per_unit_q8 < (ex << 8)) n++;                         /* ceil */
        }
        if (n > units) n = units;
        if (n < 1u) n = 1u;
        shed = vpool_shed_units(n, 0u, &freed);                           /* until the freed units cover n */
        if (freed < n && held)
            shed += vpool_shed_units(n - freed, 1u, &freed2);
        if (shed > 0) {
            vp_cnt_t c = (vp_cnt_t)(live > (uint32_t)shed ? live - (uint32_t)shed : 0u);
            if (c < GOV_MIN_VOICES) c = (vp_cnt_t)GOV_MIN_VOICES;
            g->cap = c;
            g->shed_total += (uint32_t)shed;
            tele_count(TELE_GOV_SHED, (uint32_t)shed);
        }
        tele_count(TELE_GOV_ACTIONS, 1u);
        g->calm_blocks = 0u;
    } else {
        /* 4: the cap is always as many voices as fit under high_pct at the present cost of a voice, no fewer and no more: no
         * fewer, because a new note that fits must not take another one's place (24 Dec 2026: it used to open only after two
         * calm blocks and only to the lower mark); no more, because a chord then takes the place of old notes at once
         * instead of making a block late (T17, the 160 MHz case). */
        uint32_t fit = (uint32_t)VOICE_MAX;
        if (one != 0u) fit = live + gov_div(high > next ? high - next : 0u, one);
        if (fit < GOV_MIN_VOICES) fit = GOV_MIN_VOICES;
        g->cap = (vp_cnt_t)(fit < VOICE_MAX ? fit : VOICE_MAX);
        if (g->calm_blocks < 0xFFu) g->calm_blocks++;
    }
    if (!g->enabled) g->cap = (vp_cnt_t)VOICE_MAX;
    vpool_set_gov_cap(g->cap);
    tele_set(TELE_GOV_CAP, g->cap);
    tele_set(TELE_VOICE_ACTIVE, vpool_active());      /* the monitor page's VOICES and MOST (nothing wrote them before) */
    tele_max(TELE_VOICE_PEAK, vpool_active());
}
