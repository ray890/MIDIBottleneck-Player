/* SPDX-License-Identifier: Apache-2.0 */
/* fmx_mem.h - byte copy and clear for RAM code (audio path), which may not call libc's memcpy or
 * memset (those live in flash). The stores are volatile so the compiler cannot turn the loop back
 * into a memcpy/memset call. Always inlined, so no second copy of the code in flash. Used only on
 * small objects (an envelope, a controller block); not for bulk data. */
#ifndef FMX_MEM_H
#define FMX_MEM_H
#include "fmx_types.h"

static inline FMX_ALWAYS_INLINE void fmx_copy_ram(void *dst, const void *src, uint32_t n)
{
    volatile uint8_t *d = dst;   /* implicit conversion from void *: no cast */
    const uint8_t *s = src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static inline FMX_ALWAYS_INLINE void fmx_zero_ram(void *dst, uint32_t n)
{
    volatile uint8_t *d = dst;
    for (uint32_t i = 0; i < n; i++) d[i] = 0u;
}

#endif
