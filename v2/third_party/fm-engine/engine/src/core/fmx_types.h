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
/* fmx_types.h - shared types (blueprint sections 1.5, 1.10). */
#ifndef FMX_TYPES_H
#define FMX_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include "fmx_config.h"
#include "fmx_attrs.h"

/* Event sources (midi_ev_t.src bits 2..0; bits 7..3 reserved for section 8). */
enum { SRC_USB = 0, SRC_TRS = 1, SRC_BLE = 2, SRC_LOCAL = 3, SRC_BRIDGE = 4 };

/* The common MIDI event: running status already resolved. */
typedef struct {
    uint8_t status;   /* status byte with channel, 0x80..0xEF */
    uint8_t data1;    /* 0..127 */
    uint8_t data2;    /* 0..127; 0 for two-byte messages */
    uint8_t src;      /* SRC_* */
} midi_ev_t;          /* 4 bytes */

/* Operating modes (section 1.10). */
typedef enum { SYS_MODE_FM = 0, SYS_MODE_GM = 1, SYS_MODE_SAFE = 2, SYS_MODE_USB_DRIVE = 3 } sys_mode_t;

/* Execution contexts, for documentation and tests (rule R1). Not used at run time. */
enum { CTX_INIT = 0, CTX_MAIN, CTX_PUMP, CTX_AUDIO, CTX_CORE1, CTX_ANY };

#endif /* FMX_TYPES_H */
