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
/* spsc.c - generic one-writer-one-reader ring (WP-01-2). See spsc.h for the
   ordering rules. No allocation, no 64-bit arithmetic. The byte copy is a plain
   loop rather than memcpy so that no library code (possibly in flash, rule R8)
   is called from AUDIO, PUMP or CORE1. */
#include "spsc.h"

/* ctx: ANY (private). */
static FMX_RAMCODE void spsc_copy_(uint8_t *dst, const uint8_t *src, uint16_t n)
{
    while (n--) {
        *dst++ = *src++;
    }
}

/* ctx: INIT */
void spsc_init(spsc_t *q, void *storage, uint16_t slot_bytes, uint16_t slots)
{
    q->head = 0;
    q->tail = 0;
    q->slot_bytes = slot_bytes;
    if (storage == NULL || slot_bytes == 0 || slots == 0 || slots > 32768u ||
        (slots & (uint16_t)(slots - 1u)) != 0) {
        q->mask = 0;
        q->storage = NULL;
        return;
    }
    q->mask = (uint16_t)(slots - 1u);
    q->storage = (uint8_t *)storage;
}

/* ctx: writer */
FMX_RAMCODE int spsc_push(spsc_t *q, const void *item)
{
    uint16_t head = q->head;                      /* own index: plain read */
    uint16_t tail = SPSC_LOAD_ACQUIRE(&q->tail);  /* reader has finished with slots before tail */
    uint32_t off;

    if (q->storage == NULL) {
        return -1;
    }
    if ((uint16_t)(head - tail) > q->mask) {      /* count == slots: full */
        return -1;
    }
    off = (uint32_t)(head & q->mask) * (uint32_t)q->slot_bytes;
    spsc_copy_(q->storage + off, (const uint8_t *)item, q->slot_bytes);
    SPSC_STORE_RELEASE(&q->head, (uint16_t)(head + 1u)); /* publish after the data */
    return 0;
}

/* ctx: reader */
FMX_RAMCODE int spsc_pop(spsc_t *q, void *item)
{
    uint16_t tail = q->tail;                      /* own index: plain read */
    uint16_t head = SPSC_LOAD_ACQUIRE(&q->head);  /* slot data before head is visible */
    uint32_t off;

    if (q->storage == NULL || head == tail) {
        return -1;
    }
    off = (uint32_t)(tail & q->mask) * (uint32_t)q->slot_bytes;
    spsc_copy_((uint8_t *)item, q->storage + off, q->slot_bytes);
    SPSC_STORE_RELEASE(&q->tail, (uint16_t)(tail + 1u)); /* release the slot after the copy */
    return 0;
}

/* ctx: writer or reader */
FMX_RAMCODE uint16_t spsc_count(const spsc_t *q)
{
    uint16_t head = SPSC_LOAD_ACQUIRE(&q->head);
    uint16_t tail = SPSC_LOAD_ACQUIRE(&q->tail);
    return (uint16_t)(head - tail);
}
