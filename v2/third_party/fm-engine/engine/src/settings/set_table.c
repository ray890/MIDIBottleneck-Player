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
/* set_table.c - g_set_desc[]: the one table of all settings, in ascending ID order (13.7).
 * The rows come from one file per group, set_tab_<group>.inc, whose content the owning
 * section supplies. The files are included in group order, so the table stays ascending.
 *
 * Names: every name marked PH in a .inc file is a PLACEHOLDER derived from the setting's symbol,
 * because the blueprint gives no wording for it (rule: the user's names are the user's).
 * Names marked BP are written in the blueprint. Limits and defaults not given by the owning
 * section are marked "PH value". */
#include "settings.h"
#include "../core/fmx_config.h"

#define E_ SET_F_EXPERT
#define P_ SET_F_PER_PART
#define N_ SET_F_NOSAVE
#define R_ SET_F_RESTART
#define H_ SET_F_HIDDEN
#define MN(m) UI_MENU_##m
#define SETROW(id, fl, fmt, menu, mn, mx, df, nm, op) \
    { (uint16_t)(id), (uint8_t)(fl), (uint8_t)(fmt), (uint8_t)(menu), { 0, 0, 0 }, \
      (int32_t)(mn), (int32_t)(mx), (int32_t)(df), (nm), (op) },

const set_desc_t g_set_desc[] = {
#include "set_tab_system.inc"
#include "set_tab_midi.inc"
#include "set_tab_part.inc"
#include "set_tab_keys.inc"
#include "set_tab_voice.inc"
#include "set_tab_fx.inc"
#include "set_tab_eq.inc"
#include "set_tab_spk.inc"
#include "set_tab_audio.inc"
#include "set_tab_bridge.inc"
#include "set_tab_diag.inc"
#include "set_tab_power.inc"
#include "set_tab_gm.inc"
#include "set_tab_ui.inc"
#include "set_tab_fm.inc"
#include "set_tab_preset.inc"
#include "set_tab_auth.inc"
};
const uint16_t g_set_desc_count = (uint16_t)(sizeof g_set_desc / sizeof g_set_desc[0]);

/* ctx: ANY */
uint16_t set_count(void) { return g_set_desc_count; }

/* ctx: ANY */
const set_desc_t *set_desc_at(uint16_t n)
{
    return (n < g_set_desc_count) ? &g_set_desc[n] : 0;
}

/* ctx: ANY. binary search by ID */
const set_desc_t *set_desc(uint16_t id)
{
    uint16_t lo = 0, hi = g_set_desc_count;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        uint16_t v = g_set_desc[mid].id;
        if (v == id) return &g_set_desc[mid];
        if (v < id) lo = (uint16_t)(mid + 1u); else hi = mid;
    }
    return 0;
}
