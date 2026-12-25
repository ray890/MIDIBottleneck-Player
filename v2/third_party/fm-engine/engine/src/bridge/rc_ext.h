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
/* rc_ext.h - functions the section-15 handlers need from other sections that do not exist in the tree yet.
   Each is a REQUEST with the signature the blueprint names (15.9). Until the owner provides it, the host
   tests link tests/unit/bridge/rc_ext_stubs.c; the device build fails to link, which is intended. */
#ifndef RC_EXT_H
#define RC_EXT_H
#include "../core/fmx_types.h"
#include "../voice_pool/voice_pool.h"

typedef struct { uint32_t ram_total, ram_static, stack_free, prog_bytes; uint8_t bank_used, bank_total; } sys_mem_t;
typedef struct { uint16_t code, boot_id; uint32_t uptime_s; int32_t arg; } errlog_entry_t;

#ifndef FMX_FOUNDATION
#define FMX_FOUNDATION 0u       /* 0 = Option D, 1 = Option B fallback (section 1); RC_INFO and feature bit 7 */
#endif
uint32_t   bridge_features(void);                              /* ctx: MAIN. the feature bits of 14.7; weak 0 in bridge_core_cmds.c, real in rc_ext_real.c */
sys_mode_t sys_mode(void);                                     /* ctx: MAIN. section 1 */
void       sys_mem_info(sys_mem_t *out);                       /* ctx: MAIN. section 16. stack_free 0x1FFFFF = not measurable */
uint8_t    hal_core1_in_use(void);                             /* ctx: MAIN. section 1. 0 unused, 1 in use */
uint8_t    vpool_cap_now(void);                                /* ctx: MAIN. section 9. min(user cap, governor cap) */
uint16_t   vpool_snapshot(vpool_info_t *dst, uint8_t first, uint8_t n);   /* ctx: MAIN. section 9. returns the total of sounding voices, fills up to n from first */
uint8_t    preset_session_dirty(void);                         /* ctx: MAIN. section 5 */
const char *tele_id_name(uint8_t id);                          /* ctx: MAIN. section 16. NULL = no name */
uint8_t    tele_id_writer(uint8_t id);                         /* ctx: MAIN. section 16. 0 AUDIO, 1 PUMP, 2 MAIN */
int        errlog_get(uint16_t index, errlog_entry_t *e);      /* ctx: MAIN. section 16. total entries (>= 0), -1 when index is past the end */
uint8_t    set_differs_saved(uint16_t id, uint8_t part);       /* ctx: MAIN. section 13 (O-15-1). 1 = the value in force differs from the saved one; part 0xFF for a global setting */
int        errlog_clear(void);                               /* ctx: MAIN. section 16. 0 = queued */
uint8_t    part_muted(uint8_t part);                           /* ctx: MAIN. section 6 (O-15-2). 1 = muted (PART_P_MUTE); a MAIN-side copy of the flag */
uint8_t    part_voice_count(uint8_t part);                     /* ctx: MAIN. section 9. voices sounding on the part */
uint8_t    spk_in_use(void);                                   /* ctx: MAIN. section 12. 1 = the speaker is in use, 0 = headphones */
uint8_t    spk_curve_installed_filters(void);                  /* ctx: MAIN. section 12. n_filters of the installed curve */
int        tele_test_load(uint8_t percent, uint16_t seconds);  /* ctx: MAIN. section 16 (G-16-3). 0 = started, -1 = refused by its limits (60 s above 90 %), -2 = not built */
#endif
