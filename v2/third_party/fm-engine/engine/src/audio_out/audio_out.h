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
/* audio_out.h - the block pipeline, output stage, volume knob (section 1.4). */
#ifndef AUDIO_OUT_H
#define AUDIO_OUT_H
#include "../core/fmx_types.h"
#include "../mixer/mixer.h"

/* Unity gains. The SysEx master-volume factor is Q15 (0..32768 = 0..1.0); the knob gains are
   Q24 (0..2^24 = 0..1.0), as in section 12.4.4. */
#define AOUT_SYSEX_UNITY   32768u
#define AOUT_KNOB_UNITY    ((int32_t)1 << 24)
#define AOUT_POT_MAX       4096u

/* The knob gains. Written ONLY by aout_knob_update() (section 1.4 output stage item 6; the
   one-writer rule). Everything else may read them. aout_knob_gain: speaker path (item 6);
   aout_knob_gain_full: the "after knob" USB copy (item 5). Q24, never above 1.0. */
extern int32_t aout_knob_gain;
extern int32_t aout_knob_gain_full;

/* The knob law (section 12.4.4): one pure function from the knob reading to the attenuation the
   user asks for. These constants are the blueprint's; the 40 dB range is an unvalidated
   parameter (G-12-4), not a strength rule. */
#define AOUT_KNOB_TOP        4056u    /* at or above: 0 dB (dead zone at the top of travel) */
#define AOUT_KNOB_LINE_END     41u    /* end of the straight part of the law */
#define AOUT_KNOB_MUTE         20u    /* at or below: silence */
#define AOUT_KNOB_RANGE_CB    400u    /* attenuation at the end of the straight part: 40.0 dB */
#define AOUT_KNOB_FADE_CB     300u    /* extra attenuation across the fast fade (41 down to 20): 30.0 dB */
#define AOUT_ATT_MUTE   0xFFFFFFFFu
#define AOUT_KNOB_RANGE60_CB  600u    /* R176: the 60 dB range's attenuation at the end of the straight part */
uint32_t aout_knob_law_range_cb(uint32_t pot, uint32_t range_cb);   /* ctx: ANY. the law with a given straight-part range (0.1 dB) */
void aout_set_knob_range(uint8_t sixty);      /* ctx: ANY. VOLUME RANGE: 0 = 40 dB, 1 = 60 dB (eased in over the next blocks) */
uint32_t aout_knob_law_cb(uint32_t pot);     /* ctx: ANY. attenuation in 0.1 dB, or AOUT_ATT_MUTE */

void aout_init(void);                        /* ctx: INIT. also sets the knob to full (pot 4096) */
void aout_render_block(int32_t *dst);         /* ctx: AUDIO. AUDIO_BLOCK_FRAMES pairs (L,R), Q23 */
void aout_master_stage(mix_bus_t *bus, int32_t *usb_out, int32_t *dst);  /* ctx: AUDIO. one quantum (FM_QUANTUM_FRAMES pairs into dst and usb_out); usb_out may be NULL */
void aout_knob_update(uint32_t pot);          /* ctx: AUDIO. pot 0..4096; above 4096 counts as 4096 */
void aout_set_usb_tap(uint8_t after_eq);     /* ctx: AUDIO. SET_AUDIO_USB_TAP (B25): 0 = the computer copy before the equalizer (default), 1 = after the equalizer and the knob, 2 = also with the speaker correction curve (R102; acts as 1 while the correction is inactive); from the next block */
void aout_set_usb_mix(uint8_t on);          /* ctx: AUDIO. SET_AUDIO_USB_MIX (TEMPORARY): 1 = the computer's USB sound joins the mix before the EQ; from the next block */
void aout_set_sysex_gain(uint16_t q15);       /* ctx: AUDIO. 0..32768; above 32768 counts as 32768; ramps over one quantum */

/* FM GAIN (SET_AUDIO_FM_GAIN, user R117 option A): a gain on the synth's own sound after its effects, before the
   computer's sound joins, the USB copy, the EQ, limiter, volume knob and speaker stages. Q24 unity; whole dB. */
#define AOUT_FMG_UNITY     ((int32_t)1 << 24)
#define AOUT_FMG_MIN_DB    (-24)
#define AOUT_FMG_MAX_DB    24
void aout_set_fm_gain(int32_t db);            /* ctx: AUDIO. -24..+24 dB (clamped); 0 = unity, bit-identical; ramps over one quantum */
#endif
