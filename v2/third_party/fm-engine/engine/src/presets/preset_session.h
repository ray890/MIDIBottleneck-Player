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
/* preset_session.h - the session record: what the parts were set to when the power went (blueprint 5.9, WP-05-10).
 *
 * First version (11-23): the body holds the 16 parts' per-part settings (bank, program, level, pan,
 * sends, bend range, transpose, tune, mono, glide, receive channel and so on: slots 0..14 of every
 * part, 16-bit each, little endian) at offset 16. The edit buffers (an edited, unsaved sound with its
 * mask) and the performance record of 5.9 are NOT stored yet: nothing can edit a sound yet.
 * Sector envelope of section 5.5 (kind 4), two sectors of STOR_SESSION used alternately; bytes
 * 0xF00..0xF07 stay 0xFF (the update loader's record slot).
 */
#ifndef PRESET_SESSION_H
#define PRESET_SESSION_H
#include "../core/fmx_types.h"

/* Layout. Rows 0..14 of every part stand in the first body, part by part, as every build since 11-23 wrote them; this
   must never change. All later part rows (15 = LOCK, 24 Dec 2026) follow behind the slot's name: the byte at PSESS_OFF_X
   says how many of them the file holds, then row by row the 16 parts' values. Files of older builds hold zeros there: 0
   rows, and reading them leaves the later rows as they are. An older build reads only the first body and ignores the
   rest. The number of rows follows SET_PART_SLOTS, so a further part row is saved without a change here. */
#define PSESS_SLOTS   15u    /* per-part rows of the first body (0..14): fixed for ever */
#define PSESS_XROWS   (SET_PART_SLOTS - PSESS_SLOTS)   /* later rows (settings.h) */
#define PSESS_OFF_BODY 16u
#define PSESS_OFF_X    528u  /* number of later rows; 0 in the files of builds up to 43 */
#define PSESS_OFF_XROW 532u  /* their values, 32 bytes a row */

enum { PSESS_NONE = 0, PSESS_OK, PSESS_DEFAULTS };

/* ctx: INIT, after stor_init() and set_init(). Loads the newest valid sector into the per-part
   settings (nothing pending). Returns 1 = restored, 0 = defaults (no valid sector). */
int  preset_session_init(void);
/* ctx: INIT. As preset_session_init(), but apply 0 only reads which sector is newest and leaves the values alone
   (used when a start-up slot or the factory state is wanted instead). Returns 1 = a valid sector exists. */
int  preset_session_boot(int apply);
void preset_session_pack(uint8_t *img);                 /* ctx: ANY. the 16 parts' values into img (the layout above) */
void preset_session_pack_kept(uint8_t *img);            /* ctx: MAIN. the same with the kept value where a change is only temporary */
void preset_session_unpack(const uint8_t *img, int use_put);   /* ctx: INIT (use_put 0) or MAIN (use_put 1: through set_put_p) */
void preset_session_mark_dirty(void);   /* ctx: MAIN. a per-part value changed (set_put_p calls it) */
int  preset_session_save_now(void);     /* ctx: MAIN. requests the write now; 0 = requested or nothing to write, else a STOR_ERR_* code */
int  preset_session_save_explicit(void);   /* ctx: MAIN. as save_now but also with sound autosave off (hold SAVE) */
void preset_session_task(void);         /* ctx: MAIN. autosave timer: one request SET_SAVE_DELAY_MS after the last change */
uint8_t preset_session_dirty(void);     /* ctx: MAIN. 1 = changes not yet written (the bridge's session-dirty query) */
int  preset_session_status(void);       /* ctx: MAIN. PSESS_NONE before init, then PSESS_OK or PSESS_DEFAULTS */
#endif
