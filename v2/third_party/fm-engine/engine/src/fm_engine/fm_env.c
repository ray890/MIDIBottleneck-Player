/* SPDX-License-Identifier: Apache-2.0 */
/* fm_env.c - port of dx7env.c and dx7pitchenv.c (WP-04-5), see fm_env.h.
 * Changes, each giving the same values: own names and types; the pitch envelope's unit is
 * the constant FM_PENV_UNIT (the original computes it at start-up with a 64-bit divide);
 * the level of the operator envelope in the rising branch is a signed 32-bit product that
 * stays below 2^31 (at most 17 * 917,504 * 64, computed), so no 64-bit arithmetic is
 * needed anywhere in this file. */
#include <string.h>
#include "fm_env.h"
#include "fm_math.h"

#define FM_ENV_QUANTUM 64   /* = SYNTH_DX7_BLOCK_SAMPLES */

static FMX_RAMDATA const uint8_t lvllut[20] = {     /* read by RAM code: kept in RAM (review-engine M1) */
    0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46
};

FMX_RAMCODE uint8_t fm_outlvl(uint8_t level) /* ctx: ANY */
{
    return level >= 20u ? (uint8_t)(28u + level) : lvllut[level];
}

/* ---- operator envelope ---- */

static FMX_RAMCODE void env_advance(fm_env_t *e, int32_t newix)
{
    e->ix = newix;
    if (e->ix < 4) {
        int32_t actual = (int32_t)(fm_outlvl(e->lvls[e->ix]) >> 1);
        actual = (actual << 6) + e->outlvl - 4256;
        if (actual < 16) actual = 16;
        e->targetlvl = (int32_t)((uint32_t)actual << 16);
        e->rising = (uint8_t)(e->targetlvl > e->lvl);
        int32_t qrate = ((int32_t)e->rates[e->ix] * 41) >> 6;
        qrate += e->rate_scaling;
        if (qrate > 63) qrate = 63;
        e->inc = (4 + (qrate & 3)) << (2 + (qrate >> 2));
    }
}

FMX_RAMCODE void fm_env_set(fm_env_t *e, const uint8_t rates[4], const uint8_t lvls[4],
                            int32_t outlvl, int32_t rate_scaling) /* ctx: AUDIO */
{
    for (int32_t i = 0; i < 4; i++) { e->rates[i] = rates[i]; e->lvls[i] = lvls[i]; }
    e->outlvl = outlvl;
    e->rate_scaling = rate_scaling;
    e->lvl = 0;
    e->down = 1;
    env_advance(e, 0);
}

FMX_RAMCODE int32_t fm_env_step(fm_env_t *e) /* ctx: AUDIO */
{
    if (e->ix < 3 || (e->ix < 4 && !e->down)) {
        if (e->rising) {
            if (e->lvl < (1716 << 16)) e->lvl = 1716 << 16;
            e->lvl += (((17 << 24) - e->lvl) >> 24) * e->inc * FM_ENV_QUANTUM;
            if (e->lvl >= e->targetlvl) {
                e->lvl = e->targetlvl;
                env_advance(e, e->ix + 1);
            }
        } else {
            e->lvl -= e->inc * FM_ENV_QUANTUM;
            if (e->lvl <= e->targetlvl) {
                e->lvl = e->targetlvl;
                env_advance(e, e->ix + 1);
            }
        }
    }
    return e->lvl;
}

FMX_RAMCODE void fm_env_keyup(fm_env_t *e) /* ctx: AUDIO */
{
    if (e->down) {
        e->down = 0;
        env_advance(e, 3);
    }
}

/* ---- pitch envelope ---- */

static FMX_RAMDATA const uint8_t ratetab[100] = {
    1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12,
    12, 13, 13, 14, 14, 15, 16, 16, 17, 18, 18, 19, 20, 21, 22, 23, 24,
    25, 26, 27, 28, 30, 31, 33, 34, 36, 37, 38, 39, 41, 42, 44, 46, 47,
    49, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 79, 82,
    85, 88, 91, 94, 98, 102, 106, 110, 115, 120, 125, 130, 135, 141, 147,
    153, 159, 165, 171, 178, 185, 193, 202, 211, 232, 243, 254, 255
};

static FMX_RAMDATA const int8_t pitchtab[100] = {
    -128, -116, -104, -95, -85, -76, -68, -61, -56, -52, -49, -46, -43,
    -41, -39, -37, -35, -33, -32, -31, -30, -29, -28, -27, -26, -25, -24,
    -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12, -11, -10,
    -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
    11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27,
    28, 29, 30, 31, 32, 33, 34, 35, 38, 40, 43, 46, 49, 53, 58, 65, 73,
    82, 92, 103, 115, 127
};

static FMX_RAMCODE void penv_advance(fm_penv_t *e, int32_t newix)
{
    e->ix = newix;
    if (e->ix < 4) {
        e->targetlvl = (int32_t)pitchtab[e->lvls[e->ix]] * 524288;
        e->rising = (uint8_t)(e->targetlvl > e->lvl);
        e->inc = (int32_t)ratetab[e->rates[e->ix]] * FM_PENV_UNIT;
    }
}

FMX_RAMCODE void fm_penv_set(fm_penv_t *e, const uint8_t rates[4], const uint8_t lvls[4]) /* ctx: AUDIO */
{
    for (int32_t i = 0; i < 4; i++) { e->rates[i] = rates[i]; e->lvls[i] = lvls[i]; }
    e->lvl = (int32_t)pitchtab[lvls[3]] * 524288;
    e->down = 1;
    penv_advance(e, 0);
}

FMX_RAMCODE int32_t fm_penv_step(fm_penv_t *e) /* ctx: AUDIO */
{
    if (e->ix < 3 || (e->ix < 4 && !e->down)) {
        if (e->rising) {
            e->lvl += e->inc;
            if (e->lvl >= e->targetlvl) {
                e->lvl = e->targetlvl;
                penv_advance(e, e->ix + 1);
            }
        } else {
            e->lvl -= e->inc;
            if (e->lvl <= e->targetlvl) {
                e->lvl = e->targetlvl;
                penv_advance(e, e->ix + 1);
            }
        }
    }
    return e->lvl;
}

FMX_RAMCODE void fm_penv_keyup(fm_penv_t *e) /* ctx: AUDIO */
{
    if (e->down) {
        e->down = 0;
        penv_advance(e, 3);
    }
}
