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
/* spsc.h - generic one-writer-one-reader ring (blueprint section 1, WP-01-2).
 *
 * Used by g_ctlq, g_notifyq, g_uiq and the SysEx rings (rule R3). Lock-free:
 * the head index is written only by the writer, the tail only by the reader.
 * Both indices run freely over 0..65535; the slot is (index & (slots - 1)).
 * Limits: slots is a power of two, 1..32768; slot_bytes >= 1.
 * No allocation (R2), no 64-bit arithmetic (R7): only 16- and 32-bit math.
 *
 * ORDERING. The writer must publish the new head only after the slot bytes
 * are written; the reader must release the slot (new tail) only after it has
 * copied the slot bytes out. That needs two things:
 *   - the compiler must not move slot accesses across the index access, and
 *   - the processor (and the other core's view of memory) must not either.
 * The index accesses below go through three macros so that section 1's owner
 * can set the device spelling in one place:
 *
 *   SPSC_LOAD_ACQUIRE(p)     read *p; later memory accesses stay after it
 *   SPSC_STORE_RELEASE(p, v) write *p = v; earlier memory accesses stay before it
 *   SPSC_FENCE()             full barrier used by the two macros on the device
 *
 * Host build (gcc/clang, not FMX_DEVICE_BUILD): GCC __atomic builtins with
 * acquire/release. This is exactly correct under the C11 memory model and is
 * understood by ThreadSanitizer.
 *
 * Device build (FMX_DEVICE_BUILD, JieLi AC791N, pi32v2): volatile access plus
 * SPSC_FENCE() before a release store and after an acquire load.
 *   - Same core (MAIN/PUMP thread vs AUDIO interrupt; every ring in R3 is of
 *     this kind today): a compiler barrier is sufficient, because one core
 *     always sees its own stores in program order. [ESTIMATE: assumes pi32v2
 *     has no write buffer that an interrupt on the same core can bypass.]
 *   - Across the two cores (any ring touched by CORE1): a compiler barrier is
 *     NOT known to be enough. fm1-base calls plat_cpu2_sync() between a write
 *     and a dependent read on the other core [DOC: fm1-base, see R4]. Until
 *     WP-01-7 / G-01-4 measures it, define SPSC_HW_SYNC() to that call (or the
 *     pi32v2 sync instruction it wraps) for any build where a ring crosses
 *     cores. Default below: compiler barrier only, with SPSC_HW_SYNC() empty.
 *   TO CONFIRM ON THE DEVICE (section 1 owner, WP-01-7):
 *     1. the pi32v2 instruction or SDK call that orders stores and loads
 *        between the two cores, and whether caches on core 1 need cleaning;
 *     2. that an aligned 16-bit store/load is a single instruction (no tearing);
 *     3. that the device compiler honours  __asm__ volatile("" ::: "memory").
 */
#ifndef SPSC_H
#define SPSC_H

#include "fmx_types.h"   /* <stdint.h>, fmx_attrs.h */

/* ---- ordering macros ---------------------------------------------------- */
#ifdef FMX_DEVICE_BUILD
  #ifndef SPSC_HW_SYNC
    #define SPSC_HW_SYNC()          ((void)0)  /* cross-core: set to plat_cpu2_sync() or the sync instruction */
  #endif
  #define SPSC_COMPILER_BARRIER()   __asm__ __volatile__("" ::: "memory")
  #define SPSC_FENCE()              do { SPSC_COMPILER_BARRIER(); SPSC_HW_SYNC(); SPSC_COMPILER_BARRIER(); } while (0)
  #define SPSC_LOAD_ACQUIRE(p)      spsc_load_acq_dev_(p)
  #define SPSC_STORE_RELEASE(p, v)  do { SPSC_FENCE(); *(p) = (uint16_t)(v); } while (0)
  static inline FMX_ALWAYS_INLINE uint16_t spsc_load_acq_dev_(const volatile uint16_t *p)
  {
      uint16_t v = *p;
      SPSC_FENCE();
      return v;
  }
#else
  #define SPSC_FENCE()              __atomic_thread_fence(__ATOMIC_SEQ_CST)
  #define SPSC_LOAD_ACQUIRE(p)      __atomic_load_n((p), __ATOMIC_ACQUIRE)
  #define SPSC_STORE_RELEASE(p, v)  __atomic_store_n((p), (uint16_t)(v), __ATOMIC_RELEASE)
#endif

/* ---- the ring ----------------------------------------------------------- */
typedef struct {
    volatile uint16_t head;     /* written only by the writer: next slot to fill  */
    volatile uint16_t tail;     /* written only by the reader: next slot to empty */
    uint16_t          mask;     /* slots - 1; set by spsc_init, then read-only     */
    uint16_t          slot_bytes;
    uint8_t          *storage;  /* slots * slot_bytes bytes, owned by the caller   */
} spsc_t;

/* ctx: INIT. Before either side runs. storage holds slots * slot_bytes bytes;
   slots must be a power of two from 1 to 32768 and slot_bytes at least 1;
   otherwise the ring is marked unusable (storage NULL) and push/pop return -1. */
void spsc_init(spsc_t *q, void *storage, uint16_t slot_bytes, uint16_t slots);

/* ctx: the ring's one writing context. Copies slot_bytes bytes from item.
   Returns 0, or -1 when full (nothing written). */
int spsc_push(spsc_t *q, const void *item);

/* ctx: the ring's one reading context. Copies slot_bytes bytes into item.
   Returns 0, or -1 when empty (item untouched). */
int spsc_pop(spsc_t *q, void *item);

/* ctx: writer or reader. Items waiting. Exact for the caller's own side's view:
   the writer may see fewer free slots than there are, the reader fewer items
   than there are, never the other way round. */
uint16_t spsc_count(const spsc_t *q);

#endif /* SPSC_H */
