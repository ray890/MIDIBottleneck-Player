/* SPDX-License-Identifier: GPL-3.0-only */
/* fm_ctrl.h - per-part controllers and the compatibility word (WP-04-9, blueprint
 * sections 4.5 and 4.6). Behaviour of dx7synth.c (defaults, apply_mod, refresh_modulation)
 * and of the pitch-bend lines of dx7note.c. Proven by test_fm_ctrl.c.
 */
#ifndef FM_CTRL_H
#define FM_CTRL_H

#include <stdint.h>
#include "fmx_attrs.h"
#include "fm_lfo.h"

/* index into fm_modin_t arrays */
enum { FM_SRC_WHEEL = 0, FM_SRC_BREATH = 1, FM_SRC_FOOT = 2, FM_SRC_AT = 3 };
/* route bits */
enum { FM_ROUTE_PITCH = 1, FM_ROUTE_AMP = 2, FM_ROUTE_EG = 4 };

/* compatibility flags (4.6): set = stock behaviour */
enum {
    FM_COMPAT_ONSET    = 1u << 0,
    FM_COMPAT_KEYSYNC  = 1u << 1,
    FM_COMPAT_FBMEM    = 1u << 2,
    FM_COMPAT_DETUNE   = 1u << 3,   /* reserved until G-04-3 */
    FM_COMPAT_ATVIB    = 1u << 4,
    FM_COMPAT_WHEELPMS = 1u << 5,
    FM_COMPAT_VELSCALE = 1u << 6
};

/* fm_ctrl_t.flags */
enum { FM_CTRL_F_COARSE = 1, FM_CTRL_F_OWNCOMPAT = 2 };

/* The settings id (4.6: group SET_G_FM = 0x0E). firmware/src/settings/settings.h has the
   group but not this id yet, so it is defined here until section 4's settings entry lands. */
#ifndef SET_FM_COMPAT
#define SET_FM_COMPAT 0x0E00
#endif

/* The compatibility word every part follows at start-up: the three flags the blueprint
   table marks "set" (DETUNE, WHEELPMS, VELSCALE). ONSET and KEYSYNC wait for G-04-1. */
#define FM_COMPAT_DEFAULT (FM_COMPAT_DETUNE | FM_COMPAT_WHEELPMS | FM_COMPAT_VELSCALE)

/* value 0..127; route = FM_ROUTE_* bits; range 0..100 */
typedef struct { uint8_t value[4], route[4], range[4]; } fm_modin_t;

typedef struct fm_ctrl fm_ctrl_t;
struct fm_ctrl {
    int32_t  lfo_val, lfo_delay;   /* Q24 0..1<<24; written by fm_ctrl_tick */
    int32_t  pitchbase;            /* bend + master tune, logfreq units; written by fm_ctrl_tick */
    int32_t  mastertune;           /* logfreq units: 1<<24 per octave */
    int32_t  pitchbend;            /* 0..16383, centre 8192 */
    uint32_t compat;               /* FM_COMPAT_* in force for this part */
    uint8_t  bend_up, bend_dn;     /* semitones 0..24 */
    uint8_t  pitch_mod, amp_mod, eg_mod;   /* written by fm_ctrl_mod */
    uint8_t  opswitch;             /* live operator mute, default 0x3F */
    uint8_t  flags;                /* FM_CTRL_F_* */
    uint8_t  pad;
};                                 /* 32 bytes */

/* The global compatibility word. Reaches the parts at the next fm_ctrl_tick. */
FMX_RAMCODE void fm_set_compat(uint32_t flags);                         /* ctx: AUDIO */
FMX_RAMCODE uint32_t fm_get_compat(void);                               /* ctx: AUDIO */

/* Aftertouch -> pitch only if FM_COMPAT_ATVIB is set in the global word. Ranges 100;
   wheel -> pitch, breath -> amplitude, foot -> amplitude. Values: wheel 0, breath 127,
   foot 127, aftertouch 0 (the stock defaults). */
FMX_RAMCODE void fm_modin_defaults(fm_modin_t *m);                      /* ctx: AUDIO */

/* Stock defaults (dx7synth.c init_instance): bend 8192, ranges 12, opswitch 0x3F,
   mastertune 0, flags 0, compat = global word; *m = defaults; modulation computed.
   The LFO state is zeroed (the caller sets the wave with fm_lfo_set). */
FMX_RAMCODE void fm_ctrl_init(fm_ctrl_t *c, fm_lfo_t *l, fm_modin_t *m); /* ctx: AUDIO */

/* = refresh_modulation: pitch_mod, amp_mod, eg_mod from *m. */
FMX_RAMCODE void fm_ctrl_mod(fm_ctrl_t *c, const fm_modin_t *m);        /* ctx: AUDIO */

/* Once per quantum per part: lfo_val, lfo_delay, pitchbase, compat. */
FMX_RAMCODE void fm_ctrl_tick(fm_ctrl_t *c, fm_lfo_t *l);               /* ctx: AUDIO */

#endif /* FM_CTRL_H */
