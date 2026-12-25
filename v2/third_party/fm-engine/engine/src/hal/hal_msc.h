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
/* hal_msc.h - the board layer's disk mode, as the USB drive mode sees it (blueprint 14.12, WP-14-12; rule R9).
 * hal_msc.c holds the board calls (plat_disk_mode, plat_disk_poll), inside #ifdef FM1B_MSC only: FM1B_MSC is the
 * board's own build flag (fm1.toml "msc = true"). Without the flag, and on the PC, hal_msc.c is a stand-in that
 * refuses to start (so a build without the board's disk code can never enter the mode) and records its calls for
 * the tests. */
#ifndef HAL_MSC_H
#define HAL_MSC_H
#include <stdint.h>

#define HAL_MSC_BLOCKS 2880u            /* 512-byte blocks: the 1.44 MB layout of usbdrv_fat.h (USBDRV_SECTORS) */
/* What the computer's device list shows (at most 8 and 16 characters). PROVISIONAL (queue 36): the user has not
 * decided the drive's names. */
#define HAL_MSC_VENDOR  "FMX"
#define HAL_MSC_PRODUCT "FM-1 BANKS"

/* ctx: MAIN. The FM-1 leaves USB and comes back as a disk only (no USB MIDI or audio until hal_msc_stop or a
 * restart). rd fills one 512-byte block, wr stores one (0 = taken, else the computer hears a write error).
 * 0 = started; -1 = not started (no disk code in this build, or a missing function): nothing changed. */
int  hal_msc_start(void (*rd)(uint32_t, uint8_t *), int (*wr)(uint32_t, const uint8_t *));
void hal_msc_stop(void);                /* ctx: MAIN. the disk goes; the board flushes first. Harmless when not started */
int  hal_msc_ejected(void);             /* ctx: MAIN, every main-loop pass while started: serves the computer.
                                         * 1 = the computer let the disk go (ejected) */

#if !(defined FM1B_MSC && FM1B_MSC)
/* ---- the stand-in's controls (host tests only; never called by the firmware) ---- */
enum { HAL_MSC_EV_START = 1, HAL_MSC_EV_STOP = 2 };
void     hal_msc_host_reset(void);                          /* ctx: MAIN. counts 0, not available, never ejects */
void     hal_msc_host_avail(int on);                        /* ctx: MAIN. 1: hal_msc_start succeeds */
void     hal_msc_host_eject_after(uint32_t polls);          /* ctx: MAIN. the nth hal_msc_ejected() from now answers 1; 0 = never */
void     hal_msc_host_hook(void (*fn)(int ev));             /* ctx: MAIN. called with HAL_MSC_EV_* (a test's order log) */
uint32_t hal_msc_host_starts(void);                         /* ctx: MAIN. hal_msc_start calls, refused ones too */
uint32_t hal_msc_host_stops(void);                          /* ctx: MAIN */
uint32_t hal_msc_host_polls(void);                          /* ctx: MAIN */
int      hal_msc_host_on(void);                             /* ctx: MAIN. 1 between a successful start and the stop */
int      hal_msc_host_read(uint32_t lba, uint8_t *out);     /* ctx: MAIN. the computer reads a block; -1 = no disk */
int      hal_msc_host_write(uint32_t lba, const uint8_t *b);/* ctx: MAIN. the computer writes a block; -1 = no disk or refused */
#endif
#endif
