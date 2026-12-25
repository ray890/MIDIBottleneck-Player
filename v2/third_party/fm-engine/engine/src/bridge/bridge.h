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
/* bridge.h - the development bridge (sections 14, 15). */
#ifndef BRIDGE_H
#define BRIDGE_H
#include "../core/fmx_types.h"
#include "../core/fmx_config.h"

#define BRIDGE_PV            1      /* protocol version in every frame                 */
#define BRIDGE_LIST_REV      3      /* revision of the command list (bridge_cmds.def); 2 = 11-23, 17 remote commands added; 3 = 12-24, RC_TEST_AREA */
#define BRIDGE_SYX_MAX       192    /* whole frame, MIDI transports                    */
#define BRIDGE_CDC_MAX       640    /* whole frame, serial port                        */
#define BRIDGE_DATA_MAX_SYX  140    /* raw bytes per frame, MIDI transports            */
#define BRIDGE_DATA_MAX_CDC  152    /* raw bytes per frame, serial port: the reply buffer is BRIDGE_SYX_MAX (178 body bytes), and 4 + 152 + 22 packed fit; 153 would not (review M1; 512 would cost about 1.3 KB of RAM) */
#define BRIDGE_RX_BYTES      4104

typedef enum { BR_T_USB = 0, BR_T_TRS = 1, BR_T_BLE = 2, BR_T_CDC = 3, BR_T_COUNT = 4 } bridge_tr_t;

#define BRIDGE_EVENTS_PER_S  20     /* events sent per transport per second            */
#define BRIDGE_EVENT_QUEUE   16     /* queued events per transport; the oldest is dropped */
#define BRIDGE_EVENT_ARG_MAX 16     /* bytes of arguments per event                    */
enum { BR_EV_OVERRUN = 0, BR_EV_DROP = 1, BR_EV_WAIT_TIMEOUT = 2, BR_EV_MODE = 3, BR_EV_PART_PATCH = 4,
       BR_EV_POWER = 5, BR_EV_STORAGE = 6, BR_EV_AUTH = 7, BR_EV_LOG = 8, BR_EV_SETTING = 9, BR_EV_OUTPUT = 10,
       BR_EV_COUNT = 11 };

/* ctx: MAIN. Raise an event: queued for every transport whose eventMask has the bit. arg: already-encoded 7-bit
   argument bytes (use brc_put_u), len <= BRIDGE_EVENT_ARG_MAX. */
void bridge_event(uint8_t event, const uint8_t *arg, uint8_t len);

void bridge_init(void);                      /* ctx: INIT */
void bridge_set_boot_id(uint16_t id);        /* ctx: INIT. the boot id (boot_id()) the identity and status answers carry */
void bridge_task(void);                       /* ctx: MAIN */
int  bridge_send(uint8_t transport, const uint8_t *msg, uint16_t len);   /* ctx: MAIN. body starts at `kind`; adds envelope and check byte; 0 = sent, -1 = no room (nothing sent), -2 = too long */
#endif
