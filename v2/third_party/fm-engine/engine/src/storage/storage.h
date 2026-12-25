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
/* storage.h - the only writer of flash data regions (sections 1.7, 5, 16, 17). WP-01-6.
 *
 * Regions (blueprint 1.7; sector numbers are within the region, 4,096 bytes each):
 *   STOR_SETTINGS 0x093000  4 sectors   hole
 *   STOR_BANKS    0x097000 73 sectors
 *   STOR_UPDATE   0x0E0000  5 sectors   read only here: never written by storage. Written by the update path, and
 *                                       also erased at start-up by the board layer itself: ota_boot_cleanup()
 *                                       (fm1-base device/main_fm1.c ~1326, bsp/chip/ota.c) clears leftovers it finds
 *                                       in 0x0E0000..0x0E4FFF (handover/update-area-write-1206.md). Expect it erased.
 *   STOR_SESSION  0x0E5000  2 sectors   hole
 *   STOR_USER     0x0E7000 21 sectors   hole
 *   STOR_DEVICE   0x0FC000  3 sectors
 * Also refused: 0x0FA000..0x0FBFFF (STOR_USER sectors 19 and 20), the board's panel calibration
 * object (app.h APP_STORE_MAP); stor_addr_ok() returns 0 for any span touching it.
 * "hole": bytes 0xF00..0xF07 of every sector stay 0xFF (the board layer's update loader looks
 * there for its own record, PLATFORM-FACTS A.1; project decision "Board-layer fit" (a)). Data that
 * would fill them is refused (STOR_ERR_RANGE), and storage never passes those bytes to the hal.
 *
 * Writes are deferred: stor_write_request() copies the sector and returns at once; stor_task()
 * performs one flash operation per call (erase, program, verify), only while
 * power_flash_write_allowed() is 1 and, unless forced, while no voice sounds and no activity
 * was reported for STOR_IDLE_MS. A failed verify is retried once (erase, program, verify again);
 * a second failure is reported through stor_last_error() and the request dropped.
 */
#ifndef STORAGE_H
#define STORAGE_H
#include "../core/fmx_types.h"

typedef enum { STOR_SETTINGS = 0, STOR_BANKS, STOR_UPDATE, STOR_SESSION, STOR_USER, STOR_DEVICE } stor_region_t;
#define STOR_REGION_COUNT 6u
enum { STOR_OK = 0, STOR_ERR_RANGE = -1, STOR_ERR_BUSY = -2, STOR_ERR_POWER = -3, STOR_ERR_VERIFY = -4,
       STOR_ERR_PROGRAM = -5,   /* stor_program(): a 0 bit would have to become 1 (needs an erase) */
       STOR_ERR_SAFE = -6 };    /* stor_write_request*(): refused in safe mode (section 17) */

#define STOR_SECTOR_BYTES 4096u
/* Second lock on top of the hal's: every address storage hands to a hal write or erase lies
   in [STOR_GUARD_LO, STOR_GUARD_HI) and outside STOR_UPDATE (0x0E0000..0x0E4FFF). */
#define STOR_GUARD_LO     0x093000u
#define STOR_GUARD_HI     0x0FF000u

/* Rule 2 of blueprint 1.7 (deferred writes). PROVISIONAL: gate G-01-8 measures the real stall
   of an erase and may relax these; change only these constants. */
#define STOR_IDLE_MS          500u   /* no MIDI or other activity for this long before an unforced write */
#define STOR_NEED_SILENCE     1      /* 1 = unforced writes wait for vpool_active() == 0 */
#define STOR_SLOTS            2u     /* pending sector buffers (4,096 bytes of RAM each) */

void stor_init(void);                         /* ctx: INIT */
int  stor_read(stor_region_t region, uint32_t off, void *dst, uint32_t n);      /* ctx: MAIN */
int  stor_write_request(stor_region_t region, uint16_t sector, const void *src);/* ctx: MAIN. src = 4,096 bytes, copied */
int  stor_restore_request(stor_region_t region, uint16_t sector, const void *src); /* ctx: MAIN. rc_data.c only: a restore from a backup. STOR_BANKS 0..71 and STOR_USER 0..5; the one write that safe mode lets through, with class DATA open */
int  stor_write_request_n(stor_region_t region, uint16_t sector, const void *src, uint32_t n); /* ctx: MAIN. copies n <= 4,096 bytes, rest 0xFF (section 16) */
int  stor_erase_request(stor_region_t region, uint16_t sector);                 /* ctx: MAIN. deferred erase of one sector (erase, then verify all 0xFF; no program step); the rules of stor_write_request; STOR_ERR_BUSY if that sector already has a request (an erase never replaces data) */
int  stor_program(stor_region_t region, uint16_t sector, uint16_t off, const void *src, uint16_t n); /* ctx: INIT or MAIN. immediate: only clears bits, verifies, never erases (section 17) */
void stor_task(void);                         /* ctx: MAIN */
int  stor_busy(void);                         /* ctx: MAIN. 1 = a write is pending or running */
int  stor_mid_write(void);                    /* ctx: MAIN. 1 = a sector has been erased and its new content is not yet programmed and verified */
uint8_t stor_write_done(uint8_t *result);     /* ctx: MAIN. a counter that rises with every finished deferred write; *result = the last one's: 0 good, else the STOR_ERR number without its sign. Clears nothing */
void stor_force(void);                       /* ctx: MAIN. SAVE pressed: pending writes go without waiting for silence (the caller fades the sound first) */
void stor_activity(void);                     /* ctx: ANY. a MIDI event or key press happened now (restarts the STOR_IDLE_MS wait) */
int  stor_last_error(stor_region_t *region, uint16_t *sector); /* ctx: MAIN. last failed deferred write (STOR_ERR_*), then cleared; 0 = none */
int  stor_take_error(stor_region_t region, uint16_t sector); /* ctx: MAIN. the failed write of exactly this (region, sector), then forgotten; 0 = none. Other readers cannot clear it (review L7). Keeps the newest 4 failures */
int  stor_addr_ok(uint32_t addr, uint32_t n); /* ctx: ANY. 1 = storage may write or erase [addr, addr+n) */
#endif
