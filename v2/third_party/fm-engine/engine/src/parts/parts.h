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
/* parts.h - the 16 parts (section 6). WP-06-1: part table, defaults, channel map, part count. */
#ifndef PARTS_H
#define PARTS_H
#include "../core/fmx_types.h"
#include "../fm_engine/fm_patch.h"   /* fm_patch_t */
#include "../fm_engine/fm_ctrl.h"    /* fm_ctrl_t, fm_modin_t, fm_lfo_t */

#define PART_MAX        16u /* part slots; dimension of every per-part array (section 1.8) */
#define PART_MIDI_MAX   16u /* parts a MIDI channel can address; always <= PART_MAX */
#define PART_COUNT_MIN   1u /* lowest value of SET_PART_COUNT; see open item O-06-1 */
#define PART_CH_OFF     16u /* rx_ch value: the part listens to no MIDI channel */
#define PART_NONE     0xFFu
#define PART_DEFER_SLOTS 64u /* held-back note events while a patch loads (6.7) */

enum { PART_F_ACTIVE = 1, PART_F_MONO = 2, PART_F_DX7 = 4, PART_F_COARSE = 8,
       PART_F_PENDING = 16, PART_F_DRUM = 32, PART_F_RX_PC = 64, PART_F_MUTE = 128 };

/* run-time-only params of part_set_param (6.2). WP-06-1 handles only the per-part
 * SET_PART_* low byte 0x10 (rx_ch); the rest are added by WP-06-2 .. WP-06-7. */
enum { PART_P_RX_CH = 0x10,
       PART_P_LEVEL = 0x13, PART_P_PAN = 0x14, PART_P_REV_SEND = 0x15, PART_P_DLY_SEND = 0x16,
       PART_P_BEND_RANGE = 0x17, PART_P_TUNE = 0x19, PART_P_MONO = 0x1A, PART_P_GLIDE = 0x1B,
       PART_P_GLIDE_ON = 0x1C, PART_P_RX_PC = 0x1D, PART_P_LOCK = 0x1F,   /* low bytes of SET_PART_* (6.10); 0x11, 0x12 (bank, program) are not wired */
       PART_P_RESET_CTRL = 0x80, PART_P_ALL_NOTES_OFF = 0x81, PART_P_PROG_FAILED = 0x82,
       PART_P_PROGRAM_REQ = 0x83, PART_P_FM_COMPAT = 0x84, PART_P_MUTE = 0x85,
       PART_P_DRUM = 0x86 };   /* idea B4: 1 = the part plays drums in GM mode (GS / XG message; gm_set_drum_part) */

/* Lock bits (idea 4, SET_PART_LOCK, PART_P_LOCK). While a bit is set, the song's messages for that item are
 * ignored on this part (counted as ignored); the panel's own rows still change it. Local keys are not locked.
 *   SOUND:  program change (Cn) and bank select (CC0, CC32)
 *   VOLUME: CC7 only. CC11 (expression) still works: it can only lower the level CC7 and LEVEL allow, so a
 *           song keeps its swells and fades but can never make the part louder than the lock.
 *   PAN:    CC10
 *   BEND:   data entry (CC6) while RPN 0 (pitch-bend range) is selected */
enum { PART_LOCK_SOUND = 1, PART_LOCK_VOLUME = 2, PART_LOCK_PAN = 4, PART_LOCK_BEND = 8, PART_LOCK_ALL = 15 };

/* AUDIO writes it (exceptions in 6.2). All fields are 8-bit or 32-bit. */
struct part {
    const fm_patch_t *patch;   /* the patch the next note of this part uses */
    fm_ctrl_t  ctrl;           /* section 4's per-part control block */
    fm_lfo_t   lfo;
    fm_modin_t modin;
    fm_patch_t *buf[2];        /* two static buffers; buf[active] is the part's own patch */
    uint8_t  active;           /* 0 or 1 */
    uint8_t  prog, bank_msb, bank_lsb;
    uint32_t pend_gen;
    uint32_t pend_block;
    uint8_t  rx_ch;            /* 0..15, or PART_CH_OFF */
    uint8_t  flags;            /* PART_F_* */
    int8_t   transpose;        /* -24..+24 semitones */
    int8_t   tune_cents;       /* -100..+100 */
    uint8_t  level, vol, expr, pan;
    uint8_t  send_rev, send_dly;
    uint8_t  mod, breath, foot, at;
    uint8_t  pedal;
    uint8_t  porta_on, glide;
    uint8_t  bend_range;
    uint8_t  rpn_msb, rpn_lsb;
    uint32_t bend;             /* 0..16383, centre 8192 */
    uint8_t  mono_n, mono_cur, mono_vel, mono_up;
    uint8_t  mono_keys[16];
    uint8_t  lock;             /* PART_LOCK_* bits: the song's messages for these are ignored (idea 4) */
    uint8_t  gm_set;           /* General MIDI per part: 0 = not a GM part, else the GM bank it plays from (1..4). AUDIO writes, in part_gm_class() only; MAIN may read it (R4 single byte) */
    uint8_t  snd_ask;          /* PART_ASK_* bits: a song's own message set this send above 0. Cleared by the user's row, controller 121 and a GM reset (whose standard reverb never counts). AUDIO writes, MAIN may read it (R4) */
};
#define PART_ASK_REV      1u
#define PART_ASK_DLY      2u
typedef struct part part_t;

/* General MIDI per part (handover/gm-per-channel-plan-1206.md). A part is a GM part exactly when it plays from one of
 * the GM sets, section 5 banks 1 (GM on DX7 sounds), 2 (DMXOPL), 3 (Sonivox), 4 (private set), 6 (Apogee; not in the
 * PC engine package, FMX_PORTABLE). Bank 5 between them is a DX7 bank. */
#define PART_BANK_GM_LO   1u
#define PART_BANK_GM_HI   4u
#ifdef FMX_PORTABLE
#define FMX_APOGEE        0u
#else
#define FMX_APOGEE        1u
#endif
#define PART_BANK_APOGEE  6u
#define PART_GM(p)        ((p)->gm_set != 0u)
static inline FMX_ALWAYS_INLINE uint32_t part_bank_is_gm(uint32_t bank5) { return ((bank5 >= PART_BANK_GM_LO && bank5 <= PART_BANK_GM_HI) || (FMX_APOGEE != 0u && bank5 == PART_BANK_APOGEE)); }   /* ctx: ANY (pure) */
/* USER CHOICE U1 (open, not decided): a song's other bank numbers (Roland GS / Yamaha XG variation and effect banks,
 * which part_bank_from_midi() maps to PART_BANK_NONE) on a GM part. 1 = (a, recommended) the part keeps its GM set;
 * 0 = (b) the change is ignored as before (a load of bank 255 is requested and fails; the part keeps its sound). */
#define PART_GM_OTHER_BANKS_KEEP_SET  1
/* USER CHOICE U2 (open, not decided): a part on a General MIDI set. 0 = (a, recommended, built) its operator edits and
 * STORE are refused, as in GM MODE; 1 = (b) editable, copied when editing starts: NOT BUILT (setting 1 changes nothing). */
#define GM_PART_EDITABLE  0

void           part_init_all(void);           /* ctx: INIT */
void           part_handle_event(const midi_ev_t *ev);    /* ctx: AUDIO. WP-06-2 */
const part_t  *part_get(uint8_t idx);         /* ctx: AUDIO. NULL if idx >= PART_MAX */
void           part_set_param(uint8_t idx, uint8_t param, int32_t value);  /* ctx: AUDIO. WP-06-1: PART_P_RX_CH only */
fm_patch_t    *part_patch_shadow(uint8_t idx);/* ctx: MAIN. NULL while the shadow is not free (6.7, WP-06-7) */
void           part_set_global(uint16_t id, int32_t value);   /* ctx: AUDIO. WP-06-1: SET_PART_COUNT only */

void           part_task(void);               /* ctx: MAIN. WP-06-6, part_main.c: serves program requests (6.7) */

/* WP-06-1 additions: the part count and the channel tables (6.3). */
uint8_t        part_count(void);              /* ctx: AUDIO. parts 0..n-1 are active */
uint8_t        part_ch_first(uint8_t ch);     /* ctx: AUDIO. first active part on MIDI channel ch (0..15), or PART_NONE */
uint32_t       part_ch_mask(uint8_t ch);      /* ctx: AUDIO. bit p set = active part p listens on ch; 0 for ch > 15 */

/* WP-06-2 additions (part_event.c). part_handle_event() is declared above. */
enum { PART_OWN_EXT = 0, PART_OWN_LOCAL = 1 };   /* who an event came from (ownership rule, 7.5) */
enum { PART_P_TRANSPOSE = 0x18 };                /* low byte of SET_PART_TRANSPOSE; part_set_param should forward it */
void           part_apply(uint8_t idx, const midi_ev_t *ev, uint8_t own);   /* ctx: AUDIO. one event to one part (6.4) */
void           part_panic(void);                  /* ctx: AUDIO. every part: all sound off, sustain up, key lists cleared */
void           part_set_transpose(uint8_t idx, int32_t value);   /* ctx: AUDIO. clamps to -24..24; releases held notes first on a change */
void           part_set_keys_part(uint8_t part);  /* ctx: AUDIO. the part local events play; default 0 (WP-07 replaces the variable) */
FMX_RAMCODE void part_set_patch_ptr(uint8_t idx, const fm_patch_t *p);   /* ctx: AUDIO. WP-10-8: p = the part's patch from now on (GM bank); NULL = back to the part's own buf[active]. Resets the part's LFO to it */
part_t        *part_mut(uint8_t idx);            /* ctx: AUDIO. writable part for parts' own files; NULL if idx >= PART_MAX */
/* WP-09-5 glue (parts.c). part_quantum_tick() is declared in voice_pool.h (the render loop calls it). */
void           part_note_start(uint8_t idx);      /* ctx: AUDIO. fm_lfo_keydown() of the part, just before vpool_note_on */

/* WP-06-7 (part_mono.c, 6.8): the note path of a mono part. n is the transposed note. */
void           part_mono_note_on(part_t *p, uint8_t idx, uint8_t n, uint8_t vel);   /* ctx: AUDIO */
void           part_mono_note_off(part_t *p, uint8_t idx, uint8_t n);               /* ctx: AUDIO */

/* WP-06-6 additions (6.7): program change, patch swap and holding notes back.
 * part_patch.c is the AUDIO side, part_main.c the MAIN side (it reads voices with preset_load()). */
#include "../control/control.h"   /* ctl_cmd_t */
#define PART_DEFER_MS        20u  /* PROVISIONAL: waits for gate G-06-1 (20 or 40 ms) */
#define PART_DEFER_BLOCKS     7u  /* PART_DEFER_MS in 128-sample blocks of 2.9 ms, rounded up */
#define PART_SHADOW_QUIET_MS 10u  /* the shadow is free this long after MAIN saw its swap */
#define PART_SWAP_DIRECT  0x100u  /* swap values from part_request_patch() are >= this */
/* request word g_part_prog_req[p]: (gen << 24) | (direct << 21) | (bank_msb << 14) | (bank_lsb << 7) | prog;
 * with direct = 1, bits 7..20 hold a section 5 bank number instead. gen runs 1..255; 0 = none yet. */
#define PART_REQ_GEN(w)     ((uint32_t)(w) >> 24)
#define PART_REQ_DIRECT(w)  (((uint32_t)(w) >> 21) & 1u)
#define PART_REQ_BANK(w)    (((uint32_t)(w) >> 7) & 0x3FFFu)
#define PART_REQ_MSB(w)     (((uint32_t)(w) >> 14) & 0x7Fu)
#define PART_REQ_LSB(w)     (((uint32_t)(w) >> 7) & 0x7Fu)
#define PART_REQ_PROG(w)    ((uint32_t)(w) & 0x7Fu)
extern volatile uint32_t g_part_prog_req[PART_MAX];   /* AUDIO writes, MAIN reads */
extern volatile uint32_t g_part_swap_gen[PART_MAX];   /* AUDIO writes, MAIN reads */

/* Live state per part for the MIDI channel monitor (handover/channel-monitor-design-1205.md, step 1).
 * Bank: the section 5 bank number the part plays from now (written at each program request, AUDIO).
 * Activity: the sound path only stores bytes (start: raises g_part_act_vel to the note's velocity; end:
 * counts g_part_act_end up); the screen task turns them into a bar with part_live_activity(). */
extern volatile uint8_t g_part_live_bank[PART_MAX];   /* AUDIO writes, MAIN reads; PART_BANK_NONE = none */
extern volatile uint8_t g_part_act_vel[PART_MAX];     /* AUDIO raises, MAIN clears */
extern volatile uint8_t g_part_act_end[PART_MAX];     /* AUDIO counts (wraps), MAIN compares */
static inline FMX_ALWAYS_INLINE void part_act_start(uint8_t idx, uint8_t vel)   /* ctx: AUDIO. a note started on the part */
{
    if (vel > g_part_act_vel[idx]) g_part_act_vel[idx] = vel;
}
static inline FMX_ALWAYS_INLINE void part_act_end(uint8_t idx)   /* ctx: AUDIO. a note (or all notes) ended on the part */
{
    g_part_act_end[idx] = (uint8_t)(g_part_act_end[idx] + 1u);
}
FMX_RAMCODE uint8_t part_live_bank(uint8_t part);                /* ctx: MAIN. section 5 bank number the part plays from (GM mode: the GM set; 255 = none or part >= PART_MAX) */
uint8_t part_live_activity(uint8_t part, uint32_t now_ms);   /* ctx: MAIN (screen task). bar 0..8: loudest held note's velocity in 8 steps, fading out over PART_ACT_FADE_MS after the notes end */
#define PART_ACT_FADE_MS  500u

/* AUDIO side (part_patch.c) */
void  part_patch_reset(void);                       /* ctx: INIT. empty ring, request and swap words 0; after part_init_all() */
void  part_program_change(uint8_t idx, uint8_t prog);   /* ctx: AUDIO. the Cn row (6.4, 6.7) */
FMX_RAMCODE void  part_program_direct(uint8_t idx, int32_t value);  /* ctx: AUDIO. PART_P_PROGRAM_REQ: value (bank << 7) | program */
FMX_RAMCODE void  part_gm_class(uint8_t idx, uint8_t newset);       /* ctx: AUDIO. the one place gm_set changes: newset 0 = not GM, 1..4 = the GM bank. Ends drum/melodic voices, pedal, DX7 flags, native bank table as the plan's section 1 says */
int   part_defer_note(uint8_t idx, const midi_ev_t *ev);/* ctx: AUDIO. 1 = note event held back while the patch loads */
void  part_defer_drop(uint8_t idx);                 /* ctx: AUDIO. drop the part's held-back notes; PART_NONE = every part's */
FMX_RAMCODE void  part_patch_swap(uint8_t idx, uint32_t value); /* ctx: AUDIO. CTL_PART_PATCH_SWAP: flip buffers, LFO, replay */
FMX_RAMCODE void  part_prog_failed(uint8_t idx, uint32_t value);/* ctx: AUDIO. PART_P_PROG_FAILED: as the swap, without the flip */
void  part_block_tick(uint32_t block_no);           /* ctx: AUDIO. once per block, step 2 after ctlq_apply(): time-out */
void  part_ctl_swap(const ctl_cmd_t *cmd);          /* ctx: AUDIO. handler for CTL_PART_PATCH_SWAP */
void  part_ctl_param(const ctl_cmd_t *cmd);         /* ctx: AUDIO. handler for CTL_PART_PARAM (others go to part_set_param) */

/* MAIN side (part_main.c) */
void  part_main_init(void);                         /* ctx: INIT. MAIN-side state */
int   part_request_program(uint8_t idx, uint32_t bank, uint8_t prog); /* ctx: MAIN. panel/bridge: 0 posted, -1 queue full */
int   part_request_patch(uint8_t idx, const fm_patch_t *src);         /* ctx: MAIN. 0 posted, -1 shadow busy or queue full */

/* Patch source (part_main.c): section 5's preset_load() */
const uint8_t *part_src_voice(uint32_t bank, uint8_t prog);      /* ctx: MAIN. 128 packed bytes (valid until the next call), or NULL for an empty slot */

/* Section 5 bank numbers (5.2) as the parts see them. part_bank_from_midi() is the same mapping as
 * preset_bank_from_midi() (a test checks all 16,384 pairs); it lives here so RAM code can use it.
 * PART_BANK_MAX is the top bank number, the limit of SET_PART_BANK (slot banks 8..79). */
#define PART_BANK_MAX   79u
#define PART_BANK_NONE  255u
static inline FMX_ALWAYS_INLINE uint32_t part_bank_from_midi(uint32_t msb, uint32_t lsb)   /* ctx: ANY (pure) */
{
    if (msb == 0u) return 0u;
    if (msb == 1u && lsb < 48u) return 8u + lsb;
    if (msb == 2u && lsb < 24u) return 56u + lsb;
    if (msb == 3u && lsb >= 1u && lsb <= 5u + FMX_APOGEE) return lsb;   /* built-in banks 1 (GM converted), 2 (DMXOPL), 3 (Sonivox), 4 (a private sound set), 5 (example extended DX7 sounds, step 9 piece G), 6 (Apogee) */
    return PART_BANK_NONE;
}
/* the section 5 bank number a request word asks for (PART_BANK_NONE = none) */
#define PART_REQ_BANK5(w)   (PART_REQ_DIRECT(w) ? PART_REQ_BANK(w) : part_bank_from_midi(PART_REQ_MSB(w), PART_REQ_LSB(w)))

/* WP-06-3 (part_cc.c, part_ctrl.c). part_ctrl.c is the only user of fm_ctrl_t / fm_lfo_t / fm_modin_t. */
void           part_ctrl_init(part_t *p);         /* ctx: INIT. section 4 defaults, bend range 2, LFO wave from the patch */
void           part_ctrl_tick(part_t *p);         /* ctx: AUDIO. once per quantum */
void           part_ctrl_push(part_t *p);         /* ctx: AUDIO. part_t controller fields -> ctrl and modin, then fm_ctrl_mod() */
void           part_cc(part_t *p, uint8_t idx, uint8_t cc, uint8_t val);   /* ctx: AUDIO. controllers outside 64, 120, 123-127 */
void           part_pressure(part_t *p, uint8_t val);                       /* ctx: AUDIO. Dn */
void           part_bend(part_t *p, uint8_t lsb, uint8_t msb);              /* ctx: AUDIO. En */
int            part_cc_param(uint8_t idx, uint8_t param, int32_t value);    /* ctx: AUDIO. params 0x80, 0x81, 0x85; 1 = handled */


/* WP-06-8 (part_dx7.c, 6.9): the DX7 behaviour mode. Everything is AUDIO. */
void           part_dx7_set(uint16_t id, int32_t value);     /* ctx: AUDIO. SET_PART_DX7_MODE, _STRICT_OVF, _STRICT_CC */
uint8_t        part_dx7_vel(const part_t *p, uint8_t vel);   /* ctx: AUDIO. level 2: 32 velocity steps; else unchanged */
int            part_dx7_cc_blocked(const part_t *p, uint8_t cc);   /* ctx: AUDIO. 1 = strict controllers ignore this one (only a part with PART_F_DX7) */
uint8_t        part_dx7_prog(const part_t *p, uint8_t prog);       /* ctx: AUDIO. strict controllers: program change 0..63 (only a part with PART_F_DX7) */
void           part_dx7_block_tick(void);                    /* ctx: AUDIO. part_block_tick() calls it: strict overflow */

/* WP-06-5 (part_mvol.c): master-volume SysEx, MAIN side (6.6). */
uint32_t       part_mvol_from_14bit(uint32_t v);    /* ctx: ANY. 0..16383 -> Q15 (square law, 16383 -> 32768) */
void           part_sysex_master_volume(uint8_t lsb, uint8_t msb);   /* ctx: MAIN. nothing when SET_PART_MVOL_SYX is 0 */
void           part_mvol_reset(void);               /* ctx: MAIN. factor back to 1.0 (mode change, GM On, reset action) */
void           part_mvol_poll(void);                /* ctx: MAIN. every pass: resets on IGNORE and on a DX7 mode change */
uint32_t       part_mvol_q15(void);                /* ctx: MAIN. the factor last asked for */

/* WP-06-4 (part_gain.c): the square-law part gain of 6.5. */
extern uint32_t PART_GAIN_SQ[128];                  /* round((v/127)^2 * 32768); filled by part_gain_init() */
void           part_gain_init(void);                /* ctx: INIT. part_init_all() calls it */
uint32_t       part_gain_q15(uint32_t level, uint32_t vol, uint32_t expr);   /* ctx: AUDIO. at most 32768 */
void           part_gain_apply(const part_t *p, uint8_t idx);                /* ctx: AUDIO. mixer_set_gain() of the part */

#endif
