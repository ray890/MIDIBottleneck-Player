/* SPDX-License-Identifier: Apache-2.0 */
/* fm_env.h - operator envelope and pitch envelope (WP-04-5, blueprint section 4.3).
 * Port of dx7env.c and dx7pitchenv.c (M-VAVE, from Google's music-synthesizer-for-android;
 * firmware/third_party/mvave_dx7/apache/), same licence. Every function returns exactly the
 * values of its original, for 64-sample quanta at 44,100 Hz (the pitch envelope's unit is
 * FM_PENV_UNIT, fm_math.h). Own struct names; the field order is that of the originals.
 * Proven by tests/unit/fm_engine/test_fm_env.c.
 */
#ifndef FM_ENV_H
#define FM_ENV_H

#include <stdint.h>
#include "fmx_attrs.h"

/* Operator envelope. Level: 2^24 per doubling of amplitude. 36 bytes. */
typedef struct {
    uint8_t rates[4], lvls[4];
    int32_t outlvl, rate_scaling, lvl, targetlvl, ix, inc;
    uint8_t rising, down, pad[2];
} fm_env_t;

/* Pitch envelope. Level: 2^24 logfreq units per octave. 28 bytes. */
typedef struct {
    uint8_t rates[4], lvls[4];
    int32_t lvl, targetlvl, ix, inc;
    uint8_t rising, down, pad[2];
} fm_penv_t;

/* = dx7_outlvl (the output-level table of dx7synth.h; written from the same table as
   Dexed's scaleoutlevel). level 0..99. Returns 0..127. */
FMX_RAMCODE uint8_t fm_outlvl(uint8_t level);                                   /* ctx: ANY */

/* = dx7env_set. rates, lvls: the operator's four envelope rates and levels (0..99);
   outlvl: the operator's output level in 1/32 steps, including scaling and velocity;
   rate_scaling: from the keyboard rate scaling. Starts at level 0, key down. */
FMX_RAMCODE void fm_env_set(fm_env_t *e, const uint8_t rates[4], const uint8_t lvls[4],
                            int32_t outlvl, int32_t rate_scaling);              /* ctx: ANY, on the caller's own struct */
/* = dx7env_getsample_64: advance by one 64-sample quantum; returns the level. */
FMX_RAMCODE int32_t fm_env_step(fm_env_t *e);                                   /* ctx: ANY, as above */
/* = dx7env_keyup: enter the release segment (once). */
FMX_RAMCODE void fm_env_keyup(fm_env_t *e);                                     /* ctx: ANY, as above */

/* = dx7pitchenv_set. rates, lvls: patch bytes 126..129 and 130..133. */
FMX_RAMCODE void fm_penv_set(fm_penv_t *e, const uint8_t rates[4], const uint8_t lvls[4]); /* ctx: ANY, as above */
/* = dx7pitchenv_getsample: advance by one quantum; returns the offset, logfreq units. */
FMX_RAMCODE int32_t fm_penv_step(fm_penv_t *e);                                 /* ctx: ANY, as above */
/* = dx7pitchenv_keyup. */
FMX_RAMCODE void fm_penv_keyup(fm_penv_t *e);                                   /* ctx: ANY, as above */

#endif /* FM_ENV_H */
