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
/* parts.c - WP-06-1: the part table, its defaults, the channel tables and the part count
 * (blueprint 6.2, 6.3, 6.4 defaults). Events, controllers and patches come with WP-06-2 .. 6-7. */
#include "parts.h"
#include "part_keys.h"
#include "../settings/settings.h"
#include "../voice_pool/voice_pool.h"
#include "../fm_engine/fm_lfo.h"
#include "../gm/gm_hooks.h"           /* idea B4: gm_set_drum_part (weak) */

static part_t     s_part[PART_MAX];
static fm_patch_t s_buf[PART_MAX][2];
static uint8_t    s_count;
static uint8_t    ch_first[16];   /* first active part on the channel, or PART_NONE */
static uint32_t   ch_mask[16];   /* bit p set = active part p listens on the channel */

/* Rebuilt whenever rx_ch, PART_F_ACTIVE or the part count changes. */
static FMX_RAMCODE void rebuild_tables(void)    /* ctx: AUDIO */
{
    uint32_t c, p;
    for (c = 0u; c < 16u; c++) { ch_first[c] = PART_NONE; ch_mask[c] = 0u; }
    if (s_count == 1u) {            /* single part mode (project decision of 11-22): part 0 listens to all 16 channels */
        if ((s_part[0].flags & PART_F_ACTIVE) && s_part[0].rx_ch < 16u)   /* not when inactive or receive channel OFF */
            for (c = 0u; c < 16u; c++) { ch_first[c] = 0u; ch_mask[c] = 1u; }
        return;
    }
    for (p = 0u; p < PART_MAX; p++) {
        uint32_t ch = s_part[p].rx_ch;
        if (!(s_part[p].flags & PART_F_ACTIVE) || ch >= 16u) continue;
        if (ch_mask[ch] == 0u) ch_first[ch] = (uint8_t)p;
        ch_mask[ch] |= (uint32_t)1u << p;
    }
}

/* Changes that could strand a held note (6.3): release the part's notes first. */
static FMX_RAMCODE void release_part(uint8_t p)    /* ctx: AUDIO */
{
    vpool_sustain(p, 0u);
    vpool_all_off(p, VPOOL_OFF_NOTES);
    s_part[p].pedal = 0u;
    s_part[p].mono_n = 0u;
    if (p == keys_part) pk_clear();     /* WP-07-3: stranded-note rule (6.3) empties both ownership maps */
}

void part_init_all(void)    /* ctx: INIT */
{
    uint32_t i, k;
    uint8_t *z;
    part_gain_init();
    pk_init();                                      /* WP-07-3: R-07-b */
    for (i = 0u; i < PART_MAX; i++) {
        part_t *p = &s_part[i];
        z = (uint8_t *)p;
        for (k = 0u; k < (uint32_t)sizeof(part_t); k++) z[k] = 0u;
        z = (uint8_t *)&s_buf[i][0];
        for (k = 0u; k < (uint32_t)sizeof(s_buf[i]); k++) z[k] = 0u;
        p->buf[0] = &s_buf[i][0];
        p->buf[1] = &s_buf[i][1];
        p->active = 0u;
        p->patch  = p->buf[0];
        p->rx_ch  = (uint8_t)i;
        p->flags  = (uint8_t)(PART_F_ACTIVE | PART_F_RX_PC);
        p->level = 127u; p->vol = 100u; p->expr = 127u; p->pan = 64u;
        p->breath = 127u; p->foot = 127u;               /* mod, aftertouch 0 */
        p->bend_range = 2u;
        p->rpn_msb = 0x7Fu; p->rpn_lsb = 0x7Fu;
        p->bend = 8192u;
        /* section 4's stock controller defaults (opswitch 0x3F, bend ranges, modulation inputs);
           a zeroed block would mute every operator. The LFO wave follows the (empty) patch. */
        part_ctrl_init(p);
    }
    s_count = (uint8_t)PART_MAX;
    FMX_FAR(rebuild_tables)();      /* flash (INIT) calling RAM code */
}

FMX_RAMCODE const part_t *part_get(uint8_t idx)    /* ctx: AUDIO */
{
    return (idx < PART_MAX) ? &s_part[idx] : (const part_t *)0;
}

/* WP-10-8: the part's patch pointer for GM mode (10.9 row 6a). The bank patches are read-only RAM; a NULL
 * puts the part's own patch (buf[active]) back. Only AUDIO writes it, like part_patch_swap(). */
FMX_RAMCODE void part_set_patch_ptr(uint8_t idx, const fm_patch_t *p)    /* ctx: AUDIO */
{
    part_t *q = part_mut(idx);
    if (q == (part_t *)0) return;
    q->patch = (p != (const fm_patch_t *)0) ? p : q->buf[q->active];
    fm_lfo_set(&q->lfo, q->patch);
}

FMX_RAMCODE uint8_t part_count(void)    /* ctx: AUDIO */
{
    return s_count;
}

FMX_RAMCODE uint8_t part_ch_first(uint8_t ch)    /* ctx: AUDIO */
{
    return (ch < 16u) ? ch_first[ch] : (uint8_t)PART_NONE;
}

FMX_RAMCODE uint32_t part_ch_mask(uint8_t ch)    /* ctx: AUDIO */
{
    return (ch < 16u) ? ch_mask[ch] : 0u;
}

static FMX_RAMCODE void apply_count(int32_t value)    /* ctx: AUDIO */
{
    uint32_t n, p;
    n = (value < (int32_t)PART_COUNT_MIN) ? PART_COUNT_MIN
      : (value > (int32_t)PART_MAX) ? PART_MAX : (uint32_t)value;
    for (p = n; p < PART_MAX; p++) {               /* parts that become inactive */
        if (s_part[p].flags & PART_F_ACTIVE) {
            release_part((uint8_t)p);
            s_part[p].flags = (uint8_t)(s_part[p].flags & ~PART_F_ACTIVE);
        }
    }
    for (p = 0u; p < n; p++) s_part[p].flags |= PART_F_ACTIVE;
    s_count = (uint8_t)n;
    rebuild_tables();
}

FMX_RAMCODE void part_set_global(uint16_t id, int32_t value)    /* ctx: AUDIO */
{
    if (id == (uint16_t)SET_PART_COUNT) apply_count(value);
    else if (id == (uint16_t)SET_KEYS_PART) { if (value >= 0 && value < 16) pk_select_channel((uint8_t)value); }   /* R-07-c; since channel monitor step 2 the value is the selected channel (0..15), not a part */
    else if (id == (uint16_t)SET_KEYS_PROTECT) pk_set_protect((uint8_t)(value != 0));
    else if (id >= (uint16_t)SET_PART_DX7_MODE && id <= (uint16_t)SET_PART_DX7_STRICT_CC) part_dx7_set(id, value);   /* WP-06-8 */
}

FMX_RAMCODE void part_set_param(uint8_t idx, uint8_t param, int32_t value)    /* ctx: AUDIO */
{
    if (idx >= PART_MAX) return;
    if (part_cc_param(idx, param, value)) return;   /* 0x80, 0x81, 0x85 (WP-06-3) */
    if (param == PART_P_TRANSPOSE) { part_set_transpose(idx, value); return; }
    if (param == PART_P_DRUM) {                     /* idea B4: GS / XG second drum channel (gm.c; weak) */
        if (gm_set_drum_part != 0) gm_set_drum_part(idx, (uint8_t)(value != 0));
        return;
    }
    if (param == PART_P_RX_CH) {
        if (value < 0 || value > (int32_t)PART_CH_OFF) return;
        if (s_part[idx].rx_ch != (uint8_t)value) {
            release_part(idx);
            s_part[idx].rx_ch = (uint8_t)value;
            rebuild_tables();
        }
    }
}

/* part_task() (MAIN) is in part_main.c (WP-06-6). */

/* Glue for the voice pool (voice_pool.h): the part's patch and controller block. */
FMX_RAMCODE const fm_patch_t *vp_part_patch(uint8_t part)    /* ctx: AUDIO */
{
    return s_part[part].patch;
}

FMX_RAMCODE const struct fm_ctrl *vp_part_ctrl(uint8_t part)    /* ctx: AUDIO */
{
    return &s_part[part].ctrl;
}

/* Render step 1a (9.5): the per-part controller tick (LFO, pitch base, compatibility word), once per
 * quantum for every active part, before any voice renders. */
FMX_RAMCODE void part_quantum_tick(void)    /* ctx: AUDIO */
{
    uint32_t p;
    for (p = 0u; p < PART_MAX; p++)
        if (s_part[p].flags & PART_F_ACTIVE) part_ctrl_tick(&s_part[p]);
}

/* part_note_start() (the part's LFO key-down) moved to part_ctrl.c in WP-06-3. */
