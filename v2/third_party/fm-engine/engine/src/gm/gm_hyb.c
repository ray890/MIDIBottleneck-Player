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
/* gm_hyb.c - hybrid engine step 7 (handover/hyb7.md): the three native General MIDI banks, DMXOPL, Sonivox and
 * a private sound set (its handover note), as hybrid patch records for the parts and for GM mode. Own code.
 *
 * Banks 2 (DMXOPL), 3 (Sonivox, native) and 4 (the private set) are section 5 bank numbers like 0 (factory) and 1 (the Sonivox bank
 * converted to DX7 voices): a part chooses one with its BANK row, a direct program request or MIDI bank select
 * (MSB 3, LSB = the bank number). Nothing is loaded: the part keeps the bank number here and the voice pool's
 * note-on asks gm_hyb_rec() for the record of the part's program (or, on the GM drum part, of the note).
 * GM mode plays the bank chosen by gm_hyb_set_gm_bank() (0 = the converted bank, the default).
 * The records' source is flash (plain const, hyb/hyb_banks.c). The audio path never reads flash (the RAM-code
 * rule; decided by delegation 2026-11-25): gm_hyb_init() copies the three banks and their offset tables into RAM
 * (.bss, 30,400 bytes) once at start-up, in flash context, and every RAM function below reads only that copy.
 * Before the copy (or if it is never made) no part plays a native bank: gm_hyb_rec() returns NULL.
 * Every function except gm_hyb_init is RAM code (the pool and the parts call them from RAM code; gm_hooks.h
 * declares them weak). */
#include "gm_hooks.h"
#include "hyb/hyb_banks.h"
#include "../parts/parts.h"
#ifdef FMX_PORTABLE
#define FMX_APOGEE_BANK 0               /* the PC engine package has no Apogee bank (its player brings its own) */
#else
#define FMX_APOGEE_BANK 1
#include "hyb/hyb_banks_apogee.h"
#endif

static uint8_t s_part_bank[PART_MAX];   /* GM_BANK_DMXOPL, _SONIVOX, _PRIVATE, _APOGEE, or 0 = the part plays its DX7 patch */
static uint8_t s_gm_bank;               /* the bank GM mode plays: 0 = the converted bank (default), or 2 / 3 / 4 / 6 */
static uint8_t s_drum_mono;             /* 1 = stereo Sonivox drums turned off (0, the zero start, = on: the default) */

/* the RAM copy (gm_hyb_init): 8,720 + 9,800 bytes of records; the offset tables widened to 32 bits (rule R7
 * point 3: no 16-bit arrays in audio files), 2 x (128 + 47) x 4 = 1,400 bytes. 19,920 bytes for these two; with
 * the private set below, 30,400 bytes in all. */
static uint8_t  s_dmx_data[HYB_DMX_BYTES];
static uint8_t  s_son_data[HYB_SON_BYTES];
static uint32_t s_dmx_prog[128], s_son_prog[128];
static uint32_t s_dmx_drum[HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1], s_son_drum[HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1];
/* the private set (bank 4, 2026-11-25): 9,780 bytes of records + (128 + 47) x 4 = 700 bytes of tables = 10,480 bytes */
static uint8_t  s_fat_data[HYB_FAT_BYTES];
static uint32_t s_fat_prog[128], s_fat_drum[HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1];
#if FMX_APOGEE_BANK
/* the Apogee set (bank 6, T5 of 12-24): 6,264 bytes of records + 700 bytes of tables = 6,964 bytes */
static uint8_t  s_apg_data[HYB_APG_BYTES];
static uint32_t s_apg_prog[128], s_apg_drum[HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1];
#endif
static uint8_t  s_ready;                /* 1 once the copy is complete */

/* Flash code (ctx: INIT), called once by fmx_app_init before the audio starts: copies the banks into RAM with
 * plain loops. Returns the number of RAM bytes the copy uses. It also puts the per-part banks, GM SOUNDS and the
 * drum stereo switch back to their zero-start values (11 Dec, handover/reset-1211.md): the FM-1 calls it once from
 * zeroed memory, so nothing changes there; the PC package calls it again on fmsynth_reset and shutdown + init, where
 * a part left on a native bank by the previous run (GM SOUNDS in GM mode) kept playing that bank. */
uint32_t gm_hyb_init(void)    /* ctx: INIT */
{
    uint32_t i;
    s_ready = 0u;
    for (i = 0u; i < (uint32_t)PART_MAX; i++) s_part_bank[i] = 0u;
    s_gm_bank = 0u;
    s_drum_mono = 0u;
    for (i = 0u; i < (uint32_t)HYB_DMX_BYTES; i++) s_dmx_data[i] = g_hyb_dmx_data[i];
    for (i = 0u; i < (uint32_t)HYB_SON_BYTES; i++) s_son_data[i] = g_hyb_son_data[i];
    for (i = 0u; i < (uint32_t)HYB_FAT_BYTES; i++) s_fat_data[i] = g_hyb_fat_data[i];
    for (i = 0u; i < 128u; i++) {
        s_dmx_prog[i] = g_hyb_dmx_prog[i]; s_son_prog[i] = g_hyb_son_prog[i]; s_fat_prog[i] = g_hyb_fat_prog[i];
    }
    for (i = 0u; i < (uint32_t)(HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1); i++) {
        s_dmx_drum[i] = g_hyb_dmx_drum[i];
        s_son_drum[i] = g_hyb_son_drum[i];
        s_fat_drum[i] = g_hyb_fat_drum[i];
    }
#if FMX_APOGEE_BANK
    for (i = 0u; i < (uint32_t)HYB_APG_BYTES; i++) s_apg_data[i] = g_hyb_apg_data[i];
    for (i = 0u; i < 128u; i++) s_apg_prog[i] = g_hyb_apg_prog[i];
    for (i = 0u; i < (uint32_t)(HYB_DRUM_NOTE_HI - HYB_DRUM_NOTE_LO + 1); i++) s_apg_drum[i] = g_hyb_apg_drum[i];
#endif
    s_ready = 1u;
    return (uint32_t)(
#if FMX_APOGEE_BANK
                      sizeof s_apg_data + sizeof s_apg_prog + sizeof s_apg_drum +
#endif
                      sizeof s_dmx_data + sizeof s_son_data + sizeof s_dmx_prog + sizeof s_son_prog
                      + sizeof s_dmx_drum + sizeof s_son_drum + sizeof s_fat_data + sizeof s_fat_prog
                      + sizeof s_fat_drum);
}

FMX_RAMCODE uint8_t gm_hyb_bank_ok(uint32_t bank)    /* ctx: ANY (pure) */
{
    return (uint8_t)(bank == (uint32_t)GM_BANK_DMXOPL || bank == (uint32_t)GM_BANK_SONIVOX
                     || bank == (uint32_t)GM_BANK_PRIVATE || (FMX_APOGEE_BANK && bank == (uint32_t)GM_BANK_APOGEE));
}

/* the record (in the RAM copy) of program i (drum = 0) or drum note i (drum = 1) of a native bank; NULL if it
 * has none or the copy is not made */
FMX_RAMCODE const uint8_t *gm_hyb_bank_rec(uint8_t bank, uint8_t drum, uint8_t i)    /* ctx: AUDIO */
{
    const uint8_t *data;
    const uint32_t *tab;
    uint32_t off;
    if (s_ready == 0u) return (const uint8_t *)0;
    if (drum != 0u) {
        if (i < (uint8_t)HYB_DRUM_NOTE_LO || i > (uint8_t)HYB_DRUM_NOTE_HI) return (const uint8_t *)0;
        i = (uint8_t)(i - (uint8_t)HYB_DRUM_NOTE_LO);
    } else {
        i = (uint8_t)(i & 0x7Fu);
    }
    if (bank == (uint8_t)GM_BANK_DMXOPL) { data = s_dmx_data; tab = drum ? s_dmx_drum : s_dmx_prog; }
    else if (bank == (uint8_t)GM_BANK_SONIVOX) { data = s_son_data; tab = drum ? s_son_drum : s_son_prog; }
    else if (bank == (uint8_t)GM_BANK_PRIVATE) { data = s_fat_data; tab = drum ? s_fat_drum : s_fat_prog; }
#if FMX_APOGEE_BANK
    else if (bank == (uint8_t)GM_BANK_APOGEE) {
        data = s_apg_data; tab = drum ? s_apg_drum : s_apg_prog;
        if (tab[i] == (uint32_t)HYB_REC_NONE) { data = s_dmx_data; tab = drum ? s_dmx_drum : s_dmx_prog; }   /* drum 35 is missing in the original: DMXOPL's, as MIDI Player does */
    }
#endif
    else return (const uint8_t *)0;
    off = tab[i];
    if (off == (uint32_t)HYB_REC_NONE) return (const uint8_t *)0;
    return data + off;
}

FMX_RAMCODE const uint8_t *gm_hyb_rec(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    const part_t *p;
    uint8_t bank;
    if (part >= (uint8_t)PART_MAX) return (const uint8_t *)0;
    bank = s_part_bank[part];                  /* per part (plan #8): GM SOUNDS moves the parts' banks, it is not read per note */
    if (bank == 0u) return (const uint8_t *)0;
    if (GM_DRUM(part)) return gm_hyb_bank_rec(bank, 1u, note);   /* idea B4: any drum part */
    p = part_get(part);
    return gm_hyb_bank_rec(bank, 0u, p->prog);
}

/* 1 = the part plays a native bank now (outside GM: its BANK; in GM mode: GM SOUNDS), so its DX7 edit buffer is
 * not its sound. ctx: ANY (R4 single-byte reads); the editor (preset_edit.c) refuses edits and stores then. */
FMX_RAMCODE uint8_t gm_hyb_part_native(uint8_t part)    /* ctx: ANY */
{
    if (part >= (uint8_t)PART_MAX) return 0u;
    if (s_part_bank[part] != 0u) return 1u;
    /* review F2, U2 = (a): a part on any GM set (bank 1 too, or a 2..4 fall-back) plays the GM patch, never its edit buffer */
    return (uint8_t)(!GM_PART_EDITABLE && part_get(part)->gm_set != 0u);
}

FMX_RAMCODE uint8_t gm_hyb_part_bank(uint8_t part, uint32_t bank)    /* ctx: AUDIO */
{
    uint8_t hb = gm_hyb_bank_ok(bank) ? (uint8_t)bank : 0u;
    if (part < (uint8_t)PART_MAX) s_part_bank[part] = hb;
    return (uint8_t)(hb != 0u);
}

FMX_RAMCODE void gm_hyb_set_gm_bank(int32_t value)    /* ctx: AUDIO */
{
    s_gm_bank = (value == 1) ? (uint8_t)GM_BANK_DMXOPL : (value == 2) ? (uint8_t)GM_BANK_SONIVOX
              : (value == 3) ? (uint8_t)GM_BANK_PRIVATE : (FMX_APOGEE_BANK && value == 4) ? (uint8_t)GM_BANK_APOGEE : 0u;
}

FMX_RAMCODE uint8_t gm_hyb_gm_bank(void)    /* ctx: ANY. R4 single-byte read */
{
    return s_gm_bank;
}

/* Stereo Sonivox drums (decision E2, with a setting to turn them off; SET_GM_DRUM_STEREO, default on). */
FMX_RAMCODE void gm_hyb_set_drum_stereo(int32_t on)    /* ctx: AUDIO */
{
    s_drum_mono = (on == 0) ? 1u : 0u;
}

/* Queue 5 (project decision of 12-11): 1 = the part's drum note plays a DMXOPL record, so it ends at its
 * note-off as in Doom (gm.c gm_drum_hit, gm_drum_off). Sonivox, the private set and DX7 drums keep their fixed lengths.
 * The Apogee set likewise: its original player keys every channel off at the note-off (third_party/apogee-ref,
 * AL_NoteOff), and MIDI Player's Apogee drums do the same. */
FMX_RAMCODE uint8_t gm_hyb_drum_keyoff(uint8_t part, uint8_t note)    /* ctx: AUDIO */
{
    uint8_t b = part < (uint8_t)PART_MAX ? s_part_bank[part] : 0u;
    if ((b != (uint8_t)GM_BANK_DMXOPL && !(FMX_APOGEE_BANK && b == (uint8_t)GM_BANK_APOGEE)) || !GM_DRUM(part)) return 0u;
    return (uint8_t)(gm_hyb_bank_rec(b, 1u, note) != (const uint8_t *)0);
}

FMX_RAMCODE uint8_t gm_hyb_drum_pan(uint8_t part)    /* ctx: AUDIO */
{
    return (uint8_t)(part < (uint8_t)PART_MAX && s_drum_mono == 0u && s_part_bank[part] == (uint8_t)GM_BANK_SONIVOX && GM_DRUM(part));
}
