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
/* usb_drive.h - the separate soundless USB drive mode (blueprint 14.12, WP-14-12; project decision of 6 Dec 2026:
 * "30. Yes."). The FM-1 shows the computer a small drive with its sound banks (usbdrv_fat.c) and plays nothing.
 *
 * FMX_USB_DRIVE = 0 (the default): usb_drive.c compiles to nothing, the menu has no entry, and nothing the user
 * sees or hears changes. With 1 the entry exists; HOW it is entered and left is not decided by the user yet, so
 * every such choice here is a placeholder marked "PROVISIONAL (queue 36)".
 *
 * The mode is entered from the panel only: usbdrv_ask(), usbdrv_answer() and usbdrv_enter() are called by the
 * screen code (ui_screen.c) and by nothing else; no MIDI, SysEx, remote or bridge handler may call them (rule B4;
 * tests/unit/usb_drive/test_mode.c and test_mode_msg.c check it). */
#ifndef USB_DRIVE_H
#define USB_DRIVE_H
#include "../core/fmx_types.h"

/* On (queue 36, project decision of 12-11) wherever the board's disk code is built in: fm1.toml
 * msc = true gives every unit -DFM1B_MSC=1 (fm1-base tools/build.py opt_flags). Host tests set it themselves. */
#ifndef FMX_USB_DRIVE
#if defined FM1B_MSC && FM1B_MSC
#define FMX_USB_DRIVE 1
#else
#define FMX_USB_DRIVE 0
#endif
#endif

/* the mode's steps, in order (usbdrv_state) */
enum { USBDRV_OFF = 0,
       USBDRV_PANIC,      /* entering: all notes off is being sent */
       USBDRV_SAVE,       /* entering: the session save is being requested */
       USBDRV_WAIT,       /* entering: waiting for the save to be written; sound and the main loop still run */
       USBDRV_ON,         /* the computer sees the drive; no sound, no MIDI, no bridge */
       USBDRV_REPORT,     /* the drive is gone, dropped files are imported, the result is on the screen */
       USBDRV_END };      /* the restart was asked for (the device never gets past this) */
/* what the screen is asked to show (usbdrv_port_screen) */
enum { USBDRV_SCR_ON = 1,       /* the mode's own screen */
       USBDRV_SCR_REPORT,       /* usbdrv_fat_report()'s counts, then the restart */
       USBDRV_SCR_NO_DISK,      /* not entered: this build has no disk code; everything carries on */
       USBDRV_SCR_BUSY };       /* not entered: the save did not finish in time; everything carries on */

#define USBDRV_ASK_MS       10000u   /* PROVISIONAL (queue 36): an unanswered "are you sure" closes itself as "no" */
#define USBDRV_QUIET_MS       300u   /* own judgement: time for all-notes-off to fade before the sound is switched off */
#define USBDRV_SAVE_WAIT_MS  5000u   /* as the remote restart (rc_system.c): the longest wait for the session save */
#define USBDRV_REPORT_MS     5000u   /* PROVISIONAL (queue 36): how long the result stays before the restart */

void    usbdrv_ask(void);            /* ctx: MAIN. panel only: opens the "are you sure" question */
uint8_t usbdrv_asking(void);         /* ctx: MAIN. 1 while the question is open */
void    usbdrv_answer(uint8_t yes);  /* ctx: MAIN. panel only; ignored unless asking. yes: usbdrv_enter() */
void    usbdrv_enter(void);          /* ctx: MAIN. panel only. Starts the entering steps; usbdrv_task() carries them out */
uint8_t usbdrv_task(void);           /* ctx: MAIN, every main-loop pass, before everything else. 1 = the mode owns
                                      * the main loop: the caller runs no other task in this pass */
uint8_t usbdrv_state(void);          /* ctx: MAIN. USBDRV_* */
uint8_t usbdrv_read_only(void);      /* ctx: MAIN. while on: 1 = no memory was lent for dropped files: the drive only gives banks out */

#ifdef FMX_USBDRV_HOST_OVERLAY
void    usbdrv_host_reset(void);     /* ctx: MAIN. HOST TESTS ONLY (the device leaves the mode by restarting) */
#endif

/* ---- provided by the application and the screen (weak do-nothing versions in usb_drive.c) ---- */
void    usbdrv_port_sound(uint8_t on);     /* ctx: MAIN. 0: the audio render gives silence and the 1 kHz pump stops MIDI and keys */
void    usbdrv_port_screen(uint8_t what);  /* ctx: MAIN. USBDRV_SCR_* */
uint8_t usbdrv_port_leave(void);           /* ctx: MAIN. 1 = the user asked to leave since the last call */
#endif
