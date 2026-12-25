/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_kernel.h - the hybrid voice's four-operator kernel (engine plan, handover/
 * engine-hybrid-plan.md, Part D step 4). Own code; it inlines hyb_wave.h (whose log-sine /
 * exp step is a copy of fm_sin, GPL-3.0-only with the linking exception), hence the licence.
 *
 * One call renders one voice's 64-sample quantum from per-operator phase increments and
 * attenuation ramps (the envelope, step 3, supplies the ramps later; here they are inputs).
 * Output format = the DX7 kernel's (fm_kernel_64): 64 int32 samples, written (not added),
 * the sum of the carriers, each about +-2^26 at attenuation 0.
 *
 * Numbers (as hyb_wave.h): phase 32-bit, one turn = 1 << 24; attenuation 1,024 units per
 * halving (6.02 dB), 0 = loudest, HYB_ENV_MAX (16,384) = silence; within a quantum the
 * attenuation ramps from gain1 towards gain2 exactly as the DX7 kernel does (step
 * (gain2 - gain1 + 32) >> 6, added before each sample).
 *
 * Connections (codes 0..5 and 7 = tools/hybconv/HYBRID_PATCH.md; 6, 8, 9 added here for
 * OPL3's four-operator modes [MEMORY: OPL3 laws recalled, not checked against a datasheet]):
 *   code  edges ("a>b" = a modulates b)   carriers   used by
 *   0     none                            1 2 3 4    OP2 additive; Sonivox mode 0
 *   1     1>2                             2 3 4      OP2 FM (single voice; double FM + additive); Sonivox 1
 *   2     1>2, 3>4                        2 4        OP2 double FM+FM; Sonivox 2; OPL3 FM-AM
 *   3     4>1, 1>2                        2 3        Sonivox 3
 *   4     3>4, 4>1, 1>2                   2          Sonivox 4
 *   5     3>4, 4>2, 1>2                   2          Sonivox 5 (op4 and op1 summed into op2)
 *   6     1>2, 2>3, 3>4                   4          OPL3 FM-FM
 *   7     3>4                             1 2 4      OP2 double, additive + FM
 *   8     2>3, 3>4                        1 4        OPL3 AM-FM
 *   9     2>3                             1 3 4      OPL3 AM-AM
 * Unknown codes play as code 0. Operators numbered nops and above are absent (a single-voice
 * OP2 patch has nops = 2: codes 0 and 1 then give 1 + 2 and 1>2).
 *
 * Feedback (per operator; the patch's per-pair feedback sits on operators 1 and 3):
 * only an operator that nothing modulates in its connection takes feedback (both OPL and
 * Sonivox have this law); on others fb_mul is ignored. With h = previous outputs >> 5:
 *   two-sample form (DX7 / OPL):  fbin = ((h[n-2] + h[n-1]) * fb_mul) >> shift
 *   one-sample form (Sonivox):    fbin = (h[n-1] * fb_mul) >> shift
 *   shift = fb_cfg & 15, one-sample form = fb_cfg bit 4; fb_mul 0 = no feedback.
 * OPL feedback field n = 1..7 (fbin = (y[n-2] + y[n-1]) >> (9 - n) [MEMORY], the DX7 law):
 *   HYB_FB_OPL_MUL(n), HYB_FB_OPL_CFG(n). Sonivox (index 0.00614 rad x table value, one
 *   sample [EAS_FM_FORMAT.md section 3]): fb_mul = fmScaleTable value, fb_cfg = HYB_FB_ONE | 7.
 *
 * Noise operator (wave HYB_WAVE_NOISE): white noise from hyb_noise_sample with the seed in
 * fb[0], then a one-pole low-pass y += ((x - y) >> 8) * fb_mul (state in fb[1]); fb_mul 0 =
 * no filter (white). Coefficient a = fb_mul / 256: -3 dB near fs x a / (2 pi) for small a.
 * The noise operator ignores modulation input; its phase still advances.
 *
 * Modulation depth: an operator's output feeds its target shifted by mod_shift
 * (> 0: left by mod_shift & 7; < 0: arithmetic right by -mod_shift & 15). Full scale is
 * then 4 turns x 2^mod_shift of phase: 0 = OPL's depth (4 turns, the DX7 kernel's scale),
 * 2 = Sonivox's 16 turns (100.5 rad). The shift does not touch a carrier's audio output.
 *
 * Silent operators: an operator whose gain1 and gain2 are both above HYB_SILENT (DX7's
 * kLevelThresh, FM_ENV_MAX - 100: below 2^-15.9 of full scale) is not computed: it gives
 * no output and no modulation, its phase advances by 64 x freq, its feedback and noise state
 * stay as they are.
 *
 * RAM code rules: FMX_RAMCODE static inline helpers, FMX_RAMDATA const table, 32-bit
 * arithmetic only, no division, no library calls, no struct copies. */
#ifndef HYB_KERNEL_H
#define HYB_KERNEL_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "hyb_wave.h"
#include "../core/fmx_lossy.h"

#define HYB_KERNEL_OPS      4
#define HYB_KERNEL_SAMPLES  FMX_QINT    /* 64 (32 at 22,050 Hz; variable in FMX_RUNTIME_RATE) */
#define HYB_KERNEL_SAMPLES_MAX FMX_QINT_MAX
#define HYB_ENV_MAX         (1 << 14)
#define HYB_SILENT          (HYB_ENV_MAX - FMX_QUIET_RT)   /* 100 unless FMX_LOSSY_QUIET_DB or PERF QUIET (run time) */
#define HYB_CONN_COUNT      10
/* scratch the caller passes: one 64-sample buffer per operator plus one input buffer */
#define HYB_KERNEL_SCRATCH_WORDS ((HYB_KERNEL_OPS + 1) * HYB_KERNEL_SAMPLES_MAX)

#define HYB_FB_ONE          0x10u                    /* fb_cfg: one-sample (Sonivox) form */
#define HYB_FB_OPL_MUL(n)   ((n) <= 0 ? 0u : (n) <= 4 ? 1u : 1u << ((n) - 4))
#define HYB_FB_OPL_CFG(n)   ((n) <= 4 ? (unsigned)(4 - (n)) & 15u : 0u)

typedef struct {
    uint32_t phase;      /* state: wrapping phase, 1 << 24 per turn */
    uint32_t freq;       /* input: phase increment per sample */
    int32_t  gain1;      /* input: attenuation at the start of the quantum, 0..HYB_ENV_MAX */
    int32_t  gain2;      /* input: attenuation at its end */
    int32_t  fb[2];      /* state: feedback h[n-2], h[n-1]; noise: fb[0] generator seed,
                            fb[1] low-pass state */
    uint8_t  wave;       /* hyb_wave.h shape 0..8 (8 = noise); above 8 plays as sine */
    int8_t   mod_shift;  /* modulation-depth shift, -15..+7 */
    uint8_t  fb_mul;     /* feedback multiplier (0 = none); noise: low-pass coefficient */
    uint8_t  fb_cfg;     /* bits 0-3 feedback shift, bit 4 one-sample form */
} hyb_op_t;              /* 28 bytes */

typedef char hyb_op_size_check_t[(sizeof(hyb_op_t) == 28) ? 1 : -1];

/* The connection table: per code, the processing order (2 bits per step, step 0 in bits
   0-1), the modulation sources of each operator (bit s = operator s + 1 modulates it) and
   the carriers (bit n = operator n + 1 is heard). */
typedef struct { uint8_t order, src[HYB_KERNEL_OPS], carriers; } hyb_conn_t;
extern const hyb_conn_t hyb_conn[HYB_CONN_COUNT];

/* One 64-sample quantum of one voice.
 *   out:     64 samples, written;  scratch: HYB_KERNEL_SCRATCH_WORDS words;
 *   op:      nops operators (1..4; more are ignored): phase, feedback and noise state updated;
 *   conn:    connection code (above).
 * Returns the number of operators computed (not silent): x 64 = operator-samples. */
FMX_RAMCODE uint32_t hyb_kernel_64(int32_t *out, int32_t *scratch, hyb_op_t *op,
                                   uint32_t nops, uint32_t conn); /* ctx: AUDIO */

#endif /* HYB_KERNEL_H */
