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
/* midi_in_sysex.c - the three SysEx byte rings (blueprint 8.9, WP-08-8).
   Writer: PUMP. Reader: MAIN (bridge_task). Bytes are stored as received, F0 and F7 included.
   A damaged message is replaced in the ring by one marker byte 0xFF after the partial bytes;
   the reader throws the partial message away and returns -1 once. No allocation, 16-bit math. */
#include "midi_in.h"
#include "../core/spsc.h"
#include "../core/fmx_attrs.h"
#include "../telemetry/telemetry.h"

#define SX_N        3
#define SX_F0       0xF0u
#define SX_F7       0xF7u

enum { W_IDLE = 0, W_IN = 1, W_DISCARD = 2 };

typedef struct { uint8_t state; uint8_t marker_pending; } sx_wr_t;                  /* PUMP only  */
typedef struct { uint8_t *buf; uint16_t len; uint8_t skip; } sx_rd_t;               /* MAIN only  */

static uint8_t g_store_usb[2048] FMX_POOL;
static uint8_t g_store_trs[512] FMX_POOL;
static uint8_t g_store_ble[512] FMX_POOL;
static spsc_t  g_ring[SX_N];
static sx_wr_t g_wr[SX_N];
static sx_rd_t g_rd[SX_N];

/* ctx: INIT */
void midi_in_sysex_init(void)
{
    uint8_t i;
    spsc_init(&g_ring[0], g_store_usb, 1, 2048);
    spsc_init(&g_ring[1], g_store_trs, 1, 512);
    spsc_init(&g_ring[2], g_store_ble, 1, 512);
    for (i = 0; i < SX_N; i++) {
        g_wr[i].state = W_IDLE;
        g_wr[i].marker_pending = 0;
        g_rd[i].buf = NULL;
        g_rd[i].len = 0;
        g_rd[i].skip = 0;
    }
}

/* ctx: PUMP (private) */
static void sx_flush_marker(uint8_t src)
{
    uint8_t m = MIDI_SYSEX_MARKER;
    if (g_wr[src].marker_pending && FMX_FAR(spsc_push)(&g_ring[src], &m) == 0) {   /* flash calling RAM code */
        g_wr[src].marker_pending = 0;
    }
}

/* ctx: PUMP (private). Count it, queue the marker. ended = 1 when the message is over
   (F7 or a status byte seen); 0 when its remaining bytes must be discarded up to F7. */
static void sx_damage(uint8_t src, uint8_t ended)
{
    tele_count(TELE_MIDI_SYSEX_DAMAGED, 1);
    g_wr[src].marker_pending = 1;
    g_wr[src].state = ended ? W_IDLE : W_DISCARD;
    sx_flush_marker(src);
}

/* ctx: PUMP */
int midi_in_sysex_write(uint8_t src, uint8_t b, uint8_t hold)
{
    sx_wr_t *w;
    if (src >= SX_N) {
        return 0;
    }
    w = &g_wr[src];
    sx_flush_marker(src);

    if (w->state == W_DISCARD) {
        if (b == SX_F7) {
            w->state = W_IDLE;
            sx_flush_marker(src);
            return 0;
        }
        if (b < 0x80u) {
            return 0;
        }
        w->state = W_IDLE;              /* a status byte ends the discarded message */
    } else if (w->state == W_IN) {
        if (b == SX_F7) {
            if (FMX_FAR(spsc_push)(&g_ring[src], &b) == 0) {
                w->state = W_IDLE;
            } else if (hold) {
                return -1;
            } else {
                sx_damage(src, 1);
            }
            return 0;
        }
        if (b < 0x80u) {
            if (FMX_FAR(spsc_push)(&g_ring[src], &b) != 0) {
                if (hold) {
                    return -1;
                }
                sx_damage(src, 0);
            }
            return 0;
        }
        sx_damage(src, 1);              /* cut short by a status byte (not stored) */
    }

    /* idle: only F0 starts a message */
    if (b != SX_F0) {
        return 0;
    }
    if (w->marker_pending) {            /* no room even for the marker yet */
        if (hold) {
            return -1;
        }
        tele_count(TELE_MIDI_SYSEX_DAMAGED, 1);
        w->state = W_DISCARD;
        return 0;
    }
    if (FMX_FAR(spsc_push)(&g_ring[src], &b) == 0) {
        w->state = W_IN;
    } else if (hold) {
        return -1;
    } else {
        sx_damage(src, 0);
    }
    return 0;
}

/* ctx: PUMP */
void midi_in_sysex_abort(uint8_t src)
{
    if (src < SX_N && g_wr[src].state == W_IN) {
        sx_damage(src, 0);
    }
}

/* ctx: PUMP */
void midi_in_sysex_service(void)
{
    uint8_t i;
    for (i = 0; i < SX_N; i++) {
        sx_flush_marker(i);
    }
}

/* ctx: MAIN. A message longer than the ring is gathered in buf over several calls (0 while
   incomplete), so the caller passes the same buf each time until a call returns non-zero. If buf
   changes while a message is half read, the half message is dropped and -1 returned. */
int midi_in_sysex_read(uint8_t src, uint8_t *buf, uint16_t cap)
{
    sx_rd_t *r;
    uint16_t n;
    uint8_t b;

    if (src >= SX_N || buf == NULL) {
        return 0;
    }
    r = &g_rd[src];
    if ((r->len != 0 || r->skip) && r->buf != buf) {
        r->len = 0;
        r->skip = 0;
        r->buf = buf;
        return -1;
    }
    r->buf = buf;
    n = FMX_FAR(spsc_count)(&g_ring[src]);       /* bound: bytes present at entry */
    while (n--) {
        if (FMX_FAR(spsc_pop)(&g_ring[src], &b) != 0) {
            break;
        }
        if (b == MIDI_SYSEX_MARKER) {
            r->len = 0;
            r->skip = 0;
            return -1;
        }
        if (r->skip) {
            if (b == SX_F7) {
                r->skip = 0;
                return -1;
            }
            continue;
        }
        if (r->len == 0 && b != SX_F0) {
            continue;                   /* stray byte: not part of a message */
        }
        if (r->len >= cap) {            /* message longer than the caller's buffer */
            r->len = 0;
            if (b == SX_F7) {
                return -1;
            }
            r->skip = 1;
            continue;
        }
        buf[r->len++] = b;
        if (b == SX_F7) {
            uint16_t len = r->len;
            r->len = 0;
            return (int)len;
        }
    }
    return 0;
}
