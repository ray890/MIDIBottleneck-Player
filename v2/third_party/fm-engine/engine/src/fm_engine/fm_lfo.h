/* SPDX-License-Identifier: Apache-2.0 */
/* fm_lfo.h - the low-frequency oscillator and its delay (WP-04-5, blueprint section 4.5).
 * Port of dx7lfo.c (M-VAVE; firmware/third_party/mvave_dx7/apache/), same licence, for
 * 64-sample quanta at 44,100 Hz. One fm_lfo_t per part. Proven by test_fm_lfo.c.
 */
#ifndef FM_LFO_H
#define FM_LFO_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "fm_patch.h"

/* 24 bytes. waveform: 0 triangle, 1 saw down, 2 saw up, 3 square, 4 sine, 5 sample and hold. */
typedef struct {
    uint32_t phase, delta, delaystate, delayinc, delayinc2;
    uint8_t waveform, randstate, sync, pad;
} fm_lfo_t;

/* = dx7lfo_reset with patch bytes 137..142 (speed, delay, ..., sync, wave) and the unit
   FM_LFO_UNIT. Leaves phase, delay state and the random state alone, as the original. */
FMX_RAMCODE void fm_lfo_set(fm_lfo_t *l, const fm_patch_t *p);                  /* ctx: AUDIO */
/* The same from the four bytes (speed 0..99, delay 0..99, sync, wave): fm_lfo_set passes patch bytes 137, 138,
   141, 142. Also used for a GM drum voice's own LFO (voice pool, vp_dx_render, 1 Dec 2026). */
FMX_RAMCODE void fm_lfo_params(fm_lfo_t *l, uint8_t speed, uint8_t delay, uint8_t sync, uint8_t wave); /* ctx: AUDIO */
/* = dx7lfo_keydown: with sync, phase = 2^31 - 1; the delay restarts. */
FMX_RAMCODE void fm_lfo_keydown(fm_lfo_t *l);                                   /* ctx: AUDIO */
/* = dx7lfo_getsample: advance one quantum; returns the wave, unsigned Q24 (0..2^24). */
FMX_RAMCODE int32_t fm_lfo_sample(fm_lfo_t *l);                                 /* ctx: AUDIO */
/* = dx7lfo_getdelay: advance one quantum; returns the delay ramp, Q24 (0..2^24). */
FMX_RAMCODE int32_t fm_lfo_delay(fm_lfo_t *l);                                  /* ctx: AUDIO */

#endif /* FM_LFO_H */
