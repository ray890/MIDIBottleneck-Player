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
/* part_main.c - WP-06-6, MAIN side (blueprint 6.7): part_task() serves the program requests,
 * part_patch_shadow() says when the shadow buffer may be written, part_request_program() and
 * part_request_patch() are the panel/bridge entries. AUDIO side: part_patch.c.
 * part_task() moved here from parts.c (where it was an empty function); main_loop.c calls it. */
#include "parts.h"
#include "../hal/hal.h"
#include "../presets/presets.h"
#ifndef FMX_COUNT
#define FMX_COUNT(what) ((void)0)                /* the PC package's statistics hook (port/fmx_port.h); none on the FM-1 */
#endif

static uint8_t  s_served[PART_MAX];   /* gen of the last request served (0 = none) */
static uint32_t s_posted[PART_MAX];   /* value of the last swap or "failed" posted (0 = none) */
static uint8_t  s_seen[PART_MAX];     /* 1 once MAIN saw g_part_swap_gen equal s_posted */
static uint32_t s_seen_ms[PART_MAX];  /* hal_ms() at that moment */
static uint32_t s_direct_next;        /* next part_request_patch() value, >= PART_SWAP_DIRECT */
static uint8_t  s_rr;                 /* rotation: the part served first in the next pass */

void part_main_init(void)    /* ctx: INIT */
{
    uint32_t i;
    for (i = 0u; i < PART_MAX; i++) { s_served[i] = 0u; s_posted[i] = 0u; s_seen[i] = 0u; s_seen_ms[i] = 0u; }
    s_direct_next = PART_SWAP_DIRECT;
    s_rr = 0u;
}

static int shadow_free(uint8_t idx)    /* ctx: MAIN */
{
    if (s_posted[idx] == 0u) return 1;
    if (g_part_swap_gen[idx] != s_posted[idx]) return 0;          /* AUDIO has not applied it yet */
    if (!s_seen[idx]) { s_seen[idx] = 1u; s_seen_ms[idx] = hal_ms(); return 0; }
    return (uint32_t)(hal_ms() - s_seen_ms[idx]) >= PART_SHADOW_QUIET_MS;
}

fm_patch_t *part_patch_shadow(uint8_t idx)    /* ctx: MAIN */
{
    const part_t *p = FMX_FAR(part_get)(idx);
    if (p == (const part_t *)0 || !shadow_free(idx)) return (fm_patch_t *)0;
    return p->buf[p->active ^ 1u];   /* stable: AUDIO flips only on a swap MAIN posts */
}

static int post(uint8_t op, uint8_t idx, uint16_t id, uint32_t value)    /* ctx: MAIN */
{
    ctl_cmd_t c;
    c.op = op; c.part = idx; c.id = id; c.value = (int32_t)value;
    if (ctl_post(&c) != 0) return -1;
    s_posted[idx] = value;
    s_seen[idx] = 0u;
    return 0;
}

/* The patch source: section 5's preset_load(). One 128-byte buffer, MAIN only; the pointer stays valid until
 * the next call. NULL = no such voice (reserved or missing bank, empty slot, damaged data). */
static uint8_t s_voice[128];
const uint8_t *part_src_voice(uint32_t bank, uint8_t prog)    /* ctx: MAIN */
{
    if (bank > 255u || prog > 127u) return (const uint8_t *)0;
    if (preset_load((uint8_t)bank, prog, s_voice) != PRESET_OK) return (const uint8_t *)0;
    return s_voice;
}

/* Serve one part's request. Returns 1 if a patch was loaded (at most one per pass). */
static int serve(uint8_t idx, uint32_t w)    /* ctx: MAIN */
{
    uint32_t gen = PART_REQ_GEN(w);
    uint32_t bank = PART_REQ_BANK5(w);
    uint8_t prog = (uint8_t)PART_REQ_PROG(w);
    fm_patch_t *sh = part_patch_shadow(idx);
    int rc;
    if (part_bank_is_gm(bank)) {   /* hybrid step 7: AUDIO took it, nothing to load */
        s_served[idx] = (uint8_t)gen;
        return 0;
    }
    if (sh == (fm_patch_t *)0) return 0;
    /* Blueprint 5.6/6.7: preset_load_patch() keeps the stored operator mask; BUSY = try again next pass. */
    rc = (bank > 255u || prog > 127u) ? PRESET_ERR_RANGE : preset_load_patch((uint8_t)bank, prog, sh);
    if (rc == PRESET_ERR_BUSY) return 0;
    if (rc != PRESET_OK) {                                /* empty bank or slot: the part keeps its sound */
        if (post((uint8_t)CTL_PART_PARAM, idx, (uint16_t)PART_P_PROG_FAILED, gen) == 0) s_served[idx] = (uint8_t)gen;
        return 0;
    }
    /* The edit copy follows the sounding voice (a DX7 parameter change or a dump request reads it). */
    preset_edit_loaded(idx, (uint8_t)bank, prog, sh);
    if (post((uint8_t)CTL_PART_PATCH_SWAP, idx, 0u, gen) == 0) s_served[idx] = (uint8_t)gen;
    return 1;                                             /* queue full: written again next pass */
}

void part_task(void)    /* ctx: MAIN */
{
    uint32_t k;
    part_mvol_poll();
    for (k = 0u; k < PART_MAX; k++) {
        uint8_t  idx = (uint8_t)((s_rr + k) % PART_MAX);
        uint32_t w = g_part_prog_req[idx];
        uint32_t gen = PART_REQ_GEN(w);
        if (gen == 0u || gen == s_served[idx] || !shadow_free(idx)) continue;
        if (serve(idx, w)) { FMX_COUNT(PROG_LOAD); s_rr = (uint8_t)((idx + 1u) % PART_MAX); return; }
    }
}

int part_request_program(uint8_t idx, uint32_t bank, uint8_t prog)    /* ctx: MAIN */
{
    ctl_cmd_t c;
    if (idx >= PART_MAX) return -1;
    c.op = (uint8_t)CTL_PART_PARAM; c.part = idx; c.id = (uint16_t)PART_P_PROGRAM_REQ;
    c.value = (int32_t)(((bank & 0x3FFFu) << 7) | (prog & 0x7Fu));
    return ctl_post(&c);
}

int part_request_patch(uint8_t idx, const fm_patch_t *src)    /* ctx: MAIN */
{
    fm_patch_t *sh;
    uint32_t v;
    if (idx >= PART_MAX || src == (const fm_patch_t *)0) return -1;
    sh = part_patch_shadow(idx);
    if (sh == (fm_patch_t *)0) return -1;
    *sh = *src;
    v = s_direct_next;
    s_direct_next = (v >= 0x7FFFFFFFu) ? PART_SWAP_DIRECT : v + 1u;
    return post((uint8_t)CTL_PART_PATCH_SWAP, idx, 0u, v);
}
