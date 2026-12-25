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
/* fx.c - the effects framework (blueprint 11.2, 11.4, 11.4.9, 11.5; WP-11-2). Own code.
 *
 * Order in fx_process() (11.2 step 5b): line clearing, 1 insert chain (distortion, filter, phaser,
 * chorus) on ins_l/ins_r then mix += ins, 2 delay return, 3 reverb return, 4 DC blocker.
 * Every effect body is a pass-through stub here (WP-11-3...11-8 fill them); only the framework
 * is real: parameter table with clamping, one-quantum cross-fade on switching, memory clear on
 * switch-on, sleep logic, tail reset, the 96-byte performance block.
 *
 * Cross-fade: an insert effect has a wet gain g (Q15), 0 = off, 32768 = on. Output =
 * in + (wet - in) * g, with g moving linearly to its target over the 64 samples of one quantum.
 * Steady on: output = wet. Steady off: the effect is not called.
 * Delay and reverb returns use the same ramp on their return gain. Switching on, and
 * fx_reset_tails(), clear the delay and reverb lines FX_CLEAR_WORDS_PER_QUANTUM words per
 * quantum while that return stays muted.
 * Sleep (11.4.9): inserts when their bus is silent (below 2^8) and no tail sounds; delay when
 * its send is silent and its own level tracker is low (then its line is emptied once); reverb when its send was
 * silent for 16 quanta and its tracker is low. A sleeping effect is not called.
 * Audio-path code: FMX_RAMCODE (rule R8). No 64-bit types (rule R7). */
#include "fx.h"
#include "fx_eff.h"
#include "../core/qmath.h"
#ifndef FMX_PROBE
#define FMX_PROBE(stage) ((void)0)               /* the PC package's per-stage timing (port/fmx_port.h); none on the FM-1 */
#endif

#define Q FM_QUANTUM_FRAMES                     /* 64u (32u at 22,050 Hz) */
#define G_ONE 32768                              /* gain 1.0, Q15 */
#define SILENT 256                               /* 2^8 */
#define SIL_ASLEEP 0xFFFFFFu                     /* silence counter: long enough for any tail */
enum { INS_N = 4, SND_DLY = 0, SND_REV = 1 };

/* parameter table, 11.5 (minimum is 0 everywhere) */
/* PN, PMAX and CLR_LEN are read by RAM code: FMX_RAMDATA keeps the audio path off the flash */
static FMX_RAMDATA const uint8_t PN[FX_COUNT] = { 4, 4, 5, 4, 6, 5, 1, 1 };
static FMX_RAMDATA const uint8_t PMAX[FX_COUNT][FX_PARAMS_MAX] = {
    { 1, 127, 127, 127, 0, 0, 0, 0 },     /* DIST: on, drive, tone, level */
    { 1, 2, 127, 127, 0, 0, 0, 0 },       /* FILTER: on, type, cutoff, resonance */
    { 1, 127, 127, 127, 127, 0, 0, 0 },   /* PHASER: on, rate, depth, feedback, mix */
    { 1, 127, 127, 127, 0, 0, 0, 0 },     /* CHORUS: on, rate, depth, mix */
    { 1, 127, 127, 127, 127, 1, 0, 0 },   /* DELAY: on, time, feedback, return, damp, sync (reserved) */
    { 1, 127, 127, 127, 1, 0, 0, 0 },     /* REVERB: on, time, return, damp, type */
    { 1, 0, 0, 0, 0, 0, 0, 0 },           /* LIMITER: bypass (test builds) */
    { 1, 0, 0, 0, 0, 0, 0, 0 }            /* MASTER: DC blocker */
};
static const uint8_t PDEF[FX_COUNT][FX_PARAMS_MAX] = {
    { 0, 40, 100, 100, 0, 0, 0, 0 },
    { 0, 0, 127, 0, 0, 0, 0, 0 },
    { 0, 40, 80, 60, 64, 0, 0, 0 },
    { 0, 50, 60, 64, 0, 0, 0, 0 },
    { 0, 20, 50, 100, 64, 0, 0, 0 },      /* delay and reverb start off since R249 (24 Dec 2026), as set_tab_fx.inc */
    { 0, 64, 100, 64, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 1, 0, 0, 0, 0, 0, 0, 0 }
};

static FMX_RAMDATA const uint32_t CLR_LEN[2] = { FX_DLY_LEN, FX_REV_WORDS };
static int32_t  s_par[FX_COUNT][FX_PARAMS_MAX];
static int32_t  s_ins_g[INS_N];                  /* insert wet gain, Q15 */
static uint8_t  s_ins_req[INS_N];                /* on-state seen at the last quantum */
static int32_t  s_snd_g[2];                      /* send return gain, Q15 */
static uint8_t  s_snd_req[2];
static uint8_t  s_clr_pend[2];                   /* line clearing in progress */
static uint32_t s_clr_pos[2];
static uint32_t s_sil[2];                        /* quanta of silent send input */
static uint8_t  s_dc_req;
static uint8_t  s_bypass;                        /* R112 EFFECTS BYPASS: 1 = the six effects count as off; s_par untouched */
static uint32_t s_calls[FX_COUNT];
static uint32_t s_cleared_last;
static uint8_t  s_force[FX_COUNT];
#ifdef FMX_REVERB1
static uint8_t  s_rv_type;                       /* reverb type now running (0 stock, 1 improved, WP-11-12); only in -DFMX_REVERB1 builds */
#endif
static int32_t  s_wl[FMX_QMAX], s_wr[FMX_QMAX];               /* scratch: wet / return */

/* ---- stubs: the real effects replace these ---- */
/* All effects are real: distortion (fx_dist.c), filter (fx_filter.c), phaser (fx_phaser.c), chorus, delay, reverb (fx_eff.c). */
static FMX_RAMCODE void ins_clear(uint8_t e) /* ctx: AUDIO */
{
    if (e == FX_DIST) fx_dist_clear();
    else if (e == FX_FILTER) fx_filter_clear();
    else if (e == FX_PHASER) fx_phaser_clear();
    else if (e == FX_CHORUS) fx_chorus_clear();
}
static FMX_RAMCODE void ins_run(uint8_t e, int32_t *l, int32_t *r) /* ctx: AUDIO */
{
    if (e == FX_DIST) fx_dist_run(l, r);
    else if (e == FX_FILTER) fx_filter_run(l, r);
    else if (e == FX_PHASER) fx_phaser_run(l, r);
    else if (e == FX_CHORUS) fx_chorus_run(l, r);
}
static FMX_RAMCODE int  tail_low(uint8_t e) /* ctx: AUDIO. 1 = nothing sounds any more */
{
    if (s_force[e]) return 0;
    if (e == FX_DIST) return fx_dist_tail_low();
    if (e == FX_FILTER) return fx_filter_tail_low();
    if (e == FX_PHASER) return fx_phaser_tail_low();
    if (e == FX_CHORUS) return fx_chorus_tail_low();
    if (e == FX_DELAY) return fx_delay_tail_low();
#ifdef FMX_REVERB1
    if (e == FX_REVERB && s_rv_type) return fx_reverb1_tail_low();
#endif
    if (e == FX_REVERB) return fx_reverb_tail_low();
    return 1;
}
static FMX_RAMCODE void snd_clear(uint8_t s, uint32_t pos, uint32_t n) /* ctx: AUDIO */
{
    if (s == SND_DLY) { fx_delay_clear(pos, n); return; }
#ifdef FMX_REVERB1
    if (s_rv_type) { fx_reverb1_clear(pos, n); return; }
#endif
    fx_reverb_clear(pos, n);
}
static FMX_RAMCODE uint32_t snd_len(uint8_t s) /* ctx: AUDIO. words to clear for send s */
{
#ifdef FMX_REVERB1
    if (s == SND_REV && s_rv_type) return FX_REV1_WORDS;
#endif
    return CLR_LEN[s];
}
static FMX_RAMCODE void snd_run(uint8_t s, const int32_t *in, int32_t *rl, int32_t *rr) /* ctx: AUDIO. returns left/right */
{
    uint32_t i;
    if (s == SND_DLY) {
        fx_delay_run(in, rl);
        for (i = 0; i < Q; i++) rr[i] = rl[i];
    } else {
#ifdef FMX_REVERB1
        if (s_rv_type) { fx_reverb1_run(in, rl, rr); return; }
#endif
        fx_reverb_run(in, rl, rr);
    }
}

static FMX_RAMCODE int silent_bus(const int32_t *a, const int32_t *b) /* ctx: AUDIO */
{
    uint32_t i;
    for (i = 0; i < Q; i++) {
        int32_t x = a[i], y = b ? b[i] : 0;
        if (x >= SILENT || x <= -SILENT || y >= SILENT || y <= -SILENT) return 0;
    }
    return 1;
}

static void load_defaults(void) /* ctx: INIT */
{
    uint32_t f, p;
    for (f = 0; f < FX_COUNT; f++)
        for (p = 0; p < FX_PARAMS_MAX; p++) s_par[f][p] = PDEF[f][p];
}

/* ctx: INIT */
int fx_init(void)
{
    uint32_t i;
    load_defaults();
    for (i = 0; i < INS_N; i++) { s_ins_g[i] = 0; s_ins_req[i] = 0; }
    /* flash code calls RAM code through FMX_FAR; the pool is zeroed at boot, these set the state words (a host test
       re-run clears the lines too: full clears below) */
    FMX_FAR(fx_chorus_clear)();
    FMX_FAR(fx_delay_clear)(0, FX_DLY_LEN);
    FMX_FAR(fx_reverb_clear)(0, FX_REV_WORDS);
#ifdef FMX_REVERB1
    s_rv_type = 0;
    FMX_FAR(fx_reverb1_clear)(0, FX_REV1_WORDS);
#endif
    for (i = 0; i < 2; i++) {
        s_snd_g[i] = 0; s_snd_req[i] = (uint8_t)s_par[FX_DELAY + i][0];
        s_clr_pend[i] = 0; s_clr_pos[i] = 0; s_sil[i] = SIL_ASLEEP;   /* lines empty: asleep until sound arrives */
    }
    s_dc_req = (uint8_t)s_par[FX_MASTER][0];
    fx_master_init();
    for (i = 0; i < FX_COUNT; i++) { s_calls[i] = 0; s_force[i] = 0; }
    s_cleared_last = 0;
    return 0;
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_set_param(uint8_t fx, uint8_t param, int32_t value)   /* RAM code: set_wire_ctl (every effect row but the limiter) calls it */
{
    if (fx >= FX_COUNT || param >= PN[fx]) return;
    if (value < 0) value = 0;
    if (value > (int32_t)PMAX[fx][param]) value = (int32_t)PMAX[fx][param];
    s_par[fx][param] = value;
}

/* ctx: ANY */
FMX_RAMCODE int32_t fx_get_param(uint8_t fx, uint8_t param)
{
    if (fx >= FX_COUNT || param >= PN[fx]) return 0;
    return s_par[fx][param];
}

/* ctx: AUDIO. Mutes both returns at once; the lines clear over the next quanta. */
void fx_reset_tails(void)
{
    uint32_t s;
    for (s = 0; s < 2; s++) { s_snd_g[s] = 0; s_clr_pend[s] = 1; s_clr_pos[s] = 0; }
}

/* ctx: MAIN. Layout (96 bytes): byte 0 = format 1 (so a saved block is never all zero),
   1..7 = 0, then 8 bytes per effect from byte 8 (effect f, parameter p at 8 + 8 f + p),
   bytes 72..95 = 0. Every value fits one byte (0..127). */
void fx_perf_save(uint8_t out[96])
{
    uint32_t i, f, p;
    for (i = 0; i < FX_PERF_BYTES; i++) out[i] = 0;
    out[0] = 1;
    for (f = 0; f < FX_COUNT; f++)
        for (p = 0; p < PN[f]; p++) out[8 + 8 * f + p] = (uint8_t)s_par[f][p];
}

/* fx_perf_load() is in fx_perf.c: it goes through the settings service (set_put). */

/* ctx: ANY */
uint32_t fx_calls(uint8_t fx) { return fx < FX_COUNT ? s_calls[fx] : 0; }
/* ctx: ANY */
uint32_t fx_cleared_last(void) { return s_cleared_last; }
/* ctx: ANY */
void fx_test_force_tail(uint8_t fx, uint8_t on) { if (fx < FX_COUNT) s_force[fx] = on ? 1u : 0u; }

/* gain at sample i of a ramp from cur to tgt (Q15) */
static FMX_RAMCODE int32_t ramp_g(int32_t cur, int32_t tgt, uint32_t i) /* ctx: AUDIO */
{
    return cur + ((tgt - cur) * (int32_t)(i + 1u)) / (int32_t)FM_QUANTUM_FRAMES;
}

/* ctx: AUDIO. An effect's on-switch as the chain uses it: off while EFFECTS BYPASS is on (R112), so a bypass fades
   the effects out and back in through the normal on/off cross-fade, and memories are cleared on the way back. */
FMX_RAMCODE void fx_set_bypass(uint8_t on) { s_bypass = on ? 1u : 0u; } /* ctx: AUDIO */
static FMX_RAMCODE int32_t fx_on(uint8_t fx) { return s_bypass ? 0 : s_par[fx][0]; } /* ctx: AUDIO */

static FMX_RAMCODE void insert_stage(uint8_t e, int32_t *l, int32_t *r) /* ctx: AUDIO */
{
    int32_t on = fx_on(e), cur = s_ins_g[e], tgt = on ? G_ONE : 0;
    uint32_t i;
    if (on && !s_ins_req[e]) ins_clear(e);                   /* switched on: memory cleared */
    s_ins_req[e] = (uint8_t)on;
    if (cur == 0 && tgt == 0) return;                        /* off: not called */
    if (cur == G_ONE && tgt == G_ONE && silent_bus(l, r) && tail_low(e)) return;   /* asleep */
    for (i = 0; i < Q; i++) { s_wl[i] = l[i]; s_wr[i] = r[i]; }
    ins_run(e, s_wl, s_wr);
    s_calls[e]++;
    if (cur == tgt) {                                        /* steady on */
        for (i = 0; i < Q; i++) { l[i] = s_wl[i]; r[i] = s_wr[i]; }
    } else {
        for (i = 0; i < Q; i++) {
            int32_t g = ramp_g(cur, tgt, i) << 15;
            l[i] += Q_DSP_MUL_Q30(s_wl[i] - l[i], g);
            r[i] += Q_DSP_MUL_Q30(s_wr[i] - r[i], g);
        }
    }
    s_ins_g[e] = tgt;
}

static FMX_RAMCODE void send_stage(uint8_t s, const int32_t *in, int32_t *ml, int32_t *mr) /* ctx: AUDIO */
{
    uint8_t fx = (uint8_t)(FX_DELAY + s);
    int32_t cur, tgt;
    uint32_t i;
    int quiet, asleep;
    int32_t on = fx_on(fx);
#ifdef FMX_REVERB1
    if (s == SND_REV && (uint8_t)s_par[FX_REVERB][4] != s_rv_type) {   /* type switched: mute, clear the new line, then return */
        s_rv_type = (uint8_t)s_par[FX_REVERB][4];
        s_clr_pend[s] = 1; s_clr_pos[s] = 0; s_snd_g[s] = 0;
    }
#endif
    if (on && !s_snd_req[s]) { s_clr_pend[s] = 1; s_clr_pos[s] = 0; s_snd_g[s] = 0; }
    s_snd_req[s] = (uint8_t)on;
    cur = s_snd_g[s];
    tgt = (s_snd_req[s] && !s_clr_pend[s]) ? G_ONE : 0;
    if (cur == 0 && tgt == 0) return;                        /* off or clearing: not called, the bus not read. s_sil is not
                                                                kept meanwhile: clear_lines() sets it before the return opens */
    quiet = silent_bus(in, 0);
    if (quiet) { if (s_sil[s] < 0xFFFFFFu) s_sil[s]++; } else s_sil[s] = 0;
    /* delay: asleep only when its send is silent AND its own tail is below the threshold (never while an echo
       still sounds, however long the send has been silent); reverb: also 16 quanta of silent send */
    if (s == SND_DLY) asleep = quiet && s_sil[s] >= 1u && tail_low(fx);
    else              asleep = quiet && s_sil[s] >= 16u && tail_low(fx);
    if (asleep) {
        s_snd_g[s] = tgt;
        if (s == SND_DLY && s_sil[s] != SIL_ASLEEP && tgt != 0) {   /* first quantum asleep: empty the line (once) */
            s_clr_pend[s] = 1; s_clr_pos[s] = 0; s_sil[s] = SIL_ASLEEP;
        }
        return;
    }
    snd_run(s, in, s_wl, s_wr);
    s_calls[fx]++;
#if FMX_DSP_MUL_METHOD != 2
    /* 2 Dec 2026 (speed-up, lossless): under methods 1 and 3, Q_DSP_MUL_Q30(x, g << 15) is floor(x g / 2^15) =
       q_mul_q15_u(x, g) for g 0..G_ONE (cur and tgt are 0 or G_ONE, ramp_g stays between them), and at a steady
       G_ONE it is x itself, so the usual case (return on, steady) is a plain add. Method 2 keeps the loop below. */
    if (cur == G_ONE && tgt == G_ONE) {
        for (i = 0; i < Q; i++) { ml[i] += s_wl[i]; mr[i] += s_wr[i]; }
    } else {
        for (i = 0; i < Q; i++) {
            int32_t g = (cur == tgt) ? tgt : ramp_g(cur, tgt, i);
            ml[i] += q_mul_q15_u(s_wl[i], g);
            mr[i] += q_mul_q15_u(s_wr[i], g);
        }
    }
#else
    for (i = 0; i < Q; i++) {
        int32_t g = ((cur == tgt) ? tgt : ramp_g(cur, tgt, i)) << 15;
        ml[i] += Q_DSP_MUL_Q30(s_wl[i], g);
        mr[i] += Q_DSP_MUL_Q30(s_wr[i], g);
    }
#endif
    s_snd_g[s] = tgt;
}

static FMX_RAMCODE void clear_lines(void) /* ctx: AUDIO. at most FX_CLEAR_WORDS_PER_QUANTUM words in all */
{
    uint32_t budget = FX_CLEAR_WORDS_PER_QUANTUM, s;
    s_cleared_last = 0;
    for (s = 0; s < 2; s++) {
        uint32_t n, len;
        if (!s_clr_pend[s] || budget == 0) continue;
        len = snd_len((uint8_t)s);
        n = len - s_clr_pos[s];
        if (n > budget) n = budget;
        snd_clear((uint8_t)s, s_clr_pos[s], n);
        s_clr_pos[s] += n; budget -= n; s_cleared_last += n;
        if (s_clr_pos[s] >= len) { s_clr_pend[s] = 0; s_sil[s] = SIL_ASLEEP; }   /* empty line: asleep */
    }
}

/* ctx: AUDIO */
FMX_RAMCODE void fx_process(mix_bus_t *bus)
{
    uint32_t i;
    uint8_t e;
    clear_lines();
    for (e = 0; e < INS_N; e++) insert_stage(e, bus->ins_l, bus->ins_r);
    for (i = 0; i < Q; i++) { bus->mix_l[i] += bus->ins_l[i]; bus->mix_r[i] += bus->ins_r[i]; }
    FMX_PROBE(CHORUS);                           /* (PC package timing marks; nothing on the FM-1) */
    send_stage(SND_DLY, bus->send_dly, bus->mix_l, bus->mix_r);
    FMX_PROBE(DELAY);
    send_stage(SND_REV, bus->send_rev, bus->mix_l, bus->mix_r);
    /* For the next quantum's mixer: a send whose effect is off and faded out is not mixed. Switching on reads the bus
       one quantum later at the earliest (the line is cleared first), so the mixer has the bus ready in time. */
    bus->send_idle = ((s_snd_req[SND_REV] || s_snd_g[SND_REV] != 0) ? 0u : MIX_IDLE_REV) |
                     ((s_snd_req[SND_DLY] || s_snd_g[SND_DLY] != 0) ? 0u : MIX_IDLE_DLY);
    FMX_PROBE(REVERB);
    if (s_par[FX_MASTER][0]) {
        if (!s_dc_req) fx_dc_reset();
        fx_dc_block(bus->mix_l, bus->mix_r, Q);
    }
    s_dc_req = (uint8_t)s_par[FX_MASTER][0];
}
