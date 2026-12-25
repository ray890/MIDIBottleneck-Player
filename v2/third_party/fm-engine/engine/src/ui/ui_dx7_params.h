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
/* ui_dx7_params.h - WP-13-9: the DX7 parameter numbers the screen pages use with preset_edit_get() /
 * preset_edit_param() (the unpacked 156-byte fm_patch_t of fm_patch.c). Copied from fm_patch_unpack()'s
 * layout, not from memory; tests/unit/ui/test_ui_dx7_params.c checks every number and every upper limit
 * against fm_patch_unpack() and fm_patch_clamp(). Pure constants; no code. Own code.
 * Operator numbering: the panel's operator 1..6 is block 6 - k of the patch (the DX7 stores operator 6 first),
 * so the block of 0-based operator op (0 = operator 1) starts at DX7_OP_BASE(op). */
#ifndef UI_DX7_PARAMS_H
#define UI_DX7_PARAMS_H
#include <stdint.h>

#define DX7_OP_STRIDE  21u
#define DX7_OP_BASE(op) ((uint8_t)((5u - (uint8_t)(op)) * DX7_OP_STRIDE))   /* op 0..5 = operator 1..6 */

/* offsets inside one operator's block (add DX7_OP_BASE(op)) */
enum {
    DX7_OP_R1 = 0, DX7_OP_R2 = 1, DX7_OP_R3 = 2, DX7_OP_R4 = 3,        /* envelope rates 0..99 */
    DX7_OP_L1 = 4, DX7_OP_L2 = 5, DX7_OP_L3 = 6, DX7_OP_L4 = 7,        /* envelope levels 0..99 */
    DX7_OP_BREAK = 8,                                                  /* keyboard scaling break point 0..99 */
    DX7_OP_LDEPTH = 9, DX7_OP_RDEPTH = 10,                             /* scaling depths 0..99 */
    DX7_OP_LCURVE = 11, DX7_OP_RCURVE = 12,                            /* scaling curves 0..3 */
    DX7_OP_RATESCL = 13,                                               /* rate scaling 0..7 */
    DX7_OP_AMS = 14,                                                   /* amplitude modulation sensitivity 0..3 */
    DX7_OP_VELSENS = 15,                                               /* key velocity sensitivity 0..7 */
    DX7_OP_LEVEL = 16,                                                 /* output level 0..99 */
    DX7_OP_MODE = 17,                                                  /* 0 = ratio, 1 = fixed */
    DX7_OP_COARSE = 18,                                                /* 0..31 */
    DX7_OP_FINE = 19,                                                  /* 0..99 */
    DX7_OP_DETUNE = 20                                                 /* 0..14, 7 = centre */
};

/* whole-voice parameters */
enum {
    DX7_PEG_R1 = 126, DX7_PEG_R2 = 127, DX7_PEG_R3 = 128, DX7_PEG_R4 = 129,   /* pitch envelope rates 0..99 */
    DX7_PEG_L1 = 130, DX7_PEG_L2 = 131, DX7_PEG_L3 = 132, DX7_PEG_L4 = 133,   /* pitch envelope levels 0..99, 50 = no shift */
    DX7_ALGORITHM = 134,                                               /* 0..31 (shown 1..32) */
    DX7_FEEDBACK = 135,                                                /* 0..7 */
    DX7_OSC_SYNC = 136,                                                /* 0/1 (oscillator key sync) */
    DX7_LFO_SPEED = 137, DX7_LFO_DELAY = 138,                          /* 0..99 */
    DX7_LFO_PMD = 139, DX7_LFO_AMD = 140,                              /* pitch / amplitude modulation depth 0..99 */
    DX7_LFO_SYNC = 141,                                                /* 0/1 (LFO key sync) */
    DX7_LFO_WAVE = 142,                                                /* 0..5: triangle, saw down, saw up, square, sine, sample and hold */
    DX7_LFO_PMS = 143,                                                 /* pitch modulation sensitivity 0..7 */
    DX7_TRANSPOSE = 144,                                               /* 0..48, 24 = C3 (no shift) */
    DX7_NAME = 145,                                                    /* 10 characters, 145..154 */
    DX7_OPMASK = 155                                                   /* operator on/off mask, bit k = block k */
};

/* the largest value of parameter n (the same limits as fm_patch_clamp; the name bytes 127, the mask 63) */
static inline uint8_t dx7_param_max(uint8_t n)
{
    static const uint8_t op_max[DX7_OP_STRIDE] = {99,99,99,99, 99,99,99,99, 99,99,99, 3,3, 7, 3, 7, 99, 1, 31, 99, 14};
    static const uint8_t voice_max[19] = {99,99,99,99, 99,99,99,99, 31, 7, 1, 99,99,99,99, 1, 5, 7, 48};
    if (n < 126u) return op_max[n % DX7_OP_STRIDE];
    if (n < 145u) return voice_max[n - 126u];
    if (n < 155u) return 127u;
    return n == 155u ? 63u : 0u;
}
#endif
