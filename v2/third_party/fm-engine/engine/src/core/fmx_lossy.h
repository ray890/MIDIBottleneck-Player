/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fmx_lossy.h - sound-changing ("lossy") speed options, prototypes of 1 Dec 2026 (handover/lossy-options-1201.md).
 * Each is a compile-time switch, OFF by default; none is decided (the user decides after listening and timing).
 * With no switch given, every value below equals the literal it replaced, so the engine compiles exactly as before
 * (checked by the host tests and the package's bit-identical checks). Both the FM-1 and the PC package read them.
 *
 * FMX_LOSSY_QUIET_DB=<d> (whole dB, 20..90): an operator, and a released voice, count as silent once they are more
 *   than d dB below the operator's full level (default: the original's 100 units above the 96 dB floor, about
 *   95.7 dB). Quiet operators are then skipped sooner (DX7, DX7-form and hybrid kernels), and a voice whose
 *   envelopes are all in their release and whose carriers are all below the level ends (fm_voice_done,
 *   hyb_voice_done). Level unit: 1/1024 of an octave of attenuation = 6.0206 / 1024 dB (1 dB = 170.08 units).
 *
 * FMX_LOSSY_SINE_BITS=<b> (8..11): the operators' log-sine table is read with b phase bits instead of 12
 *   (1 << b entries instead of 4,096; 2 KB at 10 bits instead of 8 KB), sampled at the centre of each step. Same
 *   instruction count; a smaller working set (for processors with a small data cache, such as the Pentium's
 *   8 KB). Adds a little distortion (phase rounded to 1 / 2^b of a turn). The table is filled from the full one
 *   on the first kernel call (fm_sin_small_fill, fm_math.c).
 *
 * FMX_OPCOUNT (measurement only): counts operator samples computed in g_fmx_opcount (defined by the caller). */
#ifndef FMX_LOSSY_H
#define FMX_LOSSY_H

#ifdef FMX_LOSSY_QUIET_DB
#if (FMX_LOSSY_QUIET_DB) < 20 || (FMX_LOSSY_QUIET_DB) > 90
#error "FMX_LOSSY_QUIET_DB: 20 .. 90"
#endif
#define FMX_QUIET_UNITS (16384 - ((FMX_LOSSY_QUIET_DB) * 17008) / 100)
#else
#define FMX_QUIET_UNITS 100
#endif
/* The same threshold as a run-time choice (4 Dec 2026, DEVICE TEST row PERF QUIET, PROVISIONAL name, never saved):
 * g_fmx_quiet_units starts at FMX_QUIET_UNITS (the build's choice, 100 by default), so OFF is exactly the build;
 * 72 dB = 4139 units, 60 dB = 6180 units (the formula above). Read once per operator per quantum and once per voice
 * check, never per sample. Defined in qmath.c (linked by every engine). Written in the AUDIO context (set_wire.c). */
#include <stdint.h>
#include "fmx_attrs.h"
extern uint16_t g_fmx_quiet_units;
#define FMX_QUIET_RT ((int32_t)g_fmx_quiet_units)
#define FMX_QUIET_DB_UNITS(db) (16384 - ((db) * 17008) / 100)
/* OPERATOR LIMIT (5 Dec 2026, DEVICE TEST row 0x0809, PROVISIONAL name, never saved): 0 = off (every operator, the
 * build's sound bit for bit); 1..5 = a note started from now on keeps at most N operators.
 * Fixed 17 Dec 2026 (the user heard it in the MIDI Player copy: "1 cuts out most (or all, depending on sound bank) of
 * the tracks/notes"; the same fix as that copy's): the first version kept the N lowest-numbered operators,
 * which were often modulators only (no operator left that reaches the output), so notes went silent. Now the kept
 * operators are chosen by fmx_oplimit_pick below: the carriers (the operators that reach the output) first,
 * lowest-numbered first, then, while operators are left to keep, the lowest-numbered operator that modulates one
 * already kept. So a limit never silences a note (one carrier always stays), and what goes first are the modulators
 * farthest from the output. A sound with no more operators than N is not changed (bit for bit).
 *   six-operator voices (DX7, the General MIDI bank, extended voices; fm_voice_start): the others are switched off
 *     (the operator switch);
 *   native four-operator voices (hyb_voice_start): the others are made silent (and the voice's operator count ends at
 *     the last operator kept).
 * Read once per note start, never per sample. Defined in qmath.c with g_fmx_quiet_units. Written in the AUDIO context
 * (set_wire.c). */
extern uint8_t g_fmx_op_limit;
/* Which operators to keep: on = the operators the sound uses (bit k = operator k, numbered from 0 = OP1 up),
 * carriers = those that reach the output, src[k] = the operators that modulate operator k (a bit mask), nops = how many
 * operators the voice has (at most 8), limit = 1..5. Returns the mask of the operators kept (at most limit). The
 * body of the MIDI Player copy's fmx_oplimit_pick, plus one line here: a sound with no more operators
 * than the limit keeps them all (that copy would drop a switched-on modulator that feeds only a switched-off operator,
 * so such a sound was not "unchanged bit for bit" as said above). RAM code (the note start in the audio path calls
 * it); static inline, so it has no symbol of its own (tools/audio_path_symbols.txt). */
static inline FMX_RAMCODE uint32_t fmx_oplimit_pick(uint32_t on, uint32_t carriers, const uint32_t *src, uint32_t nops,
                                                    uint32_t limit) /* ctx: AUDIO */
{
    uint32_t keep = 0, n = 0, i;
    on &= (1u << nops) - 1u;
    for (i = 0; i < nops; i++) n += (on >> i) & 1u;
    if (n <= limit) return on;                      /* FM1 addition (17 Dec): nothing to drop */
    n = 0;
    for (i = 0; i < nops && n < limit; i++)
        if (carriers & on & (1u << i)) { keep |= 1u << i; n++; }
    while (n < limit) {
        uint32_t need = 0, cand;
        for (i = 0; i < nops; i++)
            if (keep & (1u << i)) need |= src[i];
        cand = need & on & ~keep;
        if (!cand) break;
        for (i = 0; !(cand & (1u << i)); i++) { }
        keep |= 1u << i;
        n++;
    }
    return keep;
}

#ifndef FMX_LOSSY_SINE_BITS
#define FMX_LOSSY_SINE_BITS 12
#endif
#if FMX_LOSSY_SINE_BITS < 8 || FMX_LOSSY_SINE_BITS > 12
#error "FMX_LOSSY_SINE_BITS: 8 .. 12"
#endif

#ifdef FMX_OPCOUNT
#include "fmx_opcount.h"                            /* research builds only: research/tools/, not in this tree (rule R7) */
#else
#define FMX_OPCOUNT_ADD(n) ((void)0)
#endif

#endif /* FMX_LOSSY_H */
