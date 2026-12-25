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
/* key_lights.h - the 27 key lights (R206, project decision of 6 Dec 2026). Own code.
 * A key lights while it is held (local keys, always), and, with SET_MIDI_KEY_LIGHTS on (default off,
 * PROVISIONAL name "MIDI KEY LIGHTS"), while a note arriving over MIDI is held that this key would play at
 * the current octave shift. Lights follow held keys and notes, not the sustain pedal. */
#ifndef KEY_LIGHTS_H
#define KEY_LIGHTS_H
#include "../core/fmx_types.h"

/* ctx: ANY. Pure: the key mask (bit i = key i) of the held MIDI notes in held[] (bit n%32 of held[n/32]) at
   octave shift oct; notes outside the 27 keys light nothing. */
uint32_t key_lights_midi_mask(const uint32_t held[4], int32_t oct);
/* ctx: ANY. Pure (R207): the button lights wanted, bit b = logical button b (UI_BTN_*). oct = octave shift,
   lit_btn = the button of the page shown (UI_BTN_* or 0xFF for none), save_wait = a save question waits. */
uint16_t key_lights_button_mask(int32_t oct, uint8_t lit_btn, uint8_t save_wait);
/* The two read-only questions about the screen (ctx MAIN), to be defined by ui_screen.c (private page state);
   key_lights.c holds weak defaults (dark) so builds without them link. */
uint8_t  ui_lit_button(void);       /* ctx: MAIN. the UI_BTN_* of the page shown: HOME, FX, EDIT (operator page), GLO (any sub-page); 0xFF = none */
uint8_t  ui_save_waiting(void);     /* ctx: MAIN. 1 = a save/store question waits for the answer (SAVE page asking, operator STORE TO asking) */
uint32_t key_lights_wanted(void);  /* ctx: MAIN. the keys that should be lit now */
void     key_lights_task(void);     /* ctx: MAIN. applies the changes through hal_led_set (main_loop task) */
#endif
