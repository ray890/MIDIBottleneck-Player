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
/* auth.h - command classes and their unlocking (section 18). Prototypes as in 18.2; no implementation yet:
   the bridge tests use stubs. */
#ifndef AUTH_H
#define AUTH_H
#include "../core/fmx_types.h"
#include "../core/fmx_config.h"
enum { AUTH_CLASS_READ = 0, AUTH_CLASS_PLAY = 1, AUTH_CLASS_CONFIG = 2, AUTH_CLASS_SPK = 3,
       AUTH_CLASS_DATA = 4, AUTH_CLASS_TEST = 5, AUTH_CLASS_PRESET_IMPORT = 6, AUTH_CLASS_BOOT = 7,
       AUTH_CLASS_UPDATE = 8, AUTH_CLASS_RECOVERY = 9,
       AUTH_CLASS_COUNT = 10, AUTH_CLASS_NEVER = 0x7E, AUTH_CLASS_ALL = 0x7F };
int      auth_allowed(uint8_t cmd_class);     /* ctx: MAIN. 1 = run the command; a 1 restarts the idle timer and uses up a one-use opening */
int      auth_request(uint8_t cmd_class);     /* ctx: MAIN. 0 question now on the screen, 1 already open, -1 cannot be asked for, -2 busy */
void     auth_task(void);                     /* ctx: MAIN */
void     auth_lock(uint8_t cmd_class);        /* ctx: MAIN. one class, or AUTH_CLASS_ALL */
uint8_t  auth_flash_budget(uint8_t cmd_class); /* ctx: MAIN. 18.6 layer 5: 1 = one more flash write may be queued now (counts it), 0 = refused */
uint8_t  auth_setting_class(uint16_t id, uint8_t save);   /* ctx: MAIN. 18.5: class a setting write (save = 0) or save (1) needs; AUTH_CLASS_NEVER = panel only; 0xFF = unknown group */
uint16_t auth_state(void);                  /* ctx: MAIN. bit n = class n open now; changes nothing */

/* UNRESTRICTED (R251): 1 while the user has it switched on at the FM-1 (never in safe mode). Opens TEST and temporary
   changes of every setting that is not panel-only; while on, CONFIG, SPK, DATA and BOOT are refused whatever REMOTE says. */
#if FMX_UNRESTRICTED
uint8_t  auth_unrestricted(void);           /* ctx: MAIN. notices a switch-off and restores the temporary values */
#else
#define auth_unrestricted() ((uint8_t)0u)
#endif

/* REMOTE, part 1 (auth_remote.c; project decision of 2026-11-24, R103). States of the computer link: */
enum { AUTH_RS_OFF = 0,        /* REMOTE off: read commands only                                  */
       AUTH_RS_WAIT = 1,       /* REMOTE on, question on, the computer has not asked yet           */
       AUTH_RS_ASKING = 2,     /* "ALLOW COMPUTER?" is on the screen                               */
       AUTH_RS_ALLOWED = 3,    /* classes above PLAY run (CONFIG..BOOT; never UPDATE or RECOVERY)  */
       AUTH_RS_REFUSED = 4 };  /* answered no (or locked): above PLAY refused until REMOTE is switched on again */
/* Part 2: READ and PLAY are open in every state and never raise the question (G-15-1, G-18-1). */
void    auth_remote_init(void);             /* ctx: INIT. power cycle: nothing accepted */
/* fn is told of every change (BR_EV_AUTH, 14.9). state 0 locked, 1 open, 2 refused by the user; class = the one asked
   for, AUTH_CLASS_ALL when no question stood behind the change. ctx: INIT; fn runs in MAIN. */
void    auth_set_hook(void (*fn)(uint8_t cmd_class, uint8_t state));
uint8_t auth_remote_status(void);           /* ctx: MAIN. AUTH_RS_* */
uint8_t auth_remote_asking(void);           /* ctx: MAIN. 1 = the screen must show the question */
void    auth_remote_answer(uint8_t yes);    /* ctx: MAIN. the panel's answer; ignored unless asking */
#endif
