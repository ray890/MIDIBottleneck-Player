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
/* main_loop.c - the MAIN context: one pass of the cooperative task list (blueprint 1.2, WP-01-5).
 *
 * The table below is the order and the period of section 1.2. Every task is a bounded function
 * that returns. The default task bodies here are weak stubs: the package that owns a task
 * defines the same name and replaces the stub at link time. Every task except auth_task now
 * has a real definition (power.c, bridge_rx.c, set_apply.c, ui_screen.c, tele_task.c, storage.c,
 * preset_task.c, boot.c, part_main.c, eq_main.c, spk_task.c); the stubs remain for builds that
 * do not link the owner, and auth_task has none yet (auth_stub.c). Period 0 = every pass.
 * Time comes from hal_ms() (periods) and hal_ticks24() (task and pass durations).
 * Telemetry (section 16): TELE_MAIN_TASK_MAX_US = slowest single task, TELE_MAIN_PASS_MAX_US =
 * slowest whole pass, both in microseconds, written only here (context MAIN). */
#include "control.h"
#include "../hal/hal.h"
#include "../telemetry/telemetry.h"

#define ML_WEAK __attribute__((weak))

/* The task functions of section 1.2 (each owned by the named section). */
void power_task(void);    /* ctx: MAIN. section 15 */
void bridge_task(void);   /* ctx: MAIN. section 4 */
void set_task(void);      /* ctx: MAIN. section 7 */
void ui_task(void);       /* ctx: MAIN. section 13 */
void stor_task(void);     /* ctx: MAIN. section 1.7 */
void stor_sweep_task(void); /* ctx: MAIN. section 1.7: clears the old firmware's leftovers (R205, stor_sweep.c) */
void preset_task(void);   /* ctx: MAIN. section 5 */
void auth_task(void);     /* ctx: MAIN. section 4 */
void boot_task(void);     /* ctx: MAIN. section 17 */
void part_task(void);     /* ctx: MAIN. section 6 */
void eq_task(void);       /* ctx: MAIN. section 12 */
void spk_task(void);      /* ctx: MAIN. section 12 */
void key_lights_task(void); /* ctx: MAIN. R206 key lights (local_keys/key_lights.c) */
ML_WEAK void key_lights_task(void) { }   /* ctx: MAIN. stub: builds without key_lights.c light nothing */

ML_WEAK void power_task(void)  { }   /* ctx: MAIN. stub */
ML_WEAK void bridge_task(void) { }   /* ctx: MAIN. stub */
ML_WEAK void set_task(void)    { }   /* ctx: MAIN. stub */
ML_WEAK void ui_task(void)     { }   /* ctx: MAIN. stub */
ML_WEAK void tele_task(void)   { }   /* ctx: MAIN. stub: telemetry.h declares it; the real one is src/telemetry/tele_task.c */
ML_WEAK void stor_task(void)   { }   /* ctx: MAIN. stub */
ML_WEAK void stor_sweep_task(void) { }   /* ctx: MAIN. stub: builds without src/storage/stor_sweep.c sweep nothing */
ML_WEAK void preset_task(void) { }   /* ctx: MAIN. stub */
ML_WEAK void auth_task(void)   { }   /* ctx: MAIN. stub */
ML_WEAK void boot_task(void)   { }   /* ctx: MAIN. stub */
ML_WEAK void part_task(void)   { }   /* ctx: MAIN. stub */
ML_WEAK void eq_task(void)     { }   /* ctx: MAIN. stub */
ML_WEAK void spk_task(void)    { }   /* ctx: MAIN. stub */

typedef struct {
    void   (*fn)(void);
    uint32_t period_ms;   /* 0 = every pass */
    uint32_t next_ms;     /* time of the next call (wrap-safe compare) */
} ml_task_t;

/* Order of section 1.2: 1, 2, 3, 4, 5, 6, 6a, 7, 8, 9, 10 (eq then spk). */
static ml_task_t s_tasks[] = {
    { power_task,  250u, 0u },
    { bridge_task,   0u, 0u },
    { set_task,      0u, 0u },
    { ui_task,       0u, 0u },
    { key_lights_task, 0u, 0u },   /* R206: after the panel's events */
    { tele_task,     0u, 0u },
    { stor_task,     0u, 0u },
    { stor_sweep_task, 0u, 0u },
    { preset_task,   0u, 0u },
    { auth_task,   100u, 0u },
    { boot_task,     0u, 0u },
    { part_task,     0u, 0u },
    { eq_task,       0u, 0u },
    { spk_task,      0u, 0u },
};
#define ML_NTASKS ((uint32_t)(sizeof s_tasks / sizeof s_tasks[0]))

static int      s_started;
static uint32_t s_gen;

static uint32_t ml_us(uint32_t t0, uint32_t t1) { return (uint32_t)(t1 - t0) / 24u; }

/* ctx: MAIN. One pass. The first pass calls every task once; after that a periodic task is
   called when its time has come, and if it is more than one period late it does not
   catch up (the next call is one period after now). */
void ctl_main_loop(void)
{
    uint32_t i, now, p0, t0, t1, us;

    p0 = FMX_FAR(hal_load_ticks24)();  /* hal_ticks24 (the load clock, hal.h) and tele_max are RAM code (the audio path uses them) */
    now = hal_ms();
    if (g_tele.reset_gen != s_gen) {          /* tele_reset(): writers clear their own max words */
        s_gen = g_tele.reset_gen;
        g_tele.c[TELE_MAIN_PASS_MAX_US] = 0;
        g_tele.c[TELE_MAIN_TASK_MAX_US] = 0;
    }
    if (!s_started) {
        for (i = 0; i < ML_NTASKS; i++) s_tasks[i].next_ms = now;
        s_started = 1;
    }
    for (i = 0; i < ML_NTASKS; i++) {
        ml_task_t *t = &s_tasks[i];
        if (t->period_ms != 0u) {
            if ((int32_t)(now - t->next_ms) < 0) continue;
            t->next_ms += t->period_ms;
            if ((int32_t)(now - t->next_ms) >= 0) t->next_ms = now + t->period_ms;
        }
        t0 = FMX_FAR(hal_load_ticks24)();
        t->fn();
        t1 = FMX_FAR(hal_load_ticks24)();
        us = ml_us(t0, t1);
        FMX_FAR(tele_max)(TELE_MAIN_TASK_MAX_US, us);
    }
    FMX_FAR(tele_max)(TELE_MAIN_PASS_MAX_US, ml_us(p0, FMX_FAR(hal_load_ticks24)()));
}
