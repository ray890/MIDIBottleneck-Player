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
/* set_apply.c - set_task() and the apply hooks (13.7). WP-13-2.
   Every MAIN pass applies at most SET_APPLY_PER_PASS pending settings in ascending ID order
   (per-part settings: ascending ID, then part). A hook returns 0 = done, else the bit stays set
   and the setting is tried again on the next pass. Failed attempts do not use the pass budget
   (a full command queue cannot be helped by trying more of the same). */
#include "settings.h"
#include "../control/control.h"

#define SET_GROUPS 32u
static set_apply_fn s_hook[SET_GROUPS];

/* ctx: MAIN. Default hook: post { CTL_SETTING, part, id, value }; the queue's full answer is "retry".
   Groups with no AUDIO side (system, ui, auth) and the keys group (keys_setting_changed(), section 7)
   have no default posting. */
static int set_apply_default(uint16_t id, uint8_t part, int32_t value)
{
    ctl_cmd_t c;
    uint8_t g = (uint8_t)(id >> 8);
    if (g == SET_G_SYSTEM || g == SET_G_UI || g == SET_G_AUTH || g == SET_G_KEYS) return 0;
    c.op = CTL_SETTING; c.part = part; c.id = id; c.value = value;
    return ctl_post(&c) == 0 ? 0 : 1;
}

/* ctx: INIT */
int set_group_hook(uint8_t group, set_apply_fn fn)
{
    if (group >= SET_GROUPS) return -1;
    s_hook[group] = fn;
    return 0;
}

/* ctx: MAIN */
static int set_deliver(uint16_t id, uint8_t part, int32_t value)
{
    set_apply_fn fn = s_hook[(id >> 8) & (SET_GROUPS - 1u)];
    if (!fn) fn = set_apply_default;
    return fn(id, part, value);
}

/* ctx: MAIN */
void set_task(void)
{
    uint16_t i, n = g_set_desc_count;
    uint8_t p, budget = SET_APPLY_PER_PASS;
    set_store_task();                 /* WP-13-3: autosave timer */
    if (g_set_npend == 0) return;
    for (i = 0; i < n && budget; i++) {
        const set_desc_t *d = &g_set_desc[i];
        if (d->flags & SET_F_PER_PART) {
            uint8_t nib = (uint8_t)(d->id & 15u);
            for (p = 0; p < PART_MAX_ && budget; p++) {
                if (!((g_set_ppend[p] >> nib) & 1u)) continue;
                if (set_deliver(d->id, p, g_set_part[p][nib]) == 0) {
                    g_set_ppend[p] = (uint16_t)(g_set_ppend[p] & ~(1u << nib));
                    g_set_npend--;
                    budget--;
                }
            }
        } else if (g_set_pend[i]) {
            if (set_deliver(d->id, 0xFFu, g_set_val[i]) == 0) {
                g_set_pend[i] = 0;
                g_set_npend--;
                budget--;
            }
        }
    }
}
