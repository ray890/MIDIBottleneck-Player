/* preset_factory.c - our own decoder of stock's packed factory bank (fm_factory.inc, Apache-2.0).
 *
 * Format (as firmware/tests/fm/gen_factory_raw.py decodes it):
 * a byte k below 128 is a literal; k >= 128 starts a copy of (k - 128 + 3) bytes from dist bytes back,
 * where dist = next & 127, and when that byte's top bit is set, a further byte gives dist's bits 7 and up.
 * preset_factory_voice() runs in MAIN for every program change to bank 0 and for the factory-bank export
 * (one voice per pass there, see preset_tx.c); the packed table stays in flash. */
#include "preset_factory.h"

#include "../../third_party/mvave_dx7/apache/fm_factory.inc"   /* static const uint8_t factory_packed[] */

int32_t preset_factory_decode(uint8_t *out, uint32_t cap)    /* ctx: ANY (pure) */
{
    uint32_t i = 0u, o = 0u;
    const uint32_t n = (uint32_t)sizeof factory_packed;
    if (cap > PRESET_FACTORY_BYTES) cap = PRESET_FACTORY_BYTES;
    while (i < n && o < cap) {
        uint32_t k = factory_packed[i++];
        if (k < 128u) {
            out[o++] = (uint8_t)k;
        } else {
            uint32_t lo, dist, len;
            if (i >= n) return -1;
            lo = factory_packed[i++];
            dist = lo & 127u;
            if (lo & 128u) {
                if (i >= n) return -1;
                dist |= (uint32_t)factory_packed[i++] << 7;
            }
            if (dist == 0u || dist > o) return -1;
            for (len = k - 128u + 3u; len && o < cap; len--, o++) out[o] = out[o - dist];
        }
    }
    return (int32_t)o;
}

/* Cursors still to resolve, sorted by output position: pos = the position the byte comes from now,
 * slot = where it goes in out[]. MAIN only (not re-entrant). */
static uint16_t s_cpos[128];
static uint8_t  s_cslot[128];

int32_t preset_factory_voice(uint8_t v, uint8_t *out)    /* ctx: MAIN */
{
    const uint32_t n = (uint32_t)sizeof factory_packed;
    uint32_t cnt = 128u, c;
    if (v >= PRESET_FACTORY_VOICES) return -1;
    for (c = 0u; c < 128u; c++) { s_cpos[c] = (uint16_t)((uint32_t)v * 128u + c); s_cslot[c] = (uint8_t)c; }
    while (cnt != 0u) {
        uint32_t i = 0u, o = 0u, keep = 0u;
        c = 0u;
        /* one scan: every cursor inside a literal is resolved, inside a copy it steps back by dist */
        while (c < cnt) {
            uint32_t k, len, dist = 0u;
            if (i >= n) return -1;                       /* the data ends before the cursor */
            k = factory_packed[i++];
            if (k < 128u) {
                len = 1u;
            } else {
                uint32_t lo;
                if (i >= n) return -1;
                lo = factory_packed[i++];
                dist = lo & 127u;
                if (lo & 128u) {
                    if (i >= n) return -1;
                    dist |= (uint32_t)factory_packed[i++] << 7;
                }
                if (dist == 0u || dist > o) return -1;
                len = k - 128u + 3u;
            }
            while (c < cnt && (uint32_t)s_cpos[c] < o + len) {
                if (dist == 0u) {
                    out[s_cslot[c]] = (uint8_t)k;
                } else {
                    s_cpos[keep] = (uint16_t)(s_cpos[c] - dist);
                    s_cslot[keep] = s_cslot[c];
                    keep++;
                }
                c++;
            }
            o += len;
        }
        /* the cursors that stepped back: insertion sort by position for the next scan */
        for (c = 1u; c < keep; c++) {
            uint16_t p = s_cpos[c];
            uint8_t  s = s_cslot[c];
            uint32_t j = c;
            while (j > 0u && s_cpos[j - 1u] > p) { s_cpos[j] = s_cpos[j - 1u]; s_cslot[j] = s_cslot[j - 1u]; j--; }
            s_cpos[j] = p; s_cslot[j] = s;
        }
        cnt = keep;
    }
    return 128;
}
