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
/* fx_perf.c - loading the effects block of a performance (blueprint 11 fx_perf_load: "values go
 * through set_put()"; section 5.9). Own code.
 *
 * Every value goes through the settings service, as an edit on the Effects page does: the
 * settings row, the Effects page and the sound then show one value, and the settings service
 * delivers it to the effects (AUDIO) by its normal path. Before 2026-11-24 the values were
 * written straight into the effects from MAIN, so the page and the stored rows kept the old values.
 * Only parameters with a settings row are loaded (set_put refuses an unknown id): not the delay's
 * reserved sync parameter (always 0), and never the limiter's test-build bypass (skipped by name,
 * as set_wire skips it). Kept apart from fx.c so the effects' own tests link without the settings. */
#include "fx.h"
#include "../settings/settings.h"

/* ctx: MAIN. All zero or an unknown format byte: effects left as they are. Values are clamped
   by the settings rows. Layout: fx.c fx_perf_save (effect f, parameter p at byte 8 + 8 f + p). */
void fx_perf_load(const uint8_t in[96])
{
    uint32_t i, f, p, any = 0;
    for (i = 0; i < FX_PERF_BYTES; i++) any |= in[i];
    if (any == 0 || in[0] != 1) return;
    for (f = 0; f < FX_COUNT; f++) {
        if (f == FX_LIMITER) continue;
        for (p = 0; p < FX_PARAMS_MAX; p++)
            (void)set_put(SET_FX_ID(f, p), (int32_t)in[8 + 8 * f + p]);   /* no row: SET_E_ID, ignored */
    }
}
