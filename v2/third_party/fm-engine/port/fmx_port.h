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
/* fmx_port.h - force-included into every engine file of the portable package (gcc: -include port/fmx_port.h;
 * MSVC: /FI port\fmx_port.h). Own code, GPL-3.0-only like the package.
 *
 * The device-only macros: the engine's placement macros (FMX_RAMCODE, FMX_RAMDATA, FMX_POOL, FMX_FAR,
 * FMX_NOINLINE in core/fmx_attrs.h) are already empty, or a plain call, unless FMX_DEVICE_BUILD is defined; the
 * memory-order helpers of core/spsc.h and event_queue.h use GCC's __atomic builtins on the PC. So for GCC (Linux,
 * MinGW for modern Windows, the Windows 98 i586 MinGW) this header only makes sure the device build is off.
 *
 * MSVC (modern Windows and XP builds of MIDIBottleneck Player): checked with clang in Microsoft mode only
 * (build.sh step 7), never with Microsoft's own compiler. The engine uses __attribute__((weak)) for
 * optional hooks, __attribute__((__may_alias__)), an __asm__ compiler barrier and GCC __atomic builtins; the
 * section below maps them. Without weak symbols every hook must then be defined once (the package defines
 * them all). */
#ifndef FMX_PORT_H
#define FMX_PORT_H

#ifdef FMX_DEVICE_BUILD
#error "fmx_port.h: the portable package is never a device build"
#endif
#define FMX_PORTABLE 1
#if defined(FMSYNTH_QUEUE_ONE_THREAD) && FMSYNTH_QUEUE_ONE_THREAD && !(defined(FMSYNTH_PC_PROFILE) && FMSYNTH_PC_PROFILE)
#error "fmx_port.h: -DFMSYNTH_QUEUE_ONE_THREAD=1 needs the PC profile (-DFMSYNTH_PC_PROFILE=1) and its one-thread contract"
#endif
/* The package's render drops the speaker path's output (fmsynth.c render_block), so with the computer copy taken
   before the equalizer (copy position 0) audio_out.c's master_stage skips the speaker path's limiter, knob step and
   clipping. Same copy (its own limiter still runs, N40), less work. Never defined for the FM-1 (this file is force-included by the package build only). */
#define FMX_PC_SKIP_SPEAKER_PATH 1
/* The player's level meter (local change): while on, audio_out.c hands each quantum of the copy to
   fmx_meter_tap() (port/fmsynth.c) just before the limiter and the cut to full scale. Reads only; off = one test
   per quantum. */
#include <stdint.h>
extern uint8_t g_fmx_meter_on;
void fmx_meter_tap(const int32_t *l, const int32_t *r, uint32_t n);
/* the sine step reads one 128 KB table (fm_sin.h, fm_math.c) instead of a second table, a variable shift
   and a sign fold; the same value bit for bit. PC package only (the FM-1 keeps its RAM). Not on Android or ARM:
   measured the LG G6 11-14 % slower with it (arm64 and armeabi-v7a, 12-06; the table does not fit a
   phone's small data cache, a guess), so phones keep the small table. */
#if !defined(__ANDROID__) && !defined(__arm__) && !defined(__aarch64__) && !defined(_M_ARM) && !defined(_M_ARM64)
#define FMX_SIN_BIG 1
#endif

/* FM Core phase 1, the PC profile (-DFMSYNTH_PC_PROFILE=1; research/19 section 4, blueprint 4.2-4.5). The engine's
 * limits become build options; each can also be set on its own (-DVOICE_MAX=64 ...). Defaults here equal the FM-1's
 * values except where noted: the profile's "no message limit" comes from fmsynth.c's apply-and-refill, not from bigger
 * queues, so the queues keep their FM-1 sizes (the merge index is 8-bit: EVQ_EXT_SLOTS at most 256). */
#if defined(FMSYNTH_PC_PROFILE) && FMSYNTH_PC_PROFILE
  #ifndef VOICE_MAX
    #define VOICE_MAX 32u          /* -DVOICE_MAX=64 for a desktop build: up to 254 a fixed pool; 255..65535 a pool
                                      reserved at run time for the voice limit (vp_idx.h, fmsynth_voice_pool()) */
  #endif
  #ifndef FMX_VOICE_CAP_MAX
    #define FMX_VOICE_CAP_MAX VOICE_MAX   /* the voice-limit setting's maximum follows the pool */
  #endif
  /* drop 2: channel messages go from fmsynth_event() to the engine without being packed as USB-MIDI packets
     (midi_in.c's second read loop, hal_midi_read_direct in fmsynth.c). Never defined for the FM-1. */
  #define MIDI_IN_DIRECT 1
  /* 12-10: a separate load clock (engine hal/hal.h). The time measurements of the telemetry and of the automatic
     voice limit (the governor) read hal_load_ticks24(), which fmsynth.c answers from the host's clock when one is
     set (fmsynth_set_load_clock) and from the sample count otherwise (the behaviour before). Event timing keeps
     the sample count. Never defined for the FM-1, nor for the package's builds without the PC profile. */
  #define FMX_LOAD_CLOCK 1
  /* 12-11: -DFMSYNTH_QUEUE_ONE_THREAD=1 leaves the memory barriers of the engine's event queue out (event_queue.h
     FMX_EVQ_ONE_THREAD). The queue's writer and reader both run inside the calls of the one-thread contract
     (fmsynth.h), never at the same time, so the barriers order nothing. Default 0: barriers kept, as on the FM-1. */
  #if defined(FMSYNTH_QUEUE_ONE_THREAD) && FMSYNTH_QUEUE_ONE_THREAD
    #define FMX_EVQ_ONE_THREAD 1
  #endif
  /* drop 2: per-stage times and program-change counts (-DFMSYNTH_STAGE_TIMES=1; default 0 = no code at all). The
     engine files mark stage ends with FMX_PROBE(stage) and events with FMX_COUNT(what); without this switch each
     file's own default makes both ((void)0), so the FM-1's code and the default package build are unchanged. With
     it, a probe costs one test of the host's clock pointer while no clock is set (fmsynth_set_clock). */
  #if defined(FMSYNTH_STAGE_TIMES) && FMSYNTH_STAGE_TIMES
    #include <stdint.h>
    /* drop 3: the effects split into CHORUS (the insert chain: chorus, distortion, filter, phaser; fx/fx.c),
       DELAY, REVERB and EFFECTS (the rest: the DC blocker); same order as fmsynth.h's FMSYNTH_STAGE_* */
    enum { FMX_ST_INTAKE, FMX_ST_MAIN, FMX_ST_DRAIN, FMX_ST_PLAN, FMX_ST_VOICES, FMX_ST_CHORUS, FMX_ST_DELAY,
           FMX_ST_REVERB, FMX_ST_EFFECTS, FMX_ST_OUT, FMX_ST_END, FMX_ST_N };
    /* drop 3: PROG_REUSED (a program change that needed no sound prepared), VOICE_STOLEN, VOICE_REUSED, VOICE_SHED */
    enum { FMX_CN_PROG_CHANGE, FMX_CN_PROG_LOAD, FMX_CN_PROG_REUSED, FMX_CN_VOICE_STOLEN, FMX_CN_VOICE_REUSED,
           FMX_CN_VOICE_SHED };
    extern uint32_t (*fmx_probe_clock)(void);
    void fmx_probe_mark(unsigned stage);
    void fmx_probe_count(unsigned what);
    #define FMX_PROBE(st) do { if (fmx_probe_clock) fmx_probe_mark((unsigned)FMX_ST_##st); } while (0)
    #define FMX_COUNT(w)  fmx_probe_count((unsigned)FMX_CN_##w)
  #endif
#endif

/* MinGW (Windows 98 i586, Windows 95 i386, modern Windows): the GM hooks of gm/gm_hooks.h become plain declarations.
 * The PE/COFF linker binds a weak reference to a weak-only definition only when the defining file comes earlier on
 * the command line, else to address 0 (Trial 15: the GM SOUNDS setting was lost). Plain declarations bind in any
 * order, and a hook no file defines fails the link instead of becoming a jump to 0. build.sh's hookcheck verifies
 * every Windows exe. */
#if defined(__MINGW32__)
  #define GM_HOOK_WEAK
  /* the engine's "hook present?" guards (GM_ON(), GM_HYB_REC() ...) are then always true: expected, not worth a warning */
  #pragma GCC diagnostic ignored "-Waddress"
#endif

/* Microsoft's compiler (drop 2, step A). FMX_EMULATE_MSVC: build.sh's check, clang in Microsoft mode, takes this
 * branch too (clang itself understands the GCC forms, so without it the branch would never be seen there).
 * - __attribute__((...)) vanishes (weak hooks become plain declarations, as under MinGW above; may_alias: MSVC does
 *   no type-based alias optimisation).
 * - the compiler barrier `__asm__ __volatile__("" ::: "memory")` (spsc.h, device branch only; port/fmsynth.c uses
 *   FMX_COMPILER_BARRIER below): __asm__ vanishes and __volatile__(...) becomes MSVC's compiler barrier. The old
 *   `#define __asm__(x)` missed it, because __volatile__ stands between the name and the bracket.
 * - the GCC __atomic builtins of spsc.h and event_queue.h (their non-device branch): x86 and x64 keep loads and
 *   stores in order (acquire / release cost nothing there), so a compiler barrier around a volatile access gives
 *   the same ordering; the full fence is a locked exchange. Valid for x86 and x64 only (not ARM64). */
#if defined(_MSC_VER) && (!defined(__clang__) || defined(FMX_EMULATE_MSVC))
  /* the two compiler intrinsics used below, declared as <intrin.h> does (no header needed) */
  void _ReadWriteBarrier(void);
  long _InterlockedExchange(long volatile *target, long value);
  #if !defined(__clang__)
    #pragma intrinsic(_ReadWriteBarrier, _InterlockedExchange)
  #endif
  #if !defined(_M_IX86) && !defined(_M_X64)
    #error "fmx_port.h: the MSVC atomics below are written for x86 and x64 only"
  #endif
  #define __attribute__(x)
  #define __asm__
  #define __volatile__(...)              _ReadWriteBarrier()
  #define FMX_COMPILER_BARRIER()         _ReadWriteBarrier()
  #include <stdint.h>
  /* the value is read as the argument, then the barrier: no later access moves before the load (acquire). The
     engine loads only 16- and 32-bit unsigned counters and 32-bit event words this way. */
  static __inline uint32_t fmx_msvc_acquire_(uint32_t v) { _ReadWriteBarrier(); return v; }
  #define __atomic_load_n(p, o)          fmx_msvc_acquire_((uint32_t)*(p))
  #define __atomic_store_n(p, v, o)      do { _ReadWriteBarrier(); *(p) = (v); _ReadWriteBarrier(); } while (0)
  #define __atomic_thread_fence(o)       do { long fmx_fence_ = 0; (void)_InterlockedExchange(&fmx_fence_, 1); } while (0)
  #if !defined(__clang__)
    #define inline __inline
  #endif
#else
  #define FMX_COMPILER_BARRIER()         __asm__ __volatile__("" ::: "memory")
#endif

#endif
