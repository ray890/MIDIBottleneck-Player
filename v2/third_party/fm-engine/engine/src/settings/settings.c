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
/* settings.c - values, get/put with clamping, pending bits, defaults (13.7). WP-13-2.
   A put never talks to AUDIO: it stores, marks the setting pending and sets the dirty flag;
   set_task() (set_apply.c) delivers it. No allocation. */
#include "settings.h"
#include "../core/fmx_attrs.h"
#include "../boot/boot_safe.h"

#define ML_WEAK __attribute__((weak))

/* Safe mode (17.5): factory values, except these two. Neither is ever stored. */
#define SET_SAFE_VOICES     8      /* VOICE LIMIT: start value and most that can be set */
#define SET_SAFE_VOL_RANGE  1      /* VOLUME RANGE: 60 dB, the quieter one below full volume (PROVISIONAL, the user is asked; 0 = 40 dB, the factory value) */

uint8_t g_set_src;
uint8_t g_set_remote;
static uint8_t  s_tmp[(SET_MAX_ROWS + 7u) / 8u];           /* bit per table row: temporary (O-15-3) */
static uint16_t s_ptmp[PART_MAX_];                         /* bit per slot of a part: temporary */
static int32_t  s_kept[SET_MAX_ROWS] FMX_POOL;             /* the kept value of a temporary row */
static int16_t  s_pkept[PART_MAX_][SET_PART_SLOTS] FMX_POOL;
#define SET_PAIR ((uint16_t)((1u << (SET_PART_BANK & 15u)) | (1u << (SET_PART_PROGRAM & 15u))))
#define TMP(row) ((s_tmp[(row) >> 3] >> ((row) & 7u)) & 1u)

/* ctx: MAIN. Weak: rc_settings.c provides the allowance of an allowed computer. */
ML_WEAK int set_remote_budget(void) { return 1; }

int32_t  g_set_val[SET_MAX_ROWS];
int16_t  g_set_part[PART_MAX_][SET_PART_SLOTS];
uint8_t  g_set_pend[SET_MAX_ROWS];
uint16_t g_set_ppend[PART_MAX_];
uint16_t g_set_npend;
uint8_t  g_set_dirty;
uint8_t  g_set_gm_req;
uint32_t g_set_chg;

/* ctx: MAIN. Weak: set_store.c (WP-13-3) provides the autosave timer. */
ML_WEAK void set_store_task(void) { }

/* Section 5's hook for per-part changes (13.7); a weak stub until section 5 provides it. */
ML_WEAK void preset_session_mark_dirty(void) { }   /* ctx: MAIN. stub */

/* ctx: MAIN */
int32_t set_clamp(const set_desc_t *d, int32_t v)
{
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    if (d->id == (uint16_t)SET_MIDI_WAIT_LIMIT_MS && v > 0 && v < 50)
        v = 50;                                        /* blueprint 8.11: 0 (no limit) or 50-5,000 ms (L2) */
    else if (d->id == (uint16_t)SET_SPK_BASS_FREQ)
        v = d->min + ((v - d->min + 25) / 50) * 50;    /* nearest of 200/250/300/350/400 Hz (L3); v >= min here */
    else if (d->id == (uint16_t)SET_VOICE_CAP && v > SET_SAFE_VOICES && boot_is_safe())
        v = SET_SAFE_VOICES;
    return v;
}

/* ctx: MAIN. The panel's knob step: cur + clicks, clamped; a step that lands in the wait limit's gap
 * (1..49 ms) jumps over it: down gives 0, up gives 50 (blueprint 8.11), so 0 stays reachable. */
int32_t set_step(const set_desc_t *d, int32_t cur, int32_t clicks)
{
    int32_t v = cur + clicks;
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    if (d->id == (uint16_t)SET_MIDI_WAIT_LIMIT_MS && v > 0 && v < 50)
        v = clicks < 0 ? 0 : 50;
    /* USB AUDIO's third value (SPEAKER EQ, user R102) is only offered while speaker correction is on (SPEAKER MODE
       not off): stepping up stops at EQUALIZER. Already on it (set while correction was on): left as it is until
       stepped down; the audio then acts as EQUALIZER. */
    if (d->id == (uint16_t)SET_AUDIO_USB_TAP && v == 2 && cur != 2 && set_get((uint16_t)SET_SPK_MODE) == 0)
        v = 1;
    /* GM MODE (step 5): MIXED (2) is a state the row shows, never a value to ask for. A step up stops at ON;
       from MIXED a step up stays MIXED (the caller sends nothing), a step down gives ON, two give OFF. */
    if (d->id == (uint16_t)SET_GM_MODE && v == 2 && cur != 2)
        v = 1;
    return v;
}

/* ctx: MAIN */
static uint16_t set_row(const set_desc_t *d) { return (uint16_t)(d - g_set_desc); }

/* ctx: MAIN */
static void set_mark_global(uint16_t row)
{
    if (!g_set_pend[row]) { g_set_pend[row] = 1u; g_set_npend++; }
}

/* ctx: MAIN */
static void set_mark_part(uint8_t part, uint8_t nib)
{
    uint16_t bit = (uint16_t)(1u << nib);
    if (!(g_set_ppend[part] & bit)) { g_set_ppend[part] = (uint16_t)(g_set_ppend[part] | bit); g_set_npend++; }
}

/* ctx: INIT. Every value to its default; nothing pending. */
void set_fill_defaults(void)
{
    uint16_t i;
    uint8_t p;
    for (i = 0; i < g_set_desc_count; i++) {
        const set_desc_t *d = &g_set_desc[i];
        if (d->flags & SET_F_PER_PART) {
            for (p = 0; p < PART_MAX_; p++) g_set_part[p][d->id & 15u] = (int16_t)d->def;
        } else {
            g_set_val[i] = set_clamp(d, d->def);           /* the default itself, except safe mode's voice limit */
            if (d->id == (uint16_t)SET_AUDIO_VOL_RANGE && boot_is_safe()) g_set_val[i] = SET_SAFE_VOL_RANGE;
        }
        g_set_pend[i] = 0;
    }
    /* The default receive channel of a part is its own number (6.10). */
    for (p = 0; p < PART_MAX_; p++) g_set_part[p][SET_PART_RX_CH & 15u] = (int16_t)p;
    for (p = 0; p < PART_MAX_; p++) { g_set_ppend[p] = 0; s_ptmp[p] = 0; }
    for (i = 0; i < sizeof s_tmp; i++) s_tmp[i] = 0;
    g_set_npend = 0; g_set_src = SET_SRC_LOCAL; g_set_remote = 0;
}

/* ctx: MAIN */
int32_t set_val_saved(uint16_t row) { return TMP(row) ? s_kept[row] : g_set_val[row]; }
/* ctx: MAIN */
int16_t set_part_saved(uint8_t part, uint8_t slot)
{
    return ((s_ptmp[part] >> slot) & 1u) ? s_pkept[part][slot] : g_set_part[part][slot];
}

/* ctx: MAIN */
int set_is_temp(uint16_t id, uint8_t part)
{
    const set_desc_t *d = set_desc(id);
    if (!d) return 0;
    if (d->flags & SET_F_PER_PART) return (part < PART_MAX_ && ((s_ptmp[part] >> (id & 15u)) & 1u)) ? 1 : 0;
    return TMP((uint16_t)(d - g_set_desc)) ? 1 : 0;
}

/* ctx: MAIN */
void set_temp_keep_parts(void)
{
    uint8_t p, any = 0u;
    for (p = 0; p < PART_MAX_; p++) { if (s_ptmp[p]) any = 1u; s_ptmp[p] = 0; }
    g_set_remote &= (uint8_t)~2u;
    if (any) { g_set_dirty = 1; g_set_chg++; preset_session_mark_dirty(); }
}

/* ctx: MAIN */
void set_temp_keep(void)
{
    uint16_t i;
    uint8_t any = 0u;
    if (set_get(SET_AUTH_UNRESTRICTED) != 0) return;       /* a test's values are never kept (R251) */
    for (i = 0; i < sizeof s_tmp; i++) { if (s_tmp[i]) any = 1u; s_tmp[i] = 0; }
    if (any) { g_set_dirty = 1; g_set_chg++; }
    set_temp_keep_parts();
    g_set_remote = 0;
}

/* ctx: INIT. WP-13-3 replaces it with defaults + load. */
ML_WEAK int set_init(void)
{
    set_fill_defaults();
    g_set_dirty = 0;
    return 0;
}

/* ctx: MAIN. WP-13-3 replaces it. Makes every setting pending (so it reaches the engine) and dirty. */
ML_WEAK void set_defaults(void)
{
    set_fill_defaults();
    set_apply_all();
    g_set_dirty = 1;
}

/* ctx: MAIN. stub until WP-13-3 */
ML_WEAK void set_save_request(void) { }

/* ctx: MAIN */
int  set_dirty(void) { return g_set_dirty ? 1 : 0; }
/* ctx: MAIN */
void set_dirty_clear(void) { g_set_dirty = 0; }

/* ctx: MAIN */
int32_t set_get(uint16_t id)
{
    const set_desc_t *d = set_desc(id);
    if (!d) return 0;
    if (d->flags & SET_F_PER_PART) return g_set_part[0][id & 15u];
    return g_set_val[set_row(d)];
}

/* ctx: MAIN */
int32_t set_get_p(uint16_t id, uint8_t part)
{
    const set_desc_t *d = set_desc(id);
    if (!d || part >= PART_MAX_) return 0;
    if (d->flags & SET_F_PER_PART) return g_set_part[part][id & 15u];
    return g_set_val[set_row(d)];   /* a global value read through the part call */
}

/* R193: SPEAKER LIMITER's six modes as the speaker ceiling's value (0 off, 1 LIMIT, 2 SATURATE); the bass limiter is
   on in the odd modes. OFF, BASS ONLY, SATURATE, BASS LIMIT + SATURATE, FULL RANGE, MULTI-BAND. */
static const uint8_t SPK_LIM_CEIL[6] = { 0u, 0u, 2u, 2u, 1u, 1u };
/* ctx: ANY. The mode with this bass limiter (0/1) and speaker ceiling (0/1/2; above 2 counts as 2) */
int32_t set_spk_lim_mode(int32_t bass, int32_t ceil)
{
    return (ceil == 0 ? 0 : (ceil == 1 ? 4 : 2)) + (bass != 0 ? 1 : 0);
}

/* ctx: MAIN/INIT. SPEAKER LIMITER (0x070B) is the saved setting; BASS LIMIT (0x0707) and SPEAKER CEILING (0x0708)
   are its two halves, kept as hidden never-saved rows that carry the value to the audio side (hook_spk). Copies the
   halves into them; mark = 1 marks a changed one pending (set_put), 0 only writes (set_init: everything follows). */
void set_spk_lim_sync(int mark)
{
    const set_desc_t *dm = set_desc(SET_SPK_LIMITER), *d;
    int32_t m, v;
    uint16_t k;
    if (!dm) return;
    m = g_set_val[set_row(dm)];
    if (m < 0 || m > 5) m = 5;
    for (k = 0u; k < 2u; k++) {
        d = set_desc(k == 0u ? (uint16_t)SET_SPK_BASS_LIMIT : (uint16_t)SET_SPK_CEILING);
        if (!d) continue;
        v = k == 0u ? (m & 1) : (int32_t)SPK_LIM_CEIL[m];
        if (g_set_val[set_row(d)] != v) {
            g_set_val[set_row(d)] = v;
            if (mark) set_mark_global(set_row(d));
        }
    }
}

/* ctx: MAIN */
int set_put(uint16_t id, int32_t value)
{
    const set_desc_t *d;
    uint16_t row;
    int32_t v;
    if (id == (uint16_t)SET_SPK_BASS_LIMIT || id == (uint16_t)SET_SPK_CEILING) {
        /* the old ids (remote commands of builds 30/31): change that half of SPEAKER LIMITER. Bass: any non-zero is
           on. Ceiling: 0 off, 1 LIMIT, 2 or more SATURATE (R193; old commands only sent 0 and 1) */
        int32_t m = set_get(SET_SPK_LIMITER), b, c;
        if (m < 0 || m > 5) m = 5;
        b = m & 1; c = (int32_t)SPK_LIM_CEIL[m];
        if (id == (uint16_t)SET_SPK_BASS_LIMIT) b = value != 0 ? 1 : 0;
        else c = value <= 0 ? 0 : (value == 1 ? 1 : 2);
        value = set_spk_lim_mode(b, c);
        id = (uint16_t)SET_SPK_LIMITER;
    }
    d = set_desc(id);
    if (!d) return SET_E_ID;
    if (d->flags & SET_F_PER_PART) return SET_E_PART;
    row = set_row(d);
    v = set_clamp(d, value);
    /* GM MODE's MIXED is only shown. A request for it changes nothing and is never stored: a stored 2 would do
       nothing at the next start-up, so an "all General MIDI" set-up would be lost at power-off (12-06). */
    if (id == (uint16_t)SET_GM_MODE && v == 2) return SET_OK;
    if (!(d->flags & SET_F_NOSAVE) || g_set_src == SET_SRC_TEMP) {   /* a never-saved row is marked too, so that it can be restored */
        uint8_t bit = (uint8_t)(1u << (row & 7u)), *t = &s_tmp[row >> 3];
        if (g_set_src == SET_SRC_TEMP) {                   /* starts no save */
            if (!(*t & bit)) { s_kept[row] = g_set_val[row]; *t |= bit; }
            if (v == s_kept[row]) *t &= (uint8_t)~bit;     /* back at the kept value: nothing temporary left */
        } else {
            *t &= (uint8_t)~bit;
            if (g_set_src == SET_SRC_KEEP) g_set_remote |= 1u; else g_set_remote &= (uint8_t)~1u;
            g_set_dirty = 1; g_set_chg++;
        }
    }
    g_set_val[row] = v;
    set_mark_global(row);
    if (id == (uint16_t)SET_SPK_LIMITER) set_spk_lim_sync(1);
    if (id == (uint16_t)SET_GM_MODE) g_set_gm_req = 1u;   /* asked for now, not a re-delivery of the stored value */
    return SET_OK;
}

/* ctx: MAIN. apply 0 = the value is only noted, not handed on again. */
static int put_part(uint16_t id, uint8_t part, int32_t value, int apply)
{
    const set_desc_t *d = set_desc(id);
    uint8_t n = (uint8_t)(id & 15u), temp;
    uint16_t bit = (uint16_t)(1u << n), row;
    int32_t v;
    if (!d) return SET_E_ID;
    if (!(d->flags & SET_F_PER_PART) || part >= PART_MAX_) return SET_E_PART;
    v = set_clamp(d, value);
    row = (bit & SET_PAIR) ? SET_PAIR : bit;               /* BANK and PROGRAM are kept or temporary together */
    temp = (uint8_t)(g_set_src == SET_SRC_TEMP);
    if (g_set_src == SET_SRC_LOCAL && (bit & SET_PAIR))    /* see SET_SRC_* in settings.h: the app's copy of the live voice */
        temp = (uint8_t)(((s_ptmp[part] & SET_PAIR) && v == g_set_part[part][n]) || (set_is_temp(SET_GM_MODE, 0) && set_get(SET_GM_MODE) != 0));
    if (!(d->flags & SET_F_NOSAVE)) {
        if (temp) {
            if (!(s_ptmp[part] & bit)) { s_pkept[part][n] = g_set_part[part][n]; s_ptmp[part] |= bit; }
            if (v == s_pkept[part][n]) s_ptmp[part] &= (uint16_t)~bit;
        } else {
            s_ptmp[part] &= (uint16_t)~row;
            if (g_set_src == SET_SRC_KEEP) g_set_remote |= 3u; else g_set_remote &= (uint8_t)~3u;
            g_set_dirty = 1; g_set_chg++;
            preset_session_mark_dirty();
        }
    }
    g_set_part[part][n] = (int16_t)v;
    if (apply) set_mark_part(part, n);
    return SET_OK;
}

/* ctx: MAIN. Stores a per-part value its owner already has (N29): shown and saved like a put, but not delivered; a
   delivery of the row still waiting is taken back. */
int set_store_p(uint16_t id, uint8_t part, int32_t value)
{
    uint16_t bit = (uint16_t)(1u << (id & 15u));
    if (set_get_p(id, part) != value) {
        int r = set_put_p(id, part, value);
        if (r != SET_OK) return r;
    }
    if (part < PART_MAX_ && (g_set_ppend[part] & bit)) { g_set_ppend[part] = (uint16_t)(g_set_ppend[part] & ~bit); g_set_npend--; }
    return SET_OK;
}

/* ctx: MAIN */
int set_put_p(uint16_t id, uint8_t part, int32_t value) { return put_part(id, part, value, 1); }

/* ctx: MAIN */
void set_note_program(uint8_t part, int32_t bank, int32_t prog)
{
    (void)put_part((uint16_t)SET_PART_BANK, part, bank, 0);
    (void)put_part((uint16_t)SET_PART_PROGRAM, part, prog, 0);
}

/* ctx: MAIN */
void set_keep_voice(uint8_t part)
{
    if (part >= PART_MAX_ || !(s_ptmp[part] & SET_PAIR) || (set_is_temp(SET_GM_MODE, 0) && set_get(SET_GM_MODE) != 0)) return;
    s_ptmp[part] &= (uint16_t)~SET_PAIR;
    g_set_remote &= (uint8_t)~3u;
    g_set_dirty = 1; g_set_chg++;
    preset_session_mark_dirty();
}

#if FMX_UNRESTRICTED
/* ctx: MAIN. Puts the kept value back as a temporary change: that clears the mark, delivers it and starts no save. */
void set_temp_restore(void)
{
    uint16_t i;
    uint8_t p, src = g_set_src;
    g_set_src = SET_SRC_TEMP;
    for (i = 0; i < g_set_desc_count; i++) {
        const set_desc_t *d = &g_set_desc[i];
        if (d->flags & SET_F_PER_PART) {
            uint8_t n = (uint8_t)(d->id & 15u);
            for (p = 0; p < PART_MAX_; p++)
                if ((s_ptmp[p] >> n) & 1u) (void)set_put_p(d->id, p, s_pkept[p][n]);
        } else if (TMP(i)) (void)set_put(d->id, s_kept[i]);
    }
    g_set_src = src;
}
#endif

/* ctx: MAIN */
void set_apply_all(void)
{
    uint16_t i;
    uint8_t p;
    for (i = 0; i < g_set_desc_count; i++) {
        const set_desc_t *d = &g_set_desc[i];
        if (d->flags & SET_F_PER_PART) {
            for (p = 0; p < PART_MAX_; p++) set_mark_part(p, (uint8_t)(d->id & 15u));
        } else {
            set_mark_global(i);
        }
    }
}

/* ctx: MAIN. Like set_apply_all, for one group only (id >> 8 == group); used on leaving GM mode (10.2.1). */
void set_apply_group(uint8_t group)
{
    uint16_t i;
    uint8_t p;
    for (i = 0; i < g_set_desc_count; i++) {
        const set_desc_t *d = &g_set_desc[i];
        if ((uint8_t)(d->id >> 8) != group) continue;
        if (d->flags & SET_F_PER_PART) {
            for (p = 0; p < PART_MAX_; p++) set_mark_part(p, (uint8_t)(d->id & 15u));
        } else {
            set_mark_global(i);
        }
    }
}

/* ctx: MAIN */
int set_pending(uint16_t id, uint8_t part)
{
    const set_desc_t *d = set_desc(id);
    if (!d) return 0;
    if (d->flags & SET_F_PER_PART) return (part < PART_MAX_ && (g_set_ppend[part] >> (id & 15u)) & 1u) ? 1 : 0;
    return g_set_pend[set_row(d)] ? 1 : 0;
}

/* ctx: MAIN */
uint16_t set_pending_count(void) { return g_set_npend; }
