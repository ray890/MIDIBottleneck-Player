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
/* local_keys.h - the 27 keys and performance controls as MIDI events (section 7, 7.2). */
#ifndef LOCAL_KEYS_H
#define LOCAL_KEYS_H
#include "../core/fmx_types.h"
#include "../core/fmx_config.h"

#define KEYS_COUNT            27u          /* [DOC: research/02 section 1, Keys row; hal_keys()] */
#define KEYS_MASK             0x07FFFFFFu
#define KEYS_NOTE_NONE        0xFFu
#define KEYS_BASE_NOTE        53u          /* MIDI note of key 0 (the leftmost, an F) at octave 0: F3, as the FM-1's manual p. 12 (research/12). Was the placeholder 48 up to Build 43 */
#define KEYS_OCTAVE_MIN       FMX_OCTAVE_MIN   /* -3, decided (fmx_config.h): the default of OCTAVE RANGE (R70, +-2..+-4) */
#define KEYS_OCTAVE_MAX       FMX_OCTAVE_MAX   /* +3 */
#define KEYS_DEBOUNCE_MAX     4u           /* readings; dimension of the history */
#define KEYS_DEBOUNCE_TICKS   2u           /* default of SET_KEYS_DEBOUNCE; gate G-07-2 */
#define KEYS_VELOCITY_DEFAULT 100u         /* default of SET_KEYS_VELOCITY. PROVISIONAL, O-07-4 */

/* WP-07-1 (this package defines these four). */
void     keys_init(void);                              /* ctx: INIT */
void     keys_scan_tick(void);                         /* ctx: PUMP; once per 1 kHz tick, after midi_in_pump(), before ui_scan_tick(); step 0 calls boot_keys_tick() (section 17) */
uint32_t keys_state(void);                             /* ctx: ANY; debounced key mask, one word */
uint32_t keys_sounding(void);                          /* ctx: ANY; keys with a note-on sent and no note-off yet (tests, status) */

/* Later packages (WP-07-2, WP-07-3) define these; declared here as section 7.2 states them. */
int      keys_set_octave(int8_t octave);               /* ctx: MAIN; 0 ok, -1 out of range */
int32_t  keys_octave(void);                            /* ctx: ANY; the octave shift in force (R206 key lights) */
int      keys_set_part(uint8_t part);                  /* ctx: MAIN; 0 ok, -1 bad part or command queue full (caller retries next pass) */
int      keys_select_channel(uint8_t ch);              /* ctx: MAIN; the channel (0..15) the keys play as; 0 ok, -1 bad channel or queue full. Not stored; the Channels page calls it */
uint8_t  keys_channel(void);                           /* ctx: MAIN; the selected channel 0..15 (0 at start-up) */
#define KEYS_SET_FULL 1  /* keys_setting_changed(): command queue full, the value was not applied; try again next pass */
int      keys_setting_changed(uint16_t id, int32_t value); /* ctx: MAIN; 0 ok, -1 refused value, KEYS_SET_FULL queue full; the one entry the settings component calls for group SET_G_KEYS (7.8) */
int      keys_post_event(uint8_t status, uint8_t d1, uint8_t d2); /* ctx: MAIN; a local controller from the panel (7.4); 0 ok, -1 queue full */
#endif
