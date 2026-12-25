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
/* fmx_attrs.h - placement and inlining macros. The only file allowed compiler-specific syntax.
   On the host (PC build) they are empty (FMX_FAR is a plain call). The device build (FMX_DEVICE_BUILD,
   from fm1.toml o2_cflags and app.c) uses the pinned board layer's sections (fm1-base 565fafe;
   open item O-01-5, settled by the RAM-placement package 2026-11-21):

   FMX_RAMCODE  a function that runs from RAM: section .app_ram, the board's PLAT_RAM_CODE (include/plat.h),
                copied at boot into RAMTEXT (32 KiB, shared with the board's own .ram_text: device/app.ld).
                It may call only RAM code (other FMX_RAMCODE functions), directly, never through a pointer
                and never a flash (XIP) function: the board's build checks it over the disassembly
                (tools/ramcode.py). That includes the compiler's own calls (memcpy for a struct copy) and a
                static inline helper kept out of line: a helper RAM code calls is FMX_RAMCODE itself.
   FMX_RAMDATA  a constant table the RAM code reads: section .data.fmx_ramdata, which the board's linker
                script puts in .data (RAM, copied at boot), so a table read is never a flash read.
                Only for const objects: on JieLi clang a const and a mutable object in one named section
                in one file is a "section type conflict". Mutable objects need no macro: .data and .bss
                are RAM already.
   FMX_POOL     a big mutable zero-initialised buffer placed in the board's 344 KB pool (section .pool, the board's
                PLAT_POOL: same on-chip SRAM, zeroed at boot, no initialiser allowed) instead of the 98 KB .bss.
                For buffers the audio path does not touch. See handover/ram-free.md.
   FMX_FAR(fn)  calls fn through a pointer the compiler cannot turn back into a direct call: how flash code
                calls RAM code (RAM and flash are about 4 MiB apart, beyond a direct call's reach of +-2 MiB;
                the board's check refuses a direct call either way). The board's PLAT_FAR, spelled here.
                Usage: FMX_FAR(fn)(args). Only from flash code; RAM code calls RAM code directly.
   FMX_NOINLINE a function the optimiser keeps out of line (rule R7's q_mul_* helpers). */
#ifndef FMX_ATTRS_H
#define FMX_ATTRS_H

#if defined(FMX_DEVICE_BUILD)
  #define FMX_RAMCODE   __attribute__((section(".app_ram")))
  #define FMX_RAMDATA   __attribute__((section(".data.fmx_ramdata")))
  #define FMX_POOL      __attribute__((section(".pool")))
  #define FMX_NOINLINE  __attribute__((noinline))
  #define FMX_ALWAYS_INLINE __attribute__((always_inline))   /* a header helper used by RAM and flash code */
  static inline __attribute__((always_inline)) void *fmx_far_ptr_(void *fn)
  {
      void *volatile held = fn;       /* read back from memory: the compiler no longer knows the target */
      return held;
  }
  #define FMX_FAR(fn)   ((__typeof__(&(fn)))fmx_far_ptr_((void *)&(fn)))
#else
  #define FMX_RAMCODE
  #define FMX_RAMDATA
  #define FMX_POOL
  #define FMX_NOINLINE
  #define FMX_ALWAYS_INLINE
  #define FMX_FAR(fn)   (&(fn))
#endif

#endif /* FMX_ATTRS_H */
