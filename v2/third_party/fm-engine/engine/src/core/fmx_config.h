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
/* fmx_config.h - global configuration constants (blueprint section 1.4). */
#ifndef FMX_CONFIG_H
#define FMX_CONFIG_H

/* UNRESTRICTED (R248, R251; 24 Dec): the prototype stage's measuring mode. 0 removes all of it (row, sign, command
   0x0305, code). To be removed after the prototype stage. */
#ifndef FMX_UNRESTRICTED
#define FMX_UNRESTRICTED 1
#endif

/* The engine's sample rate, chosen when the program is built (port step W1, decided by delegation 11-25).
   The device firmware is always 44,100 Hz (the default). 22,050 Hz is for the portable package only (the
   Windows 98 build): the processing step (quantum) keeps its duration of 1.451 ms, so it holds 32 frames
   instead of 64, and every per-quantum value (envelopes, LFOs, glides, fades, timing) stays as it is; only
   the per-sample values change with the rate. One rate per program build. */
#ifdef FMX_RUNTIME_RATE
/* Portable package only (port step "any rate", 11-25): the rate is chosen at start-up (fmsynth_init, 8,000 ..
   96,000 Hz). The quantum keeps its 1.451 ms; its frame count g_fmx_q is set by the package before every block
   (both quanta of a block equal; on average 64 x rate / 44,100). FMX_RATE_HZ, FMX_RATE_DIV, FMX_QUANTUM_LOG2
   and FMX_FRAME_TICKS24 do not exist in this mode, so every use must be written for it. Never in the device. */
#ifdef FMX_DEVICE_BUILD
#error "FMX_RUNTIME_RATE is for the portable package only"
#endif
#include <stdint.h>
extern uint32_t g_fmx_rate_hz;          /* the chosen sample rate */
extern uint32_t g_fmx_q;                /* frames in the current quantum (11 .. 140) */
extern uint32_t g_fmx_ramp_in, g_fmx_ramp_out;   /* ceil(32768 / q), ceil(16384 / q) */
/* per-sample values worked out at start-up by the package (port/fmx_rate.c, fmx_rate_set) */
extern uint32_t g_fmx_tone_step;        /* test tone 440 Hz: 440 x 2^32 / rate */
extern uint32_t g_fmx_lim_hold;         /* limiter hold, samples: round(1,024 x rate / 44,100) (23.2 ms) */
extern uint32_t g_fmx_lim_rel;          /* limiter release time constant, samples: round(4,096 x rate / 44,100) */
extern int32_t  g_fmx_ch_center;        /* chorus centre delay 10 ms, Q16 samples */
extern int32_t  g_fmx_ch_depth;         /* chorus depth 6 ms, Q4 samples */
extern int32_t  g_fm_freq_adj;          /* fm_freq: 1 below about 16,385 Hz (table halved to stay in 32 bits) */
#define FMX_RATE_MIN_HZ         8000u
#define FMX_RATE_MAX_HZ         96000u
#define FMX_QMAX                140u     /* the largest quantum: 64 x 96,000 / 44,100 = 139.3, rounded up */
#define FM_QUANTUM_FRAMES       g_fmx_q
#define AUDIO_BLOCK_FRAMES      (2u * g_fmx_q)
#define AUDIO_BLOCK_MAX         (2u * FMX_QMAX)
#define FMX_QUANTUM_TICKS24     34816u   /* 1.451 ms in 24 MHz ticks, at every rate */
#define AUDIO_BLOCK_TICKS24     69632u
#define FMX_RATE_NOMINAL_HZ     g_fmx_rate_hz
#define FM_RAMP_IN_STEP         g_fmx_ramp_in
#define FM_RAMP_OUT_STEP        g_fmx_ramp_out
/* floor(x / q): the quantum's per-sample share (x >> FMX_QUANTUM_LOG2 in the fixed-rate builds) */
static inline int32_t fmx_qdiv(int32_t x)
{
    int32_t q = (int32_t)g_fmx_q;
    return x >= 0 ? x / q : -((-x + q - 1) / q);
}
#define FMX_QDIV(x)             fmx_qdiv(x)
#define FMX_QINT                ((int)g_fmx_q)      /* the engines' quantum as an int */
#define FMX_QINT_MAX            ((int)FMX_QMAX)     /* the engines' work-area size */
#else
#ifndef FMX_RATE_HZ
#define FMX_RATE_HZ             44100u
#endif
#if FMX_RATE_HZ == 44100
#define FMX_QUANTUM_LOG2        6        /* FM_QUANTUM_FRAMES = 1 << FMX_QUANTUM_LOG2 */
#define FM_QUANTUM_FRAMES       64u      /* FM engine's internal step (1.451 ms) */
#define FMX_FRAME_TICKS24       544u     /* 24 MHz timer ticks per sample: true rate 24e6/544 Hz */
#ifndef AUDIO_BLOCK_FRAMES
#define AUDIO_BLOCK_FRAMES      128u     /* 64 allowed; always a multiple of FM_QUANTUM_FRAMES (gate G-01-7) */
#endif
#elif FMX_RATE_HZ == 22050
#define FMX_QUANTUM_LOG2        5
#define FM_QUANTUM_FRAMES       32u      /* the same 1.451 ms at half the rate */
#define FMX_FRAME_TICKS24       1088u    /* true rate 24e6/1088 = 22,058.8 Hz */
#ifndef AUDIO_BLOCK_FRAMES
#define AUDIO_BLOCK_FRAMES      64u      /* the same 2.902 ms as 128 frames at 44,100 Hz */
#endif
#else
#error "FMX_RATE_HZ: only 44100 and 22050 are supported"
#endif
#define FMX_RATE_NOMINAL_HZ     FMX_RATE_HZ   /* nominal sample rate */
/* The voices' onset fade-in (fm_voice, hyb_voice, hyb_xvoice) reaches full level (ramp 32768) in one
   quantum, the fade-out from full level (r >> 7 = 256) in two: the per-sample steps of the ramp. */
#define FM_RAMP_IN_STEP         (32768u >> FMX_QUANTUM_LOG2)   /* 512 at 44,100 Hz */
#define FM_RAMP_OUT_STEP        (16384u >> FMX_QUANTUM_LOG2)   /* 256 at 44,100 Hz */
#define FMX_RATE_DIV            (44100u / FMX_RATE_HZ)   /* 1 at 44,100 Hz, 2 at 22,050 Hz */
#define AUDIO_BLOCK_TICKS24     (FMX_FRAME_TICKS24 * AUDIO_BLOCK_FRAMES)
#define FMX_QUANTUM_TICKS24     (FM_QUANTUM_FRAMES * FMX_FRAME_TICKS24)
#define FMX_QMAX                FM_QUANTUM_FRAMES      /* array sizes: the quantum (fixed in these builds) */
#define AUDIO_BLOCK_MAX         AUDIO_BLOCK_FRAMES
#define FMX_QDIV(x)             ((x) >> FMX_QUANTUM_LOG2)
#define FMX_QINT                (1 << FMX_QUANTUM_LOG2)
#define FMX_QINT_MAX            (1 << FMX_QUANTUM_LOG2)
#if (AUDIO_BLOCK_FRAMES % FM_QUANTUM_FRAMES) != 0
#error "AUDIO_BLOCK_FRAMES must be a multiple of FM_QUANTUM_FRAMES"
#endif
#endif /* FMX_RUNTIME_RATE */
#define FMX_TIMER_HZ            24000000u

#define FMX_OUT_Q23_MIN         (-8388608)
#define FMX_OUT_Q23_MAX         8388607

/* Octave range of the FM-1's keys, -3..+3 (user decision "3 octaves would be fine"). One constant for the
   settings table, the keys and the screen. */
#define FMX_OCTAVE_MIN          (-3)
#define FMX_OCTAVE_MAX          3
/* OCTAVE RANGE setting (R70, PROVISIONAL): the keys' octave may go +-2, +-3 (default, = the two constants above) or
   +-4. The ends of the choice; at +-4 the notes are 0..122 (base note 48, 27 keys), inside MIDI 0..127. +-5 would
   leave it (134), so 4 is the largest range possible. */
#define FMX_OCTAVE_RANGE_MIN    2
#define FMX_OCTAVE_RANGE_MAX    4
#define FMX_OCTAVE_RANGE_DEF    3

#define CTLQ_MAX_PER_BLOCK     16u      /* commands applied per block by ctlq_apply() */
#define CTLQ_SLOTS              64u      /* g_ctlq command slots (WP-01-4) */
#define NOTEQ_SLOTS             32u      /* g_notifyq notice slots (WP-01-4) */

#endif /* FMX_CONFIG_H */
