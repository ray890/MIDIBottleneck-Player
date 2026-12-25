/* SPDX-License-Identifier: Apache-2.0 */
/* fm_voice.c - one FM voice (WP-04-7, blueprint 4.3 items 4-10, stock path; 4.4).
 * Port of M-VAVE's dx7note.c (firmware/third_party/mvave_dx7/apache/), Apache-2.0,
 * Copyright 2012, 2013 Google Inc., Copyright 2016-2025 Pascal Gauthier, modified for FM1
 * by M-VAVE, 2026; this port 2026. Changes from the original:
 *   - every 64-bit product goes through core/qmath (blueprint 4.4; same bits);
 *   - the bend and master tune come ready in c->pitchbase (fm_ctrl_tick), the LFO values
 *     in c->lfo_val / c->lfo_delay; the operator switch is c->opswitch & v->opmask;
 *   - compatibility flags (4.6): key sync, feedback memory, wheel vibrato substitute,
 *     velocity scaling, onset ramp; all set = the original;
 *   - the voice adds its own output (>> 4, onset/fade ramp) and keeps its done state.
 * The pitch envelope and glide are stepped every quantum; with FM_CTRL_F_COARSE (4.5) they
 * advance two quanta at once on even quanta and hold on odd ones (WP-04-10). */
#include <string.h>
#include "fm_engine.h"
#include "fm_kernel.h"
#include "fm_math.h"
#ifdef FMX_SIN_BIG
#include "fm_sin.h"                              /* fm_sin_big_init */
#endif
#include "../core/qmath.h"
#include "../core/fmx_mem.h"
#include "../core/fmx_lossy.h"
#include "../core/fmx_opsteps.h"

/* = coarsemul (dx7note.c line 11) */
static FMX_RAMDATA const int32_t coarsemul[32] = {
    -16777216, 0, 16777216, 26591258, 33554432, 38955489, 43368474, 47099600,
    50331648, 53182516, 55732705, 58039632, 60145690, 62083076, 63876816,
    65546747, 67108864, 68576247, 69959732, 71268397, 72509921, 73690858,
    74816848, 75892776, 76922906, 77910978, 78860292, 79773775, 80654032,
    81503396, 82323963, 83117622
};
static FMX_RAMDATA const uint8_t velocity_data[64] = {
    0, 70, 86, 97, 106, 114, 121, 126, 132, 138, 142, 148, 152, 156, 160, 163,
    166, 170, 173, 174, 178, 181, 184, 186, 189, 190, 194, 196, 198, 200, 202,
    205, 206, 209, 211, 214, 216, 218, 220, 222, 224, 225, 227, 229, 230, 232,
    233, 235, 237, 238, 240, 241, 242, 243, 244, 246, 246, 248, 249, 250, 251,
    252, 253, 254
};
static FMX_RAMDATA const uint8_t exp_scale_data[33] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 16, 19, 23, 27, 33, 39, 47,
    56, 66, 80, 94, 110, 126, 142, 158, 174, 190, 206, 222, 238, 250
};
static FMX_RAMDATA const uint8_t pitchmodsenstab[8] = { 0, 10, 20, 33, 55, 92, 153, 255 };
static FMX_RAMDATA const int32_t ampmodsenstab[4] = { 0, 4342338, 7171437, 16777216 };

/* Work areas, one per core (4.3): kernel output, bus scratch, amplitude-modulation cache. */
typedef struct { int32_t out[FM_KERNEL_SAMPLES_MAX], bus[2][FM_KERNEL_SAMPLES_MAX];
                 uint32_t mod_in[4], mod_att[4]; } fm_work_t;
static fm_work_t g_fm_work[2];   /* plain .bss (RAM); FMX_RAMDATA here clashed with the const tables
                                   * above on the JieLi compiler ("section type conflict") */

FMX_RAMCODE static inline int32_t iabs(int32_t x) { return x < 0 ? -x : x; }
FMX_RAMCODE static inline int32_t imin(int32_t a, int32_t b) { return a < b ? a : b; }
FMX_RAMCODE static inline int32_t imax(int32_t a, int32_t b) { return a > b ? a : b; }

/* = osc_freq (lines 19-39) */
FMX_RAMCODE static inline int32_t osc_freq(int32_t notelogfreq, uint8_t mode, uint8_t coarse,
                                           uint8_t fine, uint8_t detune)
{
    int32_t logfreq;
    if (mode == 0) {
        logfreq = notelogfreq;
        if (detune != 7) {
            int32_t exponent = -q_mul_q30(logfreq, 425201762);
            uint32_t decay = fm_exp2_fixed(q_mul_q30(exponent, 1549082005), 30);
            int32_t ratio = q_mul_q30((int32_t)decay, 3205886);
            int32_t m = (int32_t)detune - 7;
            int32_t p = q_mul_shr(ratio * iabs(m), logfreq, 30);
            logfreq += m < 0 ? -p : p;
        }
        logfreq += coarsemul[coarse & 31];
        if (fine) logfreq += fm_log2((uint32_t)((1 << 24) + 167772 * (int32_t)fine));
    } else {
        logfreq = (4458616 * ((coarse & 3) * 100 + fine)) >> 3;
        logfreq += detune > 7 ? 13457 * (detune - 7) : 0;
    }
    return logfreq;
}

/* = sacle_vel (lines 50-54) */
FMX_RAMCODE static inline int32_t scale_vel(int32_t velocity, int32_t sensitivity)
{
    int32_t vel_value = velocity_data[velocity >> 1] - 239;
    return ((sensitivity * vel_value + 7) >> 3) * 16;
}

/* = scalerate (lines 56-63) */
FMX_RAMCODE static inline int32_t scalerate(int32_t midinote, int32_t sensitivity)
{
    int32_t x = imin(31, imax(0, midinote / 3 - 7));
    int32_t qratedelta = (sensitivity * x) >> 3;
    int32_t rem = x & 7;
    if (sensitivity == 3 && rem == 3) qratedelta -= 1;
    else if (sensitivity == 7 && rem > 0 && rem < 4) qratedelta += 1;
    return qratedelta;
}

/* = scalecurve (lines 70-81) */
FMX_RAMCODE static inline int32_t scalecurve(int32_t group, int32_t depth, int32_t curve)
{
    int32_t scale;
    if (curve == 0 || curve == 3) scale = (group * depth * 329) >> 12;
    else scale = (exp_scale_data[imin(group, 32)] * depth * 329) >> 15;
    if (curve < 2) scale = -scale;
    return scale;
}

/* = scale_lvl (lines 83-88) */
FMX_RAMCODE static inline int32_t scale_lvl(int32_t midinote, int32_t break_pt, int32_t left_depth,
                                            int32_t right_depth, int32_t left_curve, int32_t right_curve)
{
    int32_t offset = midinote - break_pt - 17;
    if (offset >= 0) return scalecurve((offset + 1) / 3, right_depth, right_curve);
    return scalecurve(-(offset - 1) / 3, left_depth, left_curve);
}

/* = dx7note_init (lines 98-125) with cents 0, plus the compat flags of 4.3 item 4. */
FMX_RAMCODE uint8_t fm_voice_start(fm_voice_t *v, const fm_patch_t *p, const fm_ctrl_t *c,
                                   uint8_t note, uint8_t vel) /* ctx: AUDIO */
{
    const uint8_t *b = p->b;
    uint32_t k = c->compat, had, kept, lim = 0u;
    int32_t midinote, velocity, notelogfreq;
    uint8_t keysync;
    if (!fm_patch_note_ok(p, note)) return 0;
    midinote = (int32_t)note + b[144] - 24;
    velocity = (k & FM_COMPAT_VELSCALE) ? ((int32_t)vel * 100) >> 7 : (int32_t)vel;
    keysync = (uint8_t)((k & FM_COMPAT_KEYSYNC) || b[136]);
    notelogfreq = 50857777 + ((midinote << 24) / 12);
    v->fixed_ops = v->freq_valid = 0;
    v->freq_pitch[0] = v->freq_pitch[1] = 0;
    for (int op = 0; op < 6; op++) {
        const uint8_t *parm = b + op * 21;
        int32_t outlvl = fm_outlvl(parm[16]);
        outlvl += scale_lvl(midinote, parm[8], parm[9], parm[10], parm[11], parm[12]);
        outlvl = imin(127, outlvl) * 32;   /* original: << 5, undefined for a negative value */
        outlvl += scale_vel(velocity, parm[15]);
        outlvl = imax(0, outlvl);
        fm_env_set(&v->env[op], parm, parm + 4, outlvl, scalerate(midinote, parm[13]));
        v->basepitch[op] = osc_freq(notelogfreq, parm[17], parm[18], parm[19], parm[20]);
        v->ampmodsens[op] = parm[14] & 3;
        if (parm[17]) v->fixed_ops |= (uint8_t)(1u << op);
        if (keysync) v->op[op].phase = 0;
        v->op[op].gaindst = 0;
        v->op[op].gaincur = 0;
    }
    fm_penv_set(&v->pitchenv, b + 126, b + 130);
    v->algorithm = b[134];
    v->fb_shift = b[135] ? 8 - b[135] : 16;
    v->pitchmoddepth = (b[139] * 165) >> 6;
    v->pitchmodsens = pitchmodsenstab[b[143] & 7];
    v->ampmoddepth = (b[140] * 165) >> 6;
    v->glide_offset = 0;
    v->glide_step = 0;
    if (!(k & FM_COMPAT_FBMEM)) v->fb_buf[0] = v->fb_buf[1] = 0;
    v->opmask = b[155] & 0x3F;
    had = kept = fmx_ops_popc(v->opmask);
    lim = fmx_ops_limit(had);
    if (lim != 0u) {  /* OPERATOR LIMIT (fmx_lossy.h, fixed 17 Dec) and simpler notes under load (fmx_opsteps.h): carriers first, then their modulators */
        /* fmx_oplimit_pick's bit k = OPk+1; the mask and the algorithm table use bit 5 - k (table index i = OP 6 - i).
           The sources of an operator are the operators that wrote the bus it reads (the same bus rules as
           fm_kernel_64: a write without the add flag replaces the bus). Once per note start, never per sample. */
        const uint8_t *alg = fm_algorithms[v->algorithm & 31];
        uint32_t busmask[3] = { 0, 0, 0 }, src[6], on = 0, car = 0, aud = 0, cnt = 0, keep, op, i;
        for (i = 0; i < 6; i++) {                   /* kernel order */
            uint32_t f = alg[i], inb = (f >> 4) & 3u, outb = f & 3u, k = 5u - i;
            src[k] = inb ? busmask[inb] : 0u;       /* table bits, converted below */
            if (outb == 0u) car |= 1u << k;
            else if (f & 4u) busmask[outb] |= 1u << i;
            else busmask[outb] = 1u << i;
        }
        for (op = 0; op < 6; op++) {                /* source masks from table index to OP bit */
            uint32_t m = 0;
            for (i = 0; i < 6; i++) if (src[op] & (1u << i)) m |= 1u << (5u - i);
            src[op] = m;
            if (v->opmask & (1u << (5u - op))) on |= 1u << op;
            if (b[(5u - op) * 21u + 16u] != 0u) aud |= 1u << op;   /* output level: byte 16 of block 5 - op */
            if (on & (1u << op)) cnt++;
        }
        /* An operator whose output level is 0 adds nothing, but took the place of an audible one (the MIDI Player copy's
           finding: at limit 1, 5 of the 128 factory voices kept only a level-0 carrier and went silent). When the limit
           must drop operators, those go first, as long as an audible carrier stays; a sound within the limit is unchanged.
           (Kept as plain statements, not a nested block: tools/check_rules.py R1 misreads a bare block as declarations.) */
        if (cnt > lim && (on & aud & car)) on &= aud;
        keep = fmx_oplimit_pick(on, car, src, 6u, lim);
        v->opmask = 0;
        for (op = 0; op < 6; op++) if (keep & (1u << op)) v->opmask |= (uint8_t)(1u << (5u - op));
        kept = fmx_ops_popc(keep);
    }
    fmx_ops_started(had, lim, kept, 9u * kept + 6u);   /* the cost scale of vp_units (vpool_render.c) */
    v->carriers = fm_carrier_mask[v->algorithm & 31];
    v->keydown = 1;
    v->first = 1;
    v->qcount = 0;
    v->compat = (uint8_t)k;
    v->own_lfo = 0;
    if (k & FM_COMPAT_ONSET) { v->ramp_mode = FM_RAMP_NONE; v->ramp = 32768; }
    else                     { v->ramp_mode = FM_RAMP_IN;   v->ramp = 0; }
    return 1;
}

/* = dx7note_setglide (lines 127-131) */
FMX_RAMCODE void fm_voice_set_glide(fm_voice_t *v, int32_t start_offset, int32_t step) /* ctx: AUDIO */
{
    v->glide_offset = start_offset;
    v->glide_step = step;
}

/* = dx7note_keyup (lines 242-246) */
FMX_RAMCODE void fm_voice_release(fm_voice_t *v) /* ctx: AUDIO */
{
    v->keydown = 0;
    for (int op = 0; op < 6; op++) fm_env_keyup(&v->env[op]);
    fm_penv_keyup(&v->pitchenv);
}

FMX_RAMCODE void fm_voice_fade_out(fm_voice_t *v) /* ctx: AUDIO */
{
    if (v->ramp_mode != FM_RAMP_OUT && v->ramp_mode != FM_RAMP_DEAD) v->ramp_mode = FM_RAMP_OUT;
}

/* = dx7note_compute_64 (lines 133-240), then the voice's own output step (4.3 item 7). */
FMX_RAMCODE static void voice_render(fm_voice_t *v, const fm_ctrl_t *c, int32_t *out, fm_work_t *w)
{
    int32_t lfo_val = c->lfo_val, lfo_delay = c->lfo_delay;
    uint32_t opsw = (uint32_t)(c->opswitch & v->opmask);
    if (v->ramp_mode == FM_RAMP_DEAD) return;

    /* ==== PITCH ==== */
    uint32_t pmd = (uint32_t)v->pitchmoddepth * (uint32_t)lfo_delay;       /* <= 255 * 2^24 */
    int32_t senslfo = v->pitchmodsens * (lfo_val - (1 << 23));
    int32_t pmd1 = pmd ? iabs(q_mulu_shr(pmd, senslfo, 39)) : 0;
    int32_t wsens = v->pitchmodsens ? v->pitchmodsens
                  : ((v->compat & FM_COMPAT_WHEELPMS) ? 10 : 0);
    int32_t wheel_lfo = wsens * (lfo_val - (1 << 23));
    int32_t pmd2 = c->pitch_mod ? iabs(q_mul_shr((int32_t)c->pitch_mod, wheel_lfo, 14)) : 0;
    int32_t pitchmod = imax(pmd1, pmd2);
    if (wheel_lfo < 0) pitchmod = -pitchmod;
    /* Coarse steps (4.5, FM_CTRL_F_COARSE): the pitch envelope and the glide advance two
       quanta at once on even quanta and hold on odd ones; stock (flag clear) steps each one. */
    int32_t gstep = v->glide_step;
    if (c->flags & FM_CTRL_F_COARSE) {
        if (!(v->qcount & 1u)) { (void)fm_penv_step(&v->pitchenv); pitchmod += fm_penv_step(&v->pitchenv); gstep *= 2; }
        else { pitchmod += v->pitchenv.lvl; gstep = 0; }
    } else {
        pitchmod += fm_penv_step(&v->pitchenv);
    }
    int32_t pitchbase = c->pitchbase;
    pitchmod += pitchbase;

    /* ---- GLIDE ---- */
    if (v->glide_offset) {
        pitchmod += v->glide_offset;
        if (v->glide_offset > 0) {
            v->glide_offset -= gstep;
            if (v->glide_offset < 0) v->glide_offset = 0;
        } else {
            v->glide_offset += gstep;
            if (v->glide_offset > 0) v->glide_offset = 0;
        }
    }

    /* ==== AMP MOD ==== */
    lfo_val = (1 << 24) - lfo_val;
    uint32_t amod_1 = ((uint32_t)v->ampmoddepth * (uint32_t)lfo_delay) >> 8;
    if (amod_1) amod_1 = (uint32_t)q_mul_q24((int32_t)amod_1, lfo_val);
    uint32_t amod_2 = ((uint32_t)c->amp_mod * (uint32_t)lfo_val) >> 7;
    uint32_t amd_mod = amod_1 > amod_2 ? amod_1 : amod_2;
    uint32_t amod_3 = (uint32_t)(c->eg_mod + 1) << 17;
    uint32_t egfloor = (1u << 24) - amod_3;
    if (egfloor > amd_mod) amd_mod = egfloor;

    if (pitchmod != v->freq_pitch[0]) v->freq_valid &= v->fixed_ops;
    if (pitchbase != v->freq_pitch[1]) v->freq_valid &= (uint8_t)~v->fixed_ops;
    v->freq_pitch[0] = pitchmod;
    v->freq_pitch[1] = pitchbase;
    uint32_t changed = opsw & ~(uint32_t)v->freq_valid;

    uint32_t cached_sensitivity = 0, cached_attenuation = 0;
    for (int op = 0; op < 6; op++) {
        fm_op_t *o = &v->op[op];
        uint32_t bit = 1u << op;
        o->gaincur = o->gaindst;
        if (opsw & bit) {
            if (changed & bit)
                o->freq = fm_freq(v->basepitch[op] + ((v->fixed_ops & bit) ? pitchbase : pitchmod));
            int32_t level = fm_env_step(&v->env[op]);
            uint32_t s = v->ampmodsens[op];
            if (s) {
                if (s != cached_sensitivity) {
                    if (!w->mod_att[s] || w->mod_in[s] != amd_mod) {
                        uint32_t sensamp = (uint32_t)q_mul_q24((int32_t)amd_mod, ampmodsenstab[s]);
                        int32_t exponent = 204682035 + (int32_t)(sensamp * 112U / 25U);
                        w->mod_att[s] = fm_exp2_fixed(q_mul_q30(exponent, 1549082005), 0);
                        w->mod_in[s] = amd_mod;
                    }
                    cached_attenuation = w->mod_att[s];
                    cached_sensitivity = s;
                }
                level -= q_mul_q24(level, (int32_t)cached_attenuation);
            }
            o->gaindst = level;
        } else {
            (void)fm_env_step(&v->env[op]);
            o->gaindst = 0;
        }
    }
    v->freq_valid |= (uint8_t)opsw;
    fm_kernel_64(w->out, &w->bus[0][0], v->op, v->algorithm, v->fb_buf, v->fb_shift,
                 (v->first && !(v->compat & FM_COMPAT_ONSET)) ? 1u : 0u);

    /* ==== OUTPUT (4.3 item 7, steps 4-6) ==== */
    if (v->ramp_mode == FM_RAMP_NONE) {
        for (int i = 0; i < FM_KERNEL_SAMPLES; i++) out[i] += w->out[i] >> 4;
    } else if (v->ramp_mode == FM_RAMP_IN) {
        uint32_t r = v->ramp;
        for (int i = 0; i < FM_KERNEL_SAMPLES; i++) {
            r += FM_RAMP_IN_STEP;
            out[i] += ((w->out[i] >> 4) >> 8) * (int32_t)(r >> 7);
        }
        v->ramp = r;
        v->ramp_mode = FM_RAMP_NONE;
    } else {                                                    /* FM_RAMP_OUT */
        uint32_t r = v->ramp;
        for (int i = 0; i < FM_KERNEL_SAMPLES; i++) {
            r = r > FM_RAMP_OUT_STEP ? r - FM_RAMP_OUT_STEP : 0;
            out[i] += ((w->out[i] >> 4) >> 8) * (int32_t)(r >> 7);
        }
        v->ramp = r;
        if (r == 0) v->ramp_mode = FM_RAMP_DEAD;
    }
    v->first = 0;
    v->qcount++;
}

FMX_RAMCODE void fm_voice_render(fm_voice_t *v, const fm_ctrl_t *c, int32_t *out) /* ctx: AUDIO */
{
    voice_render(v, c, out, &g_fm_work[0]);
}

FMX_RAMCODE void fm_voice_render_c1(fm_voice_t *v, const fm_ctrl_t *c, int32_t *out) /* ctx: CORE1 */
{
    voice_render(v, c, out, &g_fm_work[1]);
}

FMX_RAMCODE uint32_t fm_voice_level(const fm_voice_t *v) /* ctx: ANY */
{
    int32_t best = 0;
    if (v->first) return 16383;
    for (int op = 0; op < 6; op++)
        if (v->carriers & (1u << op)) best = imax(best, FM_ENV_MAX - v->op[op].gaindst);
    return (uint32_t)best;
}

FMX_RAMCODE uint8_t fm_voice_done(const fm_voice_t *v) /* ctx: ANY */
{
    if (v->ramp_mode == FM_RAMP_DEAD) return 1;
    if (v->keydown) return 0;
    if (FMX_QUIET_RT != 100) {
        /* sound-changing option FMX_LOSSY_QUIET_DB or PERF QUIET (fmx_lossy.h, off by default): ends once every
           envelope is in its release and every carrier is quieter than the threshold (as fm_voice_level) */
        for (int op = 0; op < 6; op++)
            if (v->env[op].down || v->env[op].ix < 4) return 0;
        return fm_voice_level(v) < (uint32_t)FMX_QUIET_RT;
    }
    for (int op = 0; op < 6; op++) {
        const fm_env_t *e = &v->env[op];
        /* all six envelopes, like stock note_finished (dx7synth.c:478-487); not carriers only (O-04-7) */
        if (e->down || e->ix < 4 || e->lvl >= (100 << 14)) return 0;
    }
    return 1;
}

/* = dx7note_transfer_signal / dx7note_transfer_state (lines 256-271) */
FMX_RAMCODE void fm_voice_legato(fm_voice_t *dst, const fm_voice_t *src, uint8_t with_env) /* ctx: AUDIO */
{
    for (int op = 0; op < 6; op++) {
        if (with_env) fmx_copy_ram(&dst->env[op], &src->env[op], (uint32_t)sizeof dst->env[op]);
        dst->op[op].gaindst = src->op[op].gaindst;
        dst->op[op].phase = src->op[op].phase;
    }
}

FMX_RAMCODE uint8_t fm_voice_cost(const fm_voice_t *v) /* ctx: ANY */
{
    uint8_t n = 0;
    for (uint32_t m = v->opmask; m; m &= m - 1u) n++;
    return n;
}

int fm_init(uint32_t rate_hz) /* ctx: INIT */
{
#ifdef FMX_SIN_BIG
    fm_sin_big_init();                           /* the one-lookup sine's table (fm_sin.h) */
#endif
    if (rate_hz != FM_TABLE_RATE_HZ) return -1;   /* the built rate (fmx_config.h FMX_RATE_HZ) */
    memset(g_fm_work, 0, sizeof g_fm_work);
    FMX_FAR(fm_set_compat)(FM_COMPAT_DEFAULT);
    return 0;
}
