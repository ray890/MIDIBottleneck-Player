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
/* boot.h - start-up order, safe mode, version, update/recovery entry (section 17; WP-17-4, WP-17-6). */
#ifndef BOOT_H
#define BOOT_H
#include "../core/fmx_types.h"

enum { BOOT_MODE_NORMAL = 0, BOOT_MODE_SAFE_KEY = 1, BOOT_MODE_SAFE_CRASH = 2, BOOT_MODE_SAFE_IMAGE = 3 };
enum { BOOT_ERR_BATTERY = -1, BOOT_ERR_BUSY = -2, BOOT_ERR_NOT_CONFIRMED = -3, BOOT_ERR_UNSUPPORTED = -4 };

#define BOOT_HEALTHY_MS        10000u    /* a start is "healthy" after this long without a failure */
#define BOOT_CRASH_LIMIT       3u        /* this many unhealthy starts in a row -> safe mode */
#define BOOT_KEYS_READ_MS      200u      /* the key read of 17.4 step 2 */
#define BOOT_RECOVERY_HOLD_MS  5000u     /* OCT- and OCT+ held together */
#define BOOT_RESCUE_ASK_MS     10000u    /* the question after the hold cancels itself after this */
#define BOOT_MAIN_STALE_MS     2000u     /* MAIN silent this long = frozen: the hold switches without the question */
#define BOOT_UPDATE_ARM_MS    120000u   /* the armed-update window */
#define BOOT_CONFIRM_MS        30000u    /* an unanswered recovery dialog closes after this */
#define BOOT_UPDATE_SAVE_WAIT_MS 5000u   /* the final save before arming may take this long */

/* Dialog ids of section 13.6 / 17.10 (the screen owns the dialog; boot only asks for it). */
#define BOOT_CONFIRM_UPDATE_ARM 16u
#define BOOT_CONFIRM_RECOVERY   17u

/* The recovery message F0 22 24 35 7D F7 (exactly 6 bytes, USB port only). */
#define BOOT_SYX_RECOVERY_LEN 6u
extern const uint8_t BOOT_SYX_RECOVERY[BOOT_SYX_RECOVERY_LEN];

void     boot_init_sequence(void);            /* ctx: INIT */
void     boot_keys_at_start(void);            /* ctx: INIT. the 200 ms key read of 17.4 step 2 */
void     boot_task(void);                     /* ctx: MAIN. healthy mark; the armed-update window */
/* Packed version: (major << 16) | (minor << 8) | patch, each 0..127 (they travel in SysEx).
   Decided here (WP-17-4), as section 14's bridge already assumed. */
uint32_t boot_version(void);                  /* ctx: ANY */
const char *boot_build_id(void);              /* ctx: ANY. 8 characters + 0: 7 hex digits of the commit, then 'c' clean or 'd' dirty */
int      boot_safe_mode(void);                /* ctx: ANY. BOOT_MODE_*, 0 = normal */
uint8_t  boot_core1_up(void);                 /* ctx: ANY. 1 = the second core was started at boot */
int      boot_request_update(void);           /* ctx: MAIN. first step auth_consume(AUTH_CLASS_UPDATE); 0 = armed, <0 = BOOT_ERR_* */
int      boot_request_recovery(void);         /* ctx: MAIN. first step auth_consume(AUTH_CLASS_RECOVERY); returns only if refused (<0) */
/* Every SysEx message the bridge did not claim (14.3 row 6). src = MIDI_SYSEX_SRC_*. */
void     boot_sysex_unclaimed(uint8_t src, const uint8_t *msg, uint16_t len);   /* ctx: MAIN */
void     boot_keys_tick(uint8_t oct_minus, uint8_t oct_plus);   /* ctx: PUMP. flash code, called through FMX_FAR from keys_scan_tick */
uint8_t  boot_rescue_asking(void);                /* ctx: ANY. 1 while the screen must show "RESCUE MODE? SAVE = YES" */
/* The screen reports the answer of the recovery or update dialog (SEL = 1, HOME or timeout = 0). */
void     boot_confirm_answer(uint8_t dialog, int yes);   /* ctx: MAIN */

/* Used inside src/boot only. */
void     boot_keys_reset(void);               /* ctx: INIT. clears the rescue-hold state (host tests) */
void     boot_main_beat(void);               /* ctx: MAIN. proof of life for the PUMP's rescue hold */
void     boot_entry_task(void);            /* ctx: MAIN. called by boot_task() */
int      boot_update_armed(void);             /* ctx: ANY. 1 = update messages are accepted now */
#endif
