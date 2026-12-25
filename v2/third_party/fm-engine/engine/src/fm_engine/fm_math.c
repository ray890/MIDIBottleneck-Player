/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* fm_math.c - port of mk_sin, freqlut_qx, k_sin_q24, k_log2_q24 (M-VAVE dx7math.c) and
 * fm_exp2_fixed (M-VAVE fixed.c), from firmware/third_party/mvave_dx7/gpl/ (WP-04-3).
 * Changes, each giving the same bits (blueprint section 4.4):
 *   - every 64-bit product goes through core/qmath (rule R7); no 64-bit type here;
 *   - the tables come from fm_tables_gen.c (generated on the PC), so nothing is built at
 *     start-up: no freq_lut_acquire/release, no 64-bit divide;
 *   - fm_exp2_fixed computes its centred fraction f modulo 2^32 (its true value fits 32
 *     bits), and its final shift count in unsigned arithmetic;
 *   - locals are 32-bit (the original's unsigned short locals are masked to 16 bits).
 * Proven against the originals by tests/unit/fm_engine/test_fm_math.c. */
#include "fm_math.h"
#include "qmath.h"
#include "fm_sin.h"

#if FMX_LOSSY_SINE_BITS < 12
/* Sound-changing option FMX_LOSSY_SINE_BITS (fmx_lossy.h; off by default): the smaller log-sine table, each entry
   the full table's entry at the centre of its step (the step never crosses a quarter, so fold and sign hold). */
fm_sin_tab_t fm_sin_logfold_small[1u << FMX_LOSSY_SINE_BITS];
uint8_t fm_sin_small_ready;
FMX_RAMCODE void fm_sin_small_fill(void) /* ctx: AUDIO */
{
    for (uint32_t j = 0; j < (1u << FMX_LOSSY_SINE_BITS); j++)
        fm_sin_logfold_small[j] = fm_sin_logfold_tab[(j << (12 - FMX_LOSSY_SINE_BITS)) + (1u << (11 - FMX_LOSSY_SINE_BITS))];
    fm_sin_small_ready = 1;
}
#endif

#ifdef FMX_SIN_BIG
/* the one-lookup sine's table (fm_sin.h); entry e = the original fm_sin_step's (result ^ sign) for the
   16-bit sum e, computed with its own steps. Filling it twice writes the same values. */
int16_t fm_sin_big_tab[65536];
void fm_sin_big_init(void) /* ctx: INIT */
{
    uint32_t e;
    for (e = 0u; e < 65536u; e++) {
        const uint32_t sign = 0u - (e >> 15), x = e & 0x7FFFu;
        const uint32_t result = (uint32_t)fm_sin_expoff_tab[x & 0x3FFu] >> (x >> 10);
        fm_sin_big_tab[e] = (int16_t)(int32_t)(result ^ sign);   /* result < 2^13: (int16_t) keeps every bit */
    }
}
#endif

/* = mk_sin (dx7math.c). The phase's top 12 bits pick a quarter-wave log-sine entry; the
   gain (attenuation) is added in the log domain; the exp table turns it back. */
FMX_RAMCODE int32_t fm_sin(int32_t phase, uint32_t gain) /* ctx: ANY */
{
    uint32_t phi = ((uint32_t)phase >> 12) & 0xFFFFu;
    uint32_t index = phi & 0x3FFu;
    index ^= (0u - ((phi >> 10) & 1u)) & 0x3FFu;           /* quadrants 1 and 3 mirror */
    uint32_t expval = ((uint32_t)fm_sin_log_tab[index] | ((phi & 0x800u) << 4)) & 0xFFFFu;
    expval = (expval + gain) & 0xFFFFu;
    uint32_t neg = expval & 0x8000u;                       /* quadrants 2 and 3: sign */
    expval &= 0x7FFFu;
    uint32_t result = 4096u + (uint32_t)fm_sin_exp_tab[(expval & 0x3FFu) ^ 0x3FFu];
    result >>= expval >> 10;
    return neg ? -((int32_t)result + 1) * 8192 : (int32_t)result * 8192;
}

/* = freqlut_qx (dx7math.c) with the 44,100 Hz table. */
FMX_RAMCODE int32_t fm_freq(int32_t logfreq) /* ctx: ANY */
{
    int32_t ix = (logfreq & 0xFFFFFF) >> 14;
    int32_t y0 = fm_freq_lut[ix];
    int32_t y1 = fm_freq_lut[ix + 1];
    int32_t lowbits = logfreq & ((1 << 14) - 1);
    int32_t y = (int32_t)((uint32_t)y0 + (uint32_t)q_mul_shr(y1 - y0, lowbits, 14u));
    int32_t hibits = logfreq >> 24;
#ifdef FMX_RUNTIME_RATE
    int32_t shift = 20 - hibits - g_fm_freq_adj;   /* portable package: the table is halved below 16,385 Hz */
#else
    int32_t shift = 20 - hibits;
#endif
    /* Higher pitches scale modulo the 32-bit phase accumulator (as the original). */
    if ((uint32_t)shift < 32u)
        return y >> shift;
    if (shift <= -32 || shift >= 32)
        return 0;
    return (int32_t)((uint32_t)y << -shift);
}

/* = fm_exp2_fixed (fixed.c): 2^x, x signed Q24, result with 'fraction' fractional bits.
   Centred Horner polynomial; f is the fraction in [-0.5, 0.5) as signed Q32. */
FMX_RAMCODE uint32_t fm_exp2_fixed(int32_t x, uint32_t fraction) /* ctx: ANY */
{
    int32_t n = (x >> 24) + ((x >> 23) & 1);
    int32_t f = (int32_t)(((uint32_t)x - ((uint32_t)n << 24)) << 8);
    int32_t p = 164774;
    p = q_mul_shr(p, f, 32u) + 1438807;
    p = q_mul_shr(p, f, 32u) + 10327774;
    p = q_mul_shr(p, f, 32u) + 59596201;
    p = q_mul_shr(p, f, 32u) + 257941207;
    p = q_mul_shr(p, f, 32u) + 744261145;
    p = q_mul_shr(p, f, 32u) + 1073741824;                 /* FM_Q30_ONE */
    int32_t shift = (int32_t)(30u - fraction - (uint32_t)n);
    if (shift >= 32) return 0;
    if (shift >= 0) return (uint32_t)p >> shift;
    if (shift <= -32 || (uint32_t)p > (UINT32_MAX >> -shift)) return UINT32_MAX;
    return (uint32_t)p << -shift;
}

/* = k_sin_q24 (dx7math.c): x has 1 << 24 per turn; quarter-wave table of 257 entries,
   each interval spanning 23 bits of the mirrored phase. */
FMX_RAMCODE int32_t fm_lfo_sin(int32_t x) /* ctx: ANY */
{
    uint32_t nor = ((uint32_t)x << 9) & 0x7FFFFFFFu;
    int32_t qk = (x & 0xC00000) >> 22;
    if (qk & 1)
        nor = 0x80000000u - nor;
    int32_t idx = (int32_t)(nor >> 23);
    int32_t frac = (int32_t)(nor & 0x7FFFFFu);
    int32_t next_idx = idx < 256 ? idx + 1 : 256;
    int32_t v = fm_sin_q24_tab[idx]
              + q_mul_q23(frac, fm_sin_q24_tab[next_idx] - fm_sin_q24_tab[idx]);
    return (qk & 2) ? -v : v;
}

/* = k_log2_q24 (dx7math.c): log2(x) in Q24. The original masks with a 64-bit
   (1LL << left_bits) - 1; for left_bits 1..31 the 32-bit mask and shift give the same low
   32 bits, and for left_bits 0 (x = 0 or 1) the original's result is 0. */
FMX_RAMCODE int32_t fm_log2(uint32_t x) /* ctx: ANY */
{
    int32_t left_bits = 31;
    for (int32_t i = 0; i < 31; i++) {
        if (!(x & (1u << (31 - i))))
            left_bits -= 1;
        else
            break;
    }
    int32_t ext_bits = left_bits - 24;
    uint32_t lut_round = left_bits == 0 ? 0u
        : (x & ((1u << left_bits) - 1u)) << (32 - left_bits);
    uint32_t ix = lut_round >> 24;
    uint32_t frac = lut_round & 0xFFFFFFu;
    uint32_t y0 = fm_log2_q24_tab[ix];
    uint32_t y1 = fm_log2_q24_tab[ix + 1];
    uint32_t y = y0 + (uint32_t)q_mul_q24((int32_t)(y1 - y0), (int32_t)frac);
    return (int32_t)(y + (uint32_t)ext_bits * (1u << 24));
}
