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
/* hal.h - the only code that touches the board layer (blueprint 02-foundation 2.4; WP-02-3).
 *
 * Two implementations: src/hal/hal_fm1.c (the device, WP-02-4) and host/hal_host.c (the PC).
 * Flash addresses are flash offsets, 0..0xFFFFF. Return codes: HAL_OK (0) or a negative HAL_E_*.
 *
 * Audio has no start call: the platform starts audio itself and calls the application's
 * link-time hook app_render() once per block (fm1-base template/app.h 30, main_fm1.c 187;
 * PLATFORM-FACTS A.4, platform-reconciliation-P1 item 4). On the host, hal_host_advance_block()
 * stands in for that interrupt.
 *
 * The functions after "Interface changes to section 1" were added by WP-02-14; where the
 * board-layer behaviour is not yet known (gates noted per line) the host has a stub and the
 * signature is provisional until that gate's result.
 */
#ifndef HAL_H
#define HAL_H
#include "../core/fmx_types.h"

/* --- return codes --- */
#define HAL_OK              0
#define HAL_E_FORBIDDEN    (-1)   /* address below 0x004000 or from 0x0FF000 (hal_flash_addr_forbidden) */
#define HAL_E_RANGE        (-2)   /* outside this function's compiled-in window */
#define HAL_E_ALIGN        (-3)   /* erase address not on a 4 KiB sector start */
#define HAL_E_PROGRAM      (-4)   /* a 0 bit would have to become 1 without an erase. Returned by neither implementation now: the device does not read back (a 1 over a 0 stays 0), so use hal_flash_verify */
#define HAL_E_HOLE         (-5)   /* data sector bytes 0xF00..0xF07 would stop being 0xFF */
#define HAL_E_VERIFY       (-6)   /* flash content differs from the reference */
#define HAL_E_ABSENT       (-7)   /* not available on this board layer / build */
#define HAL_E_FULL         (-8)   /* host test aid only (hal_host_midi_out_fail_after); the device's plat_midi_send never refuses */

/* --- flash map constants used by the guard (blueprint 1.7, section 18 R18-2) --- */
#define HAL_FLASH_SIZE          0x100000u
#define HAL_FLASH_SECTOR        0x1000u
#define HAL_FLASH_LOW_LIMIT     0x004000u   /* never written below: boot head */
#define HAL_FLASH_HIGH_LIMIT    0x0FF000u   /* never written from here: last sector */
#define HAL_FLASH_DATA_LO       0x093000u   /* data window of the normal pair */
#define HAL_FLASH_DATA_HI       0x0FF000u   /* exclusive */
#define HAL_FLASH_APP_LO        0x004000u   /* update pair: application area */
#define HAL_FLASH_APP_HI        0x093000u   /* exclusive */
#define HAL_FLASH_STAGE_LO      0x0E0000u   /* update pair: STOR_UPDATE (OTA_AREA) */
#define HAL_FLASH_STAGE_HI      0x0E5000u   /* exclusive */
/* The update loader's record slot: bytes 0xF00..0xF07 of every sector of PLAT_XDATA0
   (0x93000..0x96FFF) and PLAT_XDATA1 (0xE5000..0xFBFFF) stay 0xFF (P1 item 1). */
#define HAL_FLASH_HOLE_OFF      0xF00u
#define HAL_FLASH_HOLE_LEN      8u

/* --- the audio hook (defined by the application, called by the platform) --- */
void     app_render(int32_t *lr, uint32_t n, uint32_t master_q12);  /* ctx: AUDIO. lr = n (left, right) pairs, Q23 */

/* --- the computer's sound over USB, taken by the application (board-layer patch 0001,
   firmware/vendor/patches/0001-usb-audio-tap.patch) ---
   hal_usb_audio_take: at most once per render, from inside app_render, n = the render's frames. Fills lr with n
   (left, right) pairs of the computer's sound, Q23 (a 16-bit sample x 256, as the audio output takes it), at unity
   (no knob), already resampled to the audio clock. 1 = lr holds the computer's sound; 0 = none (not streaming,
   priming, ran dry, or a second call in the same render): lr is all 0. Once taken in a render, the platform does
   NOT add the computer's sound to that render itself, and records hal_usb_audio_copy's frames instead of the render.
   hal_usb_audio_copy: inside app_render, with or without a take (B25, 11-24): the n pairs (Q23) the platform sends
   to the computer as the FM-1's recording; lr must stay valid until the next render (the platform records it
   after app_render returns: patch 0001's uac_mix). Without a copy the render itself is recorded. Without a take the
   platform still adds the computer's sound to the render after recording. */
int      hal_usb_audio_take(int32_t *lr, uint32_t n);   /* ctx: AUDIO. 1 = the computer's sound, 0 = silence */
void     hal_usb_audio_copy(const int32_t *lr);         /* ctx: AUDIO */

/* --- time --- */
void     hal_init(void);                      /* ctx: INIT */
uint32_t hal_ticks24(void);                   /* ctx: ANY.  24 MHz free-running count; wraps every 178.9 s.  plat_ticks24() */
/* The load clock (12-10): what every LOAD measurement reads (how long work took: the block, render, MIDI, pump and
   main-loop times of the telemetry, and the governor's prediction). Event stamps, due times and periods read
   hal_ticks24(). On the FM-1 and in every host build the load clock IS hal_ticks24() (the plain name below: no
   code changes). A port whose hal_ticks24() is a sample count may define FMX_LOAD_CLOCK for the whole build and
   provide the function: the same unit (24 MHz ticks, wrapping at 32 bits) from a real monotonic clock. With
   FMX_LOAD_CLOCK the files that feed both sides keep two values (tele_time.c, evq_drain.c), so that nothing
   that decides the sound depends on the load clock, except the governor's shedding. */
#ifdef FMX_LOAD_CLOCK
uint32_t hal_load_ticks24(void);              /* ctx: ANY.  the port's load clock, 24 MHz ticks */
#else
#define hal_load_ticks24 hal_ticks24
#endif
uint32_t hal_ms(void);                        /* ctx: ANY.  plat_ms() */
uint32_t hal_cpu_khz(void);                   /* ctx: ANY.  plat_cpu_khz(); 0 = unknown (the clock set-up failed) */

/* --- MIDI --- */
int      hal_midi_read(uint32_t *pkt, uint8_t *src);  /* ctx: PUMP. 1 = one 4-byte packet returned, 0 = none. src = SRC_USB, SRC_TRS or SRC_BLE.  plat_midi_in() */
uint32_t hal_midi_out_room(uint8_t dst);      /* ctx: MAIN. plat_midi_out_room(): free 4-byte packets; 0 = no room or nobody listening, always 0 for SRC_TRS */
int      hal_midi_write(uint32_t pkt, uint8_t dst);   /* ctx: MAIN. plat_midi_send(). HAL_OK (0) = taken; negative = not sent (review-settings H1). A packet written
                                                         with no room is DROPPED and still HAL_OK (device and host): check hal_midi_out_room() first. HAL_E_ABSENT for SRC_TRS */

/* --- USB serial port --- */
int      hal_cdc_read(void);                  /* ctx: MAIN. one byte, or -1.  plat_console_read() */
uint32_t hal_cdc_room(void);                  /* ctx: MAIN. plat_console_room() */
uint32_t hal_cdc_write(const void *p, uint32_t n);    /* ctx: MAIN. plat_console_write() */

/* --- panel --- */
uint32_t hal_keys(void);                      /* ctx: PUMP. bit i set = key i held, 27 keys.  plat_keys() */
uint32_t hal_buttons(void);                   /* ctx: PUMP. plat_buttons() */
int32_t  hal_enc(uint8_t id);                 /* ctx: PUMP. steps turned since the last call.  plat_enc() */
uint32_t hal_master_pot(void);                /* ctx: PUMP. volume knob, 0..4096.  plat_master() */
int      hal_headphones(void);                /* ctx: MAIN. 1 plugged in, 0 not, -1 unknown.  plat_headphones() */
int32_t  hal_battery_raw(void);               /* ctx: MAIN. plat_battery_raw(): converter counts of the platform's slow average (device ~500-600); -1 = not read yet */
void     hal_led_set(uint8_t index, uint8_t level);   /* ctx: MAIN. 0..26 key i, 27..40 button bit (index - 27) of hal_buttons(); level 0 off, else lit (R206) */
void     hal_lcd_blit(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *rgb565);  /* ctx: MAIN. Device: returns while the DMA still reads rgb565 (until the next LCD access): do not rewrite it before the next blit (R205) */

/* --- flash (addresses are flash offsets, 0..0xFFFFF) ---
   Normal pair (erase4k, write): only 0x093000..0x0FEFFF, except 0x0E0000..0x0E4FFF (HAL_E_RANGE:
   the board layer refuses the staging area). Every write/erase function first applies
   hal_flash_addr_forbidden() to the first and last byte. Read and verify work only in the board
   layer's data windows 0x093000..0x0DFFFF and 0x0E5000..0x0FEFFF; HAL_E_RANGE elsewhere. */
uint32_t hal_flash_jedec(void);               /* ctx: MAIN. fl_jedec() */
int      hal_flash_read(uint32_t addr, void *dst, uint32_t n);          /* ctx: MAIN. fl_read() */
int      hal_flash_erase4k(uint32_t addr, uint32_t *took_us);           /* ctx: MAIN. fl_erase4k() */
int      hal_flash_write(uint32_t addr, const void *src, uint32_t n);   /* ctx: MAIN. fl_write() */
int      hal_flash_verify(uint32_t addr, const void *ref, uint32_t n);  /* ctx: MAIN. fl_verify_xip(); HAL_OK = equal */

/* --- second core --- */
int      hal_core1_start(void);               /* ctx: INIT.  0 = running, -1 = not available.  plat_cpu2_set(1) */
int      hal_core1_run(void (*fn)(uint32_t), uint32_t arg);             /* ctx: AUDIO. 0 = taken, -1 = not taken: run it yourself. plat_cpu2_run() (1/0 there, A.9) */
int      hal_core1_wait(void);                /* ctx: AUDIO. 0 = job done, -1 = job lost.  plat_cpu2_wait() */

void     hal_restart(void);                   /* ctx: MAIN.  plat_restart() */

/* --- Interface changes to section 1 (WP-02-14) --- */
int      hal_flash_addr_forbidden(uint32_t addr);   /* ctx: ANY.  1 = below 0x004000 or from 0x0FF000 (R18-2) */
int      hal_flash_update_erase4k(uint32_t addr, uint32_t *took_us);          /* ctx: MAIN. update path only: 0x004000..0x092FFF and STOR_UPDATE (R18-2, G-17-4) */
int      hal_flash_update_write(uint32_t addr, const void *src, uint32_t n);  /* ctx: MAIN. same limits as hal_flash_update_erase4k */
/* Device backing of each addition below (as first planned; hal_fm1.c now implements them, see there; PLATFORM-FACTS.md names no board-layer
   call for any of them, so "none known" means a source check is still open, never a guess):
   hal_recovery_enter  - 6 Dec 2026: sets the board layer's own request flag for F0 22 24 35 7D F7 (usb.uboot_req,
                         bsp/chip/usb.c); the board's main loop then enters rescue mode as for that message (measured
                         on the device for the message). Returns on the device too. No public board call exists, and
                         FM1 Open's fm1_device_recovery() is in libfm1_engine.a, which this build does not link.
                         Host: only counts the call (hal_host_recovery_requests()); touches nothing real.
   hal_update_feed     - none known (O-17-7, G-17-4). Host: only records the call; returns HAL_E_ABSENT.
   hal_keys_velocity   - none known (O-07-6, G-07-1: option name and value format unknown). Host: settable.
   hal_stack_bounds    - none known (O-16-7, G-16-4: needs the linker's stack start and end addresses). Host: absent unless a test sets it.
   hal_audio_underruns - none known (G-16-2: only if the platform keeps a dropped-block count). Host: settable.
   hal_midi_read_src   - plat_midi_in(pkt, &port) with the port filter done in hal_fm1.c: one shared input, so a
                         packet of another source is read and DROPPED (O-08-1, G-08-2). Host: the same, counted in
                         hal_host_midi_in_dropped(). midi_in.c no longer calls it (review-hal-stubs H1).
   hal_usb_connected   - none known (G-18-5, source check open). Host: settable.
   hal_lcd_busy        - none known (G-13-3). Left in from WP-02-3; not needed unless G-13-3's table says so. */
void     hal_recovery_enter(void);            /* ctx: MAIN. or PUMP; enters ROM download mode (section 17). Host: records the call only */
int      hal_update_feed(const uint8_t *msg, uint16_t len);   /* ctx: MAIN. board updater entry (section 17, G-17-4). Host: records the call only, HAL_E_ABSENT */
int32_t  hal_keys_velocity(uint8_t key);      /* ctx: PUMP. provisional: raw strength of the last press, -1 unknown (O-07-6, G-07-1). Host: settable */
int      hal_stack_bounds(uint32_t **lo, uint32_t **hi);      /* ctx: MAIN. HAL_OK or HAL_E_ABSENT (section 16, G-16-4; section 16 writes it as void, int is a superset) */
uint32_t hal_flash_guard_hits(void);          /* ctx: MAIN. erases and writes the flash guard refused since start (the error log watches it, 16.9) */
uint32_t hal_audio_underruns(void);           /* ctx: ANY. platform's dropped-block count, if it has one (G-16-2). Host: settable */
int      hal_midi_read_src(uint8_t src, uint32_t *pkt);       /* ctx: PUMP. as hal_midi_read, one source only (O-08-1); on the device a packet from another source is read and dropped (returns 0) */
int      hal_ble_enable(int on);              /* ctx: MAIN. Bluetooth MIDI on/off (R212): 0 = done, HAL_E_ABSENT = this build has no radio code. Host: records the last state (hal_host_ble_state()) */
int      hal_usb_connected(void);           /* ctx: MAIN. 1 / 0 / -1 unknown; only if G-18-5 allows. Host: settable */
int      hal_lcd_busy(void);                  /* ctx: MAIN. 1 = a blit is still in progress; only for G-13-3. Host: 0 */
/* hal_lcd_brightness() is not declared: O-13-9 (no board-layer call known) is still open. */

#endif
