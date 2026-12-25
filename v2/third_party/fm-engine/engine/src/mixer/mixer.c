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
/* mixer.c - the per-part mixer (blueprint section 11.3, WP-11-1). Own code.
 *
 * Each part has four combined gains (left, right, reverb send, delay send), unsigned Q15,
 * 0..46,341, each a current value and a target. The mixer_set_*() calls compute the
 * targets (32-bit integer arithmetic, truncating); mixer_add_part() moves a changed gain
 * to its target in 64 equal steps across the quantum: sample i (0..63) uses
 * cur + (tgt - cur) * (i + 1) / 64, kept exactly in Q21, so the last sample of the
 * quantum is at the target.
 *
 * Per-sample arithmetic (rule R7: no 64-bit multiply here):
 *   steady gain g <= 32768   Q_DSP_MUL_Q15(x, g)      (its argument limit, O-11-5)
 *   steady gain g >  32768   Q_DSP_MUL_Q30(x, g << 15)
 *   ramping gain (Q21 g21)   Q_DSP_MUL_Q30(x, g21 << 9)
 * all equal to floor(x * g / 2^15) (floor(x * g21 / 2^21) while ramping) with the exact
 * multiply methods 1 and 3. Shortcuts (section 11.3): gain 0 adds nothing, gain 32768 is a
 * plain add, equal steady left and right gains share one multiplication, a part whose
 * four gains are all 0 returns at once. Bus sums are plain 32-bit adds (Q24 headroom).
 * Code on the audio path: FMX_RAMCODE; tables FMX_RAMDATA (rule R8). */
#include "mixer.h"
#include "../core/qmath.h"

enum { G_L = 0, G_R = 1, G_REV = 2, G_DLY = 3, G_N = 4 };

typedef struct {
    int32_t  cur[G_N];   /* Q15, current combined gains */
    int32_t  tgt[G_N];   /* Q15, targets */
    uint16_t gain;       /* Q15 part gain, 0..32768 */
    uint8_t  pan;        /* 0..127 */
    uint8_t  send[2];    /* 0..127 */
    uint8_t  insert;     /* 1 = insert bus */
} mix_part_t;

static mix_part_t s_part[MIX_PARTS];
/* R112 test switch SOLO PART (PROVISIONAL name): 0 = off (safe), 1..16 = only that part reaches the buses. The
   other parts still render (voice counts and processor load stay as they are); their target gains are 0, so
   they fade out (and back in) over one quantum with the normal gain ramp instead of clicking. AUDIO only. */
static uint8_t s_solo;

FMX_RAMDATA const int32_t MIXER_PAN[128] = {
        0,   573,  1146,  1719,  2292,  2864,  3436,  4007,
     4578,  5148,  5717,  6285,  6853,  7419,  7984,  8548,
     9111,  9672, 10232, 10790, 11347, 11902, 12455, 13006,
    13555, 14102, 14647, 15189, 15730, 16268, 16803, 17336,
    17866, 18394, 18918, 19440, 19959, 20475, 20987, 21497,
    22003, 22506, 23005, 23501, 23993, 24481, 24966, 25447,
    25924, 26397, 26866, 27331, 27792, 28248, 28701, 29148,
    29592, 30031, 30465, 30894, 31319, 31739, 32154, 32768,
    32768, 33370, 33765, 34155, 34540, 34920, 35294, 35662,
    36026, 36383, 36736, 37082, 37423, 37758, 38088, 38411,
    38729, 39041, 39347, 39646, 39940, 40228, 40509, 40784,
    41053, 41316, 41572, 41823, 42066, 42303, 42534, 42758,
    42976, 43187, 43392, 43590, 43781, 43965, 44143, 44314,
    44478, 44636, 44787, 44930, 45067, 45197, 45320, 45436,
    45546, 45648, 45743, 45831, 45913, 45987, 46054, 46114,
    46167, 46213, 46252, 46284, 46309, 46327, 46337, 46341,
};

FMX_RAMDATA const int32_t MIXER_SEND[128] = {
        0,     2,     8,    18,    33,    51,    73,   100,
      130,   165,   203,   246,   293,   343,   398,   457,
      520,   587,   658,   733,   813,   896,   983,  1075,
     1170,  1270,  1373,  1481,  1593,  1709,  1828,  1952,
     2080,  2212,  2349,  2489,  2633,  2781,  2934,  3090,
     3251,  3415,  3584,  3756,  3933,  4114,  4299,  4488,
     4681,  4878,  5079,  5284,  5494,  5707,  5924,  6146,
     6371,  6601,  6834,  7072,  7314,  7560,  7810,  8064,
     8322,  8584,  8850,  9120,  9394,  9673,  9955, 10241,
    10532, 10827, 11125, 11428, 11735, 12045, 12360, 12679,
    13002, 13329, 13661, 13996, 14335, 14678, 15026, 15377,
    15733, 16092, 16456, 16824, 17196, 17571, 17951, 18335,
    18723, 19116, 19512, 19912, 20316, 20725, 21137, 21553,
    21974, 22399, 22827, 23260, 23697, 24138, 24583, 25032,
    25485, 25942, 26403, 26868, 27337, 27811, 28288, 28770,
    29255, 29745, 30239, 30736, 31238, 31744, 32254, 32768,
};

/* ---- per-sample loops --------------------------------------------------------------------- */

/* 2 Dec 2026 (speed-up, lossless): Q_DSP_MUL_Q15(x, g) for 0 <= g <= 2^15, any x, with two 32-bit
   multiplications instead of the split multiply's four (qmath.h q_mul_q15_u; method 2 keeps its float macro). */
#define mul_q15_lt1(x, g) Q_DSP_MUL_Q15U((x), (g))

/* dst += x * g, steady gain g (Q15, 1..46341). */
static FMX_RAMCODE void mix_add1(int32_t *dst, const int32_t *x, int32_t g) /* ctx: AUDIO */
{
    uint32_t i;
    if (g == (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) dst[i] += x[i];
    } else if (g < (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) dst[i] += mul_q15_lt1(x[i], g);
    } else {
        int32_t g30 = g << 15;
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) dst[i] += Q_DSP_MUL_Q30(x[i], g30);
    }
}

/* dl += x * g and dr += x * g with one multiplication per sample. */
static FMX_RAMCODE void mix_add2(int32_t *dl, int32_t *dr, const int32_t *x, int32_t g) /* ctx: AUDIO */
{
    uint32_t i;
    if (g == (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) { dl[i] += x[i]; dr[i] += x[i]; }
    } else if (g < (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t y = mul_q15_lt1(x[i], g);
            dl[i] += y; dr[i] += y;
        }
    } else {
        int32_t g30 = g << 15;
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t y = Q_DSP_MUL_Q30(x[i], g30);
            dl[i] += y; dr[i] += y;
        }
    }
}

/* 2 Dec 2026 (speed-up, lossless, second pass): one pass over x for the steady centre case plus its steady
   sends, instead of mix_add2 and one mix_add1 per send (x read once, one loop). 0 < gc <= unity, 0 < gs < unity (a send at
   exactly unity takes the old path). Every bus gets the same additions in the same part order as before (the
   buses and x are separate arrays), and each term is the same value: centre at unity x itself (the plain add),
   below unity the same mul_q15_lt1, under every multiply method. */
static FMX_RAMCODE void mix_fused1(int32_t *dl, int32_t *dr, int32_t *ds, const int32_t *x,
                                   int32_t gc, int32_t gs) /* ctx: AUDIO */
{
    uint32_t i;
    if (gc == (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t v = x[i];
            dl[i] += v; dr[i] += v; ds[i] += mul_q15_lt1(v, gs);
        }
    } else {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t v = x[i], y = mul_q15_lt1(v, gc);
            dl[i] += y; dr[i] += y; ds[i] += mul_q15_lt1(v, gs);
        }
    }
}

/* the same with both sends non-zero */
static FMX_RAMCODE void mix_fused2(mix_bus_t *bus, int32_t *dl, int32_t *dr, int32_t gc, int32_t gv,
                                   int32_t gd) /* ctx: AUDIO */
{
    uint32_t i;
    const int32_t *x = bus->part;
    int32_t *sv = bus->send_rev, *sd = bus->send_dly;
    if (gc == (int32_t)MIX_GAIN_UNITY) {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t v = x[i];
            dl[i] += v; dr[i] += v; sv[i] += mul_q15_lt1(v, gv); sd[i] += mul_q15_lt1(v, gd);
        }
    } else {
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            int32_t v = x[i], y = mul_q15_lt1(v, gc);
            dl[i] += y; dr[i] += y; sv[i] += mul_q15_lt1(v, gv); sd[i] += mul_q15_lt1(v, gd);
        }
    }
}

/* dst += x * gain for one combined gain; ramps it to its target and settles it. */
static FMX_RAMCODE void mix_channel(int32_t *dst, const int32_t *x, int32_t *cur, int32_t tgt) /* ctx: AUDIO */
{
    if (*cur == tgt) {
        if (tgt != 0) mix_add1(dst, x, tgt);
    } else {
#ifdef FMX_RUNTIME_RATE
        /* portable package, any quantum length q: the same ramp, floor((cur q + (tgt - cur)(i + 1)) 2^15 / q),
           equal to the shifts below when q is a power of two. Gains are >= 0, so gq >= 0; 32-bit only:
           gq <= 46,341 x 140, (gq % q) << 15 < 140 x 2^15 */
        int32_t d15 = tgt - *cur, q = (int32_t)FM_QUANTUM_FRAMES, gq = *cur * q;
        uint32_t i;
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            gq += d15;
            dst[i] += Q_DSP_MUL_Q30(x[i], ((gq / q) << 15) + ((gq % q) << 15) / q);
        }
        *cur = tgt;
        return;
#else
        int32_t g21 = *cur << FMX_QUANTUM_LOG2;   /* Q21 (Q20 at 22,050 Hz) */
        int32_t inc = tgt - *cur;          /* (tgt - cur) / 64 in Q21: one ramp increment */
        uint32_t i;
        for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
            g21 += inc;
            dst[i] += Q_DSP_MUL_Q30(x[i], g21 << (15 - FMX_QUANTUM_LOG2));
        }
        *cur = tgt;
#endif
    }
}

/* ---- targets --------------------------------------------------------------------------------- */

static FMX_RAMCODE void mix_targets(mix_part_t *p) /* ctx: AUDIO */
{
    uint32_t g = p->gain;                  /* <= 32768; products <= 32768 * 46341 < 2^31 */
    if (s_solo != 0u && (uint32_t)(p - s_part) + 1u != (uint32_t)s_solo) g = 0u;   /* R112 SOLO PART: muted */
    p->tgt[G_L]   = (int32_t)((g * (uint32_t)MIXER_PAN[127u - p->pan]) >> 15);
    p->tgt[G_R]   = (int32_t)((g * (uint32_t)MIXER_PAN[p->pan]) >> 15);
    p->tgt[G_REV] = (int32_t)((g * (uint32_t)MIXER_SEND[p->send[MIX_SEND_REV]]) >> 15);
    p->tgt[G_DLY] = (int32_t)((g * (uint32_t)MIXER_SEND[p->send[MIX_SEND_DLY]]) >> 15);
}

/* ---- public functions ------------------------------------------------------------------------ */

/* ctx: AUDIO. R112 SOLO PART: new targets for every part; mixer_add_part ramps to them. */
FMX_RAMCODE void mixer_set_solo(uint8_t n) /* ctx: AUDIO */
{
    uint32_t k;
    s_solo = (n <= (uint8_t)MIX_PARTS) ? n : 0u;
    for (k = 0; k < MIX_PARTS; k++) mix_targets(&s_part[k]);
}

/* ctx: INIT. Every part: full gain, centre, sends 0, insert switch on; no ramp pending. */
void mixer_init(void)
{
    uint32_t n, k;
    for (n = 0; n < MIX_PARTS; n++) {
        mix_part_t *p = &s_part[n];
        p->gain = (uint16_t)MIX_GAIN_UNITY;
        p->pan = 64u;
        p->send[0] = 0u; p->send[1] = 0u;
        p->insert = 1u;
        FMX_FAR(mix_targets)(p);
        for (k = 0; k < G_N; k++) p->cur[k] = p->tgt[k];
    }
}

/* ctx: AUDIO */
FMX_RAMCODE void mixer_begin(mix_bus_t *bus)
{
    uint32_t i;
    for (i = 0; i < FM_QUANTUM_FRAMES; i++) {
        bus->mix_l[i] = 0; bus->mix_r[i] = 0;
        bus->ins_l[i] = 0; bus->ins_r[i] = 0;
        bus->send_rev[i] = 0; bus->send_dly[i] = 0;
    }
}

/* ctx: AUDIO */
FMX_RAMCODE void mixer_add_part(mix_bus_t *bus, uint8_t part)
{
    mix_part_t *p;
    int32_t *dl, *dr;
    uint32_t idle;
    if (part >= MIX_PARTS) return;
    p = &s_part[part];                                  /* a part muted by SOLO PART has target gains 0 (mix_targets) */
    /* A send nobody reads (bus->send_idle) is not mixed, but its gain settles as if it had been: when the effect comes
       back, everything is as if the send had been mixed all along. */
    idle = bus->send_idle;
    if (idle & MIX_IDLE_REV) p->cur[G_REV] = p->tgt[G_REV];
    if (idle & MIX_IDLE_DLY) p->cur[G_DLY] = p->tgt[G_DLY];
    if ((p->cur[0] | p->cur[1] | p->cur[2] | p->cur[3] |
         p->tgt[0] | p->tgt[1] | p->tgt[2] | p->tgt[3]) == 0)
        return;                                         /* part gain 0: adds nothing */
    dl = p->insert ? bus->ins_l : bus->mix_l;
    dr = p->insert ? bus->ins_r : bus->mix_r;
    {   /* everything steady, centred, centre at most unity, sends below unity, at least one send: one fused pass */
        int32_t gc = p->tgt[G_L];
        int32_t gv = (idle & MIX_IDLE_REV) ? 0 : p->tgt[G_REV], gd = (idle & MIX_IDLE_DLY) ? 0 : p->tgt[G_DLY];
        if (p->cur[G_L] == gc && p->cur[G_R] == gc && p->tgt[G_R] == gc && p->cur[G_REV] == p->tgt[G_REV] &&
            p->cur[G_DLY] == p->tgt[G_DLY] && gc != 0 && gc <= (int32_t)MIX_GAIN_UNITY && gv < (int32_t)MIX_GAIN_UNITY &&
            gd < (int32_t)MIX_GAIN_UNITY && (gv | gd) != 0) {
            if (gv != 0 && gd != 0) mix_fused2(bus, dl, dr, gc, gv, gd);
            else if (gv != 0) mix_fused1(dl, dr, bus->send_rev, bus->part, gc, gv);
            else mix_fused1(dl, dr, bus->send_dly, bus->part, gc, gd);
            return;
        }
    }
    if (p->cur[G_L] == p->tgt[G_L] && p->cur[G_R] == p->tgt[G_R] && p->tgt[G_L] == p->tgt[G_R]) {
        if (p->tgt[G_L] != 0) mix_add2(dl, dr, bus->part, p->tgt[G_L]);
    } else {
        mix_channel(dl, bus->part, &p->cur[G_L], p->tgt[G_L]);
        mix_channel(dr, bus->part, &p->cur[G_R], p->tgt[G_R]);
    }
    if (!(idle & MIX_IDLE_REV)) mix_channel(bus->send_rev, bus->part, &p->cur[G_REV], p->tgt[G_REV]);
    if (!(idle & MIX_IDLE_DLY)) mix_channel(bus->send_dly, bus->part, &p->cur[G_DLY], p->tgt[G_DLY]);
}

/* ctx: AUDIO. Hybrid step 7 (stereo General MIDI drums, handover/hyb7.md): adds bus->part[] (one voice) with
   the part's pan moved by off (clamped to 0..127), at the part's target gains (no ramp; the part's own
   mixer_add_part() of the quantum does the ramp). Sends as the part. Used only for off-centre hybrid drum
   voices; a part with none never calls it, so its output is unchanged. */
FMX_RAMCODE void mixer_add_part_pan(mix_bus_t *bus, uint8_t part, int8_t off)
{
    mix_part_t *p;
    int32_t pan, gl, gr;
    if (part >= MIX_PARTS) return;
    if (s_solo != 0u && part + 1u != (uint32_t)s_solo) return;   /* R112 SOLO PART: these voices stop at once (no ramp here) */
    p = &s_part[part];
    if (p->gain == 0u) return;
    pan = (int32_t)p->pan + (int32_t)off;
    if (pan < 0) pan = 0;
    if (pan > 127) pan = 127;
    gl = (int32_t)(((uint32_t)p->gain * (uint32_t)MIXER_PAN[127 - pan]) >> 15);
    gr = (int32_t)(((uint32_t)p->gain * (uint32_t)MIXER_PAN[pan]) >> 15);
    if (gl != 0) mix_add1(p->insert ? bus->ins_l : bus->mix_l, bus->part, gl);
    if (gr != 0) mix_add1(p->insert ? bus->ins_r : bus->mix_r, bus->part, gr);
    if (p->tgt[G_REV] != 0 && !(bus->send_idle & MIX_IDLE_REV)) mix_add1(bus->send_rev, bus->part, p->tgt[G_REV]);
    if (p->tgt[G_DLY] != 0 && !(bus->send_idle & MIX_IDLE_DLY)) mix_add1(bus->send_dly, bus->part, p->tgt[G_DLY]);
}

/* ctx: AUDIO. A part with no sounding voice: its pending gain change takes effect at once, so the
   next note does not start with a ramp from the old gain. */
FMX_RAMCODE void mixer_settle(uint8_t part)
{
    mix_part_t *p;
    uint32_t k;
    if (part >= MIX_PARTS) return;
    p = &s_part[part];
    for (k = 0; k < G_N; k++) p->cur[k] = p->tgt[k];
}

/* ctx: AUDIO */
FMX_RAMCODE void mixer_set_gain(uint8_t part, uint16_t q15)
{
    if (part >= MIX_PARTS) return;
    s_part[part].gain = (q15 > MIX_GAIN_UNITY) ? (uint16_t)MIX_GAIN_UNITY : q15;
    mix_targets(&s_part[part]);
}

/* ctx: AUDIO */
FMX_RAMCODE void mixer_set_pan(uint8_t part, uint8_t pan)
{
    if (part >= MIX_PARTS) return;
    s_part[part].pan = (pan > 127u) ? 127u : pan;
    mix_targets(&s_part[part]);
}

/* ctx: AUDIO */
FMX_RAMCODE void mixer_set_send(uint8_t part, uint8_t which, uint8_t amount)
{
    if (part >= MIX_PARTS || which > MIX_SEND_DLY) return;
    s_part[part].send[which] = (amount > 127u) ? 127u : amount;
    mix_targets(&s_part[part]);
}

/* ctx: AUDIO. Takes effect at the next mixer_add_part(), at once (no crossfade). */
FMX_RAMCODE void mixer_set_insert(uint8_t part, uint8_t on)
{
    if (part >= MIX_PARTS) return;
    s_part[part].insert = on ? 1u : 0u;
}
