/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_voice.c - one hybrid voice (engine plan Part D step 5; laws in hyb_voice.h).
 * Not yet called by the firmware (step 6 wires it into the voice pool). */
#include "hyb_voice.h"
#include "../fm_engine/fm_math.h"
#include "../core/qmath.h"

#define NOTE_LF0     50857777          /* log pitch of MIDI note 0 (the DX7 voice's base) */
#define CENT_LF      13981             /* 2^24 / 1200 */
#define FINE_LF      43691             /* 2^24 / (12 x 32): DMX fine-tune step, 1/32 semitone */
#define OPL_AM_INC   23062315u         /* 3.70 Hz: 2^32 x 64 / 44,100 x f, per quantum [MEMORY] */
#define OPL_VIB_INC  37834662u         /* 6.07 Hz [MEMORY] */

#include "../core/fmx_opsteps.h"     /* OPERATOR LIMIT and simpler notes under load */

/* OPL frequency multiplier field -> multiplier x 2 [MEMORY, to check]. */
static FMX_RAMDATA const uint8_t opl_mulh[16] = {
    1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30
};
/* fmScaleTable (eas_fmtables.c, Apache-2.0; the same numbers as hyb_env.c's son_scale). */
static FMX_RAMDATA const uint8_t son_scale_v[16] = {
    0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 96, 128, 160, 192, 255
};

typedef struct { int32_t out[HYB_QUANTUM_MAX], scratch[HYB_KERNEL_SCRATCH_WORDS]; } hyb_work_t;
static hyb_work_t g_hyb_work[2];      /* plain .bss, one per core (as fm_voice.c's g_fm_work) */

/* ---- helpers ---- */

FMX_RAMCODE static inline int32_t note_lf(int32_t note)    /* note 0..127 */
{
    return NOTE_LF0 + (note << 24) / 12;                      /* constant divisor */
}

/* 2,048 x log2(127 / x), rounded: Sonivox's -fmControlTable[x] law (hyb_env.c son_ctl). */
FMX_RAMCODE static inline int32_t ctl_att(uint32_t x)
{
    if (x == 0u) x = 1u;
    return ((fm_log2(127u) - fm_log2(x)) + (1 << 12)) >> 13;
}

/* The DMX (Doom) carrier level for velocity 1..127 at channel volume 100, in OPL level steps (0.75 dB, 0 = loudest,
   63 = quietest): 63 - (1679 v - 6 v^2 - 1408) / 2048, rounded down. Our own quadratic, fitted to the reference
   behaviour (tools/dmx_carv_check.py measures it: within 1 step at every velocity, exact at 100); no table. */
FMX_RAMCODE static inline int32_t dmx_carv(uint32_t vel)     /* vel 1..127 */
{
    return 63 - (int32_t)((vel * (1679u - 6u * vel) - 1408u) >> 11);
}

/* Triangle of a 16-bit phase t: -32768 at 0, 0 at 0x4000, 32767 at 0x8000. */
FMX_RAMCODE static inline int32_t tri16(uint32_t t)
{
    t &= 0xFFFFu;
    return t < 0x8000u ? (int32_t)(t << 1) - 0x8000 : 0x17FFF - (int32_t)(t << 1);
}

FMX_RAMCODE static inline int32_t clamp_att(int32_t a)
{
    if (a < 0) return 0;
    return a > HYB_ENV_MAX ? HYB_ENV_MAX : a;
}

FMX_RAMCODE static inline int32_t s16_at(const uint8_t *b)
{
    return (int32_t)(int16_t)(uint16_t)((uint32_t)b[0] | ((uint32_t)b[1] << 8));
}

/* OP2 note of voice 1 (second = 0) or voice 2 (Chocolate Doom FrequencyForVoice [MEMORY]). */
FMX_RAMCODE static inline int32_t op2_note(const uint8_t *rec, uint32_t second, uint32_t note)
{
    int32_t n;
    if (rec[HYB_H_FLAGS] & HYB_HF_FIXED) n = rec[HYB_H_FIXED];
    else n = (int32_t)note + s16_at(rec + (second ? HYB_H_OFF_B : HYB_H_OFF_A));
    while (n < 0) n += 12;
    while (n > 95) n -= 12;
    return n;
}

/* OPL key (block / F-number, as hyb_opl_key) of DMX note nn shifted by f fine steps of 1/32 semitone (voice 2's
   detune, -64..63). The chip derives key-scale level and key-scale rate from the channel's own F-number, which DMX
   computes with the detune included, so voice 2's KSL / KSR follow the detuned pitch (p030 fine 6: 1.9 semitones
   lower). Own law: linear between the neighbouring semitones' F-numbers (under 0.05 % from the exponential). */
FMX_RAMCODE static inline uint32_t opl_key_fine(int32_t nn, int32_t f)
{
    int32_t x = nn * 32 + f;
    if (x < 0) x = 0;
    uint32_t w = (uint32_t)x >> 5, r = (uint32_t)x & 31u;
    uint32_t k0 = hyb_opl_key(w);
    if (r == 0u) return k0;
    uint32_t k1 = hyb_opl_key(w + 1u), b0 = k0 >> 10, f0 = k0 & 1023u, f1 = k1 & 1023u;
    if ((k1 >> 10) > b0) f1 <<= 1;                      /* the next semitone starts a new block */
    uint32_t fn = f0 + (((f1 - f0) * r) >> 5);
    if (fn > 1023u) {
        if (b0 >= 7u) return (7u << 10) | 1023u;
        b0++; fn >>= 1;
    }
    return (b0 << 10) | fn;
}

/* DMX's own tuning (R208, 6 Dec 2026: the user, "Try your own formula"; switch HYB_DMX_TUNING, hyb_voice.h).
   DMX gives the chip an integer F-number per 1/32 semitone, rounded DOWN from the exact one, in a block whose
   F-numbers run 513..1023 (below index 284, block 0 with 307..511). So every DMX pitch sits 0..3.4 cents flat
   (up to 5.6 in block 0) by an amount that changes from step to step; two detuned voices of one note therefore
   beat at DMX's rate, not at the nominal one. Our own law from that description (no table): with fi = DMX's
   frequency index (64 + 32 x note + fine), F = 513.006 x 2^(s / 384), s = fi - 284 taken modulo 384 from index
   284 up, and the correction is log2(floor(F) / F) + log2(0.9999845). The 513.006 (= 2^(LF284 / 2^24)) is the exact F-number at
   index 284 (49,716 Hz chip, A = 440 Hz) times 0.9999845: tools/dmx_tune_check.py measures it against the
   reference driver (the F-number matches at 667 of its 668 steps; this code's pitch within 0.03 cents of it).
   The one other step, the reference's odd last step of each octave (index 667, about 270 cents flat, reached
   only through fine tune or pitch bend), is NOT copied. Returns the
   correction in log-pitch units (2^24 per octave), 0 or negative. */
#define DMX_LF284    151042447         /* log2(513.0137822 x 0.9999845), Q24 */
FMX_RAMCODE int32_t hyb_dmx_tune_lf(int32_t fi) /* ctx: ANY */
{
    if (fi < 0) fi = 0;
    int32_t s = fi - 284;
    if (s >= 0) s %= 384;                                 /* constant divisor */
    uint32_t fq = fm_exp2_fixed(DMX_LF284 + (s * 131072) / 3, 8);   /* F x 256; 131,072 / 3 = 2^24 / 384 */
    uint32_t ff = fq & ~255u;                             /* the F-number DMX sends: rounded down */
    if (ff == 0u) return 0;
    return fm_log2(ff) - fm_log2(fq) - 375;               /* 375 = -log2(0.9999845) x 2^24: the base's own trim */
}

/* Sonivox feedback on an operator with output attenuation a: Sonivox takes feedback before
   the output gain, the kernel after it, so the multiplier is raised by 2^(a / 1024). */
FMX_RAMCODE static inline void son_fb(hyb_op_t *p, uint32_t m, int32_t a)
{
    if (p->wave == HYB_WAVE_NOISE) {               /* noise: the value is the low-pass k [ESTIMATE] */
        p->fb_mul = (uint8_t)m;
        p->fb_cfg = 0;
        return;
    }
    if (m == 0u) { p->fb_mul = 0; p->fb_cfg = HYB_FB_ONE | 7u; return; }
    int32_t sh = 7 - (a >> 10);
    uint32_t f = (m * fm_exp2_fixed((a & 1023) << 14, 16)) >> 16;   /* m x [1, 2) */
    if (f > 255u) { f >>= 1; sh--; }
    if (sh < 0) { f = 255u; sh = 0; }               /* beyond the kernel's range: saturate */
    p->fb_mul = (uint8_t)f;
    p->fb_cfg = (uint8_t)(HYB_FB_ONE | (uint32_t)sh);
}

/* OPL feedback field fb (1..7, the two-sample form) on an operator whose kernel gain holds x units (1,024 =
   6.02 dB) more attenuation than the chip's operator would have: the kernel takes feedback after the gain (as the
   chip does), so a static offset that the chip does not have would change the feedback depth. The multiplier is
   raised by 2^(x / 1024) to keep the chip's depth: gain 2^(fb - 4 + x / 1024) = f / 2^sh, f in [128, 256).
   x = 0 gives exactly HYB_FB_OPL_MUL / HYB_FB_OPL_CFG's result (128 h >> (sh) equals h << or >> the same). */
FMX_RAMCODE static inline void opl_fb_comp(hyb_op_t *p, uint32_t fb, int32_t x)
{
    int32_t a = x + 1024 * ((int32_t)fb - 4) + 8 * 1024;          /* biased: >= 0 below */
    if (a < 0) a = 0;                                             /* shift at most 15 */
    int32_t sh = 15 - (a >> 10);
    uint32_t f = (a & 1023) ? (128u * fm_exp2_fixed((a & 1023) << 14, 16)) >> 16 : 128u;
    if (f > 255u) f = 255u;
    if (sh < 0) { f = 255u; sh = 0; }               /* beyond the kernel's range: saturate */
    p->fb_mul = (uint8_t)f;
    p->fb_cfg = (uint8_t)sh;
}

/* ---- the chip-wide OPL LFOs ---- */

FMX_RAMCODE void hyb_lfo_init(hyb_lfo_t *l) /* ctx: AUDIO */
{
    l->am_phase = 0;
    l->vib_phase = 0x40000000u;                     /* vibrato starts at 0 */
    l->am = 0;
    l->vib = 0;
    l->am_deep = 0;
    l->vib_deep = 0;
}

FMX_RAMCODE void hyb_lfo_tick(hyb_lfo_t *l) /* ctx: AUDIO */
{
    l->am_phase += OPL_AM_INC;
    l->vib_phase += OPL_VIB_INC;
    l->am = ((tri16(l->am_phase >> 16) + 0x8000) * HYB_OPL_AM_DEPTH) >> 16;  /* 0..depth */
    l->vib = (tri16(l->vib_phase >> 16) * 3058) >> 10;          /* 3058 = 97,867 / 32 */
    /* the chip's deep settings (a bank's HYB_HF_DEEPTREM / HYB_HF_DEEPVIB), from the same phases */
    l->am_deep = ((tri16(l->am_phase >> 16) + 0x8000) * HYB_OPL_AM_DEEP) >> 16;
    l->vib_deep = (tri16(l->vib_phase >> 16) * 6116) >> 10;     /* 6116 = 2 x 3058: 14 cents */
}

/* ---- the voice ---- */

FMX_RAMCODE uint8_t hyb_voice_start(hyb_voice_t *v, const uint8_t *rec, uint8_t note,
                                    uint8_t vel) /* ctx: AUDIO */
{
    uint32_t src = rec[HYB_H_SOURCE], fl = rec[HYB_H_FLAGS];
    uint32_t nops = rec[HYB_H_NOPS], conn = rec[HYB_H_CONN];
    if (src > HYB_SRC_SONIVOX || nops == 0u || nops > HYB_KERNEL_OPS || conn >= HYB_CONN_COUNT)
        return 0;
    if (note > 127u) note = 127u;
    if (vel == 0u) vel = 1u;
    if (vel > 127u) vel = 127u;
    uint32_t car = hyb_conn[conn].carriers & ((1u << nops) - 1u);
    uint32_t vbits = 0, abits = 0;
    int32_t velatt = ctl_att(vel);
    for (uint32_t n = 0; n < nops; n++) {
        const uint8_t *o = rec + HYB_REC_HDR + HYB_REC_OP * n;
        hyb_op_t *p = &v->op[n];
        uint32_t b0 = o[0], bit = 1u << n;
        p->phase = 0;
        p->freq = 0;
        p->gain1 = HYB_ENV_MAX;
        p->gain2 = HYB_ENV_MAX;                     /* the first quantum ramps from silence */
        p->wave = (uint8_t)((b0 & HYB_OP0_NOISE) ? HYB_WAVE_NOISE : (b0 & 7u));
        /* fb[0] is the noise seed for a noise operator, but the feedback history for any
           other: a seed left there would kick the first feedback samples (overflow). */
        p->fb[0] = (p->wave == HYB_WAVE_NOISE) ? (int32_t)(0x9E3779B9u * (n + 1u)) : 0;
        p->fb[1] = 0;
        p->fb_mul = 0;
        p->fb_cfg = 0;
        if (src == HYB_SRC_OP2) {
            uint32_t second = n >= 2u;
            int32_t nn = op2_note(rec, second, note);           /* DMX's folds work on DMX's note */
            if (fl & HYB_HF_DMXPITCH) nn += 12;                  /* DMX note n = MIDI-standard n + 12 */
            int32_t fine = (second && (fl & HYB_HF_DOUBLE)) ? (((int32_t)rec[HYB_H_FINE] >> 1) - 64) : 0;
            hyb_env_start_opl(&v->env[n], o, opl_key_fine(nn, fine));
            v->lf[n] = note_lf(nn) + fine * FINE_LF;
#if HYB_DMX_TUNING
            if (fl & HYB_HF_DMXPITCH)                            /* DMX's own tuning, at the unbent pitch */
                v->lf[n] += hyb_dmx_tune_lf(32 * nn - 320 + fine);   /* fi = 64 + 32 x (nn - 12) + fine */
#endif
            v->mulh[n] = opl_mulh[o[HYB_OP_MULT] & 15u];
            v->att[n] = (car & bit) ? velatt : 0;
            /* DMX's volume law for an additive voice's first operator (GENMIDI.op2 banks, marked by the DMX pitch
               flag; behaviour as in Chocolate Doom i_oplmusic.c SetVoiceVolume, 1 Dec 2026): its level is the larger
               of its own level and the carrier's level carv, not their sum; level 63 stays at 63 (never raised).
               carv comes from dmx_carv (our own formula); the carrier itself keeps our velocity law (velatt), so
               the first operator sits 128 x max(own - carv, 0) units below the carrier. The envelope's base
               already holds the own level, so it is taken off here (the sum may be negative; clamped later). */
            if ((fl & HYB_HF_DMXPITCH) && !(n & 1u) && (car & bit)) {
                int32_t own = (int32_t)(o[HYB_OP_LEVEL] & 63u), carv = dmx_carv(vel);
                v->att[n] = own == 63 ? 0 : velatt + 128 * ((own > carv ? own - carv : 0) - own);
            }
            p->mod_shift = 0;
            if (b0 & HYB_OP0_VIB) vbits |= bit;
            if (b0 & HYB_OP0_AM) abits |= bit;
        } else {
            hyb_env_start_son(&v->env[n], o, note, vel, fl & HYB_HF_ONESHOT);
            int32_t base = (o[HYB_OP_FLAGS] & HYB_OPF_MONOTONE) ? note_lf(60) : note_lf((int32_t)note);
            v->lf[n] = base + s16_at(o + 2) * CENT_LF;
            v->mulh[n] = 2;
            v->att[n] = hyb_son_out_att(o[HYB_OP_LEVEL]);
            p->mod_shift = 2;
            if (!(o[HYB_OP_FLAGS] & HYB_OPF_NOVIB)) vbits |= bit;
        }
    }
    /* feedback: operator 1 takes fb_a, operator 3 fb_b */
    for (uint32_t k = 0; k < 2u; k++) {
        uint32_t n = k << 1;
        if (n >= nops) break;
        uint32_t fb = rec[HYB_H_FB_A + k];
        hyb_op_t *p = &v->op[n];
        if (src == HYB_SRC_OP2) {
            fb &= 7u;
            if (p->wave != HYB_WAVE_NOISE) {
                p->fb_mul = (uint8_t)HYB_FB_OPL_MUL(fb);
                p->fb_cfg = (uint8_t)HYB_FB_OPL_CFG(fb);
                /* an additive DMX pair's first operator (a carrier with feedback): its gain holds our velocity law
                   and the level trim, the chip's only max(own, carv) (DMX law above; level 63 stays 63). The
                   difference x is taken out of the feedback depth, so its feedback-made harmonics follow the
                   chip's at every velocity (ninth helper, 2 Dec 2026: Kalimba 12th partial -41.8 -> ref -35.2 dB). */
                if (fb != 0u && (fl & HYB_HF_DMXPITCH) && ((car >> n) & 1u)) {
                    int32_t own = (int32_t)(rec[HYB_REC_HDR + HYB_REC_OP * n + HYB_OP_LEVEL] & 63u);
                    int32_t carv = dmx_carv(vel), chip = (own == 63 || own > carv) ? own : carv;
                    opl_fb_comp(p, fb, 128 * (own - chip) + v->att[n] + ((int32_t)rec[HYB_H_TRIM] << 5));
                }
            }
        } else {
            son_fb(p, son_scale_v[fb & 15u], v->att[n]);
        }
    }
    /* level trim (header byte 15, hybrid step 7): carriers attenuated by 32 units (0.188 dB) per step; after the
       feedback set-up so a Sonivox carrier's feedback keeps its own level. 0 in every record before step 7. */
    {
        int32_t trim = (int32_t)rec[HYB_H_TRIM] << 5;
        for (uint32_t n = 0; n < nops; n++)
            if ((car >> n) & 1u) v->att[n] += trim;
    }
    const uint32_t had = nops, lim = fmx_ops_limit(nops);
    uint32_t kept = nops;
    if (lim != 0u) {                                /* OPERATOR LIMIT (fmx_lossy.h, fixed 17 Dec) and simpler notes under load (fmx_opsteps.h): carriers first, then their modulators */
        /* The kernel takes operators 1..nops by position (an operator past nops is absent), so a dropped operator
           cannot simply be left out when a kept one sits above it. Instead: a dropped operator below the last kept one
           gets the full attenuation (HYB_ENV_MAX, so clamp_att keeps its gain at silence and hyb_kernel_64 skips it,
           as a modulator that is not there: no output, nothing added to the operators it would modulate); nops ends
           at the last operator kept; the voice's carriers keep only the kept ones (level and done checks). The
           record's src[] / carriers bits use the same numbering as fmx_oplimit_pick (bit n = operator n + 1). */
        uint32_t s4[HYB_KERNEL_OPS], keep, last = 0;
        for (uint32_t n = 0; n < HYB_KERNEL_OPS; n++) s4[n] = hyb_conn[conn].src[n];
        keep = fmx_oplimit_pick((1u << nops) - 1u, car, s4, nops, lim);
        kept = fmx_ops_popc(keep);
        for (uint32_t n = 0; n < nops; n++) {
            if ((keep >> n) & 1u) { last = n + 1u; continue; }
            v->att[n] = HYB_ENV_MAX;
        }
        car &= keep;
        nops = last;
    }
    fmx_ops_started(had, lim, kept, 8u * kept + 3u);   /* the cost scale of vp_units (vpool_render.c) */
    v->source = (uint8_t)src;
    v->nops = (uint8_t)nops;
    v->conn = (uint8_t)conn;
    v->carriers = (uint8_t)car;
    v->pm_last[0] = v->pm_last[1] = 0;
    if (src == HYB_SRC_OP2) {
        v->vibmask = (uint8_t)vbits;
        v->ammask = (uint8_t)abits;
        v->son_vib = (uint8_t)((fl & HYB_HF_DEEPVIB) ? 1u : 0u);    /* OP2: deep flags, see hyb_voice.h */
        v->son_trem = (uint8_t)((fl & HYB_HF_DEEPTREM) ? 1u : 0u);
        v->son_square = 0;
        v->son_rate = v->son_delay = 0;
        v->son_phase = 0;
    } else {
        uint32_t vt = rec[HYB_H_VIBTREM], lfo = rec[HYB_H_LFO];
        v->vibmask = (uint8_t)vbits;
        v->son_vib = son_scale_v[vt >> 4];
        v->son_trem = son_scale_v[vt & 15u];
        v->ammask = (uint8_t)(v->son_trem ? car : 0u);
        v->son_square = (uint8_t)((fl & HYB_HF_SQUARELFO) ? 1u : 0u);
        v->son_rate = ctl_att(((15u - (lfo >> 4)) << 3) + 4u);   /* -fmControlTable[], per frame */
        v->son_delay = (int32_t)son_scale_v[lfo & 15u] << 2;    /* frames x 4 [ESTIMATE] */
        v->son_phase = 0x4000u << 2;                            /* triangle starts at 0 */
    }
    v->keydown = 1;
    v->first = 1;
    v->ramp_mode = HYB_RAMP_IN;
    v->ramp = 0;
    return 1;
}

FMX_RAMCODE void hyb_voice_release(hyb_voice_t *v) /* ctx: AUDIO */
{
    v->keydown = 0;
    for (uint32_t n = 0; n < v->nops; n++) hyb_env_keyup(&v->env[n]);
}

FMX_RAMCODE void hyb_voice_fade_out(hyb_voice_t *v) /* ctx: AUDIO */
{
    if (v->ramp_mode != HYB_RAMP_OUT && v->ramp_mode != HYB_RAMP_DEAD) v->ramp_mode = HYB_RAMP_OUT;
}

FMX_RAMCODE static void voice_render(hyb_voice_t *v, const fm_ctrl_t *c, const hyb_lfo_t *l,
                                     int32_t *out, hyb_work_t *w)
{
    if (v->ramp_mode == HYB_RAMP_DEAD) return;
    uint32_t nops = v->nops, son = v->source == HYB_SRC_SONIVOX;

    /* ==== modulation ==== */
    int32_t wheel = c->pitch_mod ? q_mul_shr((int32_t)c->pitch_mod, 10 * (c->lfo_val - (1 << 23)), 14) : 0;
    int32_t vib, trem = 0;
    if (son) {
        int32_t s = 0;
        if (v->son_vib | v->son_trem) {
            if (v->son_delay > 0) v->son_delay--;
            else {
                v->son_phase += (uint32_t)v->son_rate;
                uint32_t t = (v->son_phase >> 2) & 0xFFFFu;
                s = v->son_square ? (t < 0x8000u ? -32767 : 32767) : tri16(t);
            }
        }
        vib = (((s * (int32_t)v->son_vib) >> 8) * CENT_LF) >> 8;  /* depth / 2 cents at full swing */
        trem = (s * (int32_t)(v->son_trem >> 1)) >> 12;
    } else {
        vib = v->son_vib ? l->vib_deep : l->vib;
        trem = v->son_trem ? l->am_deep : l->am;
    }
    int32_t pv = c->pitchbase + wheel + vib;            /* vibrato-enabled operators */
    int32_t pn = c->pitchbase + (son ? 0 : wheel);      /* the others */

    /* ==== frequencies (only when the pitch moved) ==== */
    if (v->first || pv != v->pm_last[0] || pn != v->pm_last[1]) {
        for (uint32_t n = 0; n < nops; n++) {
            uint32_t f = (uint32_t)fm_freq(v->lf[n] + (((v->vibmask >> n) & 1u) ? pv : pn));
            v->op[n].freq = v->mulh[n] == 2u ? f : (f * v->mulh[n]) >> 1;
        }
        v->pm_last[0] = pv;
        v->pm_last[1] = pn;
    }

    /* ==== levels ==== */
    int32_t am = trem;
    for (uint32_t n = 0; n < nops; n++) {
        hyb_op_t *p = &v->op[n];
        int32_t a = hyb_env_step(&v->env[n]) + v->att[n];
        if ((v->ammask >> n) & 1u) a += am;
        p->gain1 = p->gain2;
        p->gain2 = clamp_att(a);
    }
    (void)hyb_kernel_64(w->out, w->scratch, v->op, nops, v->conn);

    /* ==== output: the DX7 voice's step (fm_voice.c), onset ramp always on ==== */
    if (v->ramp_mode == HYB_RAMP_NONE) {
        for (int i = 0; i < HYB_QUANTUM; i++) out[i] += w->out[i] >> 4;
    } else if (v->ramp_mode == HYB_RAMP_IN) {
        uint32_t r = v->ramp;
        for (int i = 0; i < HYB_QUANTUM; i++) {
            r += FM_RAMP_IN_STEP;
            out[i] += ((w->out[i] >> 4) >> 8) * (int32_t)(r >> 7);
        }
        v->ramp = r;
        v->ramp_mode = HYB_RAMP_NONE;
    } else {                                                    /* HYB_RAMP_OUT */
        uint32_t r = v->ramp;
        for (int i = 0; i < HYB_QUANTUM; i++) {
            r = r > FM_RAMP_OUT_STEP ? r - FM_RAMP_OUT_STEP : 0;
            out[i] += ((w->out[i] >> 4) >> 8) * (int32_t)(r >> 7);
        }
        v->ramp = r;
        if (r == 0) v->ramp_mode = HYB_RAMP_DEAD;
    }
    v->first = 0;
}

FMX_RAMCODE void hyb_voice_render(hyb_voice_t *v, const fm_ctrl_t *c, const hyb_lfo_t *l,
                                  int32_t *out) /* ctx: AUDIO */
{
    voice_render(v, c, l, out, &g_hyb_work[0]);
}

FMX_RAMCODE void hyb_voice_render_c1(hyb_voice_t *v, const fm_ctrl_t *c, const hyb_lfo_t *l,
                                     int32_t *out) /* ctx: CORE1 */
{
    voice_render(v, c, l, out, &g_hyb_work[1]);
}

FMX_RAMCODE uint32_t hyb_voice_level(const hyb_voice_t *v) /* ctx: ANY */
{
    int32_t best = 0;
    if (v->first) return 16383;
    for (uint32_t n = 0; n < v->nops; n++)
        if ((v->carriers >> n) & 1u) {
            int32_t x = HYB_ENV_MAX - v->op[n].gain2;
            if (x > best) best = x;
        }
    return (uint32_t)best;
}

FMX_RAMCODE uint8_t hyb_voice_done(const hyb_voice_t *v) /* ctx: ANY */
{
    if (v->ramp_mode == HYB_RAMP_DEAD) return 1;
    for (uint32_t n = 0; n < v->nops; n++) {
        if (!((v->carriers >> n) & 1u)) continue;
        if (v->att[n] >= HYB_SILENT) continue;          /* silent by its static level */
        /* sound-changing option FMX_LOSSY_QUIET_DB or PERF QUIET (fmx_lossy.h, off by default): a released carrier
           quieter than the threshold at this quantum's end counts as ended */
        if (FMX_QUIET_RT != 100 && v->env[n].stage == HYB_EG_RELEASE && v->op[n].gain2 >= HYB_SILENT) continue;
        if (!hyb_env_done(&v->env[n])) return 0;
    }
    return 1;
}

FMX_RAMCODE uint8_t hyb_voice_cost(const hyb_voice_t *v) /* ctx: ANY */
{
    /* an operator made silent by the operator limit is skipped by the kernel, so it costs nothing (24 Dec 2026) */
    uint32_t n, c = 0u;
    for (n = 0u; n < v->nops; n++) if (v->att[n] != HYB_ENV_MAX) c++;
    return (uint8_t)c;
}
