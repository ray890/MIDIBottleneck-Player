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
/* preset_drive.h - file contents for the USB drive mode (blueprint 5.10 item 3, WP-05-12; user decision R210).
 * The list: FACT_A..FACT_D.SYX (the factory bank in four 32-voice parts), DX7_01..DX7_48.SYX and USER_01..USER_24.SYX
 * (existing slots only; the number is the slot's, so a name stays with its bank). Every file is one 4,104-byte DX7
 * 32-voice message, exactly what preset_bank_to_syx() sends. File n of the list is entry n of a fixed table of 76
 * places, so section 14's disk (usbdrv_fat.c) can give each place fixed clusters. */
#ifndef PRESET_DRIVE_H
#define PRESET_DRIVE_H
#include <stdint.h>

enum { PRESET_DRIVE_FILE_BYTES = 4104,
       PRESET_DRIVE_PLACES = 4 + 48 + 24,     /* = 76: factory parts, DX7 slots, user slots */
       PRESET_DRIVE_NAME_BYTES = 16,          /* the bank name taken from a dropped file's name */
       PRESET_DRIVE_WAIT_STEPS = 256 };       /* storage steps an import may take (erase, program, verify: 3 per try) */
enum { PDRV_DIR_FACTORY = 0, PDRV_DIR_DX7 = 1, PDRV_DIR_USER = 2 };

uint16_t preset_drive_file_count(void);                                          /* ctx: MAIN */
/* ctx: MAIN. n = 0 .. count-1. name83 "DX7_01.SYX" (NUL-terminated), size 4104. PRESET_OK or PRESET_ERR_RANGE */
int preset_drive_file(uint16_t n, char name83[13], uint32_t *size);
/* ctx: MAIN. The place (0..75) of file n, for fixed placement on the disk; -1 if n is out of range. */
int preset_drive_place(uint16_t n);
int preset_drive_read(uint16_t n, uint8_t out[4104]);                            /* ctx: MAIN. PRESET_OK or error */
/* ctx: MAIN, only in the USB drive mode (sound off): checks one dropped file and writes it into the first empty
 * DX7-library slot, with the first 16 characters of the file name (without ".SYX") as the bank name, and waits for
 * the write to finish. Never replaces a filled slot. PRESET_OK; PRESET_ERR_FORMAT / _CHECKSUM (not a valid 4,104-byte
 * message: nothing written); PRESET_ERR_FULL (no empty slot: nothing written); PRESET_ERR_BUSY (the write did not
 * finish in PRESET_DRIVE_WAIT_STEPS steps); or the write's own error. */
int preset_drive_import(const char *name, const uint8_t *data, uint32_t len);
/* ctx: ANY (pure). The bank name a dropped file gets: up to 16 characters, the extension dropped, characters
 * outside ' '..'~' as '_', space-padded (not NUL-terminated). */
void preset_drive_bank_name(const char *file_name, char out[16]);

/* in preset_sysex.c */
int preset_import_syx_named(const uint8_t *msg, uint32_t len, uint8_t bank, const char *name16);   /* ctx: MAIN */
#endif
