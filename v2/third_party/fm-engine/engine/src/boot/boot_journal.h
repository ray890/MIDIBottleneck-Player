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
/* boot_journal.h - the append-only boot journal in STOR_DEVICE sectors 1 and 2 (WP-17-5, blueprint 17.5).
 *
 * Layout (the blueprint fixes only the 8-byte entry and "8-byte sector header"; the header
 * contents below are this package's choice, see the report):
 *   sector header, 8 bytes at offset 0 of the sector:
 *       0..1 magic 0xB17D (le)   2..3 first_no: boot_no of the first entry the sector will hold
 *       4..6 0xFF                7   check = byte0 ^ byte1 ^ byte2 ^ byte3 ^ 0xA5
 *   511 entries of 8 bytes (boot_jrn_t) follow, appended without erasing.
 * The newer sector is the one with the higher first_no (16-bit wrap-around compare). When it is
 * full, the other sector is erased and given a header whose first_no continues the count, then
 * the entry goes there: the old sector stays whole until the new one has a valid header, so a
 * power cut at any point of the change never loses the count.
 * Sectors 1 and 2 of STOR_DEVICE (0x0FD000, 0x0FE000) are outside the update loader's 0xF00 scan
 * (STOR_DEVICE is exempt, PLATFORM-FACTS item 1), so the layout needs no hole.
 * Every write goes through storage (stor_program for entries and field marks, stor_write_request
 * for the sector change). With power_flash_write_allowed() = 0 nothing is written.
 */
#ifndef BOOT_JOURNAL_H
#define BOOT_JOURNAL_H
#include "../core/fmx_types.h"

typedef struct {
    uint16_t magic;      /* 0xB17E                                                        */
    uint16_t boot_no;    /* running count; boot_id() = boot_no & 0x3FFF                   */
    uint8_t  healthy;    /* 0xFF at start; programmed to 0x00 after BOOT_HEALTHY_MS       */
    uint8_t  next_mode;  /* 0xFF; 1 = USB drive, 2 = safe mode, 3 = update armed           */
    uint8_t  off_reason; /* 0xFF; 1 = battery final save done                              */
    uint8_t  check;      /* magic_lo ^ magic_hi ^ boot_no_lo ^ boot_no_hi ^ 0x5A          */
} boot_jrn_t;            /* 8 bytes */
typedef char boot_jrn_size_check[(sizeof(boot_jrn_t) == 8) ? 1 : -1];

#define BOOT_JRN_MAGIC         0xB17Eu
#define BOOT_JRN_SECT_MAGIC    0xB17Du
#define BOOT_JRN_SECTOR_A      1u        /* sectors within STOR_DEVICE */
#define BOOT_JRN_SECTOR_B      2u
#define BOOT_JRN_HDR_BYTES     8u
#define BOOT_JRN_ENTRIES       511u      /* (4096 - 8) / 8 */

enum { BOOT_JRN_F_HEALTHY = 0, BOOT_JRN_F_NEXT_MODE = 1, BOOT_JRN_F_OFF_REASON = 2 };
enum { BOOT_JRN_OK = 0, BOOT_JRN_ERR_ARG = -1, BOOT_JRN_ERR_NOENTRY = -2, BOOT_JRN_ERR_STOR = -3 };

/* Reads the journal, works out boot_id and the unhealthy run, and (when writing is allowed)
   appends this start's entry, changing sector first if the current one is full. Returns
   BOOT_JRN_OK; BOOT_JRN_ERR_STOR if an entry could not be written (boot_id is still valid,
   held in RAM). Not appending because power is low is BOOT_JRN_OK. */
int      boot_journal_open(void);                                   /* ctx: INIT */
/* boot_no & 0x3FFF of this start. */
uint16_t boot_id(void);                                             /* ctx: ANY */
/* Number of starts just before this one, newest first, that never became healthy (0..255).
   Valid entries only; torn entries are skipped. Taken before this start's entry is written. */
uint8_t  boot_journal_unhealthy_run(void);                          /* ctx: ANY */
/* Programs one field of this start's entry (BOOT_JRN_F_*). Only clears bits. BOOT_JRN_ERR_NOENTRY
   when no entry was appended (low battery, or not open); BOOT_JRN_ERR_STOR / a storage code
   passed through in the other cases is mapped to BOOT_JRN_ERR_STOR. */
int      boot_journal_mark(uint8_t field, uint8_t value);           /* ctx: MAIN */
#endif
