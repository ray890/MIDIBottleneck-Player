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
/* preset_int.h - internal: state shared by preset_bank.c and preset_store.c (blueprint 5.5, 5.6). */
#ifndef PRESET_INT_H
#define PRESET_INT_H
#include <stdint.h>
#include "presets.h"
#include "preset_sector.h"
#include "../storage/storage.h"
#include "../core/fmx_attrs.h"

typedef struct {            /* 12 bytes, as 5.5 */
    uint8_t  state;         /* PSLOT_* */
    uint8_t  collection;    /* PRESET_COLL_* */
    uint16_t pad;
    uint32_t present;       /* bitmap of existing voices */
    uint32_t seq;
} preset_dir_t;

extern preset_dir_t g_preset_dir[BANK_SLOT_COUNT];
#define PRESET_INIT_VOICE_LEN 155u
extern const uint8_t g_init_voice[PRESET_INIT_VOICE_LEN];   /* the DX7 INIT VOICE, unpacked (init_voice.c); not used by anything yet */
extern uint8_t      g_preset_work[4104] FMX_POOL;   /* new sector image (and SysEx build buffer); one operation at a time */

/* sectors of STOR_BANKS: slots 0..71, staging 72 */
enum { PRESET_STAGING = 72 };

/* preset_bank.c */
int      pb_resolve(uint8_t bank, uint8_t index, uint8_t *slot, uint8_t *voice);   /* ctx: MAIN. slot banks only; PRESET_OK or an error */
int      pb_load_any(uint8_t bank, uint8_t index, uint8_t vmem[128], uint8_t *mask);   /* ctx: MAIN. any bank; mask may be NULL */
int      pb_load_ext(uint8_t bank, uint8_t index, uint8_t ext[8]);   /* ctx: MAIN. the stored extension bytes of a slot voice; zeros (plain) for every other bank or an empty voice. PRESET_OK or an error (ext is zeros then) */
int      pb_verify_slot(uint8_t slot);       /* ctx: MAIN. CRC check by chunks; sets the state (counts TELE_PRESET_SLOT_BAD once) */
uint32_t pb_next_seq(void);                  /* ctx: MAIN. highest seq seen + 1; then counts on */
void     pb_default_name(uint8_t slot, char out[16]);   /* ctx: MAIN */
void     pb_note_written(uint8_t slot, const uint8_t *img);   /* ctx: MAIN. directory entry from a verified image */
/* g_preset_work is also the SysEx build buffer (sending) and the holding place of a received bank
   (WP-05-6, 5.7). While 1, no flash operation may start (writing calls return PRESET_ERR_BUSY). Defined in preset_bank.c. */
extern uint8_t g_preset_hold;

/* STOR_USER (5.9, section 1.7's sector-index column): performances 0..3, favourites 4, staging 8; the loader's
   record slot 0xF00..0xF07 stays 0xFF in every image */
enum { PUSER_PERF_SECTORS = 4, PUSER_FAV_SECTOR = 4, PUSER_STAGING = 8, PUSER_HOLE_OFF = 0xF00, PUSER_HOLE_LEN = 8 };

/* 5.9: part memory 24 bytes, performance record 504 bytes; eight records per STOR_USER sector 0..3.
   v[0..14] hold the first 15 part rows; v[15] (LOCK, 24 Dec 2026) counts only with flags bit 1, which older builds never
   set (and ignore): loading an older performance leaves the locks as they are. */
typedef struct { uint8_t v[16]; uint8_t rsv[8]; } part_mem_t;
typedef struct {
    uint8_t flags, nparts, z2[2];
    char    name[16];
    part_mem_t pm[16];
    uint8_t fx[96];
    uint8_t z[4];
} perf_rec_t;
enum { PERF_BODY = 32, PERF_PER_SECTOR = 8, PERF_COUNT = 32, PERF_SETTINGS = 15 };

/* preset_store.c */
int      pop_active(void);                   /* ctx: MAIN. 1 = an operation is running */
int      pop_target_slot(void);              /* ctx: MAIN. STOR_BANKS slot of the running operation, -1 if none */
void     pop_recover(void);                  /* ctx: INIT. called by preset_init() after the scan */
void     pop_task(void);                     /* ctx: MAIN */
/* region STOR_BANKS (target = slot 0..71) or STOR_USER (target = sector 0..4). Reads the target into g_preset_work
   (a fresh record when it is empty or `fresh`). PRESET_OK or an error. Then the caller edits g_preset_work and calls
   pop_commit() (starts the two-step write) or pop_abort(). */
int      pop_begin(stor_region_t region, uint8_t target, int fresh);   /* ctx: MAIN */
int      pop_adopt(stor_region_t region, uint8_t slot);   /* ctx: MAIN. image already in g_preset_work */
int      pop_commit(void);                   /* ctx: MAIN */
/* 0 waiting, 1 accepted (first empty slot), -1 refused. The real one (ui_screen.c) always waits: the screen answers
   by preset_rx_take() or preset_rx_drop() (presets.h), because the user may pick the slot. */
enum { PUI_CONFIRM_BANK_IMPORT = 1, PUI_CONFIRM_BANK_OVERWRITE = 2 };   /* same order as 13's UI_CONFIRM_* */
int      preset_ui_confirm(uint8_t what);    /* ctx: MAIN. ui_screen.c; without a screen the weak one in preset_stubs.c refuses */
void     pop_abort(void);                    /* ctx: MAIN */
void     pop_hole_ff(uint8_t *img);          /* ctx: ANY. 0xFF into the 8 hole bytes of a STOR_USER image */
/* preset_edit.c, preset_tx.c, preset_sysex.c: one step per call, from preset_task() */
void     preset_edit_task(void);             /* ctx: MAIN */
void     preset_tx_task(void);               /* ctx: MAIN */
void     preset_rx_task(void);               /* ctx: MAIN */
#endif
