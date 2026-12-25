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
/* usb_midi_fast.h - USB MIDI taken at the timer's own rate (T19, 24 Dec 2026). Own code.
 *
 * Included by board-layer patch 0002 in device/main_fm1.c (never by the firmware's own units) and by its PC test.
 * The board looks for a USB MIDI packet only in usb_poll: every 0.5 ms, one packet a look, and never while the
 * audio block renders. EP1 has one 64-byte buffer, so the computer waits for the next look after every transfer: at
 * most 2000 transfers a second, and fewer the longer the render takes. This look runs in the same TIMER5 interrupt
 * (10 kHz), also inside the render, as the board's uac_service does: ep1_rx sets the endpoint INDEX itself, and
 * neither function runs inside the other, so the USB registers are never shared halfway.
 *
 * Cost: each look is three USB register accesses. So it looks at every tick (inside the render: every second tick)
 * only for USBMF_HOT looks after a packet came; otherwise only inside the render, every 5th tick (0.5 ms), where
 * usb_poll does not look. A full MIDI ring leaves the packet waiting, as before (the computer is held back).
 *
 * The includer provides: usb.up, usb.config, usb.rx_pkts, usb_msc_on, ep1_rx(). */
#ifndef USB_MIDI_FAST_H
#define USB_MIDI_FAST_H

#define USBMF_HOT        20u   /* looks at the fast rate after the last packet */
#define USBMF_IDLE_TICKS  5u   /* ticks between looks inside the render while nothing comes */

static void fmx_usb_midi_fast(uint32_t in_audio)               /* ctx: TIMER5 (board), every tick, after usb_poll */
{
    static uint32_t seen, hot, wait;
    uint32_t got;
    if (!usb.up || !usb.config) return;
#if FELUCCA_MSC
    if (usb_msc_on) return;                                    /* disk mode has no MIDI */
#endif
    got = usb.rx_pkts;
    if (got != seen) { seen = got; hot = USBMF_HOT; }          /* usb_poll or the last look took one */
    if (hot == 0u && !in_audio) return;                        /* idle outside the render: usb_poll looks */
    wait++;
    if (wait < (hot != 0u ? (in_audio ? 2u : 1u) : USBMF_IDLE_TICKS)) return;
    wait = 0u;
    if (hot != 0u) hot--;
    ep1_rx();
}
#endif
