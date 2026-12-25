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
/* usbdrv_fat.h - the USB drive mode's virtual FAT12 disk (blueprint 14.12, WP-14-11; project decision of 6 Dec).
 * The disk is computed sector by sector, never stored: a 1.44 MB FAT12 volume with README.TXT and the folders
 * FACTORY, DX7, USER (the banks as .SYX files, from preset_drive.c) and IMPORT. What the computer writes goes to a
 * RAM overlay only; usbdrv_fat_import() (when the mode ends) passes each complete 4,104-byte file found in IMPORT to
 * preset_drive_import(), and everything else written is discarded. This file calls no flash function. */
#ifndef USBDRV_FAT_H
#define USBDRV_FAT_H
#include <stdint.h>

#define USBDRV_SECTORS          2880u     /* 512-byte sectors */
#define USBDRV_SECTOR_BYTES      512u
#define USBDRV_OVERLAY_SECTORS    52u     /* blueprint 14.12: 9 file-table + 2 root + 1 folder + 36 data + 4 spare */
#define USBDRV_OVERLAY_ENTRY_BYTES 514u   /* a sector number (2 bytes) and its 512 bytes */
#define USBDRV_OVERLAY_BYTES    (USBDRV_OVERLAY_SECTORS * USBDRV_OVERLAY_ENTRY_BYTES)   /* 26,728 bytes */
#define USBDRV_CACHE_BYTES      4104u     /* one file; on the device g_bridge_rx (the bridge is off in this mode) */

/* the fixed layout (blueprint 14.12) */
enum { USBDRV_FAT1_LBA = 1, USBDRV_FAT_SECTORS = 9, USBDRV_FAT2_LBA = 10, USBDRV_ROOT_LBA = 19,
       USBDRV_ROOT_SECTORS = 14, USBDRV_DATA_LBA = 33, USBDRV_CLUSTERS = 2847,
       USBDRV_CL_README = 2, USBDRV_CL_FACTORY = 3, USBDRV_CL_DX7 = 4, USBDRV_CL_USER = 9, USBDRV_CL_IMPORT = 14,
       USBDRV_CL_FILES = 16, USBDRV_FILE_CLUSTERS = 9 };

typedef struct {
    uint8_t imported;      /* files stored as new banks */
    uint8_t invalid;       /* 4,104-byte files that are not a valid DX7 32-voice message (or had a sector missing) */
    uint8_t full;          /* valid files with no empty DX7 bank left */
    uint8_t failed;        /* the write itself failed or did not finish */
    uint8_t ignored;       /* other files in IMPORT (wrong size) */
    int8_t  last_error;    /* the last PRESET_ERR_* seen, 0 if none */
} usbdrv_report_t;

void usbdrv_fat_init(void);   /* ctx: MAIN. reads the file list once (it does not change in the mode); overlay emptied */
/* ctx: MAIN, before usbdrv_fat_init's first read. cache: 4,104 bytes. overlay: borrowed memory (O-14-7), or NULL for a
 * read-only disk (every write then returns -1). Additional to the blueprint's list: the memory is borrowed, not owned. */
void usbdrv_fat_set_memory(uint8_t *cache, void *overlay, uint32_t overlay_bytes);
void usbdrv_fat_read(uint32_t lba, uint8_t out[512]);             /* ctx: MAIN */
int  usbdrv_fat_write(uint32_t lba, const uint8_t in[512]);       /* ctx: MAIN. 0, or -1 when the overlay is full */
int  usbdrv_fat_import(void);   /* ctx: MAIN. number imported; runs once per usbdrv_fat_init (a second call returns 0) */
const usbdrv_report_t *usbdrv_fat_report(void);                    /* ctx: MAIN. the last import's result */
uint16_t usbdrv_fat_overlay_used(void);                            /* ctx: MAIN. sectors held (for measuring) */
#endif
