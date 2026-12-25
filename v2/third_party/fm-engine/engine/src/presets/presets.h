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
/* presets.h - banks, DX7 SysEx import/export, names (section 5). Reading and writing side (WP-05-4, WP-05-5).
 * Not built yet: edit buffers (WP-05-7), SysEx receive and send (WP-05-6, WP-05-8), performances (WP-05-9).
 * preset_name() keeps its early form (a const char *) because the screen code calls it that way; the
 * blueprint's form with a caller buffer is preset_name_copy(). */
#ifndef PRESETS_H
#define PRESETS_H
#include "../core/fmx_types.h"
#include "preset_syx.h"      /* PRESET_OK ... PRESET_ERR_POWER (5.6) */
#include "../fm_engine/fm_patch.h"

enum { BANK_FACTORY = 0, BANK_GM = 1, BANK_DMXOPL = 2, BANK_SONIVOX = 3,   /* 2, 3: native hybrid banks (gm_hyb.c, hybrid step 7) */
       BANK_PRIVATE = 4,                                                    /* 4: native hybrid bank, a private sound set (2026-11-25) */
       BANK_XDEMO = 5,          /* 5: example extended DX7 sounds (step 9 piece G, read-only, in the program image); name PROVISIONAL */
       BANK_APOGEE = 6,         /* 6: native hybrid bank, the Apogee Sound System set (T5, 12-24); a General MIDI set like 1..4 (part_bank_is_gm) */
       BANK_BUILTIN_LAST = 6,   /* the last built-in bank; 7 does not exist */
       BANK_SLOT_FIRST = 8,
       BANK_DX7_FIRST = 8, BANK_USER_FIRST = 56, BANK_NONE = 255 };   /* values from 05-presets.md 5.2 */
enum { BANK_SLOT_COUNT = 72, BANK_DX7_COUNT = 48, BANK_USER_COUNT = 24, BANK_VOICES = 32 };
enum { PRESET_COLL_NONE = 0, PRESET_COLL_DX7 = 1, PRESET_COLL_USER = 2 };
enum { PSLOT_EMPTY = 0, PSLOT_UNCHECKED, PSLOT_OK, PSLOT_BAD, PSLOT_NEWER };

typedef struct { uint8_t state, collection, voices; char name[17]; uint32_t present; } preset_bank_info_t;

int  preset_init(void);                       /* ctx: INIT. after stor_init(); 1 = a recovery write was started */
void preset_core_task(void);                  /* ctx: MAIN. at most one slot check or one write step per call.
                                                 preset_task() (in preset_session.c) must call it, see handover/sec05.md */
void preset_factory_set_corrupt(uint8_t bad); /* ctx: INIT. the program image's check failed: factory loads give PRESET_ERR_CORRUPT */
int  preset_busy(void);                      /* ctx: MAIN. 1 = a write operation is running */
int  preset_op_result(void);                  /* ctx: MAIN. result of the last finished operation: PRESET_OK or an error */
uint8_t preset_op_count(void);                /* ctx: MAIN. finished operations so far (wraps): tells whose result preset_op_result() holds */

/* reading */
int  preset_load(uint8_t bank, uint8_t index, uint8_t vmem[128]);              /* ctx: MAIN. 0 = ok, else PRESET_ERR_* */
int  preset_load_patch(uint8_t bank, uint8_t index, fm_patch_t *dst);          /* ctx: MAIN. load + unpack + operator mask */
const char *preset_name(uint8_t bank, uint8_t index);                          /* ctx: MAIN. voice name, "" if none (static buffer) */
int  preset_name_copy(uint8_t bank, uint8_t index, char out[11]);              /* ctx: MAIN */
int  preset_bank_info(uint8_t bank, preset_bank_info_t *out);                  /* ctx: MAIN */
int  preset_next(uint8_t *bank, uint8_t *index, int8_t dir);                   /* ctx: MAIN. 0 = moved, else error */
uint8_t preset_bank_from_midi(uint8_t msb, uint8_t lsb);                       /* ctx: MAIN (pure) */
uint8_t preset_first_empty(uint8_t collection_first, uint8_t count);           /* ctx: MAIN. BANK_NONE if none */

/* a received set of 32 sounds that waits for the user's answer (5.7, RECEIVE BULK = ASK); the screen asks and answers */
uint8_t preset_rx_seq(void);                                                   /* ctx: MAIN. the waiting set's number 1..255, 0 = none waits (dropped after 60 s) */
void preset_rx_name(uint8_t i, char out[11]);                                  /* ctx: MAIN. name of its sound i (0..31), printable; empty when none waits */
int  preset_rx_take(uint8_t bank, int overwrite_confirmed);                    /* ctx: MAIN. yes: start writing it into slot bank; a filled slot only when overwrite_confirmed (else PRESET_ERR_FULL, still waiting) */
void preset_rx_drop(void);                                                     /* ctx: MAIN. no: throw it away */

/* writing: all return PRESET_ERR_READONLY for bank < BANK_SLOT_FIRST; 0 = the operation was started */
int  preset_store(uint8_t bank, uint8_t index, const uint8_t vmem[128], uint8_t opmask);  /* ctx: MAIN */
int  preset_store_x(uint8_t bank, uint8_t index, const uint8_t vmem[128], uint8_t opmask, const uint8_t ext[8]);   /* ctx: MAIN. as preset_store, plus the 8 stored bytes of the extension block (NULL = plain) */
int  preset_rename(uint8_t bank, uint8_t index, const char name[10]);          /* ctx: MAIN */
int  preset_delete(uint8_t bank, uint8_t index);                               /* ctx: MAIN */
int  preset_copy(uint8_t src_bank, uint8_t src_index, uint8_t dst_bank, uint8_t dst_index);   /* ctx: MAIN */
int  preset_bank_copy(uint8_t src_bank, uint8_t src_first, uint8_t dst_bank);  /* ctx: MAIN */
int  preset_bank_rename(uint8_t bank, const char name[16]);                    /* ctx: MAIN */
int  preset_bank_clear(uint8_t bank);                                          /* ctx: MAIN. also repairs a BAD slot */

/* edit buffers (WP-05-7, 5.8) */
#define PRESET_PARTS 16u                       /* = PART_MAX */
enum { PEDIT_EDITED = 1, PEDIT_WAIT = 2 };     /* flags: edited since loaded, waiting to be sent to the part */
typedef struct { fm_patch_t patch; uint8_t bank, index, flags, pad; } preset_edit_t;   /* 160 bytes */
extern preset_edit_t g_preset_edit[PRESET_PARTS];
void preset_edit_loaded(uint8_t part, uint8_t bank, uint8_t index, const fm_patch_t *p);   /* ctx: MAIN. flags cleared */
const fm_patch_t *preset_edit_get(uint8_t part);                               /* ctx: MAIN. NULL if part >= 16 */
/* Step 9 piece E (PROVISIONAL numbers): 156..161 = wave shape of extension operator 1..6 (0..8, above 8 -> 0),
 * 162 = noise filter (0..15). They edit the extension block, not the DX7 patch. */
enum { PRESET_PARAM_XSHAPE = 156, PRESET_PARAM_XNOISE = 162, PRESET_PARAM_MAX = 162 };
int  preset_edit_readonly(uint8_t part);                                       /* ctx: MAIN. 1 = preset_edit_param on this part is refused (it plays a General MIDI / native bank voice); the same test, without an edit */
int  preset_edit_param(uint8_t part, uint8_t param, uint8_t value);          /* ctx: MAIN. param 0..155 DX7 (+ mask), 156..162 extension; else PRESET_ERR_RANGE; native part: PRESET_ERR_READONLY */
void preset_edit_ext_get(uint8_t part, uint8_t ext[8]);                        /* ctx: MAIN. the part's extension block as stored (8 bytes; zeros = plain DX7; zeros for a bad part) */
int  preset_edit_voice(uint8_t part, const fm_patch_t *p);                     /* ctx: MAIN. replaces the whole edit buffer */
int  preset_store_part(uint8_t part, uint8_t bank, uint8_t index);             /* ctx: MAIN. stores the part's edit buffer with its mask */

/* sending (WP-05-8, 5.7). dst = SRC_USB or SRC_BLE (section 14). Paced by preset_task(); writing calls return PRESET_ERR_BUSY meanwhile */
#define PRESET_TX_GAP_MS 200u
/* An export that makes no progress (no piece accepted by the output, no voice decoded) for this long is abandoned
 * and the preset lock released. Generous: a working link never comes near it; the output's own stall close (about
 * 1 s once a message is open) acts first. It covers an output that never offers room before the first piece or
 * between two factory messages. */
#define PRESET_TX_IDLE_MS 5000u
int  preset_export_syx(uint8_t dst, uint8_t bank, uint8_t first, uint8_t count);   /* ctx: MAIN. count 1 = one voice (163 bytes), 32 = a bank (4,104); BANK_FACTORY with count 128 = four messages */
int  preset_export_part(uint8_t dst, uint8_t part);                            /* ctx: MAIN. the part's edit buffer, 163 bytes */
int  preset_bank_to_syx(uint8_t bank, uint8_t first, uint8_t out[4104]);       /* ctx: MAIN. 4,104 bytes of 32 voices from `first`; PRESET_OK or error */
int  preset_tx_busy(void);                                                     /* ctx: MAIN. 1 = a message is being sent */

/* receiving (WP-05-6, 5.7) */
int  preset_sysex(uint8_t src, const uint8_t *msg, uint16_t len);              /* ctx: MAIN. 1 = consumed (a message starting F0 43) */
int  preset_import_syx(const uint8_t *msg, uint32_t len, uint8_t bank);        /* ctx: MAIN. one 4,104-byte message into slot bank (an empty or filled one); starts the write */
int  preset_rx_pending(void);                                                  /* ctx: MAIN. 1 = a received bank waits for the user's answer */

/* performances (WP-05-9, 5.9) */
int  preset_perf_save(uint8_t n, const char name[16]);                         /* ctx: MAIN. name: NUL-terminated or 16 chars, never read past the NUL. n = 0..31; 0 = write started */
int  preset_perf_save_replace(uint8_t n, const char name[16]);                  /* ctx: MAIN. as preset_perf_save, but a damaged area is cleared and replaced (only after the user confirmed the warning) */
int  preset_perf_area_damaged(uint8_t n);                                       /* ctx: MAIN. 1 = a save into n's area would clear the other 7 (preset_perf_save then returns PRESET_ERR_AREA_DAMAGED and writes nothing) */
int  preset_perf_load(uint8_t n);                                             /* ctx: MAIN. PRESET_OK; a count of missed parts in preset_perf_missed() */
int  preset_perf_name(uint8_t n, char out[17]);                                /* ctx: MAIN. PRESET_ERR_EMPTY if unused */
int  preset_perf_delete(uint8_t n);                                            /* ctx: MAIN */
int  preset_perf_copy_part(uint8_t n, uint8_t src_part, uint8_t dst_part);     /* ctx: MAIN. part memory of performance n into a live part */
uint16_t preset_perf_missed(void);                                             /* ctx: MAIN. bitmap of parts whose voice was missing in the last load */
int  preset_fav_save(const uint8_t pairs[][2], uint16_t count);                /* ctx: MAIN. up to 256 pairs */
int  preset_fav_load(uint8_t pairs[][2], uint16_t cap);                        /* ctx: MAIN. count >= 0 (0 = nothing stored); negative = PRESET_ERR_BUSY / _CORRUPT / _FORMAT (already negative) */

int  preset_sector_check(const uint8_t sector[4096], uint8_t kind);            /* ctx: ANY (pure). for restore (5.10) */
#endif
