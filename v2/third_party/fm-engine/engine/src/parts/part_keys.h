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
/* part_keys.h - the keys' part and the ownership rule on a shared part (section 7.4, 7.5). AUDIO only.
 * WP-07-3 (routing, pk_set_part), WP-07-4 (ownership), WP-07-5 (protection, one-pass keep rule). */
#ifndef PART_KEYS_H
#define PART_KEYS_H
#include "parts.h"

/* Case 5 of 7.5 (O-07-3, accepted): one pass that spares the keys' voices. 0 = cases 3 and 4. */
#ifndef PART_KEYS_KEEP
#define PART_KEYS_KEEP 1
#endif

/* PART_OWN_LOCAL / PART_OWN_EXT are in parts.h (EXT = 0, LOCAL = 1). */
typedef struct {
    uint32_t own_local[4];   /* bit n: the keys hold note n on the keys' part (n after transpose) */
    uint32_t own_ext[4];     /* bit n: external MIDI holds note n on the keys' part               */
    uint8_t  part;           /* the keys' part, 0..PART_MAX-1                                     */
    uint8_t  protect;        /* SET_KEYS_PROTECT                                                  */
    uint8_t  pedal_local;    /* 1 while the last local controller 64 was >= 64                    */
    uint8_t  sel_ch;         /* the selected channel 0..15 (channel monitor step 2; never stored, starts at 0)  */
    uint8_t  none;           /* 1 while no part listens on sel_ch: the keys are silent                          */
} part_keys_t;             /* 52 bytes; one object g_pk (36 in the blueprint's count of two 16-byte maps) */

extern part_keys_t g_pk;
#define keys_part (g_pk.part)       /* request R-07-d: one copy only */

void pk_init(void);                              /* ctx: INIT. maps empty, part 0, protect 0 (the settings path sets it) */
FMX_RAMCODE void pk_on_started(uint8_t note, uint8_t owner);   /* ctx: AUDIO. after the part's note-on action, if it was not refused */
FMX_RAMCODE int  pk_off_allowed(uint8_t note, uint8_t owner);  /* ctx: AUDIO. before the part's note-off action: 1 = carry it out */
FMX_RAMCODE void pk_release_owner(uint8_t owner);              /* ctx: AUDIO. end every note of one owner */
FMX_RAMCODE void pk_ext_all_off(uint8_t cc);                   /* ctx: AUDIO. external controllers 120, 123-125 on the keys' part (all four cases) */
FMX_RAMCODE void pk_clear(void);                               /* ctx: AUDIO. both maps empty */
FMX_RAMCODE void pk_set_part(uint8_t new_part);                /* ctx: AUDIO. 7.4 */
FMX_RAMCODE void pk_select_channel(uint8_t ch);                /* ctx: AUDIO. the keys play the first part on channel ch (0..15); held keys end now */
FMX_RAMCODE uint8_t pk_follow(void);                           /* ctx: AUDIO. the part the keys play now (re-resolved from the channel), or PART_NONE */
FMX_RAMCODE void pk_set_protect(uint8_t on);                   /* ctx: AUDIO. SET_KEYS_PROTECT */
FMX_RAMCODE void pk_panic(void);                               /* ctx: AUDIO. both maps empty, local pedal flag down */

/* part_event.c: the normal action of controllers 120 and 123-125 on one part (6.4), used by pk_ext_all_off() */
FMX_RAMCODE void part_off_normal(part_t *p, uint8_t idx, uint8_t cc);   /* ctx: AUDIO */

#ifdef PK_CALL_COUNT        /* test builds: counts calls to pk_* from the event path */
extern uint32_t g_pk_calls;
#endif
#endif
