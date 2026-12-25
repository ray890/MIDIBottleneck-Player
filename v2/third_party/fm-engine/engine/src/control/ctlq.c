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
/* ctlq.c - the MAIN -> AUDIO command path and the AUDIO -> MAIN notices (WP-01-3).
   No allocation, only 16/32-bit math. ctl_post/ctl_room: MAIN is the only writer of g_ctlq.
   ctlq_apply: AUDIO is the only reader. ctl_notify: AUDIO is the only writer of g_notifyq. */
#include "control.h"
#include "../core/spsc.h"

static ctl_cmd_t  s_cmd_store[CTLQ_SLOTS];
static ctl_note_t s_note_store[NOTEQ_SLOTS];
static spsc_t     g_ctlq;
static spsc_t     g_notifyq;
static ctl_handler_t s_handlers[CTL_OP_COUNT];
static volatile uint32_t s_dropped_cmds;
static volatile uint32_t s_dropped_notes;

/* ctx: INIT */
void ctlq_init(void)
{
    spsc_init(&g_ctlq, s_cmd_store, (uint16_t)sizeof(ctl_cmd_t), CTLQ_SLOTS);
    spsc_init(&g_notifyq, s_note_store, (uint16_t)sizeof(ctl_note_t), NOTEQ_SLOTS);
    s_dropped_cmds = 0;
    s_dropped_notes = 0;
}

/* ctx: INIT */
int ctlq_set_handler(uint8_t op, ctl_handler_t fn)
{
    if (op >= CTL_OP_COUNT) return -1;
    s_handlers[op] = fn;
    return 0;
}

/* ctx: any */
uint32_t ctlq_dropped_cmds(void) { return s_dropped_cmds; }
uint32_t ctl_dropped_notes(void) { return s_dropped_notes; }

/* ctx: MAIN */
int ctl_post(const ctl_cmd_t *cmd)
{
    if (cmd == 0) return -1;
    return FMX_FAR(spsc_push)(&g_ctlq, cmd);      /* flash code calling RAM code (spsc.c) */
}

/* ctx: MAIN */
uint8_t ctl_room(void)
{
    uint16_t n = FMX_FAR(spsc_count)(&g_ctlq);
    return (uint8_t)(CTLQ_SLOTS - n);
}

/* ctx: AUDIO. Applies at most CTLQ_MAX_PER_BLOCK commands, in order. */
FMX_RAMCODE void ctlq_apply(void)
{
    uint8_t i;
    ctl_cmd_t c;
    for (i = 0; i < CTLQ_MAX_PER_BLOCK; i++) {
        if (spsc_pop(&g_ctlq, &c) != 0) break;
        if (c.op == CTL_NOP) continue;
        if (c.op < CTL_OP_COUNT && s_handlers[c.op] != 0) s_handlers[c.op](&c);
        else s_dropped_cmds++;
    }
}

/* ctx: AUDIO. A full queue drops the notice and counts it; AUDIO never waits. RAM code: gm_set_mode() (RAM)
   calls it (WP-10-8), and RAM code calls spsc_push() directly. */
FMX_RAMCODE void ctl_notify(ctl_note_t note)
{
    if (spsc_push(&g_notifyq, &note) != 0) s_dropped_notes++;
}

/* ctx: MAIN */
int ctl_poll_note(ctl_note_t *note)
{
    if (note == 0) return 0;
    return FMX_FAR(spsc_pop)(&g_notifyq, note) == 0 ? 1 : 0;
}
