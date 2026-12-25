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
/* part_cc.c - WP-06-3: the controller table of 6.4 (every controller except 64 and 120, 123-127,
 * which stay in part_event.c), channel pressure, pitch bend, RPN 0-2, CC121, and the run-time
 * params 0x80 (reset controllers), 0x81 (all notes off) and 0x85 (mute). Runs in AUDIO.
 *
 * Calls made from here, and only these: part_ctrl_push() (part_ctrl.c), mixer_set_gain/pan/send,
 * vpool_sustain, vpool_all_off, part_set_transpose (which releases held notes first, 6.3),
 * tele_count. No aout_ function is referenced (6.5 point 1). */
#include "parts.h"
#include "part_keys.h"
#include "../mixer/mixer.h"
#include "../voice_pool/voice_pool.h"
#include "../telemetry/telemetry.h"

/* the square-law gain of 6.5 lives in part_gain.c (WP-06-4) */
#define gain_apply(p, idx) part_gain_apply((p), (idx))

static FMX_RAMCODE int32_t clamp_i(int32_t v, int32_t lo, int32_t hi)    /* ctx: AUDIO */
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

/* CC121 (6.4 column 3). Volume, pan, bank, program, sends, bend range, tuning and glide time stay. */
static FMX_RAMCODE void reset_ctrl(part_t *p, uint8_t idx)    /* ctx: AUDIO */
{
    p->mod = 0u; p->breath = 127u; p->foot = 127u; p->at = 0u;
    p->porta_on = 0u;
    p->expr = 127u;
    p->pedal = 0u;
    p->rpn_msb = 0x7Fu; p->rpn_lsb = 0x7Fu;
    p->bend = 8192u;
    vpool_sustain(idx, 0u);
    gain_apply(p, idx);
    part_ctrl_push(p);
}

static FMX_RAMCODE void data_entry(part_t *p, uint8_t idx, uint8_t val)    /* ctx: AUDIO */
{
    if (p->rpn_msb != 0u) return;              /* 0x7F (none, also set by NRPN select) or another bank */
    switch (p->rpn_lsb) {
    case 0u:
        p->bend_range = (val > 24u) ? 24u : val;
        part_ctrl_push(p);
        break;
    case 1u:
        p->tune_cents = (int8_t)(((int32_t)val - 64) * 100 / 64);
        part_ctrl_push(p);
        break;
    case 2u: {
        int32_t t = (int32_t)val - 64;
        part_set_transpose(idx, (t < -24) ? -24 : (t > 24) ? 24 : t);
        break;
    }
    default:
        break;
    }
}

/* the Effects page's OFF, SONG ASKS (R249): bit set while the song's own send is above 0 */
static FMX_RAMCODE void snd_asked(part_t *p, uint8_t bit, uint8_t val)    /* ctx: AUDIO */
{
    p->snd_ask = (uint8_t)(val != 0u ? (p->snd_ask | bit) : (p->snd_ask & (uint8_t)~bit));
}

/* Bn, every controller outside 64, 120 and 123-127. */
FMX_RAMCODE void part_cc(part_t *p, uint8_t idx, uint8_t cc, uint8_t val)    /* ctx: AUDIO */
{
    switch (cc) {
    case 0u:  p->bank_msb = val; break;
    case 32u: p->bank_lsb = val; break;
    case 1u:  p->mod = val;    part_ctrl_push(p); break;
    case 2u:  p->breath = val; part_ctrl_push(p); break;
    case 4u:  p->foot = val;   part_ctrl_push(p); break;
    case 5u:  p->glide = (uint8_t)(((uint32_t)val * 100u) >> 7); break;   /* used by mono mode (6.8) */
    case 65u: p->porta_on = (uint8_t)(val >= 64u); break;
    case 7u:  p->vol = val;  gain_apply(p, idx); break;
    case 11u: p->expr = val; gain_apply(p, idx); break;
    case 10u: p->pan = val;  mixer_set_pan(idx, val); break;
    case 91u: p->send_rev = val; mixer_set_send(idx, (uint8_t)MIX_SEND_REV, val); snd_asked(p, PART_ASK_REV, val); break;
    case 94u: p->send_dly = val; mixer_set_send(idx, (uint8_t)MIX_SEND_DLY, val); snd_asked(p, PART_ASK_DLY, val); break;
    case 100u: p->rpn_lsb = val; break;
    case 101u: p->rpn_msb = val; break;
    case 98u: case 99u:                        /* NRPN select: a following data entry changes nothing */
        p->rpn_msb = 0x7Fu; p->rpn_lsb = 0x7Fu;
        break;
    case 6u:  data_entry(p, idx, val); break;
    case 38u: break;                           /* data entry LSB: ignored */
    case 121u: reset_ctrl(p, idx); p->snd_ask = 0u; break;   /* the sends stay; a song that starts with this has not asked yet */
    case 122u: break;                          /* local control: ignored on purpose (6.4) */
    default:                                   /* 66, 67, 93 and all others */
        tele_count(TELE_PART_CC_IGNORED, 1u);
        break;
    }
}

/* Dn: channel pressure. */
FMX_RAMCODE void part_pressure(part_t *p, uint8_t val)    /* ctx: AUDIO */
{
    p->at = val;
    part_ctrl_push(p);
}

/* En: pitch bend. DX7 level 2 (WP-06-8): the first data byte is discarded, bend = data2 << 7. */
FMX_RAMCODE void part_bend(part_t *p, uint8_t lsb, uint8_t msb)    /* ctx: AUDIO */
{
    if (p->flags & PART_F_COARSE) lsb = 0u;
    p->bend = ((uint32_t)msb << 7) | (uint32_t)lsb;
    part_ctrl_push(p);
}

/* Run-time params 0x80, 0x81, 0x85 of part_set_param (6.2). Returns 1 if handled. */
FMX_RAMCODE int part_cc_param(uint8_t idx, uint8_t param, int32_t value)    /* ctx: AUDIO */
{
    part_t *p = part_mut(idx);
    if (p == (part_t *)0) return 0;
    switch (param) {
    case PART_P_RESET_CTRL:                    /* panel action: vol = 100, then the CC121 column (6.5) */
        p->vol = 100u;
        reset_ctrl(p, idx);
        return 1;
    case PART_P_ALL_NOTES_OFF:
        vpool_all_off(idx, VPOOL_OFF_NOTES);
        p->mono_n = 0u;
        if (idx == keys_part) pk_clear();       /* the panel's own action: local notes too (7.5) */
        return 1;
    case PART_P_MUTE:
        if (value != 0) {
            if (!(p->flags & PART_F_MUTE)) {
                p->flags |= PART_F_MUTE;
                vpool_all_off(idx, VPOOL_OFF_NOTES);   /* released as by 0x81 */
                p->mono_n = 0u;
                if (idx == keys_part) pk_clear();
            }
        } else {
            p->flags = (uint8_t)(p->flags & ~PART_F_MUTE);
        }
        return 1;
    /* Saved per-part settings (6.10, ids 0x0213-0x021D), delivered by set_wire.c. Same fields as the
     * controllers, so the last writer wins; MIDI never writes a saved setting back (6.10). */
    case PART_P_LEVEL:
        p->level = (uint8_t)clamp_i(value, 0, 127);
        gain_apply(p, idx);
        return 1;
    case PART_P_PAN:
        p->pan = (uint8_t)clamp_i(value, 0, 127);
        mixer_set_pan(idx, p->pan);
        return 1;
    case PART_P_REV_SEND:
        p->send_rev = (uint8_t)clamp_i(value, 0, 127);
        mixer_set_send(idx, (uint8_t)MIX_SEND_REV, p->send_rev);
        snd_asked(p, PART_ASK_REV, 0u);        /* the user's own amount */
        return 1;
    case PART_P_DLY_SEND:
        p->send_dly = (uint8_t)clamp_i(value, 0, 127);
        mixer_set_send(idx, (uint8_t)MIX_SEND_DLY, p->send_dly);
        snd_asked(p, PART_ASK_DLY, 0u);
        return 1;
    case PART_P_BEND_RANGE:
        p->bend_range = (uint8_t)clamp_i(value, 0, 24);
        part_ctrl_push(p);
        return 1;
    case PART_P_TUNE:
        p->tune_cents = (int8_t)clamp_i(value, -100, 100);
        part_ctrl_push(p);
        return 1;
    case PART_P_MONO:
        if (((p->flags & PART_F_MONO) != 0u) != (value != 0)) {   /* a change releases held notes first (6.3) */
            vpool_all_off(idx, VPOOL_OFF_NOTES);
            p->mono_n = 0u;
            if (value != 0) p->flags |= PART_F_MONO;
            else p->flags = (uint8_t)(p->flags & ~PART_F_MONO);
        }
        return 1;
    case PART_P_GLIDE:
        p->glide = (uint8_t)clamp_i(value, 0, 99);
        return 1;
    case PART_P_GLIDE_ON:
        p->porta_on = (uint8_t)(value != 0);
        return 1;
    case PART_P_RX_PC:
        if (value != 0) p->flags |= PART_F_RX_PC;
        else p->flags = (uint8_t)(p->flags & ~PART_F_RX_PC);
        return 1;
    case PART_P_LOCK: {                        /* idea 4: lock bits. Turning the volume lock on puts the song's */
        uint8_t v = (uint8_t)((uint32_t)value & (uint32_t)PART_LOCK_ALL);   /* volume back to 100 (the start */
        uint8_t on = (uint8_t)(v & (uint8_t)~p->lock);                      /* value), so LEVEL alone sets it */
        p->lock = v;
        if ((on & (uint8_t)PART_LOCK_VOLUME) != 0u) { p->vol = 100u; gain_apply(p, idx); }
        return 1;
    }
    default:
        return 0;
    }
}
