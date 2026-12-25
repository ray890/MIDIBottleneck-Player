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
/* vpool_lists.c - WP-09-1: pool storage, free list and per-part lists. Constant time, no allocation.
 * bigpool (11-30): vp_link() and vp_free() keep hiwat (voice_pool.h, VP_HI): every slot from hiwat up is free. */
#include "voice_pool.h"
#include "../core/fmx_opsteps.h"

/* compile-time size check (typedef form: check_rules R1 reads a _Static_assert as a declaration) */
typedef char vp_meta_size_check[(sizeof(vp_meta_t) == ((sizeof(vp_idx_t) == 1u) ? 16u : 20u)) ? 1 : -1];

vpool_t g_vpool;

void vpool_init(void)    /* ctx: INIT */
{
    uint32_t i;
    vpool_t *p = &g_vpool;
    uint8_t *b = (uint8_t *)p;
    uint32_t n;
#if VP_WIDE
    const vpool_t keep = *p;          /* the reserved arrays and their size survive the clearing */
#endif
#if VP_MAPS
    const uint8_t keep_ns = p->maps_ns;
#endif
    for (n = 0u; n < (uint32_t)sizeof(vpool_t); n++) b[n] = 0u;
#if VP_WIDE
    p->meta = keep.meta; p->pend_patch = keep.pend_patch; p->vtype = keep.vtype; p->pend_type = keep.pend_type;
    p->pend_rec = keep.pend_rec; p->hpan = keep.hpan; p->nslots = keep.nslots; p->want = keep.want;
    for (i = 0u; i < VP_SLOTS; i++) {   /* the arrays inside the vpool_t were zeroed above; these are outside it */
        p->pend_patch[i] = 0; p->vtype[i] = 0u; p->pend_type[i] = 0u; p->pend_rec[i] = 0; p->hpan[i] = 0;
        for (n = 0u; n < (uint32_t)sizeof(vp_meta_t); n++) ((uint8_t *)&p->meta[i])[n] = 0u;
    }
    if (VP_SLOTS == 0u) p->free_head = VP_NONE;   /* nothing reserved yet: an empty pool */
#endif
    for (i = 0u; i < VP_SLOTS; i++) {
        vp_meta_t *m = &p->meta[i];
        m->state = VS_FREE;
        m->next = (vp_idx_t)((i + 1u < VP_SLOTS) ? (i + 1u) : VP_NONE);
        m->prev = (vp_idx_t)((i > 0u) ? (i - 1u) : VP_NONE);
        m->dx_slot = VP_NONE8;
        m->pend_part = VP_NONE8;
        m->pend_slot = VP_NONE8;
    }
    for (i = 0u; i < PART_MAX; i++) {
        p->part_head[i] = VP_NONE;
        p->part_tail[i] = VP_NONE;
    }
    p->free_head = 0u;
    p->cap_user = (vp_cnt_t)VP_SLOTS;
    p->cap_now = (vp_cnt_t)VP_SLOTS;
    p->gov_cap = (vp_cnt_t)VOICE_MAX;   /* the governor's "no limit" (governor.c), = VP_SLOTS on a fixed pool */
    p->hiwat = 0u;                   /* nothing in use */
#if VP_MAPS
    p->maps_ns = keep_ns;            /* the stealing setting is not cleared by vpool_init() (vpool_steal.c) */
    FMX_FAR(vp_maps_pick)();         /* wide64: maps on or off for the stealing setting and the limit (all bits 0 now) */
#endif
}

#if VP_MAPS
/* wide64 (2 Dec 2026): the maps are on with stealing off, or above VP_MAPS_MIN voices (voice_pool.h). Coming on,
 * they are rebuilt from every slot's state (slots from hiwat up are free: no bit); going off, they are left stale. */
FMX_RAMCODE void vp_maps_pick(void)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    const uint8_t on = (uint8_t)((p->maps_ns != 0u || p->cap_user > (vp_cnt_t)VP_MAPS_MIN) ? 1u : 0u);
    uint32_t i;
    if (on == p->maps_on) return;
    p->maps_on = on;
    if (on == 0u) return;
    for (i = 0u; i < VP_BMW; i++) { p->bm_rel[i] = 0u; p->bm_fade[i] = 0u; }
    for (i = 0u; i < (uint32_t)VP_HI(); i++) vp_mark_bits((vp_idx_t)i);
}
#endif

#if VP_WIDE
void vpool_slots_grown(vp_cnt_t n)    /* ctx: PC sound thread, between renders */
{
    vpool_t *p = &g_vpool;
    vp_idx_t tail = VP_NONE, v;
    uint32_t i;
    if (n <= p->nslots) return;
    if (p->nslots == 0u) p->free_head = VP_NONE;      /* the first reservation: no list yet (free_head 0 of a zeroed pool is not a slot) */
    for (v = p->free_head; v != VP_NONE; v = p->meta[v].next) tail = v;   /* the free list's last (highest) slot */
    for (i = p->nslots; i < n; i++) {
        vp_meta_t *m = &p->meta[i];
        uint32_t k;
        for (k = 0u; k < (uint32_t)sizeof(vp_meta_t); k++) ((uint8_t *)m)[k] = 0u;
        p->pend_patch[i] = 0; p->vtype[i] = 0u; p->pend_type[i] = 0u; p->pend_rec[i] = 0; p->hpan[i] = 0;
        m->state = VS_FREE;
        m->dx_slot = VP_NONE8;
        m->pend_part = VP_NONE8;
        m->pend_slot = VP_NONE8;
        m->prev = tail;
        m->next = (vp_idx_t)((i + 1u < n) ? (i + 1u) : VP_NONE);
        if (tail != VP_NONE) p->meta[tail].next = (vp_idx_t)i; else p->free_head = (vp_idx_t)i;
        tail = (vp_idx_t)i;
    }
    p->nslots = n;
#if VP_NF
    p->nf_ok = 0u;                                    /* msg-speed 2 (= vp_nf_reset): the arrays may have moved */
#endif
}

int vpool_slots_shrink(vp_cnt_t n)    /* ctx: PC sound thread, between renders */
{
    vpool_t *p = &g_vpool;
    vp_idx_t v, pv = VP_NONE;
    if (n >= p->nslots) return 1;
    if (p->hiwat > n) return 0;                       /* a voice still sounds in a slot from n up: later */
    for (v = p->free_head; v != VP_NONE && v < n; v = p->meta[v].next) pv = v;   /* ascending: the rest are all >= n */
    if (pv != VP_NONE) p->meta[pv].next = VP_NONE; else p->free_head = VP_NONE;
    p->nslots = n;
#if VP_NF
    p->nf_ok = 0u;                                    /* msg-speed 2 (= vp_nf_reset): no listed slot past the new size */
#endif
    return 1;
}
#endif

FMX_RAMCODE vp_idx_t vp_alloc(void)    /* ctx: AUDIO */
{
    vp_idx_t v = g_vpool.free_head;
    if (v != VP_NONE) vp_unlink(v);
    return v;
}

FMX_RAMCODE void vp_unlink(vp_idx_t v)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_meta_t *m = &p->meta[v];
    vp_idx_t nx = m->next, pv = m->prev;
    if (m->state == VS_FREE) {
        if (pv != VP_NONE) p->meta[pv].next = nx; else p->free_head = nx;
        if (nx != VP_NONE) p->meta[nx].prev = pv;
    } else {
        uint8_t part = m->part;
        if (pv != VP_NONE) p->meta[pv].next = nx; else p->part_head[part] = nx;
        if (nx != VP_NONE) p->meta[nx].prev = pv; else p->part_tail[part] = pv;
        p->part_count[part]--;
        if (m->state == VS_HELD) p->part_held[part]--;
        p->active--;
    }
    m->next = VP_NONE;
    m->prev = VP_NONE;
}

FMX_RAMCODE void vp_link(uint8_t part, vp_idx_t v)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_meta_t *m = &p->meta[v];
    vp_idx_t hd = p->part_head[part];
    m->state = VS_HELD;
    vp_mark(v);
    m->part = part;
    m->prev = VP_NONE;
    m->next = hd;
    if (hd != VP_NONE) p->meta[hd].prev = v; else p->part_tail[part] = v;
    p->part_head[part] = v;
    p->part_count[part]++;
    p->part_held[part]++;
    p->active++;
    if (v >= p->hiwat) p->hiwat = (vp_cnt_t)(v + 1u);   /* bigpool: the searches now reach v */
}

FMX_RAMCODE void vp_free(vp_idx_t v)    /* ctx: AUDIO */
{
    vpool_t *p = &g_vpool;
    vp_meta_t *m = &p->meta[v];
    vp_idx_t nx = p->free_head, pv = VP_NONE;
    fmx_ops_gone(vp_units(v));       /* fmx_opsteps.h. After a start that failed (never with valid data) a little too much goes, until the next plan */
    /* the free list is kept in ascending voice number, so vp_alloc() takes the lowest-numbered free
     * slot first, like the stock sound (O-04-7). At most hiwat steps (free slots below v), no multiply. */
    while (nx != VP_NONE && nx < v) { pv = nx; nx = p->meta[nx].next; }
    m->state = VS_FREE;
    vp_mark(v);
    m->prev = pv;
    m->next = nx;
    if (nx != VP_NONE) p->meta[nx].prev = v;
    if (pv != VP_NONE) p->meta[pv].next = v; else p->free_head = v;
    /* bigpool: the top slot in use was freed: lower hiwat past every free slot below it */
    if ((uint32_t)v + 1u == (uint32_t)p->hiwat)
        while (p->hiwat > 0u && p->meta[p->hiwat - 1u].state == VS_FREE) p->hiwat--;
}
