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
/* seq.h - the fixed test sequence shared by the package test (test_fmsynth.c) and the firmware host reference
 * (ref_host.c), and the fingerprint both print. Generated test data, never a user's file. Own code. */
#ifndef FMS_SEQ_H
#define FMS_SEQ_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { uint16_t blk; uint8_t unsettled; uint8_t n; uint8_t b[12]; } seq_ev_t;
#define SEQ_BLOCKS 2100u   /* about 6.1 s at 44,100 Hz */
static const seq_ev_t g_seq[] = {
    {  60, 0, 3, {0x90, 60, 100} },                          /* part 1: factory voice 1 */
    {  60, 0, 2, {0xC1, 5} },                                /* part 2: factory DX7 voice 6 */
    {  61, 0, 3, {0x91, 64, 90} },
    { 200, 0, 3, {0xB0, 1, 64} },                            /* modulation */
    { 220, 0, 3, {0xE1, 0x00, 0x50} },                       /* pitch bend */
    { 260, 0, 3, {0x80, 60, 0} },
    { 300, 0, 3, {0xB2, 0, 3} }, { 300, 0, 3, {0xB2, 32, 1} }, { 300, 0, 2, {0xC2, 0} },   /* part 3: bank 1 (GM as DX7) */
    { 320, 0, 3, {0x92, 67, 110} },
    { 500, 0, 3, {0xB3, 0, 3} }, { 500, 0, 3, {0xB3, 32, 3} }, { 500, 0, 2, {0xC3, 40} },  /* part 4: bank 3 (native Sonivox) */
    { 520, 0, 3, {0xB3, 7, 90} }, { 520, 0, 3, {0xB3, 10, 20} }, { 520, 0, 3, {0xB3, 64, 127} },
    { 521, 0, 3, {0x93, 72, 100} },
    { 600, 0, 3, {0x83, 72, 0} },
    { 760, 0, 3, {0x81, 64, 0} }, { 760, 0, 3, {0x82, 67, 0} }, { 760, 0, 3, {0xB3, 64, 0} },
    { 800, 0, 6, {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7} },     /* General MIDI on */
    { 900, 0, 3, {0x99, 36, 120} }, { 900, 0, 3, {0x99, 42, 90} }, { 901, 0, 2, {0xC0, 0} },
    { 902, 0, 3, {0x90, 60, 100} }, { 902, 0, 3, {0x90, 64, 100} }, { 902, 0, 3, {0x90, 67, 100} },
    { 980, 0, 3, {0x99, 38, 120} }, { 1060, 0, 3, {0x99, 36, 120} },
    { 1100, 0, 8, {0xF0, 0x7F, 0x7F, 0x04, 0x01, 0x00, 0x50, 0xF7} },   /* master volume */
    { 1200, 0, 3, {0x80, 60, 0} }, { 1200, 0, 3, {0x80, 64, 0} }, { 1200, 0, 3, {0x80, 67, 0} },
    { 1250, 0, 6, {0xF0, 0x7E, 0x7F, 0x09, 0x02, 0xF7} },    /* General MIDI off */
    /* bank 2 DMXOPL: in the public bank file too since 5 Dec 2026 (DMXOPL public with credit, R146), so played by
     * every build; bank 4, the private sound set: only in the FMSYNTH_UNSETTLED_BANKS=1 build */
    { 1300, 0, 3, {0xB4, 0, 3} }, { 1300, 0, 3, {0xB4, 32, 2} }, { 1300, 0, 2, {0xC4, 0} },   /* bank 2 DMXOPL */
    { 1300, 1, 3, {0xB5, 0, 3} }, { 1300, 1, 3, {0xB5, 32, 4} }, { 1300, 1, 2, {0xC5, 0} },   /* bank 4, the private sound set */
    { 1320, 0, 3, {0x94, 60, 100} }, { 1320, 1, 3, {0x95, 64, 100} },
    { 1400, 0, 3, {0x90, 48, 127} }, { 1400, 0, 3, {0x91, 55, 127} }, { 1400, 0, 3, {0x92, 62, 127} },
    { 1700, 0, 3, {0x84, 60, 0} }, { 1700, 1, 3, {0x85, 64, 0} },
    { 1700, 0, 3, {0x80, 48, 0} }, { 1700, 0, 3, {0x81, 55, 0} }, { 1700, 0, 3, {0x82, 62, 0} },
};
#define SEQ_N (sizeof g_seq / sizeof g_seq[0])

/* the fingerprint: FNV-1a 64 over the 24-bit samples (as 4 little-endian bytes) and over their 16-bit form */
typedef struct { uint64_t h32, h16; int32_t peak; uint32_t nonzero, frames; } seq_fp_t;
static void fp_init(seq_fp_t *f) { f->h32 = f->h16 = 1469598103934665603ull; f->peak = 0; f->nonzero = 0; f->frames = 0; }
static void fp_byte(uint64_t *h, uint8_t b) { *h ^= b; *h *= 1099511628211ull; }
static void fp_add(seq_fp_t *f, const int32_t *lr, uint32_t frames)
{
    uint32_t i, k;
    static int trace = -1;
    if (trace < 0) trace = getenv("FMS_TRACE") != NULL;
    if (trace) {                                       /* debugging aid: one hash per call (one block at chunk 128) */
        uint64_t h = 1469598103934665603ull;
        for (i = 0; i < 2u * frames; i++) for (k = 0; k < 4u; k++) fp_byte(&h, (uint8_t)((uint32_t)lr[i] >> (8u * k)));
        printf("B %u %016llx\n", f->frames / 128u, (unsigned long long)h);
    }
    for (i = 0; i < 2u * frames; i++) {
        int32_t v = lr[i], a = v < 0 ? -v : v, s = (v + 128) >> 8;
        int16_t s16 = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        for (k = 0; k < 4u; k++) fp_byte(&f->h32, (uint8_t)((uint32_t)v >> (8u * k)));
        fp_byte(&f->h16, (uint8_t)((uint16_t)s16 & 0xFFu)); fp_byte(&f->h16, (uint8_t)((uint16_t)s16 >> 8));
        if (a > f->peak) f->peak = a;
        if (v) f->nonzero++;
    }
    f->frames += frames;
}
static void fp_print(const char *who, const seq_fp_t *f)
{
    printf("%s frames=%u peak=%ld nonzero=%u h32=%016llx h16=%016llx\n", who, f->frames, (long)f->peak, f->nonzero,
           (unsigned long long)f->h32, (unsigned long long)f->h16);
}
#endif
