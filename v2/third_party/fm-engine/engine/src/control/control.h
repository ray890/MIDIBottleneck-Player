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
/* control.h - main loop and the MAIN -> AUDIO command path (section 1.8). */
#ifndef CONTROL_H
#define CONTROL_H
#include "../core/fmx_types.h"

typedef struct {
    uint8_t  op;     /* CTL_* below */
    uint8_t  part;   /* 0..15, or 0xFF for not part-specific */
    uint16_t id;     /* parameter or setting ID */
    int32_t  value;
} ctl_cmd_t;         /* 8 bytes */
enum { CTL_NOP = 0, CTL_PART_PARAM = 1, CTL_PART_PATCH_SWAP = 2, CTL_SETTING = 3,
       CTL_MIDI_EVENT = 4 /* value holds a midi_ev_t */,
       CTL_PANIC = 5, CTL_VOICE_CAP = 6, CTL_FX_PARAM = 7, CTL_EQ_BAND = 8, CTL_SPK = 9 };
#define CTL_PANIC_WAITING 1    /* CTL_PANIC's value: note-ons still waiting in the event queues are dropped too (the user's ALL NOTES OFF) */
typedef uint32_t ctl_note_t;  /* (kind << 24) | (part << 16) | value */

/* Command path (WP-01-3, ctlq.c). g_ctlq: 64 slots MAIN -> AUDIO; g_notifyq: 32 slots
   AUDIO -> MAIN. Both are spsc rings with one writer and one reader (rule R3). */
/* CTLQ_SLOTS, NOTEQ_SLOTS and CTLQ_MAX_PER_BLOCK come from fmx_config.h. */
#define CTL_OP_COUNT        32          /* ops 0..31; 10..31 are free for later sections */
#define CTL_PART_NONE       0xFF
#define CTL_NOTE_MAKE(kind, part, value) ((ctl_note_t)((((uint32_t)(kind) & 0xFFu) << 24) | (((uint32_t)(part) & 0xFFu) << 16) | ((uint32_t)(value) & 0xFFFFu)))
#define CTL_NOTE_KIND(n)    ((uint8_t)((n) >> 24))
#define CTL_NOTE_PART(n)    ((uint8_t)((n) >> 16))
#define CTL_NOTE_VALUE(n)   ((uint16_t)((n) & 0xFFFFu))

/* ctx: AUDIO. The owning component's setter for one op. It must take constant time. */
typedef void (*ctl_handler_t)(const ctl_cmd_t *cmd);

/* ctx: INIT. Before AUDIO or MAIN use the queues; also resets them and the counters.
   Handlers stay registered. */
void    ctlq_init(void);
/* ctx: INIT. Registers the setter for op (0..CTL_OP_COUNT-1); NULL removes it. Returns 0, or -1
   for an op out of range. A command with no setter is dropped and counted. */
int     ctlq_set_handler(uint8_t op, ctl_handler_t fn);
/* ctx: any. Commands dropped because their op had no setter or was out of range. */
uint32_t ctlq_dropped_cmds(void);   /* ctx: any */
/* ctx: any. Notices dropped because g_notifyq was full. */
uint32_t ctl_dropped_notes(void);   /* ctx: any */

void    ctl_main_loop(void);                  /* ctx: MAIN */
int     ctl_post(const ctl_cmd_t *cmd);       /* ctx: MAIN. 0 = queued, -1 = full */
void    ctlq_apply(void);                     /* ctx: AUDIO */
void    ctl_notify(ctl_note_t note);          /* ctx: AUDIO */
int     ctl_poll_note(ctl_note_t *note);      /* ctx: MAIN. 1 = one notice returned, 0 = none */
uint8_t ctl_room(void);                       /* ctx: MAIN. free slots in g_ctlq */
#endif
