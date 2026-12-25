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
/* midi_in.c - midi_in_pump() and the full-queue rules (blueprint 8.2, 8.6, 8.10; WP-08-6). Own code.
 *
 * One pump call: one hal_ticks24() stamp and one hal_ms() read, then at most MIDI_IN_MAX_PER_PUMP
 * packets, each unpacked (8.4), its SysEx bytes written to the port's ring (8.9), its channel
 * event classified (8.3) and pushed into g_evq_ext under the full-queue rule of its mode (8.6).
 *
 * Modes (byte written by MAIN, read once per call):
 *   MIDI_FULL_WAIT       USB only: a refused USB event (or SysEx byte) is held and no input is read
 *                        any more (state WAITING): the board layer's input is one shared ring, so
 *                        3.5 mm and Bluetooth wait too (review-hal-stubs H1); their own events use
 *                        the release-keeping rule. When a jam has lasted wait_limit_ms the state becomes SHEDDING: the
 *                        release-keeping rule for everything, until the queue is below half its normal region. A jam
 *                        runs from the first refused event until the queue is below that half, however many held
 *                        events got in meanwhile (T13, 12-24; before, each one restarted the clock).
 *   MIDI_FULL_DROP_NEW   what does not fit is dropped.
 *   MIDI_FULL_DROP_OLD   (T15, project decision of 12-24) the oldest waiting messages make room for the new one.
 * NOTE-OFF PROTECT (SET_MIDI_NOTEOFF_PROT; project decision of 12-24) says how the two drop modes drop. Rules (rule_for):
 *   RULE_KEEP   (on: note-based) refused note-on dropped and remembered (owed_drop), its note-off dropped
 *               later; refused releases are owed (owed_off and per-channel bits) and pushed first as soon as
 *               there is room. TELE_MIDI_DROP_RELEASE stays 0. DROP OLD uses the same rule here; the drain
 *               leaves out the oldest non-releases while more than EVQ_SKIM_AT events wait (evq_drain.c).
 *   RULE_EVENT  (off: event-based) nothing about notes is looked at: DROP NEW counts what finds the queue full, by
 *               class, note-offs too (N28, project decision of 12-23: no reserve, nothing owed); DROP OLD lets the queue run
 *               over (evq_set_overrun), so nothing is refused at all. Both have their own short loop (pump_event).
 * WAIT's fall-back (other ports, SHEDDING) is always RULE_KEEP, whatever the row says.
 *
 * Device note (vendor/PLATFORM-FACTS.md item 7): on the FM-1, USB SysEx never comes through
 * plat_midi_in(), so hal_midi_read() hands this pump no USB SysEx packets there; the SysEx path
 * below serves the host build, Bluetooth, and CIN 0xF byte streams. USB SysEx on the device must be
 * fed to the USB ring from the app_sysex hook, which runs in MAIN, not PUMP: the ring's single
 * writer (PUMP) would then be broken. That hand-over is not done here (see the WP-08-6 report).
 *
 * No allocation, no 64-bit types, all state static and written by PUMP only (except the two
 * configuration bytes written by MAIN).
 */
#include <string.h>
#include "midi_in.h"
#include "../event_queue/event_queue.h"
#include "../hal/hal.h"
#include "../telemetry/telemetry.h"

/* Written by AUDIO on CTL_PANIC (8.10). Defined weakly here until the drain package defines it. */
extern volatile uint32_t g_evq_panic_gen;
__attribute__((weak)) volatile uint32_t g_evq_panic_gen;   /* ctx: AUDIO writes, PUMP reads */

enum { HELD_NONE = 0, HELD_EVENT = 1, HELD_SYSEX = 2 };
enum { RULE_WAIT = 0, RULE_KEEP = 1, RULE_EVENT = 2 };         /* what one pump call does with a message (see above) */

#ifdef MIDI_IN_DIRECT
/* PC package only (never defined for the FM-1): the board layer may hand a channel message over as an event,
   filled exactly as midi_in_unpack() fills it (status 0x80..0xEF, data bytes masked to 7 bits, data2 0 for
   0xC0/0xD0, src the port). 0 = nothing, 1 = *pkt is a packet (as hal_midi_read), 2 = *ev is an event. */
int hal_midi_read_direct(uint32_t *pkt, midi_ev_t *ev, uint8_t *src); /* ctx: MAIN */
#endif

static struct {
    uint32_t  held_pkt;          /* HELD_SYSEX: the packet, its bytes before held_pos are written */
    midi_ev_t held_ev;           /* HELD_EVENT: the refused event, class bits set                  */
    uint32_t  wait_since_ms;     /* hal_ms() when WAITING began (the limit's clock for held SysEx)  */
    uint32_t  jam_since_ms;      /* hal_ms() of the jam's first refusal (the limit's clock for held events) */
    uint32_t  wait_last_ms;      /* hal_ms() up to which TELE_MIDI_WAIT_MS has been counted        */
    uint32_t  panic_gen;         /* last g_evq_panic_gen seen                                      */
    uint8_t   held_src, held_valid, held_pos, state, rule_seen, jam, pad[2];   /* rule_seen: RULE_* of the last call; jam: 1 while jam_since_ms runs */
    uint8_t   owed_drop[16][16]; /* a dropped note-on per channel and key: drop its note-off       */
    uint8_t   owed_off[16][16];  /* a refused note-off per channel and key: push it later          */
    uint32_t  owed_cc[8];        /* per-channel bits: refused CC 120..127 (release class); 32-bit: rule R7 point 3 (PUMP reads it) */
    uint32_t  owed_sus, owed_sos;/* per-channel bits: refused sustain-off (CC64), sostenuto-off    */
    uint16_t  owed_ch;           /* channels with any owed_off bit                                 */
    uint16_t  owed_n;            /* owed releases in all the tables above                          */
} s;

static volatile uint8_t  s_mode = MIDI_FULL_WAIT;              /* SET_MIDI_FULL_MODE, G-08-1 pending */
static volatile uint16_t s_wait_limit = MIDI_IN_WAIT_LIMIT_DEF;
static volatile uint8_t  s_protect = 1u;                       /* R110: SET_MIDI_NOTEOFF_PROT (PROVISIONAL) */
static midi_ser_t s_ser[3];                                    /* USB (CIN 0xF), TRS, BLE */
/* R206 key lights: the notes held at the sources, bit n%32 of word n/32 per channel. Note-on sets, note-off clears,
   CC 120 / 123 clear the channel; the sustain pedal is not followed. PUMP writes (each word as one aligned store),
   MAIN reads whole words (R4). Every external input is tracked, whatever the queue does with the event. */
static volatile uint32_t s_held[16][4];
/* R207 bug fix: MAIN asks PUMP to forget every held note (USB unplugged); PUMP clears when the counter moved. */
static volatile uint32_t s_held_clr_req;
static uint32_t s_held_clr_seen;                 /* PUMP only */

/* ctx: PUMP (private). All channels' held notes forgotten. */
static void held_clear_all(void)
{
    uint32_t ch;
    for (ch = 0; ch < 16u; ch++) { s_held[ch][0] = 0u; s_held[ch][1] = 0u; s_held[ch][2] = 0u; s_held[ch][3] = 0u; }
}

/* ctx: MAIN. Forget every held note (key lights), applied by the next pump call. */
void midi_in_held_clear(void) { s_held_clr_req++; }

/* ctx: PUMP (private). One received channel event into s_held. */
static void held_track(const midi_ev_t *ev)
{
    const uint8_t hi = (uint8_t)(ev->status & 0xF0u), ch = (uint8_t)(ev->status & 0x0Fu);
    const uint8_t n = (uint8_t)(ev->data1 & 0x7Fu);
    if (hi == 0x90u && ev->data2 != 0u) s_held[ch][n >> 5] |= 1u << (n & 31u);
    else if (hi == 0x80u || hi == 0x90u) s_held[ch][n >> 5] &= ~(1u << (n & 31u));
    else if (hi == 0xB0u && (ev->data1 == 120u || ev->data1 == 123u)) {
        s_held[ch][0] = 0u; s_held[ch][1] = 0u; s_held[ch][2] = 0u; s_held[ch][3] = 0u;
    }
}

/* ctx: MAIN. The notes held on any channel, OR of the 16 channels. */
void midi_in_held_notes(uint32_t out[4])
{
    uint32_t ch, w;
    for (w = 0; w < 4u; w++) out[w] = 0u;
    for (ch = 0; ch < 16u; ch++)
        for (w = 0; w < 4u; w++) out[w] |= s_held[ch][w];
}

/* ctx: ANY (private). The rule a mode and NOTE-OFF PROTECT stand for. */
static uint8_t rule_for(uint8_t mode, uint8_t prot)
{
    if (mode == (uint8_t)MIDI_FULL_WAIT) return (uint8_t)RULE_WAIT;
    return prot ? (uint8_t)RULE_KEEP : (uint8_t)RULE_EVENT;
}

/* ctx: MAIN (private). The external queue follows the setting: its last places are for releases unless the rule is
   event-based (N28, project decision of 12-23: event-based drop policies drop anything); it runs over in DROP OLD, event-based;
   the drain leaves out the oldest in DROP OLD, note-based. PUMP may run between these stores: every mix is safe,
   because RULE_EVENT still counts a refusal and the other rules are content with a queue that refuses nothing. */
static void reserve_sync(void)
{
    const uint8_t ev = (uint8_t)(rule_for(s_mode, s_protect) == (uint8_t)RULE_EVENT);
    const uint8_t old = (uint8_t)(s_mode == (uint8_t)MIDI_FULL_DROP_OLD);
    evq_set_release_protect((uint8_t)!ev);
    evq_set_overrun((uint8_t)(old && ev));
    evq_set_skim((uint8_t)(old && !ev));
}

/* ctx: MAIN */
void midi_in_set_full_mode(uint8_t mode)
{
    if (mode > (uint8_t)MIDI_FULL_DROP_OLD) return;
    s_mode = mode;
    reserve_sync();
}

/* ctx: MAIN. R110: one byte read once per pump call; the queue's reserve follows (reserve_sync). */
void midi_in_set_release_protect(uint8_t on)
{
    s_protect = (uint8_t)(on != 0u);
    reserve_sync();
}

/* ctx: MAIN */
void midi_in_set_wait_limit_ms(uint16_t ms) { s_wait_limit = ms; }

/* ctx: MAIN (private). One reading of the E2 balance from the raw totals (since switch-on; a statistics reset does
   not touch them, so the identity cannot be broken by a reset that PUMP interrupts). */
static void bal_read(midi_in_bal_t *b)
{
    volatile const uint32_t *c = g_tele.c;
    const uint32_t sx = c[TELE_MIDI_RX_SYSEX], dmg = c[TELE_MIDI_SYSEX_DAMAGED];
    b->ignored = c[TELE_MIDI_RX_REALTIME] + c[TELE_MIDI_RX_INVALID] + c[TELE_MIDI_RX_SYSCOMMON];
    b->received = c[TELE_MIDI_RX_NOTE_ON] + c[TELE_MIDI_RX_NOTE_OFF] + c[TELE_MIDI_RX_CC] + c[TELE_MIDI_RX_OTHER]
                + sx + b->ignored;
    const uint32_t old = c[TELE_EVQ_DROP_OLD];           /* queued first, then left out as the oldest (DROP OLD) */
    b->played = c[TELE_MIDI_QUEUED] - old + sx - dmg;    /* a SysEx message is handed on unless it was damaged */
    b->dropped = c[TELE_MIDI_DROP_NOTE_ON] + c[TELE_MIDI_DROP_RELEASE] + c[TELE_MIDI_DROP_OTHER]
               + c[TELE_MIDI_DROP_PAIRED_OFF] + c[TELE_MIDI_DROP_PANIC] + old + dmg;
    b->waiting = (uint32_t)s.owed_n + (s.held_valid == HELD_EVENT ? 1u : 0u);
}

/* ctx: MAIN. Two equal readings in a row (PUMP may count between the reads of one), at most 4 tries. */
void midi_in_balance(midi_in_bal_t *out)
{
    midi_in_bal_t a, b;
    uint8_t tries;
    bal_read(&a);
    for (tries = 0; tries < 3u; tries++) {
        bal_read(&b);
        if (a.received == b.received && a.played == b.played && a.dropped == b.dropped
            && a.ignored == b.ignored && a.waiting == b.waiting) break;
        bal_read(&a);
    }
    out->received = a.received; out->played = a.played; out->dropped = a.dropped;
    out->ignored = a.ignored; out->waiting = a.waiting;
}

/* ctx: ANY */
uint8_t midi_in_state(void) { return s.state; }

/* ctx: ANY */
uint16_t midi_in_owed(void) { return s.owed_n; }

/* ctx: INIT. Settings bytes (mode, wait limit) are left as they are. */
void midi_in_init(void)
{
    memset(&s, 0, sizeof s);
    memset((void *)s_held, 0, sizeof s_held);
    s_held_clr_seen = s_held_clr_req;
    s.state = MIDI_ST_OPEN;
    s.panic_gen = g_evq_panic_gen;
    s.rule_seen = rule_for(s_mode, s_protect);
    midi_in_sysex_init();
    midi_ser_init(&s_ser[SRC_USB], SRC_USB, MIDI_SYSEX_SRC_USB);
    midi_ser_init(&s_ser[SRC_TRS], SRC_TRS, MIDI_SYSEX_SRC_TRS);
    midi_ser_init(&s_ser[SRC_BLE], SRC_BLE, MIDI_SYSEX_SRC_BLE);
}

/* ctx: PUMP (private). 1 = note-off (8n, or 9n with velocity 0). */
static int is_note_off(const midi_ev_t *ev)
{
    uint8_t hi = (uint8_t)(ev->status & 0xF0u);
    return hi == 0x80u || (hi == 0x90u && ev->data2 == 0u);
}

/* ctx: PUMP (private). Received counters, once per event; the per-channel note-on count and the echo of
   section 16.8 (aids 3 and 4; tele_echo_push() returns at once while the echo is off). Both are RAM code. */
static void count_rx(const midi_ev_t *ev, uint32_t t24)
{
    uint8_t hi = (uint8_t)(ev->status & 0xF0u);
    FMX_FAR(tele_echo_push)(t24, (uint8_t)(ev->src & EV_SRC_MASK), ev->status, ev->data1, ev->data2);
    if (hi == 0x90u && ev->data2 != 0u) { tele_count(TELE_MIDI_RX_NOTE_ON, 1); FMX_FAR(tele_count_ch)((uint8_t)(ev->status & 0x0Fu)); }
    else if (is_note_off(ev))           tele_count(TELE_MIDI_RX_NOTE_OFF, 1);
    else if (hi == 0xB0u)               tele_count(TELE_MIDI_RX_CC, 1);
    else                                tele_count(TELE_MIDI_RX_OTHER, 1);
    held_track(ev);                     /* R206 key lights */
}

/* ctx: PUMP (private). The one place midi_in puts an event into g_evq_ext; counts it as played (E2). 0 ok, -1 no room. */
static int push_ev(const midi_ev_t *ev, uint32_t t24)
{
    if (FMX_FAR(evq_push_t)(&g_evq_ext, ev, t24) != 0) return -1;
    tele_count(TELE_MIDI_QUEUED, 1);
    tele_count(TELE_EVQ_ACCEPTED, 1);       /* 8.12: one per successful push into g_evq_ext (status field accepted) */
    FMX_FAR(tele_max)(TELE_EVQ_PEAK, FMX_FAR(evq_count)(&g_evq_ext));   /* most waiting, per window (status field queuePeak) */
    return 0;
}

/* ctx: PUMP (private). Push one release built from its bytes. 0 ok, -1 no room. */
static int push_rel(uint8_t st, uint8_t d1, uint32_t t24)
{
    midi_ev_t ev;
    ev.status = st;
    ev.data1 = d1;
    ev.data2 = 0;
    ev.src = (uint8_t)(SRC_USB | ((uint8_t)EVC_RELEASE << EV_CLASS_SHIFT));
    return push_ev(&ev, t24);
}

/* ctx: PUMP (private). Push owed releases while there is room: per channel CC 120..127, then
   note-offs, then sustain-off and sostenuto-off. 0 = none left, -1 = stopped for lack of room. */
static int flush_owed(uint32_t t24)
{
    uint8_t ch, k, b;
    if (evq_room(&g_evq_ext, (uint8_t)EVC_RELEASE) == 0) return -1;
    for (ch = 0; ch < 16u && s.owed_n != 0u; ch++) {
        const uint16_t bit = (uint16_t)(1u << ch);
        for (k = 0; k < 8u; k++) {
            if (s.owed_cc[k] & bit) {
                if (push_rel((uint8_t)(0xB0u | ch), (uint8_t)(120u + k), t24)) return -1;
                s.owed_cc[k] = s.owed_cc[k] & ~(uint32_t)bit;
                s.owed_n--;
            }
        }
        if (s.owed_ch & bit) {
            for (k = 0; k < 16u; k++) {
                for (b = 0; b < 8u && s.owed_off[ch][k] != 0u; b++) {
                    const uint8_t m = (uint8_t)(1u << b);
                    if (!(s.owed_off[ch][k] & m)) continue;
                    if (push_rel((uint8_t)(0x80u | ch), (uint8_t)(k * 8u + b), t24)) return -1;
                    s.owed_off[ch][k] = (uint8_t)(s.owed_off[ch][k] & ~m);
                    s.owed_n--;
                }
            }
            s.owed_ch = (uint16_t)(s.owed_ch & ~bit);
        }
        if (s.owed_sus & bit) {
            if (push_rel((uint8_t)(0xB0u | ch), 64u, t24)) return -1;
            s.owed_sus = s.owed_sus & ~(uint32_t)bit;
            s.owed_n--;
        }
        if (s.owed_sos & bit) {
            if (push_rel((uint8_t)(0xB0u | ch), 66u, t24)) return -1;
            s.owed_sos = s.owed_sos & ~(uint32_t)bit;
            s.owed_n--;
        }
    }
    return 0;
}

/* ctx: PUMP (private). Set one per-channel owed bit; a second refusal of the same release on the
   same channel is redundant with the one already owed and is counted as paired. */
static void owe_bit(uint32_t *mask, uint8_t ch)
{
    const uint32_t bit = 1u << ch;
    if (*mask & bit) { tele_count(TELE_MIDI_DROP_PAIRED_OFF, 1); return; }
    *mask = *mask | bit;
    s.owed_n++;
    tele_count(TELE_MIDI_RELEASE_DEFERRED, 1);
}

/* ctx: PUMP (private). Rule 1 of 8.6: remember a refused release. */
static void owe_release(const midi_ev_t *ev)
{
    const uint8_t ch = (uint8_t)(ev->status & 0x0Fu);
    if (is_note_off(ev)) {
        const uint8_t k = (uint8_t)(ev->data1 >> 3), m = (uint8_t)(1u << (ev->data1 & 7u));
        if (s.owed_off[ch][k] & m) { tele_count(TELE_MIDI_DROP_PAIRED_OFF, 1); return; }
        s.owed_off[ch][k] = (uint8_t)(s.owed_off[ch][k] | m);
        s.owed_ch = (uint16_t)(s.owed_ch | (1u << ch));
        s.owed_n++;
        tele_count(TELE_MIDI_RELEASE_DEFERRED, 1);
    } else if (ev->data1 == 64u) {
        owe_bit(&s.owed_sus, ch);
    } else if (ev->data1 == 66u) {
        owe_bit(&s.owed_sos, ch);
    } else {                                   /* CC 120, 121, 123..127 (evq_classify) */
        owe_bit(&s.owed_cc[(ev->data1 - 120u) & 7u], ch);
    }
}

/* ctx: PUMP (private). The RULE_* in force for an event of src in this call; mode is the call's own RULE_*. */
static uint8_t eff_mode(uint8_t mode, uint8_t src)
{
    if (mode == (uint8_t)RULE_WAIT && (src != (uint8_t)SRC_USB || s.state == MIDI_ST_SHEDDING))
        return (uint8_t)RULE_KEEP;               /* whatever NOTE-OFF PROTECT says (T15) */
    return mode;
}

/* ctx: PUMP (private). Count a thrown-away event by class (plain drop, or a panic clearing it). */
static void count_drop(uint8_t cls)
{
    if (cls == (uint8_t)EVC_NOTE_ON)      tele_count(TELE_MIDI_DROP_NOTE_ON, 1);
    else if (cls == (uint8_t)EVC_RELEASE) tele_count(TELE_MIDI_DROP_RELEASE, 1);
    else                                  tele_count(TELE_MIDI_DROP_OTHER, 1);
}

/* ctx: PUMP (private). One channel event (class bits already set) under rule m.
   0 = done (queued, deferred or dropped), -1 = refused in wait mode: the caller holds it. */
static int put_event(const midi_ev_t *ev, uint8_t m, uint32_t t24)
{
    const uint8_t cls = (uint8_t)((ev->src & EV_CLASS_MASK) >> EV_CLASS_SHIFT);
    const uint8_t ch = (uint8_t)(ev->status & 0x0Fu);
    const uint8_t hi = (uint8_t)(ev->status & 0xF0u);
    const uint8_t k = (uint8_t)(ev->data1 >> 3), bm = (uint8_t)(1u << (ev->data1 & 7u));

    if (m == (uint8_t)RULE_EVENT) {              /* event-based: no note tables, nothing owed (T15) */
        if (push_ev(ev, t24) != 0) count_drop(cls);
        return 0;
    }
    if (cls == (uint8_t)EVC_RELEASE) {
        if (is_note_off(ev) && (s.owed_drop[ch][k] & bm)) {      /* rule 4: its note-on was dropped */
            s.owed_drop[ch][k] = (uint8_t)(s.owed_drop[ch][k] & ~bm);
            tele_count(TELE_MIDI_DROP_PAIRED_OFF, 1);
            return 0;
        }
        if (hi == 0xB0u && (ev->data1 == 120u || ev->data1 == 123u))
            memset(s.owed_drop[ch], 0, sizeof s.owed_drop[ch]);
    }
    if (s.owed_n != 0u) (void)flush_owed(t24);                   /* owed releases go first */
    if (cls == (uint8_t)EVC_NOTE_ON && (s.owed_off[ch][k] & bm)) {
        /* flush_owed stopped before this key's note-off: it must not end the new note later */
        if (push_rel((uint8_t)(0x80u | ch), ev->data1, t24) == 0) {
            s.owed_off[ch][k] = (uint8_t)(s.owed_off[ch][k] & ~bm);
            s.owed_n--;
        } else {
            goto refused;
        }
    }
    if (push_ev(ev, t24) == 0) return 0;
refused:
    if (m == (uint8_t)RULE_WAIT) return -1;
    if (cls == (uint8_t)EVC_RELEASE) {
        owe_release(ev);
    } else if (cls == (uint8_t)EVC_NOTE_ON) {
        s.owed_drop[ch][k] = (uint8_t)(s.owed_drop[ch][k] | bm);
        tele_count(TELE_MIDI_DROP_NOTE_ON, 1);
    } else {
        tele_count(TELE_MIDI_DROP_OTHER, 1);
    }
    return 0;
}

/* ctx: PUMP (private). Classify (8.3) into the event's class bits, count it, put it. */
static int new_event(midi_ev_t *ev, uint8_t mode, uint32_t t24)
{
    const uint8_t cls = evq_classify(ev);
    ev->src = (uint8_t)((ev->src & EV_SRC_MASK) | (uint8_t)(cls << EV_CLASS_SHIFT));
    count_rx(ev, t24);
    if (put_event(ev, eff_mode(mode, (uint8_t)(ev->src & EV_SRC_MASK)), t24) == 0) return 0;
    s.held_ev = *ev;
    s.held_valid = HELD_EVENT;
    return -1;
}

/* ctx: PUMP (private). SysEx bytes of a packet from byte pos on. -1 = held (wait mode, ring full). */
static int put_sysex(uint32_t pkt, uint8_t src, const uint8_t *sx, uint8_t n, uint8_t pos, uint8_t mode)
{
    const uint8_t hold = (uint8_t)(eff_mode(mode, src) == (uint8_t)RULE_WAIT);
    for (; pos < n; pos++) {
        if (sx[pos] >= 0xF8u) {                   /* real-time inside a SysEx packet: dropped, the message goes on */
            tele_count(TELE_MIDI_RX_REALTIME, 1);
            continue;
        }
        if (midi_in_sysex_write(src, sx[pos], hold) != 0) {
            s.held_src = src;                     /* set only where the hold happens */
            s.held_pkt = pkt;
            s.held_pos = pos;
            s.held_valid = HELD_SYSEX;
            return -1;
        }
        if (sx[pos] == 0xF0u) tele_count(TELE_MIDI_RX_SYSEX, 1);
    }
    return 0;
}

/* ctx: PUMP (private). One packet from the board layer. 0 = done, -1 = held (s.held_* set). */
static inline FMX_ALWAYS_INLINE int put_packet(uint32_t pkt, uint8_t src, uint8_t mode, uint32_t t24)
{                                                 /* inlined: with a second caller the other modes would pay for a call (T15) */
    midi_ev_t ev;
    uint8_t sx[3], n;
    int r;
    if (src > (uint8_t)SRC_BLE) {                 /* not an external port: never expected */
        tele_count(TELE_MIDI_RX_INVALID, 1);
        return 0;
    }
    r = midi_in_unpack(pkt, src, &ev, sx, &n);
    if (r == MIDI_UNPACK_EVENT) return new_event(&ev, mode, t24);
    if (r == MIDI_UNPACK_BYTE) {
        if (sx[0] == 0xF0u) tele_count(TELE_MIDI_RX_SYSEX, 1);
        if (midi_ser_byte(&s_ser[src], sx[0], &ev) == 1) return new_event(&ev, mode, t24);
        return 0;
    }
    if (r == MIDI_UNPACK_SYSEX) {
        return put_sysex(pkt, src, sx, n, 0, mode);
    }
    return 0;
}

/* ctx: PUMP (private). 1 = the packet is a whole channel message of an external port (what midi_in_unpack() takes). */
static inline int is_channel_packet(uint32_t pkt, uint8_t src)
{
    const uint32_t cin = pkt & 0x0Fu;
    return cin >= 0x8u && cin != 0xFu && ((pkt >> 12) & 0x0Fu) == cin && src <= (uint8_t)SRC_BLE;
}

/* ctx: PUMP (private). DROP NEW, event-based, and the queue is full: a channel message is thrown away as it comes in,
   controllers, bend and pressure too (they are not merged into waiting ones). Only the counters, the key lights and the
   echo see it, with the same values as if the queue had refused it. */
static void drop_packet(uint32_t pkt, uint8_t src, uint8_t echo, uint32_t t24)
{
    const uint32_t ch = (pkt >> 8) & 0x0Fu, n = (pkt >> 16) & 0x7Fu, v = (pkt >> 24) & 0x7Fu;
    volatile uint32_t *const held = &s_held[ch][n >> 5];
    const uint32_t bit = 1u << (n & 31u);
    const uint32_t cin = pkt & 0x0Fu;
    if (echo) FMX_FAR(tele_echo_push)(t24, src, (uint8_t)(pkt >> 8), (uint8_t)n, (uint8_t)((cin == 0xCu || cin == 0xDu) ? 0u : v));
    if (cin == 0x9u && v != 0u) {
        tele_count(TELE_MIDI_RX_NOTE_ON, 1);
        FMX_FAR(tele_count_ch)((uint8_t)ch);
        *held |= bit;
        tele_count(TELE_MIDI_DROP_NOTE_ON, 1);
    } else if (cin <= 0x9u) {
        tele_count(TELE_MIDI_RX_NOTE_OFF, 1);
        *held &= ~bit;
        tele_count(TELE_MIDI_DROP_RELEASE, 1);
    } else if (cin == 0xBu) {
        midi_ev_t ev;
        ev.status = (uint8_t)(pkt >> 8); ev.data1 = (uint8_t)n; ev.data2 = (uint8_t)v; ev.src = src;
        tele_count(TELE_MIDI_RX_CC, 1);
        held_track(&ev);
        count_drop(evq_classify(&ev));
    } else {
        tele_count(TELE_MIDI_RX_OTHER, 1);
        tele_count(TELE_MIDI_DROP_OTHER, 1);
    }
}

/* ctx: PUMP (private). DROP OLD, event-based: a message that never merges (notes, programs, key pressure) goes straight
   into the queue, which runs over: the same event, stamp and counters as new_event(). 1 = done, 0 = not such a message.
   TELE_EVQ_PEAK is raised by the caller, once per pump call. Every message is written: a pump call reads at most
   MIDI_IN_MAX_PER_PUMP, fewer than the queue holds, so none of them is already too old when it comes in. */
static int over_packet(uint32_t pkt, uint8_t src, uint8_t echo, uint32_t t24)
{
    const uint32_t cin = pkt & 0x0Fu, ch = (pkt >> 8) & 0x0Fu, n = (pkt >> 16) & 0x7Fu;
    const uint32_t v = (cin == 0xCu) ? 0u : (pkt >> 24) & 0x7Fu;
    uint32_t cls = (uint32_t)EVC_OTHER;
    midi_ev_t ev;
    if (cin == 0xBu || cin >= 0xDu) return 0;                    /* may merge (8.5): the usual way */
    if (cin <= 0x9u) {
        volatile uint32_t *const held = &s_held[ch][n >> 5];
        const uint32_t bit = 1u << (n & 31u);
        if (cin == 0x9u && v != 0u) {
            cls = (uint32_t)EVC_NOTE_ON;
            tele_count(TELE_MIDI_RX_NOTE_ON, 1);
            FMX_FAR(tele_count_ch)((uint8_t)ch);
            *held |= bit;
        } else {
            cls = (uint32_t)EVC_RELEASE;
            tele_count(TELE_MIDI_RX_NOTE_OFF, 1);
            *held &= ~bit;
        }
    } else {
        tele_count(TELE_MIDI_RX_OTHER, 1);
    }
    ev.status = (uint8_t)(pkt >> 8); ev.data1 = (uint8_t)n; ev.data2 = (uint8_t)v;
    ev.src = (uint8_t)(src | (cls << EV_CLASS_SHIFT));
    if (echo) FMX_FAR(tele_echo_push)(t24, src, ev.status, ev.data1, ev.data2);
    if (FMX_FAR(evq_push_t)(&g_evq_ext, &ev, t24) != 0) {        /* only while MAIN is changing the setting */
        count_drop((uint8_t)cls);
    } else {
        tele_count(TELE_MIDI_QUEUED, 1);
        tele_count(TELE_EVQ_ACCEPTED, 1);
    }
    return 1;
}

/* ctx: PUMP (private). The input loop of the event-based drop modes (RULE_EVENT), as cheap as they allow (project decision of 12-24). Nothing is ever held here, so it reads until the input is
   empty or the call's share is used up. System messages, SysEx among them, always go the usual way. */
static void pump_event(uint8_t old, uint32_t t24)
{
    const uint8_t echo = (uint8_t)(tele_echo_is_on() != 0);
    uint32_t n, pkt;
    int room = 0;                                /* DROP NEW: places known to be free; 0 = look again */
    uint8_t src, pushed = 0u;
    for (n = 0u; n < MIDI_IN_MAX_PER_PUMP; n++) {
        if (!hal_midi_read(&pkt, &src)) break;
        if (is_channel_packet(pkt, src)) {
            if (old) {
                if (over_packet(pkt, src, echo, t24)) { pushed = 1u; continue; }
            } else {
                if (room == 0) room = evq_room(&g_evq_ext, (uint8_t)EVC_OTHER);   /* AUDIO may have emptied it meanwhile */
                if (room == 0) { drop_packet(pkt, src, echo, t24); continue; }
                room--;
            }
        }
        (void)put_packet(pkt, src, (uint8_t)RULE_EVENT, t24);
    }
    if (pushed) FMX_FAR(tele_max)(TELE_EVQ_PEAK, FMX_FAR(evq_count)(&g_evq_ext));
}

/* ctx: PUMP (private). Retry the held item. 0 = gone (queued or dropped), -1 = still held. */
static int retry_held(uint8_t mode, uint32_t t24)
{
    if (s.held_valid == HELD_EVENT) {
        if (put_event(&s.held_ev, eff_mode(mode, (uint8_t)(s.held_ev.src & EV_SRC_MASK)), t24) != 0)
            return -1;
    } else {
        midi_ev_t ev;
        uint8_t sx[3], n;
        if (eff_mode(mode, s.held_src) != (uint8_t)RULE_WAIT) midi_in_sysex_abort(s.held_src);
        (void)midi_in_unpack(s.held_pkt, s.held_src, &ev, sx, &n);
        if (put_sysex(s.held_pkt, s.held_src, sx, n, s.held_pos, mode) != 0) return -1;
    }
    s.held_valid = HELD_NONE;
    return 0;
}

/* ctx: PUMP (private). Forget every owed release, counted under id, so none is left waiting (E2). */
static void owed_void(uint8_t id)
{
    tele_count(id, s.owed_n);
    memset(s.owed_off, 0, sizeof s.owed_off);
    memset(s.owed_cc, 0, sizeof s.owed_cc);
    s.owed_sus = s.owed_sos = s.owed_ch = s.owed_n = 0;
}

/* ctx: PUMP (private). An item was refused in wait mode and is held from now on. */
static void hold_begin(uint32_t now)
{
    s.state = MIDI_ST_WAITING;
    s.wait_since_ms = s.wait_last_ms = now;
    if (s.held_valid == HELD_EVENT && !s.jam) { s.jam = 1; s.jam_since_ms = now; }
}

/* ctx: PUMP. Called by the 1 kHz timer hook (or the main loop, G-08-4). */
void midi_in_pump(void)
{
    const uint32_t t24 = FMX_FAR(hal_ticks24)(); /* the one stamp of this call (8.5) */
    const uint32_t now = hal_ms();               /* the one millisecond read of this call */
    const uint8_t mode = rule_for(s_mode, s_protect);   /* RULE_*; both bytes read once per call */
    const uint32_t gen = g_evq_panic_gen;
    uint32_t n = 0, pkt;
    uint8_t src;

    midi_in_sysex_service();
    if (s_held_clr_req != s_held_clr_seen) { s_held_clr_seen = s_held_clr_req; held_clear_all(); }
    if (gen != s.panic_gen) {                    /* CTL_PANIC (8.10): owed and held are void */
        s.panic_gen = gen;
        held_clear_all();                        /* R207: the key lights of MIDI notes go out with the sounds */
        owed_void(TELE_MIDI_DROP_PANIC);         /* E2: owed releases voided here leave "waiting" as dropped */
        memset(s.owed_drop, 0, sizeof s.owed_drop);
        if (s.held_valid == HELD_EVENT) {
            count_drop((uint8_t)((s.held_ev.src & EV_CLASS_MASK) >> EV_CLASS_SHIFT));
            s.held_valid = HELD_NONE;
        }
        /* a held SysEx packet is kept: the panic does not concern the SysEx ring */
    }
    if (mode != s.rule_seen) {                   /* a stale bit would throw away a good note-off */
        s.rule_seen = mode;
        memset(s.owed_drop, 0, sizeof s.owed_drop);
        /* N28: event-based owes nothing: what an earlier rule owed goes in now if it fits, else it is dropped */
        if (mode == (uint8_t)RULE_EVENT && s.owed_n != 0u && flush_owed(t24) != 0)
            owed_void(TELE_MIDI_DROP_RELEASE);
    }
    /* the jam is over: the queue is below half its normal room (where SHEDDING ends too), or the mode is another one */
    if (s.jam && (mode != (uint8_t)RULE_WAIT || FMX_FAR(evq_count)(&g_evq_ext) < EVQ_EXT_NORMAL / 2u)) s.jam = 0;
    if (s.state == MIDI_ST_WAITING) {
        const uint8_t ev = (uint8_t)(s.held_valid == HELD_EVENT);   /* else SysEx: its ring is full, each wait by itself */
        tele_count(TELE_MIDI_WAIT_MS, now - s.wait_last_ms);
        s.wait_last_ms = now;
        if (mode != (uint8_t)RULE_WAIT) {
            s.state = MIDI_ST_OPEN;
        } else if (s_wait_limit != 0u && (!ev || s.jam)
                   && now - (ev ? s.jam_since_ms : s.wait_since_ms) >= (uint32_t)s_wait_limit) {
            s.state = MIDI_ST_SHEDDING;
            tele_count(TELE_MIDI_WAIT_TIMEOUT, 1);
        }
    }
    if (s.state == MIDI_ST_SHEDDING && FMX_FAR(evq_count)(&g_evq_ext) < EVQ_EXT_NORMAL / 2u)   /* evq_count is RAM code */
        s.state = MIDI_ST_OPEN;
    if (s.owed_n != 0u) (void)flush_owed(t24);

    if (s.held_valid != HELD_NONE) {
        if (retry_held(mode, t24) == 0) {
            if (s.state == MIDI_ST_WAITING) s.state = MIDI_ST_OPEN;
        } else if (s.state == MIDI_ST_OPEN) {    /* mode changed back to wait while still held */
            hold_begin(now);
        }
    }
#ifndef MIDI_IN_DIRECT
    if (mode == (uint8_t)RULE_EVENT && s.held_valid == HELD_NONE) {
        pump_event((uint8_t)(s_mode == (uint8_t)MIDI_FULL_DROP_OLD), t24);
        return;
    }
    while (n < MIDI_IN_MAX_PER_PUMP && s.held_valid == HELD_NONE) {
        if (!hal_midi_read(&pkt, &src)) break;
        n++;
        if (put_packet(pkt, src, mode, t24) != 0) {   /* only a USB packet in wait mode */
            hold_begin(now);
        }
    }
#else   /* PC package only (export/fm-engine-portable, PC profile); never defined for the FM-1 */
    while (n < MIDI_IN_MAX_PER_PUMP && s.held_valid == HELD_NONE) {
        midi_ev_t ev;
        const int k = hal_midi_read_direct(&pkt, &ev, &src);
        if (k == 0) break;
        n++;                                     /* 2: a channel message handed over as it is (no packet) */
        if ((k == 2 ? new_event(&ev, mode, t24) : put_packet(pkt, src, mode, t24)) != 0) {
            hold_begin(now);
        }
    }
#endif
    /* While a USB packet is held nothing more is read (review-hal-stubs H1): the board layer has one
       shared input, so a per-source read would take and drop the next USB packets (note-offs too).
       USB is flow-controlled by NAK; 3.5 mm and Bluetooth may overflow their own buffers meanwhile. */
}
