/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_env.c - the hybrid voice's operator envelopes (engine plan Part D step 3; see hyb_env.h).
 * Own code, written from the laws below. Not yet called by the firmware (step 5's voice will).
 *
 * OPL ADSR law (YM3812 / YMF262 datasheet values and the chip's structure, [MEMORY, to check]
 * where marked; the plan's delegated choice is "datasheet laws, not a chip-exact emulation"):
 *   - attenuation in steps of 1/32 halving (the chip's 0.1875 dB EG step) = 32 of our units;
 *     the full range 96 dB = 512 steps = 16,384 units = HYB_ENV_SILENT;
 *   - effective rate = 4 x R + offset, at most 63, and 0 when R = 0 (that stage never moves);
 *     offset = key-scale number with KSR on, key-scale number / 4 with KSR off; key-scale
 *     number = 2 x block + one F-number bit (bit 8 with the note-select bit NTS = 1, which
 *     DMX sets [MEMORY, to check]; bit 9 with NTS = 0): HYB_OPL_NTS below;
 *   - decay and release: linear in dB, as the chip (Nuked-OPL3, MEASURED against it for every
 *     effective rate 4..63 and KSR case, 2 Dec 2026, handover/opl-guitar-1201.md "Tenth
 *     helper"): +1 step of 0.1875 dB every 2^(13 - R) x 4 / (4 + k) chip samples at 49,716 Hz
 *     (R >= 13: 2^(R - 13) x (4 + k) / 4 steps per chip sample; rates 60..63 all 4), so
 *     0 -> 96 dB in 42,182.6 ms at effective rate 4, each rate step of 4 halving the time.
 *     (The datasheet's 39,280.64 ms, used here until then, ran 7.4 % fast at every rate.)
 *     Decay stops at the sustain level exactly as the chip's (MEASURED, every SL). The chip
 *     silences an operator at 94.5 dB (504 steps); here at 96 dB: inaudible either way;
 *   - attack: exponential in dB (fast at first), as the chip's attack. The chip (Nuked-OPL3,
 *     MEASURED against it 2 Dec 2026, handover/opl-guitar-1201.md "Sixth helper") lowers the
 *     level by ceil((level + 1) / 8) steps of 0.1875 dB per envelope step, one step every
 *     2^(13 - R) x 4 / (4 + k) chip samples at effective rate 4R + k (R < 12): 35 steps from
 *     96 dB to 0. Here per quantum level -= (level + 160) x m / 65536 (160 = 5 of those
 *     steps: the rounding up, which makes the last 1.5 dB linear), m = 65536 x (1 - (7/8)^s),
 *     s = the chip's steps per quantum. Within one step of the chip at every level; total
 *     time within 1.3 % of the datasheet's 2,826.24 ms at rate 4. (The earlier fit to that
 *     total time alone ran 36 % fast through the audible part.) Rates 60..63 instant;
 *   - sustain level SL x 3 dB (SL 15 = 93 dB); sustained operator (EG type 1): holds at SL
 *     until key-off; percussive (EG type 0): goes on at the release rate after SL;
 *   - total level TL x 0.75 dB; key-scale level: the chip's table of F-number top 4 bits
 *     (0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64) x 4 steps minus
 *     (8 - block) x 32 steps, not below 0, shifted right by (8, 1, 2, 0) for the field
 *     values 0..3 (off, 3, 1.5, 6 dB per octave) [MEMORY, to check; it gives the datasheet's
 *     0 .. 42 dB per F-number at block 7 and 6 dB per octave].
 *
 * Sonivox law (EAS_FM_FORMAT.md section 3, read from eas_fmsynth.c FM_StartVoice,
 * FM_UpdateEG, FM_CalcEGRate, FM_ReleaseVoice): one envelope frame = 128 samples at
 * 22,050 Hz = 4 of our quanta (HYB_SON_FRAME_QUANTA; the frame length is [MEM/EST] there).
 *   - attack: linear gain 0..32767, + fmAttackTable[a] per frame; a = 15 starts at full;
 *   - decay, release: gain x fmRateTable[i] / 32768 per frame, i = clamp(table[d or r] x 128
 *     + (note - 64) x fmScaleTable[rate nibble], 0, 32767) >> 8; decay stops at the sustain
 *     gain (sustain & 0xFC) x 128: sustaining regions hold it there, one-shot regions go on
 *     at the release rate from where they are; key-off is ignored by one-shot regions;
 *   - static level: velocity term fmControlTable[vel] x (sensitivity x 16) / 128 (linear
 *     velocity flag: (vel - 127) x 32 instead), minus (note - 36) x fmScaleTable[level nibble],
 *     clipped to -32768..0; log units of 1/1024 doubling, the same as ours.
 * This port runs Sonivox's integer gain exactly (the product (gain x rate) >> 15 is
 * FMUL_15x15 [MEM]; its truncation makes very slow decays fall by 1 per frame at low gains,
 * as in Sonivox) and turns the gain into attenuation with fm_log2 once per frame. The output
 * between frame ends is interpolated linearly in attenuation over the 4 quanta (Sonivox ramps
 * its linear gain over the frame). */
#include "hyb_env.h"
#include "../fm_engine/fm_math.h"

#define HYB_OPL_NTS          1            /* see the law above [MEMORY, to check] */
#define HYB_SON_FRAME_QUANTA 4            /* not a free parameter: the code uses q & 3 */
#define OPL_FULL ((int32_t)HYB_ENV_SILENT << 16)
#define SON_FULL ((int32_t)HYB_ENV_SILENT << 5)
#define LOG2_32768_Q24 (-9 * (1 << 24))   /* fm_log2 reads its argument as Q24: log2(32768 / 2^24) */

/* ---- OPL tables (values computed from the laws above; tests/unit/hyb_engine recomputes them) ---- */

/* F-number top 4 bits -> key-scale level base, in 0.75 dB units [MEMORY, to check]. */
static FMX_RAMDATA const uint8_t opl_ksl_rom[16] = {
    0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64
};
/* Right shift of the key-scale level for the field values 0..3 (8 = off). */
static FMX_RAMDATA const uint8_t opl_ksl_shift[4] = { 8, 1, 2, 0 };

/* F-numbers of MIDI notes 19..30 at block 0 (440 x 2^((n - 69) / 12) x 2^20 / 49,716, rounded). */
static FMX_RAMDATA const uint32_t opl_fnum[12] = {
    517, 547, 580, 615, 651, 690, 731, 774, 820, 869, 921, 975
};

/* Decay/release step per quantum (units << 16) at effective rates 4..7: one chip step (32 units
   << 16 = 2^21) x the chip's steps per quantum at rate 4 + k = 2^21 x (64 x 49,716 / 44,100) x
   (4 + k) / 4 x 2^-12, rounded. Rate 4R + k = this << (R - 1); rates 60..63 = [0] << 14. */
static FMX_RAMDATA const int32_t opl_dec_base[4] = { 36941, 46176, 55411, 64647 };

/* Attack factor m per effective rate 4R + k: round(65536 x (1 - (7/8)^s)), capped at 65,535;
   s = the chip's envelope steps per quantum = (64 x 49,716 / 44,100) x (4 + k) / 4 x 2^(R - 13). */
static FMX_RAMDATA const int32_t opl_att_m[64] = {
    0, 0, 0, 0, 154, 192, 231, 269, 308, 384, 461, 537, 614, 766, 918, 1070,
    1222, 1524, 1824, 2123, 2421, 3012, 3597, 4177, 4752, 5885, 6997, 8088, 9159, 11241, 13247, 15178,
    17038, 20554, 23816, 26841, 29646, 34662, 38977, 42688, 45881, 50991, 54772, 57571, 59641, 62308, 63768, 64568,
    65006, 65377, 65488, 65522, 65532, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535
};

/* ---- Sonivox tables: the law's numbers from eas_fmtables.c (Apache-2.0, Sonic Network /
   The Android Open Source Project; third_party/sonivox_fm). 32-bit or 8-bit storage only
   (16-bit arrays are not allowed in audio files, check_rules R7b). ---- */

static FMX_RAMDATA const uint8_t son_scale[16] = {          /* fmScaleTable */
    0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 96, 128, 160, 192, 255
};
static FMX_RAMDATA const uint8_t son_decay[16] = {          /* fmDecayTable */
    4, 7, 10, 15, 20, 25, 30, 35, 40, 50, 60, 70, 80, 90, 100, 127
};
static FMX_RAMDATA const uint8_t son_release[16] = {        /* fmReleaseTable */
    10, 15, 20, 25, 30, 35, 40, 45, 50, 60, 70, 80, 90, 100, 113, 127
};
static FMX_RAMDATA const int32_t son_attack[15] = {         /* fmAttackTable */
    27, 54, 109, 327, 655, 1310, 2730, 4095, 4681, 5461, 6553, 8191, 10922, 16383, 32767
};
/* fmRateTable, two entries per word (entry 2j in the low half, 2j + 1 in the high half). */
static FMX_RAMDATA const uint32_t son_rate2[64] = {
    0x7FFC7FFFu, 0x7FEB7FF6u, 0x7FC87FDBu, 0x7F937FB0u, 0x7F4E7F73u, 0x7EF77F24u,
    0x7E8E7EC5u, 0x7E157E54u, 0x7D8C7DD3u, 0x7CF17D41u, 0x7C477C9Eu, 0x7B8C7BECu,
    0x7AC27B29u, 0x79E87A57u, 0x79007976u, 0x78087886u, 0x77027787u, 0x75EF767Au,
    0x74CE7560u, 0x739F7438u, 0x72657303u, 0x711E71C3u, 0x6FCB7076u, 0x6E6D6F1Du,
    0x6D056DBAu, 0x6B926C4Du, 0x6A166AD5u, 0x68916954u, 0x670367CBu, 0x656D6639u,
    0x63D064A0u, 0x622C62FFu, 0x60826158u, 0x5ED25FAAu, 0x5D1C5DF8u, 0x5B625C40u,
    0x59A45A84u, 0x57E358C4u, 0x561E5701u, 0x5457553Bu, 0x528F5373u, 0x50C451AAu,
    0x4EF94FDFu, 0x4D2E4E13u, 0x4B624C48u, 0x49984A7Du, 0x47CE48B2u, 0x460646E9u,
    0x443F4522u, 0x427C435Du, 0x40BB419Bu, 0x3EFD3FDBu, 0x3D433E1Fu, 0x3B8D3C67u,
    0x39DB3AB3u, 0x382E3904u, 0x36853759u, 0x34E235B3u, 0x33453413u, 0x31AD3278u,
    0x301C30E4u, 0x2E912F55u, 0x2D0C2DCDu, 0x00002C4Cu
};

/* ---- helpers ---- */

FMX_RAMCODE static inline int32_t clamp_out(int32_t a)
{
    if (a < 0) return 0;
    return a > HYB_ENV_SILENT ? HYB_ENV_SILENT : a;
}

FMX_RAMCODE static inline uint32_t opl_rate(uint32_t r4, uint32_t rof)
{
    if (r4 == 0u) return 0u;
    uint32_t r = (r4 << 2) + rof;
    return r > 63u ? 63u : r;
}

FMX_RAMCODE static inline int32_t opl_dec_inc(uint32_t r)
{
    if (r < 4u) return 0;
    if (r >= 60u) return opl_dec_base[0] << 14;
    return opl_dec_base[r & 3u] << ((r >> 2) - 1u);
}

/* Linear Sonivox gain 0..32767 -> attenuation (0 -> silent). */
FMX_RAMCODE static inline int32_t son_att(int32_t g)
{
    if (g <= 0) return HYB_ENV_SILENT;
    int32_t a = (LOG2_32768_Q24 - fm_log2((uint32_t)g)) >> 14;
    return a > HYB_ENV_SILENT ? HYB_ENV_SILENT : a;
}

/* FM_CalcEGRate: the per-frame multiplier (/ 32768). */
FMX_RAMCODE static inline int32_t son_rate(uint32_t note, uint32_t lograte, uint32_t scale)
{
    int32_t t = (int32_t)(lograte << 7) + ((int32_t)note - 64) * (int32_t)scale;
    if (t < 0) t = 0;
    if (t > 32767) t = 32767;
    uint32_t i = (uint32_t)t >> 8;
    return (int32_t)((son_rate2[i >> 1] >> ((i & 1u) << 4)) & 0xFFFFu);
}

/* fmControlTable[vel] = round(2048 x log2(vel / 127)); -32768 at 0. */
FMX_RAMCODE static inline int32_t son_ctl(uint32_t vel)
{
    if (vel == 0u) return -32768;
    return -(((fm_log2(127u) - fm_log2(vel)) + (1 << 12)) >> 13);
}

/* ---- OPL ---- */

FMX_RAMCODE uint32_t hyb_opl_key(uint32_t note) /* ctx: ANY */
{
    if (note >= 19u) {
        uint32_t b = (note - 19u) / 12u;              /* constant divisor */
        if (b > 7u) return (7u << 10) | 1023u;
        return (b << 10) | opl_fnum[note - 19u - 12u * b];
    }
    uint32_t d = note < 7u ? 2u : 1u;                  /* block 0, below its own range */
    return opl_fnum[note + 12u * d - 19u] >> d;
}

FMX_RAMCODE void hyb_env_start_opl(hyb_env_t *e, const uint8_t *op, uint32_t key) /* ctx: AUDIO */
{
    uint32_t block = (key >> 10) & 7u, fnum = key & 1023u;
    uint32_t ksn = (block << 1) | ((fnum >> (HYB_OPL_NTS ? 8 : 9)) & 1u);
    uint32_t rof = (op[HYB_OP_FLAGS] & HYB_OPF_KSR) ? ksn : ksn >> 2;
    uint32_t ad = op[HYB_OP_AD], sl = op[HYB_OP_SUS] & 15u;
    e->rate_a = opl_att_m[opl_rate(ad >> 4, rof)];
    e->rate_d = opl_dec_inc(opl_rate(ad & 15u, rof));
    e->rate_r = opl_dec_inc(opl_rate((uint32_t)op[HYB_OP_RV] >> 4, rof));
    e->sus = (int32_t)((sl == 15u ? 31u : sl) * 512u) << 16;
    int32_t ksl = (int32_t)opl_ksl_rom[fnum >> 6] * 4 - (8 - (int32_t)block) * 32;
    if (ksl < 0) ksl = 0;
    ksl >>= opl_ksl_shift[(op[HYB_OP_KS] >> 6) & 3u];
    e->base = (int32_t)(op[HYB_OP_LEVEL] & 63u) * 128 + ksl * 32;
    e->lvl = OPL_FULL;
    e->prev = e->cur = 0;
    e->kind = HYB_ENV_OPL;
    e->stage = HYB_EG_ATTACK;
    e->hold = (uint8_t)(op[HYB_OP_FLAGS] & HYB_OPF_SUSTAINED);
    e->q = 0;
}

FMX_RAMCODE static inline int32_t opl_step(hyb_env_t *e)
{
    switch (e->stage) {
    case HYB_EG_ATTACK:
        if (e->rate_a) {
            e->lvl -= ((e->lvl >> 16) + 160) * e->rate_a;    /* 160: see the law above */
            if (e->lvl <= 0) { e->lvl = 0; e->stage = HYB_EG_DECAY; }
        }
        break;
    case HYB_EG_DECAY:
        e->lvl += e->rate_d;
        if (e->lvl >= e->sus) {
            e->lvl = e->sus;
            e->stage = e->hold ? HYB_EG_SUSTAIN : HYB_EG_RELEASE;
        }
        break;
    case HYB_EG_RELEASE:
        e->lvl += e->rate_r;
        if (e->lvl >= OPL_FULL) { e->lvl = OPL_FULL; e->stage = HYB_EG_OFF; }
        break;
    default:                                            /* sustain, off: no change */
        break;
    }
    return clamp_out((e->lvl >> 16) + e->base);
}

/* ---- Sonivox ---- */

FMX_RAMCODE void hyb_env_start_son(hyb_env_t *e, const uint8_t *op, uint32_t note,
                                   uint32_t vel, uint32_t one_shot) /* ctx: AUDIO */
{
    uint32_t ad = op[HYB_OP_AD], rv = op[HYB_OP_RV], ks = op[HYB_OP_KS];
    uint32_t rs = son_scale[ks >> 4];
    e->rate_d = son_rate(note, son_decay[ad & 15u], rs);
    e->rate_r = son_rate(note, son_release[rv >> 4], rs);
    e->sus = (int32_t)(((uint32_t)op[HYB_OP_SUS] & 0xFCu) << 7);
    int32_t t = (op[HYB_OP_FLAGS] & HYB_OPF_LINVEL) ? ((int32_t)vel - 127) * 32 : son_ctl(vel); /* * 32, not << 5: vel - 127 is negative */
    t = (t * (int32_t)((rv & 15u) << 4)) >> 7;
    t -= ((int32_t)note - 36) * (int32_t)son_scale[ks & 15u];
    if (t > 0) t = 0;
    if (t < -32768) t = -32768;
    e->base = -t;
    e->kind = HYB_ENV_SONIVOX;
    e->hold = (uint8_t)(one_shot ? 0u : 1u);
    e->q = 0;
    if ((ad >> 4) == 15u) {                             /* zero attack: full, decaying */
        e->rate_a = 0;
        e->lvl = 0x7FFF;
        e->stage = HYB_EG_DECAY;
        e->cur = clamp_out(e->base);
    } else {
        e->rate_a = son_attack[ad >> 4];
        e->lvl = 0;
        e->stage = HYB_EG_ATTACK;
        e->cur = HYB_ENV_SILENT;
    }
    e->prev = e->cur;
}

/* One Sonivox frame (FM_UpdateEG); returns the attenuation at the frame's end, without base. */
FMX_RAMCODE static inline int32_t son_frame(hyb_env_t *e)
{
    switch (e->stage) {
    case HYB_EG_ATTACK:
        e->lvl += e->rate_a;
        if (e->lvl >= 0x7FFF) { e->lvl = 0x7FFF; e->stage = HYB_EG_DECAY; }
        break;
    case HYB_EG_DECAY:
        e->lvl = (e->lvl * e->rate_d) >> 15;            /* < 2^30: 32-bit product */
        if (e->lvl <= e->sus) {
            if (e->hold) { e->lvl = e->sus; e->stage = HYB_EG_SUSTAIN; }
            else e->stage = HYB_EG_RELEASE;             /* one-shot: on from where it is */
        }
        break;
    case HYB_EG_SUSTAIN:
        e->lvl = e->sus;
        break;
    case HYB_EG_RELEASE:
        e->lvl = (e->lvl * e->rate_r) >> 15;
        if (e->lvl == 0) e->stage = HYB_EG_OFF;
        break;
    default:
        e->lvl = 0;
        break;
    }
    return son_att(e->lvl);
}

FMX_RAMCODE static inline int32_t son_step(hyb_env_t *e)
{
    if (e->q == 0u) {
        e->prev = e->cur;
        e->cur = clamp_out(son_frame(e) + e->base);
    }
    int32_t k = (int32_t)e->q + 1;                      /* 1..4 quanta into the frame */
    e->q = (uint8_t)(k & (HYB_SON_FRAME_QUANTA - 1));
    return e->prev + (((e->cur - e->prev) * k) >> 2);
}

/* ---- common ---- */

FMX_RAMCODE int32_t hyb_env_step(hyb_env_t *e) /* ctx: AUDIO */
{
    return e->kind == HYB_ENV_SONIVOX ? son_step(e) : opl_step(e);
}

FMX_RAMCODE void hyb_env_keyup(hyb_env_t *e) /* ctx: AUDIO */
{
    if (e->stage >= HYB_EG_RELEASE) return;
    if (e->kind == HYB_ENV_SONIVOX && !e->hold) return; /* one-shot ignores key-off */
    e->stage = HYB_EG_RELEASE;
}
