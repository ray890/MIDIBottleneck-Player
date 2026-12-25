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
/* bridge_int.h - bridge internals shared by the bridge .c files and the host tests (section 14.6, 14.7). */
#ifndef BRIDGE_INT_H
#define BRIDGE_INT_H
#include "bridge.h"
#include "bridge_codec.h"

typedef struct { uint8_t tr, tag; uint16_t cmd; const uint8_t *arg; uint16_t arg_len; } bridge_req_t;
typedef struct { uint8_t *out; uint16_t cap, len; uint16_t sub; } bridge_rsp_t;   /* handler appends results */
typedef uint8_t (*bridge_fn_t)(const bridge_req_t *rq, bridge_rsp_t *rs);         /* returns BR_ERR_* */

enum { BR_OK = 0, BR_ERR_UNKNOWN_CMD = 1, BR_ERR_LENGTH = 2, BR_ERR_VALUE = 3, BR_ERR_LOCKED = 4, BR_ERR_BUSY = 5,
       BR_ERR_MODE = 6, BR_ERR_UNSUPPORTED = 7, BR_ERR_TOO_BIG = 8, BR_ERR_TRANSPORT = 9, BR_ERR_FAILED = 10,
       BR_ERR_DENIED = 11 };
enum { BR_F_ANY = 0, BR_F_NOT_BLE = 1, BR_F_CDC_ONLY = 2,         /* bits; the first two limit the transport */
       BR_F_FLASH = 4 };                                          /* a yes to it writes the flash (18.6 layer 5); check W1 reads it */
enum { BR_K_STATUS = 0, BR_K_REQ = 1, BR_K_RSP = 2, BR_K_EVENT = 3, BR_K_STREAM = 4 };

/* One line of bridge_cmds.def, after the preprocessor. */
typedef struct { uint16_t cmd; uint8_t cmd_class, flags; bridge_fn_t fn; } br_cmd_t;
extern const br_cmd_t BR_TABLE[];
extern const uint16_t BR_TABLE_N;

/* Response helpers: append to rs; BR_OK, or BR_ERR_TOO_BIG without writing when it would not fit. */
uint8_t br_rsp_u(bridge_rsp_t *rs, uint32_t v, uint8_t nbytes);     /* ctx: MAIN */
uint8_t br_rsp_s35(bridge_rsp_t *rs, int32_t v);                    /* ctx: MAIN */
uint8_t br_rsp_raw(bridge_rsp_t *rs, const uint8_t *p, uint16_t n); /* ctx: MAIN. plain 7-bit bytes, copied as they are */

void br_route(uint8_t src, const uint8_t *msg, uint16_t len);       /* ctx: MAIN. one whole SysEx message F0..F7 */
void br_frame_in(uint8_t tr, const uint8_t *frame, uint16_t len);   /* ctx: MAIN. a bridge frame (14.4); parses and dispatches */
void br_dispatch(uint8_t tr, uint8_t tag, uint16_t cmd, const uint8_t *arg, uint16_t arg_len);   /* ctx: MAIN */
void br_identity_reply(uint8_t src, uint8_t dev);                   /* ctx: MAIN */
uint16_t br_frame_max(uint8_t tr);                                  /* ctx: MAIN. whole-frame limit of a transport */
uint16_t br_data_max(uint8_t tr);                                   /* ctx: MAIN. raw bytes per frame of a transport */
uint8_t  br_tx_busy(uint8_t tr);                                    /* ctx: MAIN. 1 = a response is waiting for room on this transport */

void br_cdc_init(void);                                             /* ctx: INIT */
void br_cdc_task(void);                                             /* ctx: MAIN. serial port: read, flush the stream holding area */
void bridge_stream_write(uint8_t stream, const uint8_t *p, uint16_t n);   /* ctx: MAIN. stream 0 log, 1 echo; serial port only */
void br_event_init(void);                                          /* ctx: INIT */
void br_event_task(void);                                           /* ctx: MAIN. watches the counters and the state, sends queued events */
void br_event_hold(void);                                           /* ctx: MAIN. before a computer's message is handled ... */
void br_event_release(void);                                        /* ctx: MAIN. ... and after it: its own setting changes raise no event 9 */

/* Hooks owned by other sections (tests provide stubs; the device build gets the real ones). */
int  preset_sysex(uint8_t src, const uint8_t *msg, uint16_t len);   /* ctx: MAIN. section 5. 1 = consumed (as presets.h declares it) */
void part_sysex_master_volume(uint8_t lsb, uint8_t msb);            /* ctx: MAIN. section 6 */
uint8_t gm_sysex(uint8_t src, const uint8_t *msg, uint16_t len);    /* ctx: MAIN. section 10 (gm.c). 1 = it was a GM System On/Off message */
void boot_sysex_unclaimed(uint8_t src, const uint8_t *msg, uint16_t len);   /* ctx: MAIN. section 17 */
#endif
