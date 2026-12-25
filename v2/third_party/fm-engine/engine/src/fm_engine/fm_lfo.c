/* SPDX-License-Identifier: Apache-2.0 */
/* fm_lfo.c - port of dx7lfo.c (WP-04-5), see fm_lfo.h.
 * Changes, each giving the same values: own names and types; the unit is the constant
 * FM_LFO_UNIT (the original computes it with one float addition); the sine uses
 * fm_lfo_sin (= k_sin_q24); all phase arithmetic is unsigned 32-bit as in the original. */
#include "fm_lfo.h"
#include "fm_math.h"

FMX_RAMCODE void fm_lfo_set(fm_lfo_t *l, const fm_patch_t *p) /* ctx: AUDIO */
{
    const uint8_t *params = p->b + 137;
    fm_lfo_params(l, params[0], params[1], params[4], params[5]);
}

FMX_RAMCODE void fm_lfo_params(fm_lfo_t *l, uint8_t speed, uint8_t delay, uint8_t sync, uint8_t wave) /* ctx: AUDIO */
{
    const uint32_t lfo_unit = FM_LFO_UNIT;
    int32_t rate = speed;                          /* 0..99 */
    int32_t sr = rate == 0 ? 1 : (165 * rate) >> 6;
    sr *= sr < 160 ? 11 : (11 + ((sr - 160) >> 4));

    l->delta = lfo_unit * (uint32_t)sr;
    int32_t a = 99 - delay;                        /* LFO delay */
    if (a == 99) {
        l->delayinc = ~0u;
        l->delayinc2 = ~0u;
    } else {
        a = (16 + (a & 15)) << (1 + (a >> 4));
        l->delayinc = lfo_unit * (uint32_t)a;
        a &= 0xff80;
        if (a < 0x80) a = 0x80;
        l->delayinc2 = lfo_unit * (uint32_t)a;
    }
    l->waveform = wave;
    l->sync = (uint8_t)(sync != 0);
}

FMX_RAMCODE int32_t fm_lfo_sample(fm_lfo_t *l) /* ctx: AUDIO */
{
    uint32_t x;
    l->phase += l->delta;
    switch (l->waveform) {
    case 0:  /* triangle */
        x = l->phase >> 7;
        x ^= 0u - (l->phase >> 31);
        x &= (1u << 24) - 1u;
        return (int32_t)x;
    case 1:  /* sawtooth down */
        return (int32_t)((~l->phase ^ (1u << 31)) >> 8);
    case 2:  /* sawtooth up */
        return (int32_t)((l->phase ^ (1u << 31)) >> 8);
    case 3:  /* square */
        return (int32_t)(((~l->phase) >> 7) & (1u << 24));
    case 4:  /* sine */
        return (1 << 23) + (fm_lfo_sin((int32_t)(l->phase >> 8)) >> 1);
    case 5:  /* sample and hold */
        if (l->phase < l->delta)
            l->randstate = (uint8_t)((l->randstate * 179u + 17u) & 0xffu);
        return (int32_t)((((uint32_t)(l->randstate ^ 0x80u)) + 1u) << 16);
    }
    return 1 << 23;
}

FMX_RAMCODE int32_t fm_lfo_delay(fm_lfo_t *l) /* ctx: AUDIO */
{
    uint32_t delta = l->delaystate < (1u << 31) ? l->delayinc : l->delayinc2;
    uint32_t d = l->delaystate + delta;
    if (d < l->delayinc) return 1 << 24;
    l->delaystate = d;
    if (d < (1u << 31)) return 0;
    return (int32_t)((d >> 7) & ((1u << 24) - 1u));
}

FMX_RAMCODE void fm_lfo_keydown(fm_lfo_t *l) /* ctx: AUDIO */
{
    if (l->sync) l->phase = (1u << 31) - 1u;
    l->delaystate = 0;
}
