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
/* vp_idx.h - the voice pool's size and the types of voice numbers and voice counts (bigpool, 30 Nov 2026).
 * The FM-1 never defines VOICE_MAX: 32 voices, and every voice number and count is one byte, as before.
 * Narrow pool (VOICE_MAX 1..254, the FM-1 and PC builds that choose it): one-byte numbers, 0xFF = "no voice",
 * every pool array static and VOICE_MAX long; VP_SLOTS is the constant VOICE_MAX.
 * Wide pool (bigpool part b, PC only, VOICE_MAX 255..65535): two-byte numbers, 0xFFFF = "no voice" (voice numbers
 * run 0..65534, so 65,535 voices fit), and the pool's arrays are reserved at run time for the voices the setting
 * asks for (project decision of 30 Nov): VOICE_MAX is then only the largest size allowed, VP_SLOTS the size reserved
 * now (g_vpool.nslots). The PC package does the reserving (port/fmsynth.c, vpool_reserve), outside the render. */
#ifndef VP_IDX_H
#define VP_IDX_H
#include "../core/fmx_types.h"
#ifndef VOICE_MAX                      /* a build option only for the PC package (FM Core); the FM-1 never defines it */
#define VOICE_MAX            32u       /* physical voices; gate G-01-5 may confirm; section 9 may raise */
#endif
#if VOICE_MAX > 65535u
#error "vp_idx.h: VOICE_MAX is at most 65535 (two-byte voice numbers, 0xFFFF = no voice)"
#endif
#if VOICE_MAX < 1u
#error "vp_idx.h: VOICE_MAX must be at least 1"
#endif
#if VOICE_MAX > 254u
#if defined(FMX_DEVICE_BUILD)
#error "vp_idx.h: the wide (run-time reserved) voice pool is for the PC package only"
#endif
#define VP_WIDE              1
typedef uint16_t vp_idx_t;             /* a voice number (slot), or VP_NONE */
typedef uint16_t vp_cnt_t;             /* a number of voices, 0..VOICE_MAX */
#define VP_NONE              0xFFFFu   /* "no voice" in every voice-number field */
#define VP_SLOTS             (g_vpool.nslots)   /* slots reserved now (port/fmsynth.c vpool_reserve) */
#else
#define VP_WIDE              0
typedef uint8_t  vp_idx_t;             /* a voice number (slot), or VP_NONE */
typedef uint8_t  vp_cnt_t;             /* a number of voices, 0..VOICE_MAX */
#define VP_NONE              0xFFu     /* "no voice" in every voice-number field */
#define VP_SLOTS             VOICE_MAX /* the fixed pool */
#endif
/* a pool array: static and VOICE_MAX long (narrow), or reserved at run time with VP_SLOTS entries (wide) */
#if VP_WIDE
#define VP_ARR(type, name)   type *name
#else
#define VP_ARR(type, name)   type name[VOICE_MAX]
#endif
#endif
