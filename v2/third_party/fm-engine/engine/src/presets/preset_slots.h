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
/* preset_slots.h - the 9 state slots: saved copies of the sound state (what the session record holds:
 * every part's bank, program, level, pan and so on) that the user saves and loads by hand.
 *
 * Storage: STOR_USER sectors 9..18 (PSLOT_SECTORS = 10 sectors for 9 slots). Each sector is a kind-4 envelope
 * (section 5.5) like the session record: target = the slot number n, seq = a save counter that rises with
 * every save (the highest number is the newest save), body at offset 16 as the session body, the 16-character
 * name at offset 512 (space padded). Any sector may hold any slot: at start-up all ten are read and each
 * slot's copy with the highest counter wins. A save goes to a sector that holds no slot's newest copy (the
 * slot's home sector 8 + n when free), so the copy it replaces stays intact until the new one is written and
 * verified: a power cut during a save leaves the old contents (bug B17). A sector that is empty, torn by a
 * power cut (CRC wrong), or older than another copy of its slot is free. Sectors 19 and 20 are never used.
 * Writes go through stor_write_request(): they wait for silence like the session autosave.
 * Machine settings are not part of a slot: they are always kept.
 */
#ifndef PRESET_SLOTS_H
#define PRESET_SLOTS_H
#include "../core/fmx_types.h"

#define PSLOT_COUNT        9u
#define PSLOT_NAME_LEN     16u
#define PSLOT_FIRST_SECTOR 9u       /* STOR_USER sector of slot 1 (the first of the slot area) */
#define PSLOT_SECTORS      10u      /* slot area: STOR_USER sectors 9..18, one more than PSLOT_COUNT (B17) */
#define PSLOT_OFF_NAME     512u
enum { PSLOT_R_OK = 0, PSLOT_ERR_RANGE = -10, PSLOT_ERR_EMPTY = -11 };   /* other negative results are STOR_ERR_* */

/* Reads the 9 sectors into the small table (used, name, counter); after stor_init() and set_init(). */
void preset_slots_init(void);                       /* ctx: INIT */
/* ctx: INIT. The start-up choice: SET_SYS_STARTUP_SLOT 1..9 and that slot valid: its values are loaded
   (straight, nothing pending) and the session is marked changed so the autosave keeps it; else the last autosaved
   session is loaded when SET_PRESET_AUTOSAVE is on; else nothing is loaded (factory state).
   Returns 1 = a saved state was loaded, 0 = factory state. */
int  preset_slots_boot(void);
void preset_slots_task(void);                       /* ctx: MAIN. confirms a finished slot write */
int  preset_slot_used(uint8_t n);                   /* ctx: MAIN. n = 1..9. 1 = holds a valid saved state, 0 = empty (or bad, or n out of range) */
const char *preset_slot_name(uint8_t n);            /* ctx: MAIN. 16 characters, NUL terminated; "" when empty */
uint32_t preset_slot_counter(uint8_t n);            /* ctx: MAIN. save counter of the slot, 0 = empty. Higher = saved later */
/* ctx: MAIN. Saves the current sound state into slot n. name: up to 16 printable characters, or NULL to keep
   the old name (a new slot gets "SLOT n"). Returns PSLOT_R_OK (queued: the slot reads as used once preset_slots_task() has
   seen the write finish), PSLOT_ERR_RANGE, STOR_ERR_BUSY (an earlier slot write is not finished) or another STOR_ERR_*. */
int  preset_slot_save(uint8_t n, const char *name);
/* ctx: MAIN. Loads slot n into the parts through set_put_p() (applied and autosaved like a user change).
   PSLOT_R_OK, PSLOT_ERR_RANGE or PSLOT_ERR_EMPTY (nothing changes). */
int  preset_slot_load(uint8_t n);
int  preset_slot_busy(void);                        /* ctx: MAIN. 1 = a slot write has not finished */
uint8_t preset_slot_load_gen(void);                 /* ctx: MAIN. changes after every successful preset_slot_load(); app.c re-requests every part's voice */
#endif
