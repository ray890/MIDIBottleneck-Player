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
/* gm.h - General MIDI on FM (section 10.2.3). WP-10-7. */
#ifndef GM_H
#define GM_H
#include "../core/fmx_types.h"
#include "../fm_engine/fm_patch.h"   /* fm_patch_t */

#define GM_PROGRAMS        128
#define GM_DRUM_PART       9      /* MIDI channel 10 */
#define GM_DRUM_PATCH_MAX  64     /* capacity; the generated count is GM_DRUM_PATCHES (<= 64) */
#define GM_DRUM_PENDING    24     /* drum notes waiting for their automatic release */
/* Queue 5 (project decision of 12-11): a drum from the DMXOPL set ends at its note-off, as in Doom, but
   sounds at least this many quanta (64 samples each): 7 = 10.2 ms at 44.1 kHz (handover/q5-drums-1211.md). */
#define GM_DMX_DRUM_MIN_Q  7u
/* generated into gm_bank.h by the bank tool (WP-10-6): GM_DRUM_NOTE_LO, GM_DRUM_NOTE_HI,
   GM_DRUM_PATCHES, GM_BANK_HASH */

/* Notice kind for ctl_notify() (10.9, section 1 row). Provisional value until section 1 numbers it. */
#ifndef NOTE_GM_MODE
#define NOTE_GM_MODE       0x40
#endif

typedef struct {
    uint8_t patch;      /* index into the drum patch array; 0xFF = no sound on this note      */
    uint8_t play_note;  /* the note number handed to fm_voice_start() (the drum's own pitch)  */
    uint8_t hold_q;     /* quanta (64 samples each) until the automatic release, 1..255       */
    uint8_t excl;       /* exclusive group, 0 = none, 1..7 (for example the three hi-hats)    */
} gm_drum_t;            /* 4 bytes */

int               gm_init(void);                         /* ctx: INIT  unpacks the bank into RAM; 0 = ok, -1 = bank hash or content wrong */
FMX_RAMCODE void  gm_set_mode(uint8_t on);               /* ctx: AUDIO (set_wire_ctl, RAM code) sets the mode flag; on: gm_reset_parts(). Refused while gm_init() has not succeeded */
void              gm_restore_fm_setup(void);             /* ctx: MAIN. after leaving GM mode: re-posts the part settings (10.2.1); BANK/PROGRAM rows = the part's own voice (question 38) */
void              gm_snap_take(uint8_t part);            /* ctx: AUDIO (flash; RAM code calls it through FMX_FAR). question 38: the part's snapshot as it becomes GM */
void              gm_exit_parts(void);                   /* ctx: AUDIO (flash; gm_set_mode(0) calls it through FMX_FAR). question 38: own voice shown, then KEEP / RESTORE / RESET */
FMX_RAMCODE uint8_t gm_mode(void);                       /* ctx: AUDIO, or MAIN as an R4 single-word read; 1 while GM mode is on */
FMX_RAMCODE uint8_t gm_state(void);                      /* ctx: AUDIO, or MAIN (R4 byte reads). derived from the 16 parts: 0 = OFF (none GM), 1 = ON (all GM), 2 = MIXED */
FMX_RAMCODE uint8_t gm_part_is_gm(uint8_t part);         /* ctx: AUDIO, or MAIN. 1 = the part's gm_set != 0 */
FMX_RAMCODE const fm_patch_t *gm_program_patch(uint8_t program);   /* ctx: AUDIO program & 0x7F; never NULL */
FMX_RAMCODE const fm_patch_t *gm_drum_patch(uint8_t note);         /* ctx: AUDIO NULL if the note has no drum sound */
FMX_RAMCODE const gm_drum_t  *gm_drum_info(uint8_t note);          /* ctx: AUDIO NULL if the note has no drum sound */
FMX_RAMCODE void  gm_setting(uint16_t id, int32_t value);   /* ctx: AUDIO. SET_GM_REV_DEFAULT (the settings applier calls it) */
FMX_RAMCODE void  gm_reset_parts(void);                /* ctx: AUDIO the defaults table of 10.2.2, all 16 parts */
FMX_RAMCODE void  gm_drum_note_on(uint8_t note, uint8_t vel);      /* ctx: AUDIO see 10.5.1; channel 10's part (gm_drum_hit on GM_DRUM_PART) */
/* Idea B4 (user "yes" 11-25): a second drum channel. In GM mode any part whose PART_F_DRUM flag is set plays the
   drum kit like channel 10: GS "use for rhythm part" or the XG part mode sets the flag (gm_sysex -> PART_P_DRUM ->
   gm_set_drum_part); GM System On, GS reset and XG System On put back channel 10 alone (gm_set_mode). */
FMX_RAMCODE void  gm_drum_hit(uint8_t part, uint8_t note, uint8_t vel);   /* ctx: AUDIO 10.5.1 on any drum part */
FMX_RAMCODE void  gm_drum_off(uint8_t part, uint8_t note);  /* ctx: AUDIO. a drum part's note-off: ends a DMXOPL drum (after GM_DMX_DRUM_MIN_Q); other sets ignore it */
FMX_RAMCODE uint8_t gm_part_drum(uint8_t part);          /* ctx: AUDIO. 1 = the part is a GM part (gm_set != 0) and plays drums (per part, not per mode) */
FMX_RAMCODE void  gm_set_drum_part(uint8_t part, uint8_t on);   /* ctx: AUDIO. PART_P_DRUM; refused (counted) unless the part is a GM part */
FMX_RAMCODE void  gm_reset_part(uint8_t idx);            /* ctx: AUDIO. one part's GM defaults (10.2.2) and drum flag; gm_reset_parts() loops over it */
FMX_RAMCODE void  gm_pend_purge(uint8_t part);           /* ctx: AUDIO. drops the part's waiting drum releases */
FMX_RAMCODE void  gm_part_class_hook(uint8_t part, uint8_t was, uint8_t now);   /* ctx: AUDIO. part_gm_class() just changed the class (was, now = gm_set values) */
FMX_RAMCODE void  gm_quantum_tick(void);                 /* ctx: AUDIO once per quantum, called by vpool_render_quantum() step 1a (section 9.2) */
/* ctx: MAIN. The router's form (bridge_int.h): src is the input the message came from (not used by gm).
   1 = the message was GM System On or Off (handled or counted as ignored), 0 = not a GM message.
   Idea B4: also GS reset, GS "use for rhythm part", XG System On and XG part mode (1 = handled or counted). */
uint8_t           gm_sysex(uint8_t src, const uint8_t *msg, uint16_t len);
#endif
