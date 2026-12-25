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
/* fm_patch.c - WP-04-8: DX7 voice unpack, pack, clamp, note range check.
 * Own code, written from the standard 128-byte DX7 VMEM layout (blueprint
 * section 4.3 items 2-3, section 5). Limits from dx7synth.c patch_valid
 * (read as reference, nothing copied). Control-path code, not RAM-resident. */
#include "fm_patch.h"
#include "../core/fmx_attrs.h"
#include <string.h>

static const uint8_t op_max[21] = {99,99,99,99,99,99,99,99,99,99,99,3,3,7,3,7,99,1,31,99,14};
static const uint8_t global_max[19] = {99,99,99,99,99,99,99,99,31,7,1,99,99,99,99,1,5,7,48};

uint8_t fm_patch_clamp(fm_patch_t *p)
{
    uint8_t n = 0;
    unsigned i;
    for (i = 0; i < 155; i++) {
        unsigned limit = i < 126 ? op_max[i % 21] : i < 145 ? global_max[i - 126] : 127;
        if (p->b[i] > limit) { p->b[i] = (uint8_t)limit; n++; }
    }
    if (p->b[155] > 63) { p->b[155] = 63; n++; }
    return n;
}

uint8_t fm_patch_unpack(const uint8_t vmem[128], fm_patch_t *p)
{
    unsigned op;
    uint8_t *b = p->b;
    for (op = 0; op < 6; op++) {
        const uint8_t *v = vmem + op * 17;
        uint8_t *q = b + op * 21;
        memcpy(q, v, 11);
        q[11] = v[11] & 3u;        q[12] = (v[11] >> 2) & 3u;
        q[13] = v[12] & 7u;        q[20] = (v[12] >> 3) & 15u;
        q[14] = v[13] & 3u;        q[15] = (v[13] >> 2) & 7u;
        q[16] = v[14];
        q[17] = v[15] & 1u;        q[18] = (v[15] >> 1) & 31u;
        q[19] = v[16];
    }
    memcpy(b + 126, vmem + 102, 8);
    b[134] = vmem[110] & 31u;
    b[135] = vmem[111] & 7u;       b[136] = (vmem[111] >> 3) & 1u;
    memcpy(b + 137, vmem + 112, 4);
    b[141] = vmem[116] & 1u;
    b[142] = (vmem[116] >> 1) & 7u;
    b[143] = (vmem[116] >> 4) & 7u;
    memcpy(b + 144, vmem + 117, 11);
    b[155] = 0x3F;
    return fm_patch_clamp(p);
}

void fm_patch_pack(const fm_patch_t *p, uint8_t vmem[128])
{
    unsigned op;
    const uint8_t *b = p->b;
    for (op = 0; op < 6; op++) {
        uint8_t *v = vmem + op * 17;
        const uint8_t *q = b + op * 21;
        memcpy(v, q, 11);
        v[11] = (uint8_t)(q[11] | (q[12] << 2));
        v[12] = (uint8_t)(q[13] | (q[20] << 3));
        v[13] = (uint8_t)(q[14] | (q[15] << 2));
        v[14] = q[16];
        v[15] = (uint8_t)(q[17] | (q[18] << 1));
        v[16] = q[19];
    }
    memcpy(vmem + 102, b + 126, 8);
    vmem[110] = b[134];
    vmem[111] = (uint8_t)(b[135] | (b[136] << 3));
    memcpy(vmem + 112, b + 137, 4);
    vmem[116] = (uint8_t)(b[141] | (b[142] << 1) | (b[143] << 4));
    memcpy(vmem + 117, b + 144, 11);
}

FMX_RAMCODE uint8_t fm_patch_note_ok(const fm_patch_t *p, uint8_t note)
{
    int n = (int)note + (int)p->b[144] - 24;
    return (uint8_t)(n >= 0 && n <= 127);
}
