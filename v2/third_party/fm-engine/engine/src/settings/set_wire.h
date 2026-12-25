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
/* set_wire.h - the run-time path of the settings that already have an owner (own code).
   set_wire_init() registers the AUDIO-side handlers for CTL_SETTING and CTL_PANIC and the MAIN-side
   group hooks for the MIDI and keys groups. A setting not listed in set_wire_live() has no run-time
   effect yet; the GLO page hides it. */
#ifndef SET_WIRE_H
#define SET_WIRE_H
#include "settings.h"
#include "../control/control.h"

void set_wire_init(void);                         /* ctx: INIT, after boot_init_sequence() */
void set_wire_ctl(const ctl_cmd_t *cmd);          /* ctx: AUDIO. CTL_SETTING handler (also called by the tests) */
void set_wire_panic(const ctl_cmd_t *cmd);        /* ctx: AUDIO. CTL_PANIC handler */
void set_wire_voice_sync(uint8_t part);           /* ctx: MAIN, every pass: a voice asked for by MIDI is stored in the BANK and PROGRAM rows (N29) */
int  set_wire_voice_ask(uint8_t part);            /* ctx: MAIN. asks the part for the voice in its rows, also when it has it; 0 = sent, -1 = full */
int  set_wire_voice_put(uint8_t part, uint8_t bank, uint8_t prog, uint8_t src);   /* ctx: MAIN. a computer's voice: rows and part together, src = SET_SRC_*; 0 = sent, -1 = full, nothing changed */

/* Experimental settings the GLO page lists: the ones with a run-time user. */
static inline int set_wire_live(uint16_t id)      /* ctx: ANY */
{
    switch (id) {
    case SET_MIDI_FULL_MODE: case SET_MIDI_WAIT_LIMIT_MS: case SET_MIDI_TIMING:
    case SET_MIDI_STEADY_DELAY: case SET_MIDI_MERGE: case SET_MIDI_BUDGET_MAX_PCT:
    case SET_MIDI_PROC_MODEL: case SET_MIDI_PROC_TIME:   /* R92 (user 24/25 Nov) */
    case SET_MIDI_PROC_PROTECT: case SET_MIDI_NOTEOFF_PROT:   /* R110 (project decision of 25 Nov) */
    case SET_MIDI_KEY_LIGHTS:                     /* R206 (project decision of 6 Dec): read by key_lights.c */
    case SET_KEYS_DEBOUNCE: case SET_VOICE_GOV: case SET_VOICE_ON_TIME:
    case SET_KEYS_OCT_RANGE:                      /* R70 OCTAVE RANGE (PROVISIONAL) */
    case SET_PART_COUNT:                          /* R93 (project decision of 24 Nov): 1 to 16 parts */
    case SET_AUDIO_USB_MIX:                       /* TEMPORARY trial row (11-24) */
    case SET_AUDIO_USB_TAP:                       /* B25 (11-24): where the computer copy is taken */
    case SET_AUDIO_FM_GAIN:                       /* R117 (25 Nov): FM GAIN */
    case SET_AUDIO_VOL_RANGE:                     /* R176: VOLUME RANGE */
    case SET_AUDIO_LIMITER: case SET_SPK_LIMITER:  /* R118 (project decision of 25 Nov), build 32 four modes: GLO's AUDIO group */
    case SET_AUDIO_CEIL_OFS:                      /* T11 (project decision of 24 Dec): CEILING OFFSET */
    case SET_AUDIO_VC_OFS: case SET_AUDIO_VC_KNEE: /* R190: VOLUME CEILING's DEVICE TEST rows */
    case SET_AUDIO_PERF_QUIET:                    /* 4 Dec: PERF QUIET (DEVICE TEST) */
    case SET_AUDIO_OP_LIMIT:                      /* 5 Dec: OPERATOR LIMIT (DEVICE TEST) */
    case SET_SPK_MODE: case SET_SPK_STRENGTH: case SET_SPK_OUTPUT:   /* build 36 (project decision of 3 Dec): GLO's AUDIO group */
    case SET_SPK_TEST: case SET_SPK_GAIN_OFS:     /* build 32: GLO's DEVICE TEST group (test switches, not saved) */
    case SET_SPK_LIM_SPLIT: case SET_SPK_LIM_SLOPE: case SET_SPK_LIM_LOOK: case SET_SPK_LIM_ATTACK:   /* build 33 (R174) */
    case SET_SPK_LIM_CLIP: case SET_SPK_LIM_HOLD: case SET_SPK_LIM_RELEASE: case SET_SPK_LIM_BASS_OFS:
    case SET_SPK_TONE_FOLLOW:                     /* R200 TONE FOLLOW TIME (test row) */
    case SET_GM_MODE:                             /* WP-10-8 (11-24): General MIDI on all 16 channels */
    case SET_GM_AFTER_SONG:                       /* project decision of 12-11 q38: "a setting into the appropriate settings panel" */
    case SET_GM_BANK: case SET_GM_DRUM_STEREO:    /* GM SOUNDS, GM DRUM STEREO: announced as rows in BUILDS.md but never listed (found 12-11) */
    case SET_GM_REV_DEFAULT: case SET_GM_SYSEX_SWITCH: case SET_GM_QUALITY:   /* project decision of 12-12 (GENERAL MIDI group) */
    case SET_AUTH_REMOTE: case SET_AUTH_ASK:      /* REMOTE (R103): read by auth_remote.c */
#if FMX_UNRESTRICTED
    case SET_AUTH_UNRESTRICTED:                   /* R251: read by auth_remote.c */
#endif
#if defined(FM1B_BLE) && FM1B_BLE
    case SET_AUTH_BLUETOOTH:                      /* 6 Dec (R212): only a Bluetooth build has a radio to switch; other builds hide the row */
#endif
    case SET_UI_EXPERT: case SET_POWER_SHOW: case SET_POWER_WARN:   /* 4 Dec (user "Connect them"): read by ui_screen.c */
    case SET_FM_COMPAT:                           /* 4 Dec: set_wire_ctl -> fm_set_compat */
        return 1;
    case SET_PART_DX7_MODE:                       /* R249 choice 5 (24 Dec): in SOUND; the Parts page showed it without asking here */
    case SET_KEYS_LOCAL: case SET_KEYS_VELOCITY: case SET_PRESET_RX_BULK: case SET_PART_MVOL_SYX:   /* R252 (project decision of 24 Dec) */
        return 1;
    case SET_DIAG_SLOW_PCT: case SET_DIAG_SLOW_SECS:   /* TEMPORARY: slow-down test rows (project decision of 11-24, B24) */
        return 1;
    case SET_PART_DX7_STRICT_OVF: case SET_PART_DX7_STRICT_CC: case 0x0570:   /* R112 (project decision of 25 Nov): GLO's TEST group */
    case SET_VOICE_STEAL: case SET_PART_SOLO: case SET_FX_FINAL_LIM: case SET_FX_BYPASS:   /* R112: the new test switches */
        return 1;
    /* GOV HIGH PCT is wired (it works when set over the PC tool) but not shown until the user decides (2026-11-23). */
    default:
        return 0;
    }
}
#endif
