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
/* set_wire.c - joins the settings to their owners (own code).
   MAIN side: group hooks for MIDI (full mode, wait limit, merge are MAIN/PUMP setters; the rest is posted)
   and keys (keys_setting_changed()), and GM MODE (hook_gm: mode, panic, FM setup re-post). AUDIO side: set_wire_ctl() for CTL_SETTING (voice cap, MIDI timing,
   steady delay, budget, parts, effects, speaker bass stages), set_wire_panic() for CTL_PANIC. Everything else in
   CTL_SETTING is ignored. */
#include "set_wire.h"
#include "../hal/hal.h"                           /* hal_ble_enable */
#include "../core/fmx_attrs.h"
#include "../core/fmx_lossy.h"                    /* PERF QUIET: g_fmx_quiet_units */
#include "../voice_pool/voice_pool.h"
#include "../gm/gm.h"
#include "../gm/gm_hooks.h"                       /* GM_ON(): gm_mode() as a weak reference (test_wire links no gm.c) */
#include "../governor/governor.h"
#include "../parts/parts.h"
#include "../parts/part_keys.h"
#include "../event_queue/event_queue.h"
#include "../midi_in/midi_in.h"
#include "../local_keys/local_keys.h"
#include "../eq/eq.h"
#include "../spk_corr/spk_corr.h"
#include "../audio_out/audio_out.h"
#include "../audio_out/aout_vceil.h"
#include "../fx/fx.h"
#include "../ui/ui.h"
#include "../telemetry/telemetry.h"

extern volatile uint32_t g_evq_panic_gen;         /* AUDIO writes, PUMP reads (midi_in.c) */
/* FM COMPATIBILITY (0x0E00, 4 Dec): the engine's flag word FM_COMPAT_* (fm_ctrl.h). A weak reference: the settings
   test builds link no engine. The table default (104) equals FM_COMPAT_DEFAULT, which fm_init() sets. */
FMX_RAMCODE void fm_set_compat(uint32_t flags) __attribute__((weak));   /* ctx: AUDIO */

static uint8_t  s_tmode;                          /* AUDIO only */
static uint32_t s_tdelay = 40u * EVQ_TICKS_PER_0_1MS;
static uint8_t  s_pmodel;                         /* R92: SET_MIDI_PROC_MODEL, AUDIO only */
static uint32_t s_ptime = 32u;                    /* R92: SET_MIDI_PROC_TIME (10 us units), AUDIO only */
static uint8_t  s_lim_user = 1u;                  /* R118: SET_AUDIO_LIMITER (saved), AUDIO only */
static uint8_t  s_lim_test = 1u;                  /* R112: SET_FX_FINAL_LIM (test override), AUDIO only */

/* R118, R192: VOLUME CEILING (0 OFF, 1 LIMIT, 2 SATURATE; old files' ON = 1 = LIMIT, OFF = 0, the same values).
   The master limiter runs only in LIMIT with the FINAL LIMITER test switch ON; that switch also stops the flat
   saturator (stage A), not the speaker stage (aout_vceil.c). */
static FMX_RAMCODE void wire_limiter(void)       /* ctx: AUDIO */
{
    fx_set_param((uint8_t)FX_LIMITER, 0u, (s_lim_user == 1u && s_lim_test) ? 0 : 1);   /* parameter 0 = bypass */
    aout_vceil_set(s_lim_user, s_lim_test);
}

/* BANK / PROGRAM rows (6.10): a change asks the part for that voice, as a bank select plus program change does.
   MAIN (voice_post) sends both rows in one command, value = (bank << 7) | program, so a row that changes while the
   command is on its way never makes a mixture (N29). The request is skipped when the part already has (or has
   already been asked for) that voice, unless VOICE_FORCE is set (a saved voice at start-up, a loaded state slot).
   s_done counts the commands taken; MAIN compares it with s_sent. */
#define VOICE_FORCE 0x40000000u
static volatile uint8_t s_done[PART_MAX];         /* AUDIO writes, MAIN reads */
static FMX_RAMCODE void wire_voice(uint8_t part, int32_t v)     /* ctx: AUDIO */
{
    uint32_t bank, prog, cb, cp, w;
    const part_t *p;
    if (part >= (uint8_t)PART_MAX) return;
    bank = ((uint32_t)v >> 7) & 0xFFu;
    prog = (uint32_t)v & 0x7Fu;
    if (bank > PART_BANK_MAX) bank = PART_BANK_MAX;
    w = g_part_prog_req[part];
    if (PART_REQ_GEN(w) != 0u) { cb = PART_REQ_BANK5(w); cp = PART_REQ_PROG(w); }
    else {
        p = part_mut(part);
        if (p == (const part_t *)0) return;
        cb = part_bank_from_midi(p->bank_msb, p->bank_lsb); cp = p->prog;   /* section 5 number; 255 = none */
    }
    if (((uint32_t)v & VOICE_FORCE) != 0u || cb != bank || cp != prog)
        part_program_direct(part, (int32_t)((bank << 7) | prog));
    s_done[part] = (uint8_t)(s_done[part] + 1u);  /* last: MAIN then reads the request word this command left */
}

/* LOCK row (idea 4, user "yes" 11-25): the part takes the lock bits (part_cc.c). A pan or bend-range lock that
   turns on also puts the part back to its PAN or BEND RANGE row, so the locked value is the panel's, not
   whatever the song sent last. In GM mode the part rows are not applied (gm_holds), so nothing is put back
   there: the lock keeps the GM part's current value. The lock row itself works in both modes. */
static FMX_RAMCODE void wire_lock(uint8_t part, int32_t v)     /* ctx: AUDIO */
{
    const part_t *p;
    uint8_t was, on;
    if (part >= (uint8_t)PART_MAX) return;
    p = part_mut(part);
    was = (p != (const part_t *)0) ? p->lock : 0u;
    part_set_param(part, (uint8_t)PART_P_LOCK, v);
    on = (uint8_t)((uint32_t)v & (uint32_t)~was);
    if ((on & (uint8_t)PART_LOCK_PAN) != 0u)
        part_set_param(part, (uint8_t)PART_P_PAN, (int32_t)g_set_part[part][SET_PART_PAN & 15u]);
    if ((on & (uint8_t)PART_LOCK_BEND) != 0u)
        part_set_param(part, (uint8_t)PART_P_BEND_RANGE, (int32_t)g_set_part[part][SET_PART_BEND_RANGE & 15u]);
}

/* EFFECT rows (11.4, H1 of review-pages-gm): id = SET_FX_ID(fx, param) = 0x0500 | fx << 4 | param.
   fx_set_param() clamps the value and ignores a parameter the effect does not have. The stored defaults
   equal fx.c's own start-up values (checked 11-24, test_app_smoke), so the start-up delivery changes nothing.
   The limiter (FX_LIMITER) is left out on purpose: its only parameter is the test-build bypass, no settings
   row exists for it, and the limiter ceiling is an open user question. */
static FMX_RAMCODE void wire_fx(uint16_t id, int32_t v)     /* ctx: AUDIO */
{
    uint8_t fx = (uint8_t)((id >> 4) & 0x7u), param = (uint8_t)(id & 0xFu);
    if (id == (uint16_t)SET_FX_FINAL_LIM) { s_lim_test = (uint8_t)(v != 0); wire_limiter(); return; }   /* R112 test override */
    if (id == (uint16_t)SET_FX_BYPASS) { fx_set_bypass((uint8_t)(v != 0)); return; }   /* R112 EFFECTS BYPASS */
    if (fx == (uint8_t)FX_LIMITER) return;
    fx_set_param(fx, param, v);
}

/* Step 5 (R201 choice 4, 6 Dec): the part rows are no longer held while GM MODE is on. A GM part is a part like any
   other; the BANK and PROGRAM rows reach it through wire_voice(), which sends a GM bank to gm_apply (no load). */
FMX_RAMCODE void set_wire_ctl(const ctl_cmd_t *c)     /* ctx: AUDIO */
{
    switch (c->id) {
    case SET_VOICE_CAP:           vpool_set_cap((vp_cnt_t)c->value); break;
    case SET_VOICE_GOV:           gov_set_enabled((uint8_t)c->value); break;
    case SET_VOICE_GOV_HIGH_PCT:  g_gov.high_pct = (uint8_t)c->value; break;
    case SET_VOICE_ON_TIME:       vpool_set_on_time((uint8_t)(c->value != 0)); break;
    case SET_VOICE_STEAL:         vpool_set_steal((uint8_t)(c->value != 0)); break;   /* R112 test switch */
    case SET_PART_SOLO:           mixer_set_solo((uint8_t)c->value); break;          /* R112 test switch, both modes */
    case SET_PART_COUNT: case SET_PART_DX7_MODE: case SET_PART_DX7_STRICT_OVF: case SET_PART_DX7_STRICT_CC:
    case SET_KEYS_PART: case SET_KEYS_PROTECT:
        part_set_global((uint16_t)c->id, c->value); break;   /* WP-07-3: R-07-c */
    case SET_PART_RX_CH: case SET_PART_TRANSPOSE:
    case SET_PART_LEVEL: case SET_PART_PAN: case SET_PART_REV_SEND: case SET_PART_DLY_SEND:
    case SET_PART_BEND_RANGE: case SET_PART_TUNE: case SET_PART_MONO: case SET_PART_GLIDE:
    case SET_PART_GLIDE_ON: case SET_PART_RX_PC:
        part_set_param(c->part, (uint8_t)(c->id & 0xFFu), c->value); break;
    case SET_PART_PROGRAM:       wire_voice(c->part, c->value); break;   /* both rows in one value (voice_post); the BANK id is never sent */
    case SET_PART_LOCK:          wire_lock(c->part, c->value); break;   /* idea 4 */
    case SET_PART_MVOL_GAIN:     aout_set_sysex_gain((uint16_t)c->value); break;   /* 6.6: the SysEx factor, run-time only */
    case SET_AUDIO_USB_MIX:       aout_set_usb_mix((uint8_t)c->value); break;       /* TEMPORARY trial row */
    case SET_AUDIO_USB_TAP:       aout_set_usb_tap((uint8_t)c->value); break;       /* B25: where the computer copy is taken */
    case SET_AUDIO_FM_GAIN:       aout_set_fm_gain(c->value); break;                /* R117: FM GAIN, whole dB */
    case SET_AUDIO_VOL_RANGE:     aout_set_knob_range((uint8_t)(c->value != 0)); break;   /* R176 VOLUME RANGE */
    case SET_AUDIO_LIMITER:       s_lim_user = (uint8_t)(c->value > 2 ? 1 : (c->value < 0 ? 0 : c->value)); wire_limiter(); break;   /* R192 VOLUME CEILING */
    case SET_AUDIO_CEIL_OFS:      aout_vceil_cfg(2u, c->value); break;              /* T11: CEILING OFFSET, index */
    case SET_AUDIO_VC_OFS:        aout_vceil_cfg(0u, c->value); break;              /* R190 DEVICE TEST: offset moves the boundary */
    case SET_AUDIO_VC_KNEE:       aout_vceil_cfg(1u, c->value); break;              /* R190 DEVICE TEST: SATURATION KNEE */
    case SET_AUDIO_PERF_QUIET:                                                      /* 4 Dec DEVICE TEST: PERF QUIET */
        g_fmx_quiet_units = (uint16_t)(c->value == 1 ? FMX_QUIET_DB_UNITS(72) : c->value == 2 ? FMX_QUIET_DB_UNITS(60)
                                                     : FMX_QUIET_UNITS);
        break;
    case SET_AUDIO_OP_LIMIT:                                                        /* 5 Dec DEVICE TEST: OPERATOR LIMIT */
        g_fmx_op_limit = (uint8_t)(c->value >= 1 && c->value <= 5 ? 6 - c->value : 0);   /* OFF|5 OPS|4 OPS|3 OPS|2 OPS|1 OP */
        break;
    case SET_FM_COMPAT:          if (fm_set_compat != 0) fm_set_compat((uint32_t)c->value & 0x7Fu); break;   /* 4 Dec: FM COMPATIBILITY */
    case 0x0A00:                 tele_ctl_setting((uint16_t)c->id, (uint32_t)c->value); break;   /* slow-synth test load (RC_TEST_LOAD) */
    /* GM rows (WP-10-8, 11-24): MAIN's hook_gm() posts SET_GM_MODE, then CTL_PANIC (1.10), and re-posts the FM
       part setup after leaving. gm_set_mode() and gm_setting() are RAM code. GM SYSEX SW is read by MAIN
       (gm_sysex), GM QUALITY has no user yet: neither reaches this handler. */
    case SET_GM_MODE:             gm_set_mode((uint8_t)(c->value != 0)); break;
    case SET_GM_REV_DEFAULT:      gm_setting((uint16_t)c->id, c->value); break;
    case SET_GM_BANK:             gm_setting((uint16_t)c->id, c->value); break;   /* hybrid step 7 */
    case SET_GM_DRUM_STEREO:      gm_setting((uint16_t)c->id, c->value); break;   /* hybrid step 7 (E2) */
    case SET_GM_AFTER_SONG:       gm_setting((uint16_t)c->id, c->value); break;   /* question 38 (12-11): KEEP / RESTORE / RESET */
    case SET_MIDI_TIMING:       s_tmode = (uint8_t)c->value; evq_set_timing(s_tmode, s_tdelay); break;
    case SET_MIDI_STEADY_DELAY:   s_tdelay = (uint32_t)c->value * EVQ_TICKS_PER_0_1MS; evq_set_timing(s_tmode, s_tdelay); break;
    case SET_MIDI_BUDGET_MAX_PCT: evq_set_budget_max_pct((uint8_t)c->value); break;
    case SET_MIDI_PROC_MODEL:     s_pmodel = (uint8_t)(c->value != 0);   /* R92 */
                                  evq_set_proc_time(s_pmodel ? s_ptime * EVQ_TICKS_PER_10US : 0u); break;
    case SET_MIDI_PROC_TIME:      s_ptime = (uint32_t)c->value;          /* R92 */
                                  evq_set_proc_time(s_pmodel ? s_ptime * EVQ_TICKS_PER_10US : 0u); break;
    case SET_MIDI_PROC_PROTECT:   evq_set_proc_protect((uint8_t)(c->value != 0)); break;   /* R110 */
    case SET_SPK_MODE: case SET_SPK_STRENGTH: case SET_SPK_OUTPUT:   /* PH names; speaker correction (section 12) */
    case SET_SPK_BASS_FILTER: case SET_SPK_BASS_FREQ: case SET_SPK_BASS_SLOPE: case SET_SPK_BASS_LIMIT:   /* 0x0704..0x0707: bass stages */
    case SET_SPK_CEILING:                                            /* 0x0708: speaker ceiling (R118) */
    case SET_SPK_TEST: case SET_SPK_GAIN_OFS:                        /* 0x0709/0x070A: build 32 DEVICE TEST rows */
    case SET_SPK_LIM_SPLIT: case SET_SPK_LIM_SLOPE: case SET_SPK_LIM_LOOK: case SET_SPK_LIM_ATTACK:   /* build 33 (R174) */
    case SET_SPK_LIM_CLIP: case SET_SPK_LIM_HOLD: case SET_SPK_LIM_RELEASE: case SET_SPK_LIM_BASS_OFS:
    case SET_SPK_TONE_FOLLOW:                                        /* R200 TONE FOLLOW TIME */
        spk_setting(c->id, c->value); break;
    default:
        if ((c->id & 0xFF80u) == 0x0500u) wire_fx(c->id, c->value);   /* every effect row 0x0500..0x057F (11.4) */
        break;
    }
}

FMX_RAMCODE void set_wire_panic(const ctl_cmd_t *c)   /* ctx: AUDIO */
{
    if (c->value == CTL_PANIC_WAITING) evq_stop_waiting();   /* only marks them; not when GM mode starts: 8.10 */
    vpool_all_off(0xFFu, VPOOL_OFF_SOUND);
    part_panic();                                     /* pedals up, mono key lists, held-back notes and the keys' notes (7.5) too */
    g_evq_panic_gen++;                               /* PUMP voids owed and held events (8.10) */
}

static int post_setting(uint16_t id, uint8_t part, int32_t v)   /* ctx: MAIN */
{
    ctl_cmd_t c;
    c.op = CTL_SETTING; c.part = part; c.id = id; c.value = v;
    return ctl_post(&c) == 0 ? 0 : 1;             /* 1 = full, try again */
}

/* N29: the voice of a part has two writers, MIDI (AUDIO's request word) and the BANK and PROGRAM rows (panel, bridge,
   saved state). s_voice is the voice both sides last agreed on, or the one the rows last asked for: rows that differ
   from it hold a change not sent yet; rows that equal it have nothing to ask for. */
static uint32_t s_voice[PART_MAX];                /* MAIN only: (bank << 7) | program */
static uint32_t s_word[PART_MAX];                 /* MAIN only: the request word last looked at */
static uint8_t  s_sent[PART_MAX];                 /* MAIN only: voice commands sent; equal to s_done = none on its way */
static uint8_t  s_seen[PART_MAX];                 /* MAIN only: s_done when the request word was last looked at */

static uint32_t voice_rows(uint8_t part)          /* ctx: MAIN */
{
    return ((uint32_t)g_set_part[part][SET_PART_BANK & 15u] << 7) | ((uint32_t)g_set_part[part][SET_PART_PROGRAM & 15u] & 0x7Fu);
}
static int voice_post(uint8_t part, uint32_t force)             /* ctx: MAIN. 0 = sent, 1 = full, try again */
{
    uint32_t v = voice_rows(part);
    if (post_setting((uint16_t)SET_PART_PROGRAM, part, (int32_t)(v | force)) != 0) return 1;
    s_sent[part]++;
    s_voice[part] = v;
    return 0;
}
static int hook_part(uint16_t id, uint8_t part, int32_t v)      /* ctx: MAIN */
{
    if (id != (uint16_t)SET_PART_BANK && id != (uint16_t)SET_PART_PROGRAM) return post_setting(id, part, v);
    if (part >= (uint8_t)PART_MAX || voice_rows(part) == s_voice[part]) return 0;
    return voice_post(part, 0u);
}
int set_wire_voice_ask(uint8_t part)                            /* ctx: MAIN */
{
    return part < (uint8_t)PART_MAX && voice_post(part, VOICE_FORCE) == 0 ? 0 : -1;
}
/* A computer's program command (RC_PART_PROGRAM): the rows and the command go out together, counted in s_sent like a
   change of the rows. So set_wire_voice_sync() never takes an older one of several quick commands for a program change
   by MIDI, which would be saved (N32 with N29). A MIDI program change the part already has is stored first. */
int set_wire_voice_put(uint8_t part, uint8_t bank, uint8_t prog, uint8_t src)     /* ctx: MAIN */
{
    uint32_t v;
    if (part >= (uint8_t)PART_MAX) return -1;
    set_wire_voice_sync(part);
    if (bank > (uint8_t)PART_BANK_MAX) bank = (uint8_t)PART_BANK_MAX;             /* SET_PART_BANK's limit */
    v = ((uint32_t)bank << 7) | ((uint32_t)prog & 0x7Fu);
    if (post_setting((uint16_t)SET_PART_PROGRAM, part, (int32_t)(v | VOICE_FORCE)) != 0) return -1;
    s_sent[part]++;
    s_voice[part] = v;
    g_set_src = src;
    set_note_program(part, (int32_t)bank, (int32_t)prog);
    g_set_src = SET_SRC_LOCAL;
    return 0;
}
/* A program change that came in by MIDI changes the part, not the rows: store it in the rows (shown and saved), without
   sending it back to the part. Sent back, it brought the older of two quick program changes back, and the two then
   alternated for ever. One atomic read of the request word: a Bank Select with no Program Change after it changes only
   the pending registers, not the voice. The whole word is compared: gm_exit_parts() keeps its generation. */
void set_wire_voice_sync(uint8_t part)                          /* ctx: MAIN */
{
    uint32_t w, b, v;
    int waiting, midi;
    if (part >= (uint8_t)PART_MAX || s_sent[part] != s_done[part]) return;   /* a change of the rows is on its way: look again after it */
    midi = s_seen[part] == s_sent[part];                        /* no command of the rows since the last look: a new request is not theirs */
    s_seen[part] = s_sent[part];
    w = g_part_prog_req[part];
    if (w == s_word[part]) return;
    if (PART_REQ_GEN(w) == PART_REQ_GEN(s_word[part])) midi = 0;
    s_word[part] = w;
    if (PART_REQ_GEN(w) == 0u) return;
    b = PART_REQ_BANK5(w);
    if (b > PART_BANK_MAX) b = PART_BANK_MAX;                   /* SET_PART_BANK's limit; 255 = no such bank */
    v = (b << 7) | PART_REQ_PROG(w);
    waiting = voice_rows(part) != s_voice[part];
    s_voice[part] = v;
    if (waiting) return;                                        /* a change of the rows is not sent yet: it stays, and goes out next */
    if (midi && voice_rows(part) == v) set_keep_voice(part);    /* MIDI chose the very voice a computer had set for now */
    (void)set_store_p((uint16_t)SET_PART_BANK, part, (int32_t)b);
    (void)set_store_p((uint16_t)SET_PART_PROGRAM, part, (int32_t)PART_REQ_PROG(w));
}
static void voice_init(void)                                    /* ctx: INIT, after the parts have their start voice */
{
    uint8_t i;
    for (i = 0u; i < (uint8_t)PART_MAX; i++) {
        const part_t *p = FMX_FAR(part_mut)(i);
        uint32_t b = p != (const part_t *)0 ? part_bank_from_midi(p->bank_msb, p->bank_lsb) : 0u;
        s_voice[i] = ((b > PART_BANK_MAX ? PART_BANK_MAX : b) << 7) | (p != (const part_t *)0 ? p->prog : 0u);
        s_word[i] = g_part_prog_req[i];
        s_sent[i] = 0u; s_done[i] = 0u; s_seen[i] = 0u;
    }
}

static int hook_midi(uint16_t id, uint8_t part, int32_t v)      /* ctx: MAIN */
{
    switch (id) {
    case SET_MIDI_FULL_MODE:     midi_in_set_full_mode((uint8_t)v); return 0;
    case SET_MIDI_WAIT_LIMIT_MS: midi_in_set_wait_limit_ms((uint16_t)v); return 0;
    case SET_MIDI_MERGE:         evq_set_merge_mode((uint8_t)v); return 0;
    case SET_MIDI_NOTEOFF_PROT:  midi_in_set_release_protect((uint8_t)(v != 0)); return 0;   /* R110; midi_in sets the queue's reserve from this and the full mode (N28) */
    case SET_MIDI_KEY_LIGHTS:    return 0;                     /* R206: key_lights.c reads it each pass; nothing for the audio */
    default:                     return post_setting(id, part, v);
    }
}
static int hook_spk(uint16_t id, uint8_t part, int32_t v)       /* ctx: MAIN */
{
    if (id >= (uint16_t)SET_SPK_MODE && id <= (uint16_t)SET_SPK_OUTPUT)   /* 0x0700..0x0702: exactly one CTL_SPK command (0x0703 removed, R200) */
        return spk_post_setting(id, v) == 0 ? 0 : 1;          /* 1 = full, try again */
    if (id == (uint16_t)SET_SPK_LIMITER) return 0;             /* reaches the audio as its two bits, rows 0x0707/0x0708 (settings.c) */
    return post_setting(id, part, v);                         /* 0x0704..0x0708: CTL_SETTING -> spk_setting() */
}
static int hook_keys(uint16_t id, uint8_t part, int32_t v)      /* ctx: MAIN */
{
    (void)part;
    /* R70: the range in force must be known before the octave is checked against it (a saved session delivers
       KEYS OCTAVE, 0x0301, before OCTAVE RANGE, 0x0309), so KEYS OCTAVE brings the stored range along first */
    if (id == (uint16_t)SET_KEYS_OCTAVE) (void)keys_setting_changed((uint16_t)SET_KEYS_OCT_RANGE, set_get(SET_KEYS_OCT_RANGE));
    /* a refused value (-1) is dropped; a full command queue is retried like the other hooks */
    if (keys_setting_changed(id, v) == KEYS_SET_FULL) return 1;   /* 1 = full, try again */
    if (id == (uint16_t)SET_KEYS_OCT_RANGE) {             /* R70: the stored octave follows into the new range */
        int32_t o = set_get(SET_KEYS_OCTAVE), r = v;
        if (set_is_temp(id, 0u)) g_set_src = SET_SRC_TEMP;   /* a temporary range moves the octave only temporarily (O-15-3) */
        if (o > r) (void)set_put(SET_KEYS_OCTAVE, r);
        else if (o < -r) (void)set_put(SET_KEYS_OCTAVE, -r);
        g_set_src = SET_SRC_LOCAL;
    }
    return 0;
}

/* DIAGNOSTICS rows SLOW PERCENT / SLOW SECONDS (16.8 aid 2): the audio side needs both in one value,
   pct | (blocks << 8), which tele_load_pack() builds (seconds to audio blocks, 60 s limit above 90 %).
   A percent of 0 stops the test load; a change of the seconds alone does nothing while the percent is 0. */
static int hook_diag(uint16_t id, uint8_t part, int32_t v)      /* ctx: MAIN */
{
    uint32_t pct, secs;
    if (id != (uint16_t)SET_DIAG_SLOW_PCT && id != (uint16_t)SET_DIAG_SLOW_SECS)
        return post_setting(id, part, v);
    pct = (uint32_t)set_get(SET_DIAG_SLOW_PCT);
    secs = (uint32_t)set_get(SET_DIAG_SLOW_SECS);
    if (id == (uint16_t)SET_DIAG_SLOW_SECS && pct == 0u) return 0;
    return post_setting((uint16_t)SET_DIAG_SLOW_PCT, part, (int32_t)tele_load_pack((uint8_t)pct, (uint16_t)secs));
}

/* GM rows (WP-10-8, 10.2.1, 1.10). GM MODE: post the GM reverb default (so the defaults applied on entry use the
   saved value, which otherwise arrives after the mode: rows go in ascending id order), then SET_GM_MODE, then
   CTL_PANIC, all three or none. Turning it on again while on is the GM reset. Off: only when GM mode is on or
   was asked for (at start-up a stored 0 posts nothing, so no panic); after the off, the FM part setup is
   re-posted from the settings table (gm_restore_fm_setup), which lands after the mode change (FIFO).
   GM SYSEX SW is read by gm_sysex() on MAIN and GM QUALITY has no user: nothing to post. */
static uint8_t s_gm_asked;                       /* MAIN only: the last GM MODE value this hook posted */
static int hook_gm(uint16_t id, uint8_t part, int32_t v)        /* ctx: MAIN */
{
    ctl_cmd_t c;
    uint8_t on = (uint8_t)(v == 1), live, req;
    if (id == (uint16_t)SET_GM_SYSEX_SWITCH || id == (uint16_t)SET_GM_QUALITY) return 0;
    if (id != (uint16_t)SET_GM_MODE) return post_setting(id, part, v);
    req = g_set_gm_req;
    if (v == 2) { g_set_gm_req = 0u; return 0; }  /* step 5: MIXED is only shown, never asked for */
    live = (uint8_t)(gm_state != 0 && FMX_FAR(gm_state)() != 0u);   /* R4 single-byte reads; ON or MIXED, also GM entered by SysEx or program change */
    /* Off acts only when this hook turned GM on, or when GM is live and the off was asked for now (set_put). A stored
       0 delivered again (start-up, settings load) while channels are GM through their own BANK rows, SysEx or a
       program change leaves them alone: since step 5 the parts, not this row, say which channels are GM, and an off
       here took every channel out of GM at each start-up (simfix 12-06, golden sim/s15_gm1_song). */
    if (on == 0u && s_gm_asked == 0u && (live == 0u || req == 0u)) { g_set_gm_req = 0u; return 0; }
    if (ctl_room() < 3u) return 1;                /* 1 = full, try again */
    c.op = CTL_SETTING; c.part = CTL_PART_NONE;
    c.id = (uint16_t)SET_GM_REV_DEFAULT; c.value = set_get(SET_GM_REV_DEFAULT);
    (void)ctl_post(&c);
    c.id = (uint16_t)SET_GM_MODE; c.value = (int32_t)on;
    (void)ctl_post(&c);
    c.op = CTL_PANIC; c.id = 0u; c.value = 0;
    (void)ctl_post(&c);
    s_gm_asked = on;
    g_set_gm_req = 0u;
    if (on == 0u) gm_restore_fm_setup();
    return 0;
}

static int hook_ui(uint16_t id, uint8_t part, int32_t v)        /* ctx: MAIN */
{
    (void)part;
    if (id == (uint16_t)SET_UI_ACCEL) ui_input_set_accel((uint8_t)v);   /* KNOB ACCEL: 0 switches acceleration off everywhere */
    return 0;                                     /* the other UI settings have no run-time owner yet */
}

static int hook_auth(uint16_t id, uint8_t part, int32_t v)      /* ctx: MAIN */
{
    (void)part;
    if (id == (uint16_t)SET_AUTH_BLUETOOTH) (void)hal_ble_enable(v != 0);   /* R212: advertising on / off; HAL_E_ABSENT without Bluetooth code is harmless */
    return 0;                                     /* REMOTE and ASK FIRST are read by auth_remote.c */
}

void set_wire_init(void)                            /* ctx: INIT */
{
    (void)set_group_hook(SET_G_AUTH, hook_auth);
    (void)ctlq_set_handler((uint8_t)CTL_SETTING, set_wire_ctl);
    (void)ctlq_set_handler((uint8_t)CTL_PANIC, set_wire_panic);
    voice_init();
    (void)set_group_hook(SET_G_PART, hook_part);
    (void)set_group_hook(SET_G_MIDI, hook_midi);
    (void)set_group_hook(SET_G_KEYS, hook_keys);
    (void)set_group_hook(SET_G_SPK, hook_spk);
    (void)set_group_hook(SET_G_UI, hook_ui);
    (void)set_group_hook(SET_G_GM, hook_gm);
    s_gm_asked = 0u;
    g_set_gm_req = 0u;
    (void)set_group_hook(SET_G_DIAG, hook_diag);
    (void)set_group_hook(SET_G_EQ, eq_settings_hook);          /* six CTL_EQ_BAND commands per band (12.3.3) */
    (void)ctlq_set_handler((uint8_t)CTL_EQ_BAND, eq_ctl_apply);
}
