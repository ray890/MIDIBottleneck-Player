/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fmx_opsteps.h - simpler new notes under load, part of AUTO VOICE LIMIT (project decision of 24 Dec 2026; handover/opsteps-1224.md). Own code.
 * The governor states each block how full the block is (gov_ops.h). Between two plans the load follows the voices that are
 * really there: a note start adds its own cost, a voice that is freed or gives its place to the note that waited for it
 * takes its cost away (fmx_ops_gone). So the tenth note of a chord sees the nine before it, and a note in another one's
 * place counts once. A NEW note that would lift the load above the mark, played as the user's settings ask, keeps only
 * FMX_OPS_KEEP operators. Sounding notes never change. Below the mark the sound is bit for bit the old one. OPERATOR LIMIT
 * (g_fmx_op_limit) stays the upper bound. The data stands in qmath.c, which every engine links. Bounded: one
 * multiplication per note start and per voice freed; no division. */
#ifndef FMX_OPSTEPS_H
#define FMX_OPSTEPS_H
#include <stdint.h>
#include "fmx_attrs.h"
#include "fmx_lossy.h"

typedef struct {
    uint32_t load;        /* load-clock ticks this block will take, with the voices there are now            */
    uint32_t unit_q8;     /* ticks per cost unit per block, Q8 (at most FMX_OPS_UNIT_MAX)                    */
    uint32_t first;       /* a note starts simpler above this load; 0xFFFFFFFF = never (AUTO VOICE LIMIT off) */
    uint32_t count;       /* notes started simpler than the user's own settings ask, since switch-on         */
    uint32_t last_used;   /* ticks the block before had already used when it was planned                     */
    uint32_t thinned;     /* 1 = a simplified voice may still sound (legato keeps its operators then)        */
} fmx_ops_t;              /* 24 bytes */
extern fmx_ops_t g_fmx_ops;                       /* qmath.c. ctx: AUDIO only */
#define FMX_OPS_UNIT_MAX 0x02FFFFFFu              /* x 84 units (the dearest voice) stays in 32 bits */

#ifdef FMX_OPSTUDY                                /* the simulator tries other numbers (host/fmx_sim/song_ops.c) */
extern uint32_t g_ops_keep;
void fmx_ops_stat(uint32_t had, uint32_t kept);   /* ctx: AUDIO (PC only) */
#define FMX_OPS_KEEP g_ops_keep
#else
#define FMX_OPS_KEEP 2u                           /* 1 leaves mostly another sound, 3 saves next to nothing (the study) */
#define fmx_ops_stat(had, kept) ((void)0)
#endif

static inline FMX_RAMCODE uint32_t fmx_ops_popc(uint32_t m) { uint32_t n = 0; for (; m; m &= m - 1u) n++; return n; }

/* The operator limit for a note with `had` operators about to start: 0 = none. */
static inline FMX_RAMCODE uint32_t fmx_ops_limit(uint32_t had)    /* ctx: AUDIO */
{
    const uint32_t user = g_fmx_op_limit;
    const uint32_t full = (user != 0u && user < had) ? user : had;      /* what the user's settings ask for */
    if (full <= FMX_OPS_KEEP) return user;
    if (g_fmx_ops.load + (((9u * full + 6u) * g_fmx_ops.unit_q8) >> 8) <= g_fmx_ops.first) return user;   /* it fits in full */
    return FMX_OPS_KEEP;
}

/* `units` of cost (vp_units' scale) have come to the block. */
static inline FMX_RAMCODE void fmx_ops_more(uint32_t units)    /* ctx: AUDIO */
{
    g_fmx_ops.load += (units * g_fmx_ops.unit_q8) >> 8;
}

/* A note has started: had / kept = its operators before and after the limit, units = its cost. */
static inline FMX_RAMCODE void fmx_ops_started(uint32_t had, uint32_t limit, uint32_t kept, uint32_t units)    /* ctx: AUDIO */
{
    if (limit != g_fmx_op_limit) { g_fmx_ops.count++; g_fmx_ops.thinned = 1u; }
    fmx_ops_more(units);
    fmx_ops_stat(had, kept);
    (void)had; (void)kept;
}

/* A voice of that cost is gone: freed, or its place taken by the note that waited for it (voice_pool). */
static inline FMX_RAMCODE void fmx_ops_gone(uint32_t units)    /* ctx: AUDIO */
{
    const uint32_t t = (units * g_fmx_ops.unit_q8) >> 8;
    g_fmx_ops.load = g_fmx_ops.load > t ? g_fmx_ops.load - t : 0u;
}
#endif
