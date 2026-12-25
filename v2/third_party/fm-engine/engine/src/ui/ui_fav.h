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
/* ui_fav.h - WP-13-7 PROPOSAL: the favourite voices (blueprint 13.6 item 2, "Patch favorites").
 * Built only with FMX_UI_PROPOSALS = 1 (ui_proposals.h). A list in RAM of up to 256 (bank, voice) pairs, kept
 * in order of bank then voice, stored with section 5.9's record (preset_fav_save / preset_fav_load: STOR_USER
 * sector 4). Marking a favourite never writes flash by itself: ui_fav_save() writes the list, called when the
 * Browser is left (so browsing never asks for a flash write). Flash code, MAIN only. Own code.
 * Power-off (10 Dec 2026): ui_fav_task(), called from ui_task() every 100 ms, reads the stored list once after
 * the start (again while the preset store is busy; marks made before that are kept and added to it), repeats a
 * save the busy store refused, and reads the result of each write: a failed write leaves the list marked
 * changed and is reported once (UI_FAV_EV_FAILED), and the next save tries again. A save never happens before
 * the stored list was read. A damaged stored list reads as empty and the next save replaces it. */
#ifndef UI_FAV_H
#define UI_FAV_H
#include "../core/fmx_types.h"

#define UI_FAV_MAX 256u

enum { UI_FAV_EV_NONE = 0, UI_FAV_EV_FAILED = 1 };

void     ui_fav_reset(void);                                  /* ctx: MAIN. the state at power-on: empty list, nothing to save, stored list not read yet */
int      ui_fav_task(void);                                   /* ctx: MAIN. the start-up read, a waiting save, a write's result; UI_FAV_EV_FAILED once when a write failed */
int      ui_fav_load(void);                                   /* ctx: MAIN. reads the stored list: its count, or a negative PRESET_ERR_* (list left empty) */
uint8_t  ui_fav_is(uint8_t bank, uint8_t index);              /* ctx: MAIN. 1 = a favourite */
int      ui_fav_toggle(uint8_t bank, uint8_t index);          /* ctx: MAIN. 1 = now a favourite, 0 = no longer, -1 = the list is full */
uint16_t ui_fav_count(void);                                  /* ctx: MAIN */
uint8_t  ui_fav_get(uint16_t i, uint8_t *bank, uint8_t *index);   /* ctx: MAIN. pair i in order; 0 past the end */
uint8_t  ui_fav_dirty(void);                                  /* ctx: MAIN. 1 = changed since loaded or saved */
int      ui_fav_save(void);                                   /* ctx: MAIN. PRESET_OK = the write was started or nothing to write; an error keeps the list marked changed (PRESET_ERR_BUSY: ui_fav_task() tries again) */
#endif
