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
/* settings.h - the single table of all settings and the service around it (section 13.7).
 * WP-13-2: table, get/put, pending bits, set_task() and the apply hooks.
 * WP-13-3 (not here): load, save, autosave; set_init(), set_save_request() and set_defaults()
 * are weak stubs in this package so that WP-13-3 can replace them. */
#ifndef SETTINGS_H
#define SETTINGS_H
#include "../core/fmx_types.h"

/* Setting ID = (group << 8) | index (section 1.8). */
enum { SET_G_SYSTEM = 0x00, SET_G_MIDI = 0x01, SET_G_PART = 0x02, SET_G_KEYS = 0x03,
       SET_G_VOICE = 0x04, SET_G_FX = 0x05, SET_G_EQ = 0x06, SET_G_SPK = 0x07,
       SET_G_AUDIO = 0x08, SET_G_BRIDGE = 0x09, SET_G_DIAG = 0x0A, SET_G_POWER = 0x0B,
       SET_G_GM = 0x0C, SET_G_UI = 0x0D, SET_G_FM = 0x0E, SET_G_PRESET = 0x0F, SET_G_AUTH = 0x10 };

/* Every ID, as the owning section wrote it. */
enum {
    SET_SYS_AUTOSAVE = 0x0000, SET_SYS_STARTUP_SLOT = 0x0001,
    /* section 8, group 0x01 */
    SET_MIDI_FULL_MODE = 0x0100, SET_MIDI_WAIT_LIMIT_MS = 0x0101, SET_MIDI_TIMING = 0x0102,
    SET_MIDI_STEADY_DELAY = 0x0103, SET_MIDI_MERGE = 0x0104, SET_MIDI_BUDGET_MAX_PCT = 0x0105,
    SET_MIDI_PROC_MODEL = 0x0106, SET_MIDI_PROC_TIME = 0x0107,   /* R92: processing time per event */
    SET_MIDI_PROC_PROTECT = 0x0108,                              /* R110: R92 model's step-aside (PROVISIONAL) */
    SET_MIDI_NOTEOFF_PROT = 0x0109,                              /* R110: note-off protection (PROVISIONAL) */
    SET_MIDI_KEY_LIGHTS = 0x010A,                                /* R206: light keys for MIDI notes too (PROVISIONAL name) */
    /* section 6, group 0x02 (global rows, then the per-part rows 0x0210..0x021F) */
    SET_PART_COUNT = 0x0200, SET_PART_DX7_MODE = 0x0201, SET_PART_DX7_STRICT_OVF = 0x0202,
    SET_PART_DX7_STRICT_CC = 0x0203, SET_PART_MVOL_SYX = 0x0204,
    SET_PART_SOLO = 0x0205,          /* R112 test switch SOLO PART (PROVISIONAL): 0 = off, 1..16 = only that part sounds */
    SET_PART_RX_CH = 0x0210, SET_PART_BANK = 0x0211, SET_PART_PROGRAM = 0x0212,
    SET_PART_LEVEL = 0x0213, SET_PART_PAN = 0x0214, SET_PART_REV_SEND = 0x0215,
    SET_PART_DLY_SEND = 0x0216, SET_PART_BEND_RANGE = 0x0217, SET_PART_TRANSPOSE = 0x0218,
    SET_PART_TUNE = 0x0219, SET_PART_MONO = 0x021A, SET_PART_GLIDE = 0x021B,
    SET_PART_GLIDE_ON = 0x021C, SET_PART_RX_PC = 0x021D, SET_PART_VOICE_MAX = 0x021E,
    SET_PART_LOCK = 0x021F,          /* idea 4 (user "yes", 11-25): lock bits, see PART_LOCK_* in parts.h */
    SET_PART_MVOL_GAIN = 0x02F0,
    /* section 7, group 0x03 */
    SET_KEYS_PART = 0x0300 /* since R201/R202 a hidden, never-stored row fixed at 0 (kept for the apply order, see set_tab_keys.inc): the command id of the selected channel */, SET_KEYS_OCTAVE = 0x0301, SET_KEYS_VELOCITY = 0x0302,
    SET_KEYS_LOCAL = 0x0303, SET_KEYS_PROTECT = 0x0304, SET_KEYS_TO_MIDI_OUT = 0x0305,
    SET_KEYS_VEL_MODE = 0x0306, SET_KEYS_DEBOUNCE = 0x0307, SET_KEYS_RESERVE = 0x0308,
    SET_KEYS_OCT_RANGE = 0x0309,     /* R70 OCTAVE RANGE (PROVISIONAL name): the keys' octave goes +-N, N = 2..4, default 3 */
    /* section 9, group 0x04 */
    SET_VOICE_CAP = 0x0400, SET_VOICE_GOV = 0x0401, SET_VOICE_GOV_HIGH_PCT = 0x0402,
    SET_VOICE_STEAL = 0x0403,        /* R112 test switch STEAL VOICES (PROVISIONAL): 1 = steal at the cap (safe) */
    SET_VOICE_ON_TIME = 0x0404,      /* KEEP AUDIO BLOCK ON TIME (project decision of 24 Dec 2026): vpool_render.c */
    /* section 12, group 0x06 (0x0610 + 4*band + 0..3) */
    SET_EQ_ON = 0x0600,
    /* section 12 / 11, group 0x07 */
    SET_SPK_MODE = 0x0700, SET_SPK_STRENGTH = 0x0701, SET_SPK_OUTPUT = 0x0702,
    /* 0x0703 (AUTO RATE) removed, R200 */ SET_SPK_BASS_FILTER = 0x0704, SET_SPK_BASS_FREQ = 0x0705,
    SET_SPK_BASS_SLOPE = 0x0706, SET_SPK_BASS_LIMIT = 0x0707,
    SET_SPK_CEILING = 0x0708,     /* R118: the speaker ceiling's own switch (was switched with 0x0707) */
    SET_SPK_TEST = 0x0709,        /* build 32 DEVICE TEST (PROVISIONAL): built-in correction at 100 %, speaker only, not saved */
    SET_SPK_GAIN_OFS = 0x070A,    /* build 32 DEVICE TEST (R170): EQ gain offset -24..+12 dB, speaker only, not saved */
    SET_SPK_LIMITER = 0x070B,     /* build 32 SPEAKER LIMITER; R193 six modes OFF|BASS ONLY|SATURATE|BASS LIMIT + SATURATE|FULL RANGE|MULTI-BAND, carried by 0x0707/0x0708 */
    /* build 33 DEVICE TEST (R174, PROVISIONAL names): the speaker limiter's experimental settings, not saved */
    SET_SPK_LIM_SPLIT = 0x070C, SET_SPK_LIM_SLOPE = 0x070D, SET_SPK_LIM_LOOK = 0x070E,
    SET_SPK_LIM_ATTACK = 0x070F, SET_SPK_LIM_CLIP = 0x0710, SET_SPK_LIM_HOLD = 0x0711,
    SET_SPK_LIM_RELEASE = 0x0712, SET_SPK_LIM_BASS_OFS = 0x0713,
    SET_SPK_TONE_FOLLOW = 0x0714,   /* R200 TONE FOLLOW TIME (test row, not saved): how fast the correction's tone follows */
    /* section 1, group 0x08 */
    SET_AUDIO_USB_TAP = 0x0800, SET_AUDIO_BLOCK = 0x0801,
    SET_AUDIO_USB_MIX = 0x0802,   /* TEMPORARY trial row (11-24): the computer's USB sound through our mix */
    SET_AUDIO_FM_GAIN = 0x0803,   /* FM GAIN (project decision of 25 Nov): the synth's own sound, before the volume knob */
    SET_AUDIO_VOL_RANGE = 0x0805, /* R176/R177: VOLUME RANGE 40 dB|60 dB, saved, default 40 dB (name PROVISIONAL) */
    SET_AUDIO_LIMITER = 0x0804,   /* R118: the master limiter on/off, saved (FINAL LIMITER stays a test override); R192: VOLUME CEILING OFF|LIMIT|SATURATE */
    /* R190/R192 DEVICE TEST rows for VOLUME CEILING (never saved, PROVISIONAL names) */
    SET_AUDIO_VC_OFS = 0x0806,    /* VC OFFSET MOVES: EQ GAIN OFFSET moves the speaker boundary (default no) */
    SET_AUDIO_VC_KNEE = 0x0807,   /* SATURATION KNEE -12|-9|-6|-3 dB below the limit (default -6 dB) */
    SET_AUDIO_CEIL_OFS = 0x080A,  /* T11 (project decision of 24 Dec): CEILING OFFSET moves VOLUME CEILING, saved; index in 0.5 dB steps from -12 dB, 24 = 0 dB */
    SET_AUDIO_PERF_QUIET = 0x0808, /* PERF QUIET OFF|72 DB|60 DB: quiet operators skipped sooner (4 Dec, DEVICE TEST, PROVISIONAL) */
    SET_AUDIO_OP_LIMIT = 0x0809,  /* OPERATOR LIMIT OFF|5|4|3|2|1: new notes play at most N operators (5 Dec, DEVICE TEST, PROVISIONAL) */
    /* section 14, group 0x09 */
    SET_BRIDGE_ENABLE = 0x0900, SET_BRIDGE_DEVICE_ID = 0x0901, SET_BRIDGE_STATUS_USB = 0x0902,
    SET_BRIDGE_STATUS_BLE = 0x0903, SET_BRIDGE_STATUS_FAST_MS = 0x0904,
    SET_BRIDGE_STATUS_IDLE_MS = 0x0905, SET_BRIDGE_STATUS_BLE_MS = 0x0906,
    SET_BRIDGE_CDC = 0x0907, SET_BRIDGE_BLE_CMDS = 0x0908,
    /* section 16, group 0x0A */
    SET_DIAG_SLOW_PCT = 0x0A00, SET_DIAG_SLOW_SECS = 0x0A01, SET_DIAG_ECHO = 0x0A02,
    SET_DIAG_LOG_FLASH = 0x0A03,
    /* section 17, group 0x0B */
    SET_POWER_SHOW = 0x0B00, SET_POWER_WARN = 0x0B01,
    /* section 10, group 0x0C */
    SET_GM_MODE = 0x0C00, SET_GM_SYSEX_SWITCH = 0x0C01, SET_GM_QUALITY = 0x0C02,
    SET_GM_REV_DEFAULT = 0x0C03, SET_GM_BANK = 0x0C04, SET_GM_DRUM_STEREO = 0x0C05,
    SET_GM_AFTER_SONG = 0x0C06,   /* project decision of 12-11 (question 38): leaving GM mode KEEP (default) / RESTORE / RESET; PROVISIONAL name */
    /* section 13, group 0x0D */
    SET_UI_EXPERT = 0x0D00, SET_UI_KEY_LIGHTS = 0x0D01, SET_UI_KEYS_FOLLOW = 0x0D02,
    SET_UI_ACCEL = 0x0D03, SET_UI_LED_EXT = 0x0D04,
    /* section 5, group 0x0F */
    SET_PRESET_RX_BULK = 0x0F00, SET_PRESET_RX_VOICE = 0x0F01, SET_PRESET_RX_PARAM = 0x0F02,
    SET_PRESET_TX_CH = 0x0F03, SET_PRESET_DUMP_REQ = 0x0F04, SET_PRESET_AUTOSAVE = 0x0F05,
    SET_PRESET_CHECKSUM = 0x0F06,
    /* REMOTE (project decision of 2026-11-24), group 0x10: panel only (auth_setting_class) */
    SET_AUTH_REMOTE = 0x1000, SET_AUTH_ASK = 0x1001,
    SET_AUTH_BLUETOOTH = 0x1002,  /* 6 Dec (R212): Bluetooth MIDI on/off, saved */
    SET_AUTH_UNRESTRICTED = 0x1003   /* 24 Dec (R251): never saved; no row when FMX_UNRESTRICTED is 0 */
};
/* A macro, not an enum constant: fm_ctrl.h defines the same value behind #ifndef. */
#define SET_FM_COMPAT 0x0E00

/* Settings of the effects: 0x0500 | (fx << 4) | param (section 11.4); fx numbers as in section 11. */
#define SET_FX_ID(fx, param) ((uint16_t)(0x0500u | ((uint16_t)(fx) << 4) | (uint16_t)(param)))
/* R112 test switches in the effects group (PROVISIONAL names); set_wire.c handles both itself (not fx_set_param). */
#define SET_FX_FINAL_LIM 0x0562u     /* FINAL LIMITER: 1 = the master limiter works (safe), 0 = skipped */
#define SET_FX_BYPASS    0x0571u     /* EFFECTS BYPASS: 1 = the six effects are skipped, their settings kept */
/* Equaliser band b = 0..7 (section 12.3.4). */
#define SET_EQ_B_TYPE(b) ((uint16_t)(0x0610u + 4u * (uint16_t)(b)))
#define SET_EQ_B_FREQ(b) ((uint16_t)(0x0611u + 4u * (uint16_t)(b)))
#define SET_EQ_B_GAIN(b) ((uint16_t)(0x0612u + 4u * (uint16_t)(b)))
#define SET_EQ_B_Q(b)    ((uint16_t)(0x0613u + 4u * (uint16_t)(b)))

/* Results of set_put(). */
enum { SET_OK = 0, SET_E_ID = -1, SET_E_PART = -2 };

/* Menus (13.8). The one page that shows a row. UI_MENU_NONE only for hidden rows. The order of
   this enum is not the order of the Global menu (WP-13-12 owns that). */
enum { UI_MENU_NONE = 0, UI_MENU_VOICES, UI_MENU_MIDI, UI_MENU_KEYBOARD, UI_MENU_AUDIO,
       UI_MENU_EFFECTS, UI_MENU_EQ, UI_MENU_SPEAKER, UI_MENU_GM, UI_MENU_FM_ENGINE,
       UI_MENU_SYSEX, UI_MENU_DISPLAY, UI_MENU_SYSTEM, UI_MENU_BRIDGE, UI_MENU_DIAGNOSTICS,
       UI_MENU_POWER, UI_MENU_PART, UI_MENU_COUNT };

/* Value formats (13.7). */
enum { SET_FMT_INT = 0, SET_FMT_ONOFF, SET_FMT_ENUM, SET_FMT_DB10, SET_FMT_HZ, SET_FMT_PCT,
       SET_FMT_MS, SET_FMT_CH, SET_FMT_SEMI, SET_FMT_CENT, SET_FMT_DB /* whole dB, signed */ };

typedef struct {
    uint16_t id;                 /* (group << 8) | index                                     */
    uint8_t  flags;              /* SET_F_*                                                  */
    uint8_t  fmt;                /* SET_FMT_*                                                */
    uint8_t  menu;               /* UI_MENU_*: the one page that shows it (13.8)             */
    uint8_t  rsv[3];
    int32_t  min, max, def;
    const char *name;            /* at most 16 characters, capitals                          */
    const char *opts;            /* SET_FMT_ENUM: "OFF|MANUAL|AUTO"; else NULL               */
} set_desc_t;                    /* 28 bytes on the 32-bit device */
#define SET_NAME_MAX   16
#define SET_NAME_LONG  24        /* an ON/OFF row only: 24 + a space + "OFF" = 28 of the 30 columns; "HELP: " + 24 = 30 */
#define SET_F_EXPERT   0x01      /* shown only while SET_UI_EXPERT = 1                       */
#define SET_F_PER_PART 0x02      /* one value per part; use set_get_p / set_put_p            */
#define SET_F_NOSAVE   0x04      /* run-time only (example: SET_PART_MVOL_GAIN)              */
#define SET_F_RESTART  0x08      /* takes effect at the next start; the menu marks it        */
#define SET_F_HIDDEN   0x10      /* no menu row: edited on its own page (effects, EQ bands)  */

#define SET_APPLY_PER_PASS 12u   /* settings applied per set_task() pass (13.7)              */
#define SET_MAX_ROWS       192u  /* capacity of the value arrays; the table test checks it   */
#define SET_PART_SLOTS     16u   /* per-part ids 0x0210..0x021F: low nibble = slot           */
#define PART_MAX_          16u   /* = PART_MAX of parts.h; the settings table does not include it */

/* ctx: MAIN. 0 = done, else retry next pass. part = 0xFF for a global setting. */
typedef int (*set_apply_fn)(uint16_t id, uint8_t part, int32_t value);

/* The table, in ascending ID order (set_table.c). */
extern const set_desc_t g_set_desc[];
extern const uint16_t   g_set_desc_count;

/* Values and pending bits (13.7). Written by MAIN only. g_set_val is parallel to the table;
   per-part ids use g_set_part[part][id & 15]. g_set_pend[i]: row i pending; g_set_ppend[p]:
   bit n = per-part id 0x02n0|n pending for part p; g_set_npend counts all pending bits. */
extern int32_t  g_set_val[SET_MAX_ROWS];
extern int16_t  g_set_part[PART_MAX_][SET_PART_SLOTS];
extern uint8_t  g_set_pend[SET_MAX_ROWS];
extern uint16_t g_set_ppend[PART_MAX_];
extern uint16_t g_set_npend;
extern uint8_t  g_set_dirty;
/* 1 after set_put(SET_GM_MODE) (a request from the panel, a remote command or a test), 0 again once set_wire.c's
   hook_gm has delivered it. A delivery with this 0 is a re-delivery of the stored value (start-up, settings load,
   set_apply_all), which must not switch the GM channels off (simfix 12-06). Written by MAIN only. */
extern uint8_t  g_set_gm_req;

int     set_init(void);                                   /* ctx: INIT. defaults (WP-13-3 adds the load) */
int32_t set_get(uint16_t id);                             /* ctx: MAIN. unknown id: 0; per-part id: part 0 */
int     set_put(uint16_t id, int32_t value);              /* ctx: MAIN. SET_OK, SET_E_ID, SET_E_PART */
int32_t set_get_p(uint16_t id, uint8_t part);             /* ctx: MAIN. unknown id or part: 0 */
int     set_put_p(uint16_t id, uint8_t part, int32_t value);   /* ctx: MAIN */
/* Where a change comes from (O-15-3, backlog N32). The bridge sets g_set_src around its puts, everyone else leaves it
   at LOCAL. TEMP = a computer without permission: the value works at once, its row is marked temporary, every
   automatic save writes the last kept value for that row, and the change starts no save. A LOCAL or KEEP change of
   the row, or the user's own save (set_temp_keep), clears the mark; a restart brings the kept value back.
   BANK and PROGRAM of a part count as one row. Two local puts on them stay temporary, because the app copies the
   live voice into the settings: the value that is already there, and any voice while GM MODE itself was switched on
   temporarily. */
enum { SET_SRC_LOCAL = 0, SET_SRC_TEMP = 1, SET_SRC_KEEP = 2 };   /* KEEP = a computer with permission */
extern uint8_t g_set_src;                                 /* MAIN only */
extern uint8_t g_set_remote;                              /* MAIN only. bit 0 settings, bit 1 session: the waiting save is an allowed computer's */
int     set_is_temp(uint16_t id, uint8_t part);           /* ctx: MAIN */
void    set_temp_keep(void);                              /* ctx: MAIN. what is in force is kept from now on: marks cleared, dirty */
void    set_temp_restore(void);                           /* ctx: MAIN. every temporary value goes back to its kept one (UNRESTRICTED switched off) */
void    set_temp_keep_parts(void);                       /* ctx: MAIN. the same for the per-part rows only */
void    set_note_program(uint8_t part, int32_t bank, int32_t prog);   /* ctx: MAIN. a voice already requested elsewhere: noted, not applied again */
void    set_keep_voice(uint8_t part);                     /* ctx: MAIN. a temporary voice was chosen again by MIDI: it is saved from now on */
int32_t set_val_saved(uint16_t row);                      /* ctx: MAIN. what a save writes for table row `row` */
int16_t set_part_saved(uint8_t part, uint8_t slot);       /* ctx: MAIN. the same for a per-part value */
int     set_remote_budget(void);                          /* ctx: MAIN. weak 1; rc_settings.c asks auth_flash_budget() */
int     set_store_p(uint16_t id, uint8_t part, int32_t value); /* ctx: MAIN. set_put_p without delivery: the owner already has the value */
const set_desc_t *set_desc(uint16_t id);                  /* ctx: ANY. binary search; NULL = unknown */
const set_desc_t *set_desc_at(uint16_t n);                /* ctx: ANY. NULL past the end */
uint16_t set_count(void);                                 /* ctx: ANY */
void    set_task(void);                                   /* ctx: MAIN */
void    set_save_request(void);                           /* ctx: MAIN. stub until WP-13-3 */
int     set_dirty(void);                                  /* ctx: MAIN */
void    set_dirty_clear(void);                            /* ctx: MAIN. ADDED, for the saver of WP-13-3 */
void    set_apply_all(void);                              /* ctx: MAIN. marks every setting pending */
void    set_apply_group(uint8_t group);                   /* ctx: MAIN. marks every setting of one group pending */
void    set_defaults(void);                               /* ctx: MAIN. every value to its default, all pending */
void    set_fill_defaults(void);                          /* ctx: INIT. ADDED: defaults only, nothing pending */
int32_t set_step(const set_desc_t *d, int32_t cur, int32_t clicks);   /* ctx: MAIN. panel knob step: clamped, and skips the wait limit's 1..49 gap (down 0, up 50; blueprint 8.11) */
void    set_spk_lim_sync(int mark);                       /* ctx: MAIN/INIT. BASS LIMIT/SPEAKER CEILING rows follow SPEAKER LIMITER (settings.c) */
int32_t set_spk_lim_mode(int32_t bass, int32_t ceil);     /* ctx: ANY. R193: the SPEAKER LIMITER mode of bass 0/1 and ceiling 0 off / 1 LIMIT / 2 SATURATE */
int32_t set_clamp(const set_desc_t *d, int32_t v);      /* ctx: MAIN/INIT. range, plus the allowed steps of wait limit (0 or 50..5000 ms) and bass frequency (200..400 Hz in 50) */
/* WP-13-3 (set_store.c). Counts every storable change (set_put, set_put_p, set_defaults); the
   autosave timer restarts when it moves. Written by MAIN only. */
extern uint32_t g_set_chg;
#define SET_SAVE_DELAY_MS 2000u      /* autosave: this long after the last change (13.7)         */
#define SET_SNAP_VERSION  4u         /* snapshot format version (2: crc covers the header; 1 still read; 3 (R193, 4 Dec):
                                        same layout, SPEAKER LIMITER has six modes; older snapshots' 2 and 3 load as 4 and 5;
                                        4 (T15, 24 Dec): same layout, QUEUE FULL 2 is DROP OLD; an older snapshot's 2 (DROP ALL)
                                        loads as 1 with NOTE-OFF PROTECT 0) */
#define SET_SNAP_SECTORS  4u         /* = sectors of STOR_SETTINGS                               */
#define SET_SNAP_MAX      637u       /* entries: 16 + 637 * 6 = 3,838 < 0xF00 (the update loader's slot) */
enum { SET_LOAD_NONE = 0, SET_LOAD_OK, SET_LOAD_FALLBACK, SET_LOAD_NO_SNAPSHOT, SET_LOAD_FUTURE };
void    set_store_task(void);   /* ctx: MAIN. called by set_task() every pass: runs the autosave timer */
/* ctx: MAIN. 1 while a settings change is not yet confirmed written: dirty, or a queued write not yet
   read back (a failed write makes the settings dirty again). The final save (power.c) waits on it. */
int     set_save_pending(void);
/* ctx: MAIN. How set_init() ended: SET_LOAD_OK (newest sector), SET_LOAD_FALLBACK (the newest valid
   one, but another sector carried the magic and was rejected: corrupted), SET_LOAD_NO_SNAPSHOT or SET_LOAD_FUTURE (defaults; the caller
   shows the save-failed style notice). SET_LOAD_NONE before set_init(). */
int     set_load_status(void);     /* ctx: MAIN */
/* Entries of the loaded snapshot that were skipped (unknown ID) or clamped. */
uint16_t set_load_skipped(void);   /* ctx: MAIN */
/* ADDED. Installs the owning group's hook (replaces the default, which posts CTL_SETTING).
   NULL restores the default. Returns 0, or -1 for a group over 0x1F. */
int     set_group_hook(uint8_t group, set_apply_fn fn);       /* ctx: INIT */
/* ADDED, test and diagnostic access to the pending state. */
int     set_pending(uint16_t id, uint8_t part);               /* ctx: MAIN */
uint16_t set_pending_count(void);                             /* ctx: MAIN */
#endif
