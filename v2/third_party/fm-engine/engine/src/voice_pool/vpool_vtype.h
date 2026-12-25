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
/* vpool_vtype.h - hybrid engine step 6: the one branch per engine call between the voice types
 * (g_vpool.vtype[v]: VP_T_DX7 = fm_voice_*, VP_T_HYB = hyb_voice_*, and since step 9 piece D VP_T_XDX =
 * hyb_xvoice_*). Private to the voice pool. Own code.
 * Levels: both engines report the loudest carrier, 1,024 units per 6.02 dB, louder = higher (DX7 full
 * scale about 15,360, hybrid 16,383), so the quietest-first steal order and GOV_SILENT_LEVEL compare the
 * two types on one scale [ESTIMATE: about 1 dB apart at full scale; step 7 balances the levels]. The
 * extended voice reports its embedded DX7 voice's level, so it is on the DX7 scale exactly.
 * The DX7 type is tested first, so a pool of plain parts never takes a branch into the other types. */
#ifndef VPOOL_VTYPE_H
#define VPOOL_VTYPE_H
#include "voice_pool.h"

void     fm_voice_release(struct fm_voice *v);        /* ctx: AUDIO */
void     fm_voice_fade_out(struct fm_voice *v);       /* ctx: AUDIO */
uint32_t fm_voice_level(const struct fm_voice *v);    /* ctx: ANY */
uint8_t  fm_voice_done(const struct fm_voice *v);     /* ctx: ANY */

FMX_RAMCODE static inline uint32_t vp_v_level(vp_idx_t v)    /* ctx: AUDIO */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_DX7) return fm_voice_level(vp_voice(v));
    if (t == VP_T_HYB) return hyb_voice_level(vp_hyb(v));
    return hyb_xvoice_level(vp_xv(v));
}

FMX_RAMCODE static inline uint8_t vp_v_done(vp_idx_t v)    /* ctx: AUDIO */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_DX7) return fm_voice_done(vp_voice(v));
    if (t == VP_T_HYB) return hyb_voice_done(vp_hyb(v));
    return hyb_xvoice_done(vp_xv(v));
}

FMX_RAMCODE static inline void vp_v_fade_out(vp_idx_t v)    /* ctx: AUDIO */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_DX7) fm_voice_fade_out(vp_voice(v));
    else if (t == VP_T_HYB) hyb_voice_fade_out(vp_hyb(v));
    else hyb_xvoice_fade_out(vp_xv(v));
}

FMX_RAMCODE static inline void vp_v_release(vp_idx_t v)    /* ctx: AUDIO */
{
    const uint8_t t = g_vpool.vtype[v];
    if (t == VP_T_DX7) fm_voice_release(vp_voice(v));
    else if (t == VP_T_HYB) hyb_voice_release(vp_hyb(v));
    else hyb_xvoice_release(vp_xv(v));
}
#endif
