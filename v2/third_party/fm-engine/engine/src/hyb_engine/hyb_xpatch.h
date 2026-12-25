/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
/* hyb_xpatch.h - the extension block of the extended DX7 voice and the per-part store
 * (engine step 9, piece A; handover/step9-plan.md). PROVISIONAL NAMES: "hyb_xpatch", "xpart" and
 * "XDX" are working names until the user chooses (plan question 1).
 *
 * The DX7 patch (fm_patch_t, 156 bytes) is NOT changed: the extension rides beside it as a
 * 16-byte block, so no DX7 file, saved-sound format or DX7 SysEx changes (decided by
 * delegation, 25 Nov 2026).
 *
 * Block layout (16 bytes, one byte per field, so no endianness):
 *   0      version: 0 = never set (plain DX7), 1 = this layout; any other value is unknown
 *   1..6   wave shape per operator, in fm_patch_t's operator block order (fixed by piece C):
 *          shape[n] = block n = DX7 operator 6 - n (shape[0] = operator 6, shape[5] =
 *          operator 1; see hyb_xvoice.h); 0..7 = the 8 OPL3 shapes (HYB_WAVE_*),
 *          8 = noise (carried by the code; whether the panel offers it is the user's
 *          question 2)
 *   7      noise filter, 0..15 (0 = none); only used by a noise operator; reserved meaning
 *          for piece B (stored and clamped here only)
 *   8..15  reserved, always 0
 *
 * "Plain DX7" = the block does not ask for the extended voice: version 0, an unknown
 * version, or version 1 with all six shapes 0 (sine). A plain part must start today's DX7
 * voice, so every existing DX7 sound stays bit for bit (decision E1). An unknown version is
 * treated as plain on purpose: a sound saved by newer firmware plays as its DX7 part.
 *
 * Context: the setters, clamp, pack and unpack run in the control context (flash code).
 * hyb_xpart_shape and hyb_xpart_plain are single-byte readers for the audio context
 * (RAM code, no libc call, no struct copy).
 *
 * Hand-over with the patch (review of step 9, finding 1, 25 Nov 2026): while the firmware runs,
 * the control side never writes a part's live block. It stages the block (hyb_xpart_stage) just
 * before it posts the part's patch swap, and the audio side's swap handler (part_patch_swap)
 * copies it into the live block (hyb_xpart_commit) in the same step as it flips the DX7 patch, so
 * no note starts with the old patch and the new shapes or the reverse. Ordering: the stage is
 * written only while the part's patch shadow is free (no swap of that part in flight, so the
 * audio side does not read the staged block), and it is published to the audio side by the
 * control queue's release store / acquire load (core/spsc.h), like the patch shadow itself.
 * The live block is written only in the audio context (commit) or before audio runs
 * (hyb_xpart_set, hyb_xpart_reset), so its readers never see a half-written block. */
#ifndef HYB_XPATCH_H
#define HYB_XPATCH_H

#include <stdint.h>
#include "fmx_attrs.h"

#define HYB_XP_SIZE        16u    /* bytes in a block */
#define HYB_XP_OPS         6u     /* operators */
#define HYB_XP_VERSION     1u     /* the layout above */
#define HYB_XP_SHAPE_MAX   8u     /* highest stored shape (8 = noise) */
#define HYB_XP_NOISE_MAX   15u    /* highest noise filter value */
#define HYB_XPART_MAX      16u    /* parts: = PART_MAX of parts.h (not included: this file stays standalone) */

typedef struct {
    uint8_t version;
    uint8_t shape[HYB_XP_OPS];
    uint8_t noise_filt;
    uint8_t reserved[8];
} hyb_xpatch_t;

/* Sets the block to "never set" (all bytes 0 = plain DX7). */
void    hyb_xpatch_clear(hyb_xpatch_t *p);                         /* ctx: CONTROL */
/* Sets version 1, the six shapes and the noise filter, clamped; reserved bytes 0. */
void    hyb_xpatch_make(hyb_xpatch_t *p, const uint8_t shape[HYB_XP_OPS], uint8_t noise_filt); /* ctx: CONTROL */
/* Forces a block into range: a shape above HYB_XP_SHAPE_MAX becomes 0 (sine, the harmless
   choice, rather than a loud noise), a noise filter above 15 becomes 15, reserved bytes 0. A block
   with an unknown version (not 0 or 1) becomes cleared (plain). Returns the number of
   bytes it changed. */
uint8_t hyb_xpatch_clamp(hyb_xpatch_t *p);                         /* ctx: CONTROL */
/* 1 when the block is already in range (clamp would change nothing). */
uint8_t hyb_xpatch_valid(const hyb_xpatch_t *p);                   /* ctx: CONTROL */
/* 1 = plain DX7 (play the DX7 voice), 0 = extended. See the rule above. */
uint8_t hyb_xpatch_is_plain(const hyb_xpatch_t *p);                /* ctx: CONTROL */
/* The block as 16 bytes and back (the saved-sound and message form). unpack clamps and
   returns the number of bytes the clamp changed. */
void    hyb_xpatch_pack(const hyb_xpatch_t *p, uint8_t out[HYB_XP_SIZE]);   /* ctx: CONTROL */
uint8_t hyb_xpatch_unpack(const uint8_t in[HYB_XP_SIZE], hyb_xpatch_t *p);  /* ctx: CONTROL */

/* The per-part store: one block per part, in RAM, zero at start (= plain DX7).
   set clamps what it stores; part >= HYB_XPART_MAX is ignored (set) or plain (get).
   set writes the live block at once: only before the audio side runs (start, host tests). */
void                hyb_xpart_set(uint8_t part, const hyb_xpatch_t *p);   /* ctx: INIT */
const hyb_xpatch_t *hyb_xpart_get(uint8_t part);                          /* ctx: CONTROL; NULL for a bad part */
void                hyb_xpart_reset(void);                                /* ctx: INIT; all parts plain, nothing staged */
/* The running hand-over (see above). stage clamps and keeps the block for the part's next patch
   swap; call it only while the part's patch shadow is free (part_patch_shadow() != NULL) and
   before posting the swap. commit, from the swap handler, copies a staged block into the live
   block and forgets it; nothing staged = the live block stays. Bad part / NULL: ignored. */
void                hyb_xpart_stage(uint8_t part, const hyb_xpatch_t *p); /* ctx: MAIN */
FMX_RAMCODE void    hyb_xpart_commit(uint8_t part);                       /* ctx: AUDIO */
/* Audio context, single-byte reads. Shape of operator op (0..5) of the part; 0 for a bad
   part, bad operator, or a plain/unknown-version block. */
FMX_RAMCODE uint32_t hyb_xpart_shape(uint8_t part, uint8_t op);           /* ctx: AUDIO */
/* 1 = the part plays the plain DX7 voice. */
FMX_RAMCODE uint32_t hyb_xpart_plain(uint8_t part);                       /* ctx: AUDIO */

/* Audio context: the part's live block becomes plain DX7 at once (a part entering General MIDI must not keep the
   shapes of its old patch; plan 1206 risk R5). The audio side is the only writer of the live block while running. */
FMX_RAMCODE void     hyb_xpart_to_plain(uint8_t part);                    /* ctx: AUDIO */

#endif /* HYB_XPATCH_H */
