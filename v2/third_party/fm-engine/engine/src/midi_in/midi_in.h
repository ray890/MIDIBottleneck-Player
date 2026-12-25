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
/* midi_in.h - external MIDI ports into the event queue (section 8). */
#ifndef MIDI_IN_H
#define MIDI_IN_H
#include "../core/fmx_types.h"
void     midi_in_init(void);                  /* ctx: INIT */
void     midi_in_pump(void);                  /* ctx: PUMP */
int      midi_in_sysex_read(uint8_t src, uint8_t *buf, uint16_t cap);  /* ctx: MAIN. bytes of one complete message, 0 = none, -1 = damaged message skipped (WP-08-8: was uint16_t, changed to int as the blueprint says) */
void     midi_in_set_full_mode(uint8_t mode); /* ctx: MAIN. MIDI_FULL_*; one byte read by PUMP, which clears owed_drop when it changes */
void     midi_in_set_release_protect(uint8_t on); /* ctx: MAIN. R110 note-off protection, 1 (default) or 0; read once per pump call */
void     midi_in_held_clear(void);             /* ctx: MAIN. R207: forget all held notes (USB unplugged); the next pump applies it. A CTL_PANIC does the same inside the pump */
void     midi_in_held_notes(uint32_t out[4]);  /* ctx: MAIN. R206: notes held at the external inputs (any channel), bit n%32 of out[n/32] */

/* WP-08-6: the pump and the full-queue rules (8.6). */
/* QUEUE FULL (T15, project decision of 24 Dec 2026). The two drop modes are note-based (note-offs are never lost) or event-based
   (anything is dropped, less work per message) as midi_in_set_release_protect() says; WAIT's fall-back is always
   note-based. */
enum { MIDI_FULL_WAIT = 0, MIDI_FULL_DROP_NEW = 1, MIDI_FULL_DROP_OLD = 2,
       MIDI_FULL_DROP_KEEP = MIDI_FULL_DROP_NEW /* its older name, still used by tests */ };
enum { MIDI_ST_OPEN = 0, MIDI_ST_WAITING = 1, MIDI_ST_SHEDDING = 2 };
#ifndef MIDI_IN_MAX_PER_PUMP           /* a build option only for the PC package (FM Core phase 1); the FM-1 never defines it */
#define MIDI_IN_MAX_PER_PUMP   64u    /* packets read per midi_in_pump() call */
#endif
#define MIDI_IN_WAIT_LIMIT_DEF 500u   /* ms, SET_MIDI_WAIT_LIMIT_MS default */
void     midi_in_set_wait_limit_ms(uint16_t ms);   /* ctx: MAIN; 0 = no limit (SHEDDING never entered) */
uint8_t  midi_in_state(void);                      /* ctx: ANY; MIDI_ST_* */
uint16_t midi_in_owed(void);                       /* ctx: ANY; releases owed (deferred, not yet pushed) */
/* E2 (project decision of 25 Nov): every received message in exactly one bucket, so that always
   received == played + dropped + ignored + waiting (waiting: held or owed right now, usually 0).
   played  = put into the event queue for the synth, or a SysEx message handed on undamaged;
   dropped = thrown away (queue full, the note-off of a dropped note, damaged SysEx, voided by a panic);
   ignored = deliberately not used: clock and other real-time bytes, active sensing, system common, invalid bytes.
   Totals since switch-on (wrapping at 2^32 keeps the identity). */
typedef struct { uint32_t received, played, dropped, ignored, waiting; } midi_in_bal_t;
void     midi_in_balance(midi_in_bal_t *out);      /* ctx: MAIN */

/* WP-08-8: SysEx rings (8.9). Sources: */
#define MIDI_SYSEX_SRC_USB 0
#define MIDI_SYSEX_SRC_TRS 1
#define MIDI_SYSEX_SRC_BLE 2
#define MIDI_SYSEX_MARKER  0xFF   /* in a ring: the partial message before it is damaged */
void midi_in_sysex_init(void);                                  /* ctx: INIT */
/* ctx: PUMP. One SysEx byte of port src, F0 and F7 included; the caller drops real-time bytes.
   Returns 0 when the byte was stored or deliberately discarded. hold = 1 (USB, wait mode): if the
   ring is full, returns -1 and changes nothing, so the caller keeps the byte and retries.
   hold = 0 (or after midi_in_sysex_abort): a full ring damages the message (counts
   TELE_MIDI_SYSEX_DAMAGED once, discards the rest up to F7, writes the marker 0xFF in its place). */
int      midi_in_sysex_write(uint8_t src, uint8_t b, uint8_t hold);
/* Wait time-out or drop mode: damage the message in progress, as above. */
void     midi_in_sysex_abort(uint8_t src);   /* ctx: PUMP */
/* Try to write a marker that was waiting for room; call once per pump pass. */
void     midi_in_sysex_service(void);        /* ctx: PUMP */

/* WP-08-5: serial byte parser (8.4). The blueprint's pad[3] is used as ev_src, ring_src, pad. */
typedef struct {
    uint8_t status;    /* running status, 0 = none                     */
    uint8_t need;      /* data bytes this status needs: 1 or 2         */
    uint8_t have;      /* data bytes collected: 0 or 1                 */
    uint8_t d1;        /* first data byte                              */
    uint8_t in_sysex;  /* 1 between F0 and F7                          */
    uint8_t ev_src;    /* SRC_* written into every event               */
    uint8_t ring_src;  /* MIDI_SYSEX_SRC_* the SysEx bytes are written to */
    uint8_t pad;
} midi_ser_t;          /* 8 bytes */
void midi_ser_init(midi_ser_t *s, uint8_t ev_src, uint8_t ring_src);   /* ctx: INIT */
/* ctx: PUMP. Returns 1 when *out is a complete channel message. SysEx bytes (F0..F7 and the
   status byte that cuts one short) are written by the parser itself to midi_in_sysex_write
   (src = ring_src, hold = 0: a serial line cannot wait), so the ring marks damage. */
int midi_ser_byte(midi_ser_t *s, uint8_t b, midi_ev_t *out);

/* WP-08-4: USB / Bluetooth packet unpacking (8.4). */
#include "../event_queue/event_queue.h"
/* Packet byte order inside uint32_t (platform fact, plat.h 102 and bsp/chip/usb.c 2008): byte 0 = the
   header (cable number in bits 7..4, CIN in bits 3..0) is the LOW byte, bits 7..0; byte 1 (status) is
   bits 15..8; byte 2 bits 23..16; byte 3 bits 31..24. */
#define MIDI_UNPACK_NONE   0   /* nothing to do (ignored or invalid; the counter is already bumped) */
#define MIDI_UNPACK_EVENT  1   /* *out holds one channel event (class bits left 0 for the pump)      */
#define MIDI_UNPACK_SYSEX  2   /* *sysex_n (1..3) bytes in sysex[] go to midi_in_sysex_write         */
#define MIDI_UNPACK_BYTE   3   /* CIN 0xF plain byte, not real-time: sysex[0], *sysex_n = 1; the caller
                                  feeds it to the serial byte parser of that source (midi_ser_byte)  */
/* Action codes of MIDI_IN_CIN[16] (8-bit entries). */
enum { CINA_INVALID = 0, CINA_OTHER = 1, CINA_SX3 = 2, CINA_SX1_OR_F6 = 3, CINA_SX2 = 4,
       CINA_SX3_END = 5, CINA_CHANNEL = 6, CINA_SINGLE = 7 };
extern const uint8_t MIDI_IN_CIN[16];
/* ctx: PUMP. pkt: the packet as plat_midi_in gives it. src: SRC_* of fmx_types.h, copied into out->src.
   Returns MIDI_UNPACK_*. Counts TELE_MIDI_RX_INVALID, _OTHER, _REALTIME as 8.4 says. */
int midi_in_unpack(uint32_t pkt, uint8_t src, midi_ev_t *out, uint8_t sysex[3], uint8_t *sysex_n);
#endif
