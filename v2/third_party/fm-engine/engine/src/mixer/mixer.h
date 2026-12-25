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
/* mixer.h - part gain, pan, sends and insert switch into the buses (section 11.3, WP-11-1).
 *
 * Per quantum: mixer_begin(bus) once, then for each sounding part the caller fills
 * bus->part[] with that part's voices (mono, Q24) and calls mixer_add_part(bus, part).
 * The part input is therefore taken from bus->part[]; the voice pool that fills it
 * (vpool_render_quantum) is not built yet.
 *
 * Gains: four combined gains per part (left, right, reverb send, delay send), unsigned
 * Q15, 0..46,341 (sqrt 2). A changed gain is reached in 64 equal steps over the next
 * mixer_add_part() of that part (one quantum). */
#ifndef MIXER_H
#define MIXER_H
#include "../core/fmx_types.h"
typedef struct {
    int32_t part[FMX_QMAX];     /* scratch: one part, voices summed, mono Q24 */
    int32_t mix_l[FMX_QMAX];    /* dry mix, left,  Q24 until step 5d, then Q23 */
    int32_t mix_r[FMX_QMAX];    /* dry mix, right */
    int32_t send_rev[FMX_QMAX]; /* reverb send, mono Q24 */
    int32_t send_dly[FMX_QMAX]; /* delay send, mono Q24 */
    int32_t ins_l[FMX_QMAX];    /* insert bus, left (added by section 11) */
    int32_t ins_r[FMX_QMAX];    /* insert bus, right */
    uint32_t send_idle;         /* MIX_IDLE_*: sends nobody reads (their effect is off and faded out). Written by fx_process()
                                   for the next quantum; the mixer leaves those buses silent. 0 = mix both */
} mix_bus_t;                             /* 7 * 64 * 4 + 4 = 1,796 bytes at 64 frames */
#define MIX_IDLE_REV 1u
#define MIX_IDLE_DLY 2u

#define MIX_PARTS      16u               /* parts 0..15; other part numbers are ignored */
#define MIX_GAIN_UNITY 32768u            /* 1.0 in Q15 */
enum { MIX_SEND_REV = 0, MIX_SEND_DLY = 1 };

/* Pan law and send law tables (section 11.3), Q15. */
extern const int32_t MIXER_PAN[128];     /* round(32768 sqrt2 sin(pi/2 i/127)), [63] = [64] = 32768 */
extern const int32_t MIXER_SEND[128];    /* round(32768 (a/127)^2) */

void mixer_init(void);                                             /* ctx: INIT */
void mixer_begin(mix_bus_t *bus);                                  /* ctx: AUDIO. zeroes mix, ins and send buses */
void mixer_add_part(mix_bus_t *bus, uint8_t part);                 /* ctx: AUDIO. adds bus->part[] to the buses */
void mixer_add_part_pan(mix_bus_t *bus, uint8_t part, int8_t off);  /* ctx: AUDIO. one off-centre voice: part pan + off */
void mixer_settle(uint8_t part);                                  /* ctx: AUDIO. idle part: cur = tgt, no ramp pending */
void mixer_set_gain(uint8_t part, uint16_t q15);                   /* ctx: AUDIO. 0..32768, larger is taken as 32768 */
void mixer_set_pan(uint8_t part, uint8_t pan);                     /* ctx: AUDIO. 0..127, 64 = centre */
void mixer_set_send(uint8_t part, uint8_t which, uint8_t amount);  /* ctx: AUDIO. which MIX_SEND_*, amount 0..127 */
void mixer_set_insert(uint8_t part, uint8_t on);                   /* ctx: AUDIO. 1 = through the insert chain (default) */
void mixer_set_solo(uint8_t n);                                    /* ctx: AUDIO. R112 SOLO PART: 0 = off, 1..16 = only part n-1 is added */
#endif
