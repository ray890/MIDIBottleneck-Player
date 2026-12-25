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
/* boot_image.h - program image header and start-up CRC check (WP-17-3, blueprint 17.4).
 * Header layout, little-endian, 32 bytes:
 *   0  magic "FMXIMG01" (8)   8  length u32 (bytes covered: the whole image from its first byte)
 *  12  crc32 u32 (IEEE; taken over the covered bytes with this field read as zero)
 *  16  version[3]  19  build_id[8]  27  pad[5] (zero)
 * The CRC is over the plain image as the processor sees it (the package ciphers the program
 * area on the way in; the flash controller deciphers it on every read). The header is the constant
 * fmx_image_hdr (boot_image_hdr.c) in the program's read-only data; its offset is its address minus
 * _start, the program's first byte (0x02000120). tools/fmx_image_pack.py fills it in after linking. */
#ifndef BOOT_IMAGE_H
#define BOOT_IMAGE_H
#include <stdint.h>

#define FMX_IMAGE_MAGIC     "FMXIMG01"
#define FMX_IMAGE_HDR_SIZE  32u
#define FMX_IMAGE_MAX_LEN   585728u   /* 0x4000..0x93000, the whole area the loader writes */
#define FMX_IMAGE_SLOT      0x8DFBCu  /* the program's own slot in it (the board's app_packed.ld, fm1pkg_make.py) */

/* The one switch: 0 = the start-up check only reports (boot_image_result()) and boot_image_check() answers
 * "no image", so it can never cause safe mode; 1 = a damaged program starts in safe mode. Stays 0 until a
 * device has shown result 0 at every start (blueprint 17.4). */
#ifndef FMX_IMAGE_ENFORCE
#define FMX_IMAGE_ENFORCE 0
#endif

typedef struct {
    uint8_t  magic[8];
    uint32_t length;
    uint32_t crc32;
    uint8_t  version[3];
    char     build_id[8];
    uint8_t  pad[5];
} fmx_image_hdr_t;
typedef char fmx_image_hdr_size_check[(sizeof(fmx_image_hdr_t) == FMX_IMAGE_HDR_SIZE) ? 1 : -1];

/* Results of boot_image_verify() and boot_image_check(). */
enum { BOOT_IMAGE_OK = 0, BOOT_IMAGE_ERR_MAGIC = -1, BOOT_IMAGE_ERR_LENGTH = -2,
       BOOT_IMAGE_ERR_CRC = -3, BOOT_IMAGE_ERR_NOIMAGE = -4,
       BOOT_IMAGE_ERR_UNSTABLE = -5 };   /* two readings gave two different sums: a reading fault, not damage */

/* zlib convention: boot_crc32(0, p, n) is the CRC of a whole buffer; chain by passing the
 * previous result. "123456789" gives 0xCBF43926. Table of 256 words, no 64-bit arithmetic. */
uint32_t boot_crc32(uint32_t crc, const void *p, uint32_t n);      /* ctx: ANY */

/* Check an image in memory: header at byte offset hdr_off (a multiple of 4), `avail` bytes
 * readable. Returns BOOT_IMAGE_OK or a BOOT_IMAGE_ERR_* value. */
int boot_image_verify(const void *img, uint32_t avail, uint32_t hdr_off);   /* ctx: ANY */

/* The start-up verdict: OK; NOIMAGE when no usable header stands at hdr_off (wrong magic, a length that is
 * zero or impossible: not damage); CRC only when two readings in a row give the same wrong sum; UNSTABLE
 * when they differ. */
int boot_image_judge(const void *img, uint32_t avail, uint32_t hdr_off);    /* ctx: INIT */
int boot_image_verdict(uint32_t want, uint32_t first, uint32_t second);     /* ctx: ANY. its last step */

/* Check the running image, keep the verdict for boot_image_result(), and answer it to the start-up
 * sequence only when FMX_IMAGE_ENFORCE is 1 (else NOIMAGE). A PC build has no running image: NOIMAGE. */
int boot_image_check(void);                                         /* ctx: INIT */
int boot_image_result(void);                                        /* ctx: ANY. NOIMAGE before the check */
#endif
