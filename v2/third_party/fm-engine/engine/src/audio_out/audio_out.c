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
/* audio_out.c - the block pipeline and the output stage (blueprint section 1.4; WP-01-4).
 *
 * aout_render_block() runs the fixed step order of section 1.4 every block. In this skeleton
 * every step that belongs to a later section is a local stub that passes the sound through
 * unchanged (step_* below); the voice pool is replaced by a 440 Hz test tone. A later package
 * replaces the body of its own step only, never the order.
 *
 * Formats: the bus is Q24 (1.0 = 2^24) until the output stage, which turns it into Q23
 * (1.0 = 2^23) and saturates to -8,388,608 .. 8,388,607 ("the driver does not saturate").
 * Every multiply goes through qmath (rule R7): Q_DSP_MUL_Q15 and q_split_mul_shr, both exact
 * and free of 64-bit arithmetic.
 */
#include "audio_out.h"
#include "aout_scope.h"
#include "aout_vceil.h"                                   /* VOLUME CEILING (R190/R192) */
#include "../core/qmath.h"
#include "../control/control.h"
#include "../eq/eq.h"
#include "../spk_corr/spk_corr.h"
#include "../spk_bass/spk_bass.h"                         /* spk_blim_active(): the meter's BASS mark (R114) */
#include "../hal/hal.h"
#ifndef FMX_PROBE
#define FMX_PROBE(stage) ((void)0)               /* the PC package's per-stage timing (port/fmx_port.h); none on the FM-1 */
#endif

/* ---- state ---------------------------------------------------------------------------- */

int32_t aout_knob_gain;          /* Q24; written only by aout_knob_update() */
int32_t aout_knob_gain_full;     /* Q24; written only by aout_knob_update() */

/* Blueprint 12.4.4's recommendation (checked 3 Dec 2026 with the automatic strength, research/34 5.6): the knob gains
   are not stepped once per block but ramp linearly across the block after each update, from the value reached so far
   to the new one (reaching it on the block's last frame). A steady gain is exactly the old constant (bit-identical). */
static int32_t  s_kg_from;               /* aout_knob_gain at the start of the ramp */
static int32_t  s_kgf_from;              /* aout_knob_gain_full at the start of the ramp */
static uint32_t s_kg_pos = 0xFFFFFFFFu;   /* frames of the ramp already played; >= AUDIO_BLOCK_FRAMES: none (a constant:
                                             the PC runtime-rate build has no constant AUDIO_BLOCK_FRAMES) */

#define AOUT_RANGE_STEP_CB 10u   /* the range in use moves 1 dB per block */
static uint32_t s_range_cur = AOUT_KNOB_RANGE_CB;   /* VOLUME RANGE in use, 0.1 dB (400 or 600, between while it moves) */
static uint32_t s_range_tgt = AOUT_KNOB_RANGE_CB;

static mix_bus_t g_bus;         /* the one bus of section 1.4 (1,792 bytes with WP-11-1's insert pair) */

static uint32_t s_sysex_cur = AOUT_SYSEX_UNITY;   /* Q15, factor applied at the end of the last quantum */
static uint32_t s_sysex_tgt = AOUT_SYSEX_UNITY;   /* Q15, factor asked for by aout_set_sysex_gain() */

/* FM GAIN (SET_AUDIO_FM_GAIN, user R117 option A, 25 Nov): the synth's own sound only, after its effects (step 5b) and
   before the computer's sound joins, the copy is taken, the EQ, the limiter, the volume knob and the speaker stages.
   Q24 (AOUT_FMG_UNITY = 1.0; -24..+24 dB = 0.063..15.85; widened from +12 in build 36, project decision of 3 Dec: quiet MIDI files). It never touches the knob gains, so the correction strength
   still depends on the knob position alone (FR-SPK-4). At unity with no ramp pending the stage is skipped entirely,
   so 0 dB is bit-identical to the pipeline without it. */
static int32_t s_fmg_cur = AOUT_FMG_UNITY;        /* Q24, factor applied at the end of the last quantum */
static int32_t s_fmg_tgt = AOUT_FMG_UNITY;        /* Q24, factor asked for by aout_set_fm_gain() */

/* SET_AUDIO_USB_TAP, where the computer copy (the FM-1's sound sent to the computer over USB) is taken (user B25,
   decided 11-24 "Before equalizer by default"; replaces the 11-19 "after the knob" default and its before/after-knob
   choice; same setting number, 0 and 1 keep their place):
     0 = before the equalizer (default): the FM mix after the effects (step 5b) with the SysEx master volume (item 1)
         and its own VOLUME CEILING (copy_ceiling, N40): no equalizer, no volume knob;
     1 = after the equalizer and the volume knob: item 2's signal (EQ and limiter) x the full knob gain (item 5).
     2 = also with the speaker correction curve (project decision of 11-25: the user's own opt-in exception to "speaker
         correction is for the built-in speaker only"): item 2's signal x the speaker's knob gain (item 6, the gain
         left after the correction's share, so the copy's loudness follows the knob as the speaker's does, FR-SPK-4),
         then the correction curve only (spk_corr_copy: both channels, own state). Never the bass filter, bass limiter
         or speaker ceiling (bass management, FR-SPK-2). While the correction is inactive (mode off, or headphones)
         the copy is made as for 1, without changing the stored value.
   Positions 0 and 1 are taken before the speaker stages (item 7: speaker correction, bass filter and limiter,
   ceiling) and use the knob gain without the speaker correction's share (FR-SPK: speaker correction never reaches
   them). None ever holds the computer's own sound (no echo), see aout_render_block. */
static uint8_t s_usb_tap;
static uint8_t s_vc_hist;                 /* VOLUME CEILING's Colour2 of the last quanta (bit 0 = newest), speaker only */

/* SET_AUDIO_USB_MIX (TEMPORARY trial row, default 0 = off): 0 = the platform adds the computer's USB sound after this
   render, at its own knob-squared level (as before); 1 = this render takes it (hal_usb_audio_take, board-layer patch
   0001): it joins the bus before the EQ (step 5c), so it gets the EQ, limiter, knob (once) and speaker stages. */
static uint8_t s_usb_mix;
/* The block's computer sound (Q23 pairs from hal_usb_audio_take), quantum by quantum replaced by the USB copy (Q23,
   items 3/5), which is handed to the platform at the end of the block (hal_usb_audio_copy). 1 KB. */
static int32_t s_usb_io[2u * AUDIO_BLOCK_MAX];
/* This quantum's copy source when it is not the item-2 signal: the FM mix after step 5b, taken before the computer's
   sound joins and before the EQ (Q24); with SET_AUDIO_USB_TAP = 1 and USB_MIX on, EQ'd by eq_process_copy. 512 bytes. */
static int32_t s_cp_l[FMX_QMAX], s_cp_r[FMX_QMAX];
static uint8_t s_cp_own;                  /* 1 = the last block's copy went through its own ceiling (copy_ceiling) */

/* Test tone: 440 Hz at the nominal 44,100 Hz, -6 dBFS (half scale). Phase step =
   440 * 2^32 / 44100 = 42,852,281.4, rounded. At the true rate (44,117.6 Hz) it is 440.18 Hz. */
#ifdef FMX_RUNTIME_RATE
#define TONE_PHASE_STEP g_fmx_tone_step              /* portable package: worked out for the chosen rate */
#else
#define TONE_PHASE_STEP (42852281u * FMX_RATE_DIV)   /* x 2 at 22,050 Hz (portable package; 0.6 ppm high) */
#endif
static uint32_t s_tone_phase;

/* ---- the steps other sections own ------------------------------------------------------- *
 * FMX_AUDIO_TEST_TONE defined: every step is a pass-through stub and the voice pool is replaced
 * by the 440 Hz test tone (the WP-01-4 skeleton; tests/unit/audio_out/test_pipeline.c and its
 * golden use it). Not defined: the real calls of sections 8, 9, 11 and 16. The EQ (5c), the
 * speaker stage (output item 7) and the governor are real code in both modes. Only the speaker
 * correction curve comes from spk_curve_data.c when it is linked; spk_on_knob() returns the share of the knob's
 * attenuation it absorbs (automatic mode, R168), and the speaker stage (bass filter and bass limiter, spk_corr.c) works
 * without a curve. */

static FMX_RAMCODE void step_eq_process(int32_t *l, int32_t *r, uint32_t n) /* step 5c: eq_process(), section 12 */
{ eq_process(l, r, n); }
static FMX_RAMCODE void step_eq_copy(int32_t *l, int32_t *r, uint32_t n)    /* 5c': the copy's own EQ pass (B25) */
{ eq_process_copy(l, r, n); }
static FMX_RAMCODE void step_spk_process(int32_t *l, int32_t *r, uint32_t n)/* output item 7: spk_process(), section 12 */
{ spk_process(l, r, n); }
static FMX_RAMCODE void step_spk_copy(int32_t *l, int32_t *r, uint32_t n)   /* 5'': the copy's correction (R102) */
{ spk_corr_copy(l, r, n); }

#ifdef FMX_AUDIO_TEST_TONE
static FMX_RAMCODE void step_tele_block_begin(void) {}          /* step 1: tele_block_begin(), section 16 */
static FMX_RAMCODE void step_part_block_tick(void) {}           /* step 2: part_block_tick(), section 6.7 */
static FMX_RAMCODE void step_evq_drain(void) {}                 /* step 3: evq_drain(), section 8 */
static FMX_RAMCODE void step_gov_block_plan(void) {}            /* step 4: gov_block_plan(), section 9 */
static FMX_RAMCODE uint8_t step_shed_happened(void) { return 0u; }   /* vpool_shed_happened(), section 9.2 */
static FMX_RAMCODE void step_vpool_block_begin(void) {}         /* before step 5: vpool_block_begin(), section 9 */
static FMX_RAMCODE void step_fx_process(mix_bus_t *bus) { (void)bus; }   /* step 5b: fx_process(&g_bus), section 11 */
static FMX_RAMCODE void step_tele_block_end(void) {}            /* step 6: tele_block_end(), section 16 */
static FMX_RAMCODE void step_limiter(int32_t *l, int32_t *r, uint32_t n) /* output item 2: fx_limiter(), section 11 */
{ (void)l; (void)r; (void)n; }
static FMX_RAMCODE void step_limiter_ceil(void) {}              /* fx_limiter_set_ceil() */
static FMX_RAMCODE void step_limiter_copy(int32_t *l, int32_t *r, uint32_t n) { (void)l; (void)r; (void)n; }
static FMX_RAMCODE void step_limiter_copy_reset(void) {}
static FMX_RAMCODE uint8_t step_limiting(void) { return 0u; }  /* the meter's LIMIT flag: no limiter here */
#else
#include "../event_queue/event_queue.h"
#include "../voice_pool/voice_pool.h"
#include "../governor/governor.h"
#include "../fx/fx.h"
#include "../telemetry/telemetry.h"
#include "../parts/parts.h"
static FMX_RAMCODE void step_tele_block_begin(void) { tele_block_begin(); }       /* step 1 */
static uint32_t s_blk;                                                            /* free-running block number */
static FMX_RAMCODE void step_part_block_tick(void) { part_block_tick(s_blk++); }  /* step 2, after ctlq_apply (6.7) */
static FMX_RAMCODE void step_evq_drain(void)                                      /* step 3 (8.7): local keys first */
{
    uint32_t b = evq_block_budget();
    (void)evq_drain(&g_evq_local, b);
    (void)evq_drain(&g_evq_ext, evq_budget_left());
}
static FMX_RAMCODE void step_gov_block_plan(void) { gov_block_plan(); }           /* step 4 (9.7) */
static FMX_RAMCODE uint8_t step_shed_happened(void) { return vpool_shed_happened(); }   /* 9.2 */
static FMX_RAMCODE void step_vpool_block_begin(void) { vpool_block_begin(); }     /* before step 5 (9.5) */
static FMX_RAMCODE void step_vpool_render_quantum(mix_bus_t *bus) { vpool_render_quantum(bus); }   /* step 5a */
static FMX_RAMCODE void step_fx_process(mix_bus_t *bus) { fx_process(bus); }      /* step 5b */
static FMX_RAMCODE void step_tele_block_end(void) { tele_block_end(); }           /* step 6 */
static FMX_RAMCODE void step_limiter(int32_t *l, int32_t *r, uint32_t n) { fx_limiter(l, r, n); }  /* output item 2 */
static FMX_RAMCODE void step_limiter_ceil(void) { int32_t r52, c = aout_vceil_flat_limit(&r52); fx_limiter_set_ceil(c, r52); }   /* T11 */
static FMX_RAMCODE void step_limiter_copy(int32_t *l, int32_t *r, uint32_t n) { fx_limiter_copy(l, r, n); }   /* the copy's own */
static FMX_RAMCODE void step_limiter_copy_reset(void) { fx_limiter_copy_reset(); }
/* The meter's LIMIT flag (E1): 1 while the master limiter's gain is below 1.0 (Q30 1 << 30, fx_master.c G_ONE).
   fx_limiter_gain() is RAM code (fx_master.c): one plain call per quantum. Reads only. */
static FMX_RAMCODE uint8_t step_limiting(void) { return (uint8_t)(fx_limiter_gain() < (int32_t)(1 << 30)); }
#endif

/* Step 5a stand-in for vpool_render_quantum(&g_bus): the test tone, mono, into both sides
   of the dry mix (Q24); the sends are silent. Sine shape: a parabola per half cycle,
   y = 4t(1-t), integer only, so the result is the same on every compiler. */
#ifdef FMX_AUDIO_TEST_TONE
static FMX_RAMCODE void step_vpool_render_quantum(mix_bus_t *bus)
{
    uint32_t i;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        uint32_t p = s_tone_phase;
        uint32_t t = (p >> 15) & 0xFFFFu;                 /* position in the half cycle, Q16 */
        uint32_t y = (t * (65536u - t)) >> 14;            /* 0 .. 65536 (Q16) */
        int32_t s = (int32_t)(y << 7);                    /* peak 2^23 = 0.5 in Q24 */
        if (p & 0x80000000u) s = -s;
        bus->part[i] = s;
        bus->mix_l[i] = s;
        bus->mix_r[i] = s;
        bus->send_rev[i] = 0;
        bus->send_dly[i] = 0;
        s_tone_phase = p + TONE_PHASE_STEP;
    }
}
#endif

/* ---- the public functions --------------------------------------------------------------- */

/* ctx: INIT */
void aout_init(void)
{
    uint32_t i;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        g_bus.part[i] = 0; g_bus.mix_l[i] = 0; g_bus.mix_r[i] = 0;
        g_bus.send_rev[i] = 0; g_bus.send_dly[i] = 0;
    }
    s_sysex_cur = AOUT_SYSEX_UNITY;
    s_sysex_tgt = AOUT_SYSEX_UNITY;
    s_fmg_cur = AOUT_FMG_UNITY;
    s_fmg_tgt = AOUT_FMG_UNITY;
    s_usb_tap = 0u;
    s_usb_mix = 0u;
    s_cp_own = 0u;
    s_vc_hist = 0u;
    aout_vceil_init();
    s_tone_phase = 0u;
    s_range_cur = AOUT_KNOB_RANGE_CB; s_range_tgt = AOUT_KNOB_RANGE_CB;
    FMX_FAR(aout_knob_update)(AOUT_POT_MAX);   /* flash (INIT) calling RAM code */
    s_kg_pos = AUDIO_BLOCK_FRAMES;             /* switch-on: no ramp from the old value */
}

/* ctx: ANY. The knob law of section 12.4.4, in 0.1 dB of attenuation (a straight line in
   decibels, then a fast fade to silence). */
FMX_RAMCODE uint32_t aout_knob_law_range_cb(uint32_t pot, uint32_t range_cb)
{
    if (pot >= AOUT_KNOB_TOP) return 0u;
    if (pot <= AOUT_KNOB_MUTE) return AOUT_ATT_MUTE;
    if (pot >= AOUT_KNOB_LINE_END)
        return (AOUT_KNOB_TOP - pot) * range_cb / (AOUT_KNOB_TOP - AOUT_KNOB_LINE_END);
    return range_cb
         + (AOUT_KNOB_LINE_END - pot) * AOUT_KNOB_FADE_CB / (AOUT_KNOB_LINE_END - AOUT_KNOB_MUTE);
}

/* ctx: ANY. The 40 dB law (the default range), bit-identical to before the range switch (R176). */
FMX_RAMCODE uint32_t aout_knob_law_cb(uint32_t pot)
{
    return aout_knob_law_range_cb(pot, AOUT_KNOB_RANGE_CB);
}

/* ctx: AUDIO/MAIN. VOLUME RANGE (R176): 0 = 40 dB, else 60 dB. The range in use moves 1 dB per block towards the
   target (aout_knob_update), so a switch never steps the gain by more than a normal knob move does. */
FMX_RAMCODE void aout_set_knob_range(uint8_t sixty)
{
    s_range_tgt = sixty ? AOUT_KNOB_RANGE60_CB : AOUT_KNOB_RANGE_CB;
}

/* ctx: AUDIO. A knob gain at frame pos of its ramp from `from` to `to` (to itself from AUDIO_BLOCK_FRAMES on).
   |to - from| <= 2^24, so step x pos fits 32 bits. */
static FMX_RAMCODE int32_t knob_ramp_at(int32_t from, int32_t to, uint32_t pos)
{
    if (pos >= AUDIO_BLOCK_FRAMES) return to;
    return from + ((to - from) / (int32_t)AUDIO_BLOCK_FRAMES) * (int32_t)pos;
}

/* ctx: AUDIO. The knob split of section 12.4.4, the ONLY writer of both gains. att is the knob's
   attenuation in the active range (the loudness target of each volume step, R168); spk_on_knob(att)
   returns the part the speaker correction absorbs now (automatic mode), the rest is plain gain on
   the speaker path. The USB copy's gain is the full attenuation. Each new pair of gains is reached
   by a ramp across the next block (s_kg_*). */
FMX_RAMCODE void aout_knob_update(uint32_t pot)
{
    uint32_t att, absorbed;
    s_kg_from  = knob_ramp_at(s_kg_from,  aout_knob_gain,      s_kg_pos);   /* the ramp starts where the gain is now */
    s_kgf_from = knob_ramp_at(s_kgf_from, aout_knob_gain_full, s_kg_pos);
    s_kg_pos = 0u;
    if (pot > AOUT_POT_MAX) pot = AOUT_POT_MAX;
    if (s_range_cur != s_range_tgt) {                     /* VOLUME RANGE switch: 1 dB per block (R176) */
        if (s_range_cur < s_range_tgt) s_range_cur = (s_range_tgt - s_range_cur > AOUT_RANGE_STEP_CB) ? s_range_cur + AOUT_RANGE_STEP_CB : s_range_tgt;
        else                           s_range_cur = (s_range_cur - s_range_tgt > AOUT_RANGE_STEP_CB) ? s_range_cur - AOUT_RANGE_STEP_CB : s_range_tgt;
    }
    att = aout_knob_law_range_cb(pot, s_range_cur);
    if (att == AOUT_ATT_MUTE) { aout_knob_gain = 0; aout_knob_gain_full = 0; return; }
    absorbed = spk_on_knob(att);                          /* automatic strength (R168): spk_corr.c */
    if (absorbed > att) absorbed = att;                   /* residual gain never exceeds 1.0 */
    aout_knob_gain_full = (int32_t)eq_pow10_800_q24(-4 * (int32_t)att);              /* USB copy */
    aout_knob_gain      = (int32_t)eq_pow10_800_q24(-4 * (int32_t)(att - absorbed)); /* item 6 */
}

/* ctx: AUDIO. Output-stage item 1: never above 1.0. The change ramps over the next quantum
   (section 6.6 asks for a ramp of one quantum). */
FMX_RAMCODE void aout_set_sysex_gain(uint16_t q15)
{
    s_sysex_tgt = (q15 > AOUT_SYSEX_UNITY) ? AOUT_SYSEX_UNITY : (uint32_t)q15;
}

/* ctx: AUDIO. SET_AUDIO_FM_GAIN in whole dB; outside AOUT_FMG_MIN_DB..AOUT_FMG_MAX_DB counts as the nearer end.
   10^(dB/20) = 10^(40 dB/800) (eq_pow10_800_q24, RAM code); 0 dB is exactly unity. Ramps over the next quantum. */
FMX_RAMCODE void aout_set_fm_gain(int32_t db)
{
    if (db < AOUT_FMG_MIN_DB) db = AOUT_FMG_MIN_DB;
    if (db > AOUT_FMG_MAX_DB) db = AOUT_FMG_MAX_DB;
    s_fmg_tgt = db ? (int32_t)eq_pow10_800_q24(40 * db) : AOUT_FMG_UNITY;
}

/* ctx: AUDIO. FM GAIN on the synth's own mix (after step 5b), one quantum: a linear ramp from the last factor to the
   target, reaching it on the last sample (as item 1's), so a change never steps (no zipper noise). The result is
   clamped to the EQ's input range (EQ_SAT, as usb_join). Unity and no change: nothing is touched (0 dB bit-identical). */
static FMX_RAMCODE void fm_gain(mix_bus_t *bus)
{
    uint32_t i;
    int32_t g0 = s_fmg_cur, tgt = s_fmg_tgt;
    int32_t step = (tgt - g0) / (int32_t)FM_QUANTUM_FRAMES;   /* |tgt - g0| < 2^28: no overflow */
    if (g0 == AOUT_FMG_UNITY && tgt == AOUT_FMG_UNITY) return;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        int32_t g = (i + 1u == FM_QUANTUM_FRAMES) ? tgt : g0 + step * (int32_t)(i + 1u);
        /* +24 dB = 15.849 (< 2^28 in Q24). The input is first held to +-EQ_SAT (2^27 - 1), so the product shifted by 24
           is below 2^27 x 15.85 = 2.127e9 < 2^31 (int32 never wraps); then the result is clamped to EQ_SAT again. */
        int32_t xl = bus->mix_l[i], xr = bus->mix_r[i];
        int32_t l, r;
        xl = xl > EQ_SAT ? EQ_SAT : xl < -EQ_SAT ? -EQ_SAT : xl;
        xr = xr > EQ_SAT ? EQ_SAT : xr < -EQ_SAT ? -EQ_SAT : xr;
        l = Q_DSP_MUL_Q24(xl, g);
        r = Q_DSP_MUL_Q24(xr, g);
        bus->mix_l[i] = l > EQ_SAT ? EQ_SAT : l < -EQ_SAT ? -EQ_SAT : l;
        bus->mix_r[i] = r > EQ_SAT ? EQ_SAT : r < -EQ_SAT ? -EQ_SAT : r;
    }
    s_fmg_cur = tgt;
}

static FMX_RAMCODE int32_t sat_q23(int32_t v)
{
    if (v > 8388607) return 8388607;
    if (v < -8388608) return -8388608;
    return v;
}

/* ctx: AUDIO. SET_AUDIO_USB_MIX (TEMPORARY): takes effect at the next block. */
FMX_RAMCODE void aout_set_usb_mix(uint8_t on)
{
    s_usb_mix = on ? 1u : 0u;
}

/* ctx: AUDIO. SET_AUDIO_USB_TAP (B25, R102): 0 = before the equalizer (default), 1 = after the equalizer and the
   volume knob, 2 = also with the speaker correction curve; takes effect at the next block. Above 2: the default. */
FMX_RAMCODE void aout_set_usb_tap(uint8_t after_eq)
{
    s_usb_tap = (after_eq <= 2u) ? after_eq : 0u;
}

/* ctx: AUDIO. The position actually used: 2 only while the correction is active, else 1 (R102 fallback). */
static FMX_RAMCODE uint8_t usb_tap_now(void)
{
    uint8_t t = s_usb_tap;
    if (t == 2u && !spk_corr_active()) t = 1u;
    return t;
}

/* ctx: AUDIO. The copy's source for this quantum: the FM mix as it is now (after step 5b, before the computer's sound
   joins and before the EQ), into s_cp_l / s_cp_r (Q24). */
static FMX_RAMCODE void copy_pre(const mix_bus_t *bus)
{
    uint32_t i;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        s_cp_l[i] = bus->mix_l[i];
        s_cp_r[i] = bus->mix_r[i];
    }
}

/* ctx: AUDIO. Step 5b' (SET_AUDIO_USB_MIX on): the computer's sound joins the bus before the EQ. io: this quantum's
   computer frames (Q23 pairs), read only. The sum is clamped to the EQ's input range (EQ_SAT). */
static FMX_RAMCODE void usb_join(mix_bus_t *bus, const int32_t *io)
{
    uint32_t i;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        int32_t l = bus->mix_l[i] + io[2u * i] * 2;       /* Q23 -> Q24; |io| <= 2^23 */
        int32_t r = bus->mix_r[i] + io[2u * i + 1u] * 2;
        bus->mix_l[i] = l > EQ_SAT ? EQ_SAT : l < -EQ_SAT ? -EQ_SAT : l;
        bus->mix_r[i] = r > EQ_SAT ? EQ_SAT : r < -EQ_SAT ? -EQ_SAT : r;
    }
}

/* ctx: AUDIO. VOLUME CEILING on the USB copy's own source s_cp_l / s_cp_r (N40; project decision of 3 Dec): the rules of item 2 with the copy's own state, so the
   copy and the FM-1's output never disturb each other. Colour flags and level meter stay the output's. */
static FMX_RAMCODE void copy_ceiling(void)
{
    aout_vceil_copy(s_cp_l, s_cp_r, FM_QUANTUM_FRAMES);   /* SATURATE */
    step_limiter_copy(s_cp_l, s_cp_r, FM_QUANTUM_FRAMES); /* LIMIT */
}

/* ctx: AUDIO. Output stage (step 5d), items 1..8 of section 1.4 in order. pre: 0 = the USB copy's source is the
   item-2 signal; 1 = it is s_cp_l / s_cp_r (copy_pre, maybe EQ'd by step_eq_copy), which gets items 1 and 2 too
   (item 2 by copy_ceiling).
   tap: the position used (usb_tap_now: 0 no knob on the copy; 1 the full knob gain; 2 the speaker's knob gain, then
   the correction curve). usb_out may be NULL. */
static FMX_RAMCODE void master_stage(mix_bus_t *bus, uint8_t pre, uint8_t tap, int32_t *usb_out, int32_t *dst)
{
    uint32_t i;
    int32_t knob = aout_knob_gain, knob_full = aout_knob_gain_full;
    /* the knob ramp (s_kg_*): frames 0..kn-1 of this quantum are on the ramp, from frame kn on the gains are the targets */
    uint32_t kpos = s_kg_pos;
    uint32_t kn = (kpos >= AUDIO_BLOCK_FRAMES) ? 0u
                : (AUDIO_BLOCK_FRAMES - kpos - 1u < FM_QUANTUM_FRAMES) ? AUDIO_BLOCK_FRAMES - kpos - 1u : FM_QUANTUM_FRAMES;
    int32_t kstep  = (knob - s_kg_from) / (int32_t)AUDIO_BLOCK_FRAMES;
    int32_t kfstep = (knob_full - s_kgf_from) / (int32_t)AUDIO_BLOCK_FRAMES;
    uint8_t limiting, vcf;
    int32_t g0 = (int32_t)s_sysex_cur;
    int32_t dg = (int32_t)s_sysex_tgt - g0;               /* -32768 .. 32768 */
    s_kg_pos = (kpos >= AUDIO_BLOCK_FRAMES) ? kpos : kpos + FM_QUANTUM_FRAMES;

    /* 2 Dec 2026 (speed-up, lossless): at a steady unity master volume (the default) item 1 multiplies by
       exactly 1 (methods 1 and 3: x 2^15 shifted right 15 is x for every int32 x), so it is skipped.
       Method 2 (float) rounds |x| > 2^24 and keeps the loop. */
#if FMX_DSP_MUL_METHOD != 2
    if (!(dg == 0 && g0 == (int32_t)AOUT_SYSEX_UNITY))
#endif
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        /* 1. SysEx master volume, Q15, linear ramp reaching the target on the last sample.
              dg * (i+1) fits: 32768 * 64 = 2^21. */
        int32_t g = g0 + (dg * (int32_t)(i + 1u)) / (int32_t)FM_QUANTUM_FRAMES;
        /* 2 Dec 2026, second pass (lossless): g lies between g0 and the target, both 0..2^15 (aout_set_sysex_gain
           clamps; the division truncates towards zero), so Q_DSP_MUL_Q15U is the same value (qmath.h) */
        bus->mix_l[i] = Q_DSP_MUL_Q15U(bus->mix_l[i], g);
        bus->mix_r[i] = Q_DSP_MUL_Q15U(bus->mix_r[i], g);
        if (pre) {
            s_cp_l[i] = Q_DSP_MUL_Q15U(s_cp_l[i], g);
            s_cp_r[i] = Q_DSP_MUL_Q15U(s_cp_r[i], g);
        }
    }
    s_sysex_cur = s_sysex_tgt;

    /* 2'. the copy's own VOLUME CEILING, only for a source that does not pass item 2 below (never both) */
    if (g_fmx_meter_on && usb_out && pre) fmx_meter_tap(s_cp_l, s_cp_r, FM_QUANTUM_FRAMES);   /* local change: reads only */
    if (usb_out && pre) copy_ceiling();

#ifdef FMX_PC_SKIP_SPEAKER_PATH                           /* PC package only (port/fmx_port.h); never defined for the FM-1 */
    if (usb_out && tap == 0u) {                           /* copy before the EQ: only item 3 below is still needed; */
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {         /* the speaker output (items 2, 6, 7, 8) is thrown away */
            usb_out[2u * i]      = sat_q23(q_half_floor(s_cp_l[i]));   /* = q_split_mul_shr(x, 1, 1u), qmath.h */
            usb_out[2u * i + 1u] = sat_q23(q_half_floor(s_cp_r[i]));
        }
        return;
    }
#endif

    /* 2. VOLUME CEILING (R190/R192), stage A: the flat boundary at full level, both channels (headphones and the USB
          copy). LIMIT = the master limiter (section 11; bypassed by its FX parameter in the other modes), SATURATE =
          the saturator (aout_vceil.c). */
    vcf = aout_vceil_flat(bus->mix_l, bus->mix_r, FM_QUANTUM_FRAMES);
    if (vcf & VC_FLAG_MOVED) { step_limiter_ceil(); vcf &= VC_FLAG_C2; }   /* CEILING OFFSET moved the flat limit (T11) */
    step_limiter(bus->mix_l, bus->mix_r, FM_QUANTUM_FRAMES);
    limiting = step_limiting();                           /* for the level meter only (E1); changes nothing */
    /* 2b. stage B, speaker only: the amplifier ceiling on the speaker channel (left), before the knob and the
           correction, so the loudest sound after them is the viewer's yellow line. The USB copy must keep the flat
           boundary: if it would tap this signal (pre 0, tap 1 or 2), it is taken from here first (copy_pre). */
    if (spk_on_speaker()) {
        if (usb_out && !pre && tap != 0u) { copy_pre(bus); pre = 1u; }
        vcf = (uint8_t)(vcf | aout_vceil_spk(bus->mix_l, FM_QUANTUM_FRAMES));
    }

    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        int32_t l = bus->mix_l[i];
        int32_t r = bus->mix_r[i];
        int32_t ul = pre ? s_cp_l[i] : l;                 /* the USB copy's source */
        if (i < kn) {                                     /* on the knob ramp: frame kpos + i + 1 of AUDIO_BLOCK_FRAMES */
            knob      = s_kg_from  + kstep  * (int32_t)(kpos + i + 1u);
            knob_full = s_kgf_from + kfstep * (int32_t)(kpos + i + 1u);
        } else if (i == kn) {
            knob = aout_knob_gain; knob_full = aout_knob_gain_full;
        }
        int32_t ur = pre ? s_cp_r[i] : r;
        /* 3. USB copy before the equalizer (SET_AUDIO_USB_TAP = 0, default; source s_cp): no knob. Q24 -> Q23 */
        if (usb_out && tap == 0u) {
            usb_out[2u * i]      = sat_q23(q_half_floor(ul));   /* = q_split_mul_shr(x, 1, 1u) (2 Dec, lossless) */
            usb_out[2u * i + 1u] = sat_q23(q_half_floor(ur));
        }
        /* 5. USB copy after the equalizer and the knob (= 1): the item-2 signal (or the EQ'd s_cp) x the full knob
              gain, without incoming audio. Q24 x Q24 >> 25 = Q23. */
        if (usb_out && tap == 1u) {
            usb_out[2u * i]      = sat_q23(q_split_mul_shr(ul, knob_full, 25u));
            usb_out[2u * i + 1u] = sat_q23(q_split_mul_shr(ur, knob_full, 25u));
        }
        /* 5'. (= 2, R102) the same source x the speaker's knob gain (item 6), kept unsaturated (Q23, |v| <= 2^30)
               in s_cp for the correction curve below; ul/ur were read from this index above. */
        if (usb_out && tap == 2u) {
            s_cp_l[i] = q_split_mul_shr(ul, knob, 25u);
            s_cp_r[i] = q_split_mul_shr(ur, knob, 25u);
        }
        /* 4. incoming USB audio: with SET_AUDIO_USB_MIX on it joined before the EQ (usb_join), not here; Bluetooth
              audio in: none.
           6. volume knob gain, speaker path: Q24 x Q24 >> 25 = Q23. |result| <= 2^30. */
        bus->mix_l[i] = q_split_mul_shr(l, knob, 25u);
        bus->mix_r[i] = q_split_mul_shr(r, knob, 25u);
    }

    /* 5''. (= 2, R102) the copy's correction curve only (no bass stages, no ceiling), then saturate into usb_out */
    if (usb_out && tap == 2u) {
        step_spk_copy(s_cp_l, s_cp_r, FM_QUANTUM_FRAMES);
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            usb_out[2u * i]      = sat_q23(s_cp_l[i]);
            usb_out[2u * i + 1u] = sat_q23(s_cp_r[i]);
        }
    }

    /* 7. speaker correction and bass stages (section 12: spk_process(), real), every quantum */
    step_spk_process(bus->mix_l, bus->mix_r, FM_QUANTUM_FRAMES);
    if (spk_blim_active()) limiting = (uint8_t)(limiting | AOUT_METER_LIM_BASS);   /* the meter's BASS mark (R114); reads only */

    /* 8. saturate to Q23 and write the (left, right) pairs */
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        dst[2u * i]      = sat_q23(bus->mix_l[i]);
        dst[2u * i + 1u] = sat_q23(bus->mix_r[i]);
    }
    /* Colour3 (R188 item 4; T12, 24 Dec): SPEAKER LIMITER met sound over its level (spk_lim_over), or a final speaker
       sample is above the amplifier ceiling. Above, not at: VOLUME CEILING holds loud sound exactly there.
       Colour2 is delayed by the speaker stages' delay (SPK_BLIM_DELAY, about 4 quanta) so it lines up with the picture. Reads only. */
    if (spk_on_speaker()) {
        s_vc_hist = (uint8_t)((s_vc_hist << 1) | (vcf & VC_FLAG_C2));
        vcf = (uint8_t)((s_vc_hist >> (SPK_BLIM_DELAY / FM_QUANTUM_FRAMES)) & VC_FLAG_C2);
        if (spk_lim_over()) vcf |= VC_FLAG_C3;
        else for (i = 0; i < FM_QUANTUM_FRAMES; i++)
            if (dst[2u * i] > SPK_CLIP_PT || dst[2u * i] < -SPK_CLIP_PT) { vcf |= VC_FLAG_C3; break; }
    }
    aout_vceil_flag_tap(vcf);
    if (spk_on_speaker()) aout_scope_tap_spk(dst, FM_QUANTUM_FRAMES);   /* top = the amplifier ceiling (R190) */
    else aout_scope_tap(dst, FM_QUANTUM_FRAMES);          /* a copy for the Home wave picture; changes nothing */
    aout_meter_tap(dst, FM_QUANTUM_FRAMES, limiting);     /* the level meter (E1), final output; reads only */
}

/* ctx: AUDIO. The public form (tests): the copy from the item-2 signal, at the current SET_AUDIO_USB_TAP. */
FMX_RAMCODE void aout_master_stage(mix_bus_t *bus, int32_t *usb_out, int32_t *dst)
{
    master_stage(bus, 0u, usb_tap_now(), usb_out, dst);
}

/* ctx: AUDIO. Every block builds the USB copy (the FM-1's own sound, items 3/5) in s_usb_io and hands it to the
   platform at the end (hal_usb_audio_copy, patch 0001), which records it instead of the render, so the speaker
   stages (item 7) never reach the computer. SET_AUDIO_USB_MIX on: the block first takes the computer's sound
   (hal_usb_audio_take) and it joins each quantum before the EQ.
   No echo (the copy never holds the computer's own sound), in all four cases:
     USB_MIX off: the platform adds the computer's sound only after this render and after recording our copy;
     on, before the equalizer: the source is copied (copy_pre) before usb_join adds the computer's sound;
     on, after the equalizer: the same pre-join source gets its own EQ pass (step_eq_copy, the same filters with their
         own state) instead of tapping the bus, which holds the computer's sound from usb_join on;
     with the speaker correction (= 2): that same pre-join, own-EQ source, then its own correction pass (step_spk_copy,
         own state); the bus's correction (which does carry the computer's sound) never feeds the copy.
   USB IN PATH is read once, at the start of the block (a change takes effect at the next block); the copy position
   (and whether the correction is active, for = 2) once, right after this block's commands (ctlq_apply).
   The only entry point of the AUDIO context: the fixed step order of section 1.4. */
FMX_RAMCODE void aout_render_block(int32_t *dst)
{
    uint32_t q;
    uint8_t mix = s_usb_mix, tap, pre;
    if (mix)                                              /* once a block = once a render (n = 128 on fm1-base) */
        (void)hal_usb_audio_take(s_usb_io, AUDIO_BLOCK_FRAMES);   /* 0: s_usb_io is silence, joins as nothing */
    step_tele_block_begin();                              /* 1 */
    ctlq_apply();                                         /* 2 */
    tap = usb_tap_now();                                  /* after the commands: the correction's state is this block's */
    pre = (uint8_t)(mix || tap == 0u);                    /* the copy's source is s_cp, not the item-2 signal */
    if (pre && !s_cp_own) { aout_vceil_copy_reset(); step_limiter_copy_reset(); }   /* no old sound or gain in its ceiling */
    s_cp_own = pre;
    step_part_block_tick();                               /* 2: program-change time-out (6.7) */
    step_evq_drain();                                    /* 3 */
    FMX_PROBE(DRAIN);                                     /* (PC package timing marks; nothing on the FM-1) */
    step_gov_block_plan();                                /* 4 */
    spk_defer(step_shed_happened());                      /* 12.7 row 13: shedding this block holds the speaker ceiling */
    step_vpool_block_begin();                             /* 9.5: q_index = 0, render-time sums */
    FMX_PROBE(PLAN);
    for (q = 0; q < AUDIO_BLOCK_FRAMES / FM_QUANTUM_FRAMES; q++) {   /* 5 */
        step_vpool_render_quantum(&g_bus);                /* 5a */
        FMX_PROBE(VOICES);
        step_fx_process(&g_bus);                          /* 5b */
        FMX_PROBE(EFFECTS);
        {
            int32_t *qio = s_usb_io + 2u * FM_QUANTUM_FRAMES * q;
            aout_fmg_tap(g_bus.mix_l, g_bus.mix_r, FM_QUANTUM_FRAMES);   /* the synth's peak for the one-press fix; reads only */
            fm_gain(&g_bus);                              /* 5b'': FM GAIN, the synth's sound only (R117 option A) */
            if (pre) copy_pre(&g_bus);                    /* the copy's source, before the computer's sound joins */
            if (mix) usb_join(&g_bus, qio);               /* 5b': the computer's sound joins (SET_AUDIO_USB_MIX) */
            step_eq_process(g_bus.mix_l, g_bus.mix_r, FM_QUANTUM_FRAMES);  /* 5c */
            if (mix && tap) step_eq_copy(s_cp_l, s_cp_r, FM_QUANTUM_FRAMES);  /* 5c': the copy's own EQ pass */
            master_stage(&g_bus, pre, tap, qio, dst + 2u * FM_QUANTUM_FRAMES * q);  /* 5d, the USB copy into qio */
        }
        FMX_PROBE(OUT);
    }
    hal_usb_audio_copy(s_usb_io);                         /* the platform records this, not the render (no echo) */
    step_tele_block_end();                                /* 6 */
}
