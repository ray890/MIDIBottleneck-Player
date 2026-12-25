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
/* fmx_budget.h - compile-time size checks (WP-03-2, blueprint 3.3.1).
 *
 * A structure that outgrows its budget line must fail the host and device compile, not the link.
 * Each owning component adds one FMX_BUDGET_ASSERT line next to the type it owns (or in the
 * test that includes the header); this file holds only the constants and the macro.
 *
 * FMX_BUDGET_ASSERT(type_or_object, max_bytes) expands to a _Static_assert, so it can be used
 * at file scope. The constants are in bytes.
 *
 * Note: the blueprint gives FMX_RAM_MIXBUS_BYTES as 1,280; mix_bus_t holds seven 64-frame
 * Q24 buffers and one flag word (7 * 64 * 4 + 4 = 1,796 bytes, mixer.h), so the constant follows the real type. */
#ifndef FMX_BUDGET_H
#define FMX_BUDGET_H

#define FMX_RAM_VOICE_BYTES_MAX 528u     /* one voice slot: fm_voice_t (428) plus the pool's share (09-voice-allocation G-09-1) */
#define FMX_RAM_FM_VOICE_BYTES  428u     /* sizeof(fm_voice_t), fixed by fm_engine.h's own check */
#define FMX_RAM_PATCH_BYTES     156u     /* fm_patch_t */
#define FMX_RAM_MIXBUS_BYTES    1796u    /* mix_bus_t at 64 frames, seven buffers and send_idle */
#define FMX_RAM_FX_BYTES_MAX    65536u   /* all effects memory (3.3.1: 64 KiB line) */
#define FMX_RAM_GM_BYTES_MAX    28672u   /* the unpacked GM bank (3.3.1: 28 KiB line) */

#define FMX_BUDGET_ASSERT(obj, max_bytes) \
    _Static_assert(sizeof(obj) <= (max_bytes), "size budget exceeded: " #obj " (fmx_budget.h)")

#endif
