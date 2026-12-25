/* SPDX-License-Identifier: GPL-3.0-only */
/* fm_ctrl.c - controllers and compatibility word (WP-04-9), see fm_ctrl.h.
 * Same values as dx7synth.c (init_instance, apply_mod, refresh_modulation) and the
 * pitch-bend lines of dx7note.c (lines 148-160). Changes: the per-source range is used
 * (the original multiplies by a fixed 100); no 64-bit multiply is needed, because
 * |bend| <= 8192 and range <= 24 keep bend * 2048 * range below 2^31. */
#include <string.h>
#include "fm_ctrl.h"
#include "../core/fmx_mem.h"

static uint32_t g_compat = FM_COMPAT_DEFAULT;

FMX_RAMCODE void fm_set_compat(uint32_t flags) /* ctx: AUDIO */
{
    g_compat = flags;
}

FMX_RAMCODE uint32_t fm_get_compat(void) /* ctx: AUDIO */
{
    return g_compat;
}

FMX_RAMCODE void fm_modin_defaults(fm_modin_t *m) /* ctx: AUDIO */
{
    m->value[FM_SRC_WHEEL] = 0;   m->value[FM_SRC_BREATH] = 127;
    m->value[FM_SRC_FOOT] = 127;  m->value[FM_SRC_AT] = 0;
    for (int i = 0; i < 4; i++) m->range[i] = 100;
    m->route[FM_SRC_WHEEL] = FM_ROUTE_PITCH;
    m->route[FM_SRC_BREATH] = FM_ROUTE_AMP;
    m->route[FM_SRC_FOOT] = FM_ROUTE_AMP;
    m->route[FM_SRC_AT] = (g_compat & FM_COMPAT_ATVIB) ? FM_ROUTE_PITCH : 0;
}

FMX_RAMCODE void fm_ctrl_mod(fm_ctrl_t *c, const fm_modin_t *m) /* ctx: AUDIO */
{
    int32_t amp = 0, pit = 0, eg = 0;
    int any_eg = 0;
    for (int i = 0; i < 4; i++) {
        int32_t v = m->value[i];
        if (i == FM_SRC_BREATH || i == FM_SRC_FOOT) v = 127 - v;
        int32_t total = (v * (int32_t)m->range[i] + 64) >> 7;
        uint8_t r = m->route[i];
        if (r & FM_ROUTE_AMP)   { if (total > amp) amp = total; }
        if (r & FM_ROUTE_PITCH) { if (total > pit) pit = total; }
        if (r & FM_ROUTE_EG)    { if (total > eg)  eg = total; any_eg = 1; }
    }
    c->amp_mod = (uint8_t)amp;
    c->pitch_mod = (uint8_t)pit;
    c->eg_mod = (uint8_t)(any_eg ? eg : 127);
}

FMX_RAMCODE void fm_ctrl_init(fm_ctrl_t *c, fm_lfo_t *l, fm_modin_t *m) /* ctx: AUDIO */
{
    fmx_zero_ram(c, (uint32_t)sizeof *c);
    fmx_zero_ram(l, (uint32_t)sizeof *l);
    c->pitchbend = 8192;
    c->bend_up = 12;
    c->bend_dn = 12;
    c->opswitch = 0x3F;
    c->compat = g_compat;
    fm_modin_defaults(m);
    fm_ctrl_mod(c, m);
}

FMX_RAMCODE void fm_ctrl_tick(fm_ctrl_t *c, fm_lfo_t *l) /* ctx: AUDIO */
{
    c->lfo_val = fm_lfo_sample(l);
    c->lfo_delay = fm_lfo_delay(l);

    int32_t pb = c->pitchbend - 0x2000;
    if (pb != 0) {
        /* C division truncates toward zero, as the original's int64 division does. */
        if (pb >= 0) pb = pb * 2048 * (int32_t)c->bend_up / 12;
        else         pb = pb * 2048 * (int32_t)c->bend_dn / 12;
    }
    c->pitchbase = pb + c->mastertune;

    if (!(c->flags & FM_CTRL_F_OWNCOMPAT)) c->compat = g_compat;
}
