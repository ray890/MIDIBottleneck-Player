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
/* gm_hooks.h - how parts and the voice pool reach General MIDI mode (WP-10-8). Own code.
 * The functions are declared WEAK here: a build that does not link gm.c (many unit tests of parts and the
 * voice pool) sees GM mode as always off, with no change to their source lists. A build that links gm.c
 * (the device, the app and sim tests) gets the real functions. Use only the GM_ON() macro and the calls
 * made behind it. All functions are RAM code (see gm.h). */
#ifndef GM_HOOKS_H
#define GM_HOOKS_H
#include "gm.h"

/* GM_HOOK_WEAK: weak everywhere except the Windows (MinGW, PE/COFF) build of the portable package, whose
 * port/fmx_port.h defines it empty. There gm_hyb.c's definitions would be weak too (this header is visible to them),
 * and the MinGW linker binds a weak reference to a weak-only definition only if the defining file came earlier on
 * the command line, else to address 0 (Trial 15). Every Windows build links gm.c and gm_hyb.c, so plain references
 * bind in any order, and a missing one fails the link. The device build keeps the weak form: same code. */
#ifndef GM_HOOK_WEAK
#define GM_HOOK_WEAK __attribute__((weak))
#endif

uint8_t           gm_mode(void) GM_HOOK_WEAK;                              /* ctx: AUDIO */
const fm_patch_t *gm_drum_patch(uint8_t note) GM_HOOK_WEAK;                /* ctx: AUDIO */
const gm_drum_t  *gm_drum_info(uint8_t note) GM_HOOK_WEAK;                 /* ctx: AUDIO */
void              gm_drum_note_on(uint8_t note, uint8_t vel) GM_HOOK_WEAK; /* ctx: AUDIO */
void              gm_quantum_tick(void) GM_HOOK_WEAK;                      /* ctx: AUDIO */
const fm_patch_t *gm_program_patch(uint8_t program) GM_HOOK_WEAK;          /* ctx: AUDIO */
uint8_t           gm_state(void) GM_HOOK_WEAK;                             /* ctx: AUDIO or MAIN. 0 OFF, 1 ON (all parts GM), 2 MIXED */
uint8_t           gm_part_is_gm(uint8_t part) GM_HOOK_WEAK;                /* ctx: AUDIO or MAIN */
uint8_t           gm_ready(void) GM_HOOK_WEAK;                            /* ctx: ANY. 1 = the built-in GM data passed its check (gm_init) */

#define GM_ON()   (gm_mode != 0 && gm_mode() != 0u)

/* Idea B4: a part plays drums (channel 10, or another channel a GS / XG message made a drum channel). A build
 * with its own GM stand-in that has no gm_part_drum() keeps the old rule: channel 10's part in GM mode. */
uint8_t           gm_part_drum(uint8_t part) GM_HOOK_WEAK;                 /* ctx: AUDIO */
void              gm_drum_hit(uint8_t part, uint8_t note, uint8_t vel) GM_HOOK_WEAK; /* ctx: AUDIO */
void              gm_set_drum_part(uint8_t part, uint8_t on) GM_HOOK_WEAK; /* ctx: AUDIO */
void              gm_drum_off(uint8_t part, uint8_t note) GM_HOOK_WEAK;    /* ctx: AUDIO. queue 5: a drum part's note-off */
/* Per-part General MIDI (gm-per-channel plan, piece A calls, piece B implements in gm.c). Weak: absent in builds
 * without gm.c, then the callers skip them.
 *   gm_part_class_hook: part_gm_class() just changed the part's class (was, now = gm_set values, 0 = not GM).
 *   gm_pend_purge: drop the part's waiting drum releases (they are void when its drum-ness changes). */
void              gm_part_class_hook(uint8_t part, uint8_t was, uint8_t now) GM_HOOK_WEAK; /* ctx: AUDIO */
void              gm_pend_purge(uint8_t part) GM_HOOK_WEAK;                /* ctx: AUDIO */
#define GM_DRUM(part) (gm_part_drum != 0 ? gm_part_drum((part)) != 0u : ((part) == (uint8_t)GM_DRUM_PART && GM_ON()))

/* Hybrid engine step 7 (gm_hyb.c, handover/hyb7.md): the native banks. Weak as above: a build without gm_hyb.c
 * has no native banks, and every part plays its DX7 patch exactly as before. */
#define GM_BANK_DMXOPL    2u      /* section 5 bank numbers of the native banks (presets.h BANK_DMXOPL, BANK_SONIVOX) */
#define GM_BANK_SONIVOX   3u
#define GM_BANK_PRIVATE   4u      /* a private sound set (2026-11-25; presets.h BANK_PRIVATE) */
#define GM_BANK_APOGEE    6u      /* the Apogee Sound System set (12-24; presets.h BANK_APOGEE); not in the PC engine package */
uint8_t           gm_hyb_bank_ok(uint32_t bank) GM_HOOK_WEAK;               /* ctx: ANY. 1 = a native bank */
const uint8_t    *gm_hyb_rec(uint8_t part, uint8_t note) GM_HOOK_WEAK;      /* ctx: AUDIO. the record the note plays, NULL = DX7 */
uint8_t           gm_hyb_part_bank(uint8_t part, uint32_t bank) GM_HOOK_WEAK; /* ctx: AUDIO. the part's bank; 1 = native (nothing to load) */
void              gm_hyb_set_gm_bank(int32_t value) GM_HOOK_WEAK;           /* ctx: AUDIO. SET_GM_BANK: 0 converted, 1 DMXOPL, 2 Sonivox, 3 private set */
uint8_t           gm_hyb_gm_bank(void) GM_HOOK_WEAK;                        /* ctx: ANY. 0, GM_BANK_DMXOPL or GM_BANK_SONIVOX */
uint32_t          gm_hyb_init(void) GM_HOOK_WEAK;                           /* ctx: INIT (flash code). copies both banks into RAM; returns the bytes used */
const uint8_t    *gm_hyb_bank_rec(uint8_t bank, uint8_t drum, uint8_t i) GM_HOOK_WEAK; /* ctx: AUDIO. a record in the RAM copy (drum: i = note), NULL = none */
uint8_t           gm_hyb_drum_pan(uint8_t part) GM_HOOK_WEAK;               /* ctx: AUDIO. 1 = part's new hybrid voices take the record's pan */
void              gm_hyb_set_drum_stereo(int32_t on) GM_HOOK_WEAK;          /* ctx: AUDIO. SET_GM_DRUM_STEREO */
uint8_t           gm_hyb_part_native(uint8_t part) GM_HOOK_WEAK;            /* ctx: ANY. 1 = the part plays a native bank now */
uint8_t           gm_hyb_drum_keyoff(uint8_t part, uint8_t note) GM_HOOK_WEAK; /* ctx: AUDIO. 1 = the drum plays a DMXOPL record: it ends at its note-off (queue 5) */
#define GM_HYB_DRUM_PAN(part)   (gm_hyb_drum_pan != 0 && gm_hyb_drum_pan((part)) != 0u)
#define GM_HYB_REC(part, note) (gm_hyb_rec != 0 ? gm_hyb_rec((part), (note)) : (const uint8_t *)0)
#endif
