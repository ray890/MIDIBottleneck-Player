/* SPDX-License-Identifier: Apache-2.0 */
/* hyb_xvoice.c - the extended DX7 voice (engine step 9, piece C; name PROVISIONAL).
 * See hyb_xvoice.h. The render below is a copy of fm_voice.c's voice_render (itself a port of
 * M-VAVE's dx7note.c dx7note_compute_64, Apache-2.0, Copyright 2012, 2013 Google Inc.,
 * Copyright 2016-2025 Pascal Gauthier, modified for FM1 by M-VAVE, 2026; this port 2026),
 * with one change: hyb_kernel6_64 with the voice's shapes in place of fm_kernel_64. Keep the
 * two in step: test_hyb_xvoice.c compares them sample for sample. */
#include "hyb_xvoice.h"
#include "../fm_engine/fm_kernel.h"
#include "../fm_engine/fm_math.h"
#include "../core/qmath.h"

/* = fm_voice.c ampmodsenstab (= dx7note.c ampmodsenstab); the equality test covers it. */
static FMX_RAMDATA const int32_t xv_ampmodsenstab[4] = { 0, 4342338, 7171437, 16777216 };

/* Work areas, one per core, as fm_voice.c's fm_work_t: kernel output, bus scratch
   (FM_KERNEL_BUS_WORDS), amplitude-modulation cache. The cache holds a pure function of its
   input, so a stale or shared entry never changes a sample. */
typedef struct { int32_t out[FM_KERNEL_SAMPLES_MAX], bus[FM_KERNEL_BUS_WORDS];
                 uint32_t mod_in[4], mod_att[4]; } hyb_xv_work_t;
static hyb_xv_work_t g_xv_work[2];   /* plain .bss (RAM), as g_fm_work */

FMX_RAMCODE static inline int32_t xv_iabs(int32_t x) { return x < 0 ? -x : x; }
FMX_RAMCODE static inline int32_t xv_imax(int32_t a, int32_t b) { return a > b ? a : b; }

FMX_RAMCODE uint8_t hyb_xvoice_start(hyb_xvoice_t *v, const fm_patch_t *p, const uint8_t *shape,
                                     const fm_ctrl_t *c, uint8_t note, uint8_t vel) /* ctx: AUDIO */
{
    if (!fm_voice_start(&v->fm, p, c, note, vel)) return 0;
    for (uint32_t n = 0; n < HYB_K6_OPS; n++) v->shape.wave[n] = shape ? shape[n] : 0u;
    v->shape.pad[0] = v->shape.pad[1] = 0;
    v->shape.seed = 0x2545F491u ^ ((uint32_t)note << 16) ^ ((uint32_t)vel << 8);
    return 1;
}

FMX_RAMCODE void hyb_xvoice_release(hyb_xvoice_t *v) /* ctx: AUDIO */
{
    fm_voice_release(&v->fm);
}

FMX_RAMCODE void hyb_xvoice_fade_out(hyb_xvoice_t *v) /* ctx: AUDIO */
{
    fm_voice_fade_out(&v->fm);
}

FMX_RAMCODE void hyb_xvoice_set_glide(hyb_xvoice_t *v, int32_t start_offset, int32_t step) /* ctx: AUDIO */
{
    fm_voice_set_glide(&v->fm, start_offset, step);
}

/* = fm_voice.c voice_render, step for step; only the kernel call differs. */
FMX_RAMCODE static void xv_render(hyb_xvoice_t *xv, const fm_ctrl_t *c, int32_t *out, hyb_xv_work_t *w)
{
    fm_voice_t *v = &xv->fm;
    int32_t lfo_val = c->lfo_val, lfo_delay = c->lfo_delay;
    uint32_t opsw = (uint32_t)(c->opswitch & v->opmask);
    if (v->ramp_mode == FM_RAMP_DEAD) return;

    /* ==== PITCH ==== */
    uint32_t pmd = (uint32_t)v->pitchmoddepth * (uint32_t)lfo_delay;       /* <= 255 * 2^24 */
    int32_t senslfo = v->pitchmodsens * (lfo_val - (1 << 23));
    int32_t pmd1 = pmd ? xv_iabs(q_mulu_shr(pmd, senslfo, 39)) : 0;
    int32_t wsens = v->pitchmodsens ? v->pitchmodsens
                  : ((v->compat & FM_COMPAT_WHEELPMS) ? 10 : 0);
    int32_t wheel_lfo = wsens * (lfo_val - (1 << 23));
    int32_t pmd2 = c->pitch_mod ? xv_iabs(q_mul_shr((int32_t)c->pitch_mod, wheel_lfo, 14)) : 0;
    int32_t pitchmod = xv_imax(pmd1, pmd2);
    if (wheel_lfo < 0) pitchmod = -pitchmod;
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
                        uint32_t sensamp = (uint32_t)q_mul_q24((int32_t)amd_mod, xv_ampmodsenstab[s]);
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
    (void)hyb_kernel6_64(w->out, w->bus, v->op, v->algorithm, v->fb_buf, v->fb_shift,
                         (v->first && !(v->compat & FM_COMPAT_ONSET)) ? 1u : 0u, &xv->shape);

    /* ==== OUTPUT (blueprint 4.3 item 7, steps 4-6) ==== */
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

FMX_RAMCODE void hyb_xvoice_render(hyb_xvoice_t *v, const fm_ctrl_t *c, int32_t *out) /* ctx: AUDIO */
{
    xv_render(v, c, out, &g_xv_work[0]);
}

FMX_RAMCODE void hyb_xvoice_render_c1(hyb_xvoice_t *v, const fm_ctrl_t *c, int32_t *out) /* ctx: CORE1 */
{
    xv_render(v, c, out, &g_xv_work[1]);
}

FMX_RAMCODE uint32_t hyb_xvoice_level(const hyb_xvoice_t *v) /* ctx: ANY */
{
    return fm_voice_level(&v->fm);
}

FMX_RAMCODE uint8_t hyb_xvoice_done(const hyb_xvoice_t *v) /* ctx: ANY */
{
    return fm_voice_done(&v->fm);
}

FMX_RAMCODE void hyb_xvoice_legato(hyb_xvoice_t *dst, const hyb_xvoice_t *src, uint8_t with_env) /* ctx: AUDIO */
{
    fm_voice_legato(&dst->fm, &src->fm, with_env);
}

FMX_RAMCODE uint8_t hyb_xvoice_cost(const hyb_xvoice_t *v) /* ctx: ANY */
{
    return fm_voice_cost(&v->fm);
}
