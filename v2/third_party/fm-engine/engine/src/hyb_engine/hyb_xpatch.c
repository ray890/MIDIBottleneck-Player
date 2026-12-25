/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_xpatch.c - the extension block and the per-part store (laws in hyb_xpatch.h).
 * PROVISIONAL names. Engine step 9, piece A; stage/commit added by the review fix (25 Nov 2026). */
#include "hyb_xpatch.h"

static hyb_xpatch_t s_xpart[HYB_XPART_MAX];     /* zero = never set = plain DX7. Live: written by commit (AUDIO) or before audio runs */
static hyb_xpatch_t s_xpend[HYB_XPART_MAX];     /* staged by MAIN for the part's next patch swap */
static volatile uint8_t s_xpend_ok[HYB_XPART_MAX];   /* 1 = s_xpend[part] waits for the swap */

void hyb_xpatch_clear(hyb_xpatch_t *p)
{
    p->version = 0;
    for (uint32_t i = 0; i < HYB_XP_OPS; i++) p->shape[i] = 0;
    p->noise_filt = 0;
    for (uint32_t i = 0; i < 8u; i++) p->reserved[i] = 0;
}

uint8_t hyb_xpatch_clamp(hyb_xpatch_t *p)
{
    uint8_t changed = 0;
    if (p->version > HYB_XP_VERSION) {              /* unknown version: plain */
        for (uint32_t i = 0; i < HYB_XP_SIZE; i++) {
            const uint8_t *b = (const uint8_t *)p;
            if (b[i]) changed++;
        }
        hyb_xpatch_clear(p);
        return changed;
    }
    for (uint32_t i = 0; i < HYB_XP_OPS; i++)
        if (p->shape[i] > HYB_XP_SHAPE_MAX) { p->shape[i] = 0; changed++; }
    if (p->noise_filt > HYB_XP_NOISE_MAX) { p->noise_filt = HYB_XP_NOISE_MAX; changed++; }
    for (uint32_t i = 0; i < 8u; i++)
        if (p->reserved[i]) { p->reserved[i] = 0; changed++; }
    return changed;
}

void hyb_xpatch_make(hyb_xpatch_t *p, const uint8_t shape[HYB_XP_OPS], uint8_t noise_filt)
{
    hyb_xpatch_clear(p);
    p->version = (uint8_t)HYB_XP_VERSION;
    for (uint32_t i = 0; i < HYB_XP_OPS; i++) p->shape[i] = shape[i];
    p->noise_filt = noise_filt;
    (void)hyb_xpatch_clamp(p);
}

uint8_t hyb_xpatch_valid(const hyb_xpatch_t *p)
{
    hyb_xpatch_t t = *p;
    return (uint8_t)(hyb_xpatch_clamp(&t) == 0);
}

uint8_t hyb_xpatch_is_plain(const hyb_xpatch_t *p)
{
    if (p->version != HYB_XP_VERSION) return 1;     /* never set or unknown version */
    for (uint32_t i = 0; i < HYB_XP_OPS; i++)
        if (p->shape[i] != 0) return 0;
    return 1;
}

void hyb_xpatch_pack(const hyb_xpatch_t *p, uint8_t out[HYB_XP_SIZE])
{
    out[0] = p->version;
    for (uint32_t i = 0; i < HYB_XP_OPS; i++) out[1u + i] = p->shape[i];
    out[7] = p->noise_filt;
    for (uint32_t i = 0; i < 8u; i++) out[8u + i] = p->reserved[i];
}

uint8_t hyb_xpatch_unpack(const uint8_t in[HYB_XP_SIZE], hyb_xpatch_t *p)
{
    p->version = in[0];
    for (uint32_t i = 0; i < HYB_XP_OPS; i++) p->shape[i] = in[1u + i];
    p->noise_filt = in[7];
    for (uint32_t i = 0; i < 8u; i++) p->reserved[i] = in[8u + i];
    return hyb_xpatch_clamp(p);
}

/* Before audio runs only (header): no reader can race it, so no ordering trick is needed (the old
   "version byte last" was not guaranteed by the compiler; review finding 2; the running path is
   stage + commit). */
void hyb_xpart_set(uint8_t part, const hyb_xpatch_t *p)
{
    if (part >= HYB_XPART_MAX) return;
    s_xpart[part] = *p;
    (void)hyb_xpatch_clamp(&s_xpart[part]);
}

void hyb_xpart_stage(uint8_t part, const hyb_xpatch_t *p)
{
    if (part >= HYB_XPART_MAX || p == (const hyb_xpatch_t *)0) return;
    s_xpend_ok[part] = 0u;
    s_xpend[part] = *p;
    (void)hyb_xpatch_clamp(&s_xpend[part]);
    s_xpend_ok[part] = 1u;      /* published to the audio side by the swap's ctl_post (release) */
}

/* field by field: no struct copy in RAM code */
FMX_RAMCODE void hyb_xpart_commit(uint8_t part)
{
    hyb_xpatch_t *d;
    const hyb_xpatch_t *s;
    uint32_t i;
    if (part >= HYB_XPART_MAX || s_xpend_ok[part] == 0u) return;
    d = &s_xpart[part];
    s = &s_xpend[part];
    d->version = s->version;
    for (i = 0u; i < HYB_XP_OPS; i++) d->shape[i] = s->shape[i];
    d->noise_filt = s->noise_filt;
    for (i = 0u; i < 8u; i++) d->reserved[i] = s->reserved[i];
    s_xpend_ok[part] = 0u;
}

const hyb_xpatch_t *hyb_xpart_get(uint8_t part)
{
    return part < HYB_XPART_MAX ? &s_xpart[part] : (const hyb_xpatch_t *)0;
}

void hyb_xpart_reset(void)
{
    for (uint32_t i = 0; i < HYB_XPART_MAX; i++) {
        hyb_xpatch_clear(&s_xpart[i]);
        hyb_xpatch_clear(&s_xpend[i]);
        s_xpend_ok[i] = 0u;
    }
}

/* version 0 reads as plain everywhere (hyb_xpart_plain / _shape); a staged block is dropped too, so a late commit
   cannot bring the old shapes back. Field by field, no struct copy in RAM code. */
FMX_RAMCODE void hyb_xpart_to_plain(uint8_t part)
{
    uint32_t i;
    if (part >= HYB_XPART_MAX) return;
    s_xpend_ok[part] = 0u;
    s_xpart[part].version = 0u;
    for (i = 0u; i < HYB_XP_OPS; i++) s_xpart[part].shape[i] = 0u;
    s_xpart[part].noise_filt = 0u;
}

FMX_RAMCODE uint32_t hyb_xpart_shape(uint8_t part, uint8_t op)
{
    if (part >= HYB_XPART_MAX || op >= HYB_XP_OPS) return 0;
    if (s_xpart[part].version != HYB_XP_VERSION) return 0;
    return s_xpart[part].shape[op];
}

FMX_RAMCODE uint32_t hyb_xpart_plain(uint8_t part)
{
    if (part >= HYB_XPART_MAX) return 1;
    if (s_xpart[part].version != HYB_XP_VERSION) return 1;
    for (uint32_t i = 0; i < HYB_XP_OPS; i++)
        if (s_xpart[part].shape[i] != 0) return 0;
    return 1;
}
