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
/* aout_scope.h - a short copy of the final output for the Home wave picture (live waveform).
 * The audio path keeps every 4th pair of frames, added together, in a ring in the pool; the screen
 * code reads the newest samples 20 times a second. Nothing here changes the sound. */
#ifndef AOUT_SCOPE_H
#define AOUT_SCOPE_H
#include "../core/fmx_types.h"

#define AOUT_SCOPE_DECIM 4u      /* output frames added together into one scope sample (44,100 / 4 = 11,025 samples per second) */
#define AOUT_SCOPE_RING  512u    /* ring length in scope samples (about 46 ms); a power of two */

/* ctx: AUDIO. dst = frames pairs (L,R), Q23, the final output of one quantum. Per group of
   AOUT_SCOPE_DECIM frames: scope sample = (sum of the L and R values) >> 12, i.e. -16384..16383 at full scale. */
void aout_scope_tap(const int32_t *dst, uint32_t frames);
void aout_scope_tap_spk(const int32_t *dst, uint32_t frames);   /* ctx: AUDIO. speaker: left only, top = SPK_CLIP_PT (R190) */
/* ctx: MAIN. Copies the newest n scope samples (n <= AOUT_SCOPE_RING), oldest first, into out. Returns the total
   number of scope samples written so far (a counter that wraps; it only grows while sound is rendered). */
uint32_t aout_scope_read(int16_t *out, uint32_t n);
void aout_scope_clear(void);   /* ctx: MAIN. Empties the ring (start-up and tests). */

/* Level meter (feature idea E1, project decision of 25 Nov; meter only, no fix). Measured on the FINAL output of each
   quantum, after the speaker correction and bass stages and after the saturation to Q23 (the same frames the Home wave
   picture copies), so CLIP means the output really reached full scale. Read only: nothing here changes the sound.
   Cost per quantum: one absolute value and one compare per sample, no multiply, no division, no call. */
#define AOUT_METER_FULL     8388607u   /* |Q23 sample| at or above this = clipped (the saturation limit) */
#define AOUT_METER_DECAY    8u         /* level falls by level >> 8 per quantum: about 23 dB per second */
#define AOUT_METER_HOLD_MS  2000u      /* CLIP and LIMIT stay lit this long (MAIN side, ui_screen.c) */
typedef struct {
    uint32_t level;      /* falling peak of the output, 0 .. 8,388,608 (Q23 full scale) */
    uint32_t peak;       /* highest single sample since start or aout_meter_reset() */
    uint32_t clips;      /* quanta that reached full scale (wraps) */
    uint32_t limits;     /* quanta in which the master limiter was turning the sound down (wraps) */
    uint32_t bass;       /* quanta in which the speaker's bass limiter was turning the bass down (wraps; R114 BASS mark) */
} aout_meter_t;
#define AOUT_METER_LIM_MASTER 1u   /* limiting bit: the master limiter's gain is below 1 (LIMIT) */
#define AOUT_METER_LIM_BASS   2u   /* limiting bit: the speaker's bass limiter's gain is below 1 (BASS) */
/* dst = frames pairs (L,R), Q23, the final output; limiting = AOUT_METER_LIM_* bits for this quantum. */
void aout_meter_tap(const int32_t *dst, uint32_t frames, uint8_t limiting);   /* ctx: AUDIO */
void aout_meter_read(aout_meter_t *out);   /* ctx: MAIN. one consistent copy (field by field; each field one writer) */
void aout_meter_reset(void);               /* ctx: MAIN. asks the audio path to restart the highest peak */
int32_t aout_meter_db(uint32_t v);         /* ctx: MAIN. whole dB relative to full scale, -60 .. 0 (-60 = at or below) */

/* The synth's own peak where it reaches the FM GAIN stage (user R117, research/18 questions 2-5, "Accept
   recommendation"): the MONITOR page's one-press level fix (short SEL) reads it. Measured on the synth's mix after its
   effects and just BEFORE FM GAIN (so before the computer's sound, the EQ and the limiter), Q24 (2^24 = full scale):
   the peak after the stage is this x FM GAIN, so turning FM GAIN never spoils the reading. Highest single sample since
   start or aout_meter_reset() (the same request as the meter's peak). Read only: nothing here changes the sound.
   Cost per quantum: one absolute value and one compare per sample, no multiply, no call. */
#define AOUT_FMG_QUIET (16777216u / 100u)   /* -40 dB of full scale: below this the fix changes nothing */
void aout_fmg_tap(const int32_t *l, const int32_t *r, uint32_t n);   /* ctx: AUDIO. n samples per side, Q24 */
uint32_t aout_fmg_peak(void);              /* ctx: MAIN. the highest peak (Q24); 0 = none yet (or a reset not yet seen) */
/* ctx: MAIN. The largest whole dB k (-60..+60) for which peak x 10^(k/20) stays below ceil (both in the same units):
   the FM GAIN that puts that peak just under the limiter's ceiling, rounded down (errs on the quiet side). peak or
   ceil 0: 0. Integer only, no product above 32 bits. */
int32_t aout_fmg_fit_db(uint32_t peak, uint32_t ceil);
#endif
