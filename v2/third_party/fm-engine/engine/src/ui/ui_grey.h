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
/* ui_grey.h - which settings rows are drawn in grey (T16, project decision of 24 Dec 2026). Own code. Included by ui_screen.c only.
 *
 * One line per condition: the rows lo..hi apply only while setting `ctl` has a value whose bit is set in `on`
 * (bit 31 = 31 and above), or, when `alt` is not 0, while setting `alt` has a value of `alt_on`. A row with several lines
 * needs all of them; the first one that fails gives the help page's sentence. ctl = 0: the row is not wired.
 * A grey row still works: it can be selected, its help opened and its value changed (PROVISIONAL, as is the wording). */
#ifndef UI_GREY_H
#define UI_GREY_H
#include "../settings/settings.h"

#define UI_V(n)     (1u << (n))
#define UI_V_NOT(n) (~(1u << (n)))
typedef struct { uint16_t lo, hi, ctl, alt; uint32_t on, alt_on; const char *why; } ui_grey_t;

static const ui_grey_t s_grey[] = {
    /* not built yet */
    { SET_GM_QUALITY, SET_GM_QUALITY, 0, 0, 0, 0,                             "GREY: NOT BUILT YET, IT CHANGES NOTHING" },
    { 0x0554u, 0x0554u, 0, 0, 0, 0,                                           "GREY: ONLY STOCK IS BUILT SO FAR" },
    /* MIDI */
    { SET_MIDI_WAIT_LIMIT_MS, SET_MIDI_WAIT_LIMIT_MS, SET_MIDI_FULL_MODE, 0, UI_V(0), 0,        "GREY: USED ONLY WHEN QUEUE FULL IS WAIT" },
    { SET_MIDI_NOTEOFF_PROT, SET_MIDI_NOTEOFF_PROT, SET_MIDI_FULL_MODE, 0, UI_V_NOT(0), 0,      "GREY: NOT USED WHEN QUEUE FULL IS WAIT" },
    { SET_MIDI_STEADY_DELAY, SET_MIDI_STEADY_DELAY, SET_MIDI_TIMING, 0, UI_V(1), 0,             "GREY: ONLY WHEN MIDI TIMING IS STEADY" },
    { SET_MIDI_PROC_TIME, SET_MIDI_PROC_PROTECT, SET_MIDI_PROC_MODEL, 0, UI_V(1), 0,            "GREY: USED ONLY WHEN PROCESS MODEL IS ON" },
    { SET_MIDI_PROC_PROTECT, SET_MIDI_PROC_PROTECT, SET_MIDI_NOTEOFF_PROT, SET_MIDI_FULL_MODE, UI_V(1), UI_V(0), "GREY: ONLY WHEN NOTE-OFF PROTECT IS ON" },   /* WAIT always protects */
    /* voices, DX7, remote, tests */
    { SET_VOICE_GOV_HIGH_PCT, SET_VOICE_GOV_HIGH_PCT, SET_VOICE_GOV, 0, UI_V(1), 0,             "GREY: ONLY WHEN AUTO VOICE LIMIT IS ON" },
    { SET_PART_DX7_STRICT_OVF, SET_PART_DX7_STRICT_CC, SET_PART_DX7_MODE, 0, UI_V_NOT(0), 0,    "GREY: NOT USED WHILE DX7 MODE IS OFF" },
    { SET_AUTH_ASK, SET_AUTH_ASK, SET_AUTH_REMOTE, 0, UI_V(1), 0,                               "GREY: USED ONLY WHEN REMOTE IS ON" },
    { SET_DIAG_SLOW_SECS, SET_DIAG_SLOW_SECS, SET_DIAG_SLOW_PCT, 0, UI_V_NOT(0), 0,             "GREY: NOT USED WHILE SLOW PERCENT IS 0" },
    /* volume ceiling and speaker */
    { SET_FX_FINAL_LIM, SET_FX_FINAL_LIM, SET_AUDIO_LIMITER, 0, UI_V_NOT(0), 0,                 "GREY: NOT USED: VOLUME CEILING IS OFF" },
    { SET_AUDIO_CEIL_OFS, SET_AUDIO_CEIL_OFS, SET_AUDIO_LIMITER, 0, UI_V_NOT(0), 0,             "GREY: NOT USED: VOLUME CEILING IS OFF" },
    { SET_AUDIO_VC_KNEE, SET_AUDIO_VC_KNEE, SET_AUDIO_LIMITER, SET_SPK_LIMITER, UI_V(2), UI_V(2) | UI_V(3), "GREY: USED ONLY BY THE SATURATE MODES" },
    { SET_SPK_MODE, SET_SPK_STRENGTH, SET_SPK_OUTPUT, 0, UI_V_NOT(2), 0,                        "GREY: SPEAKER OUTPUT IS HEADPHONES" },
    { SET_SPK_TEST, SET_SPK_TONE_FOLLOW, SET_SPK_OUTPUT, 0, UI_V_NOT(2), 0,                     "GREY: OUTPUT IS ON HEADPHONES" },   /* at most 30: SPEAKER LIMITER's long help leaves only the bottom line */
    { SET_SPK_STRENGTH, SET_SPK_STRENGTH, SET_SPK_MODE, 0, UI_V(1), 0,                          "GREY: ONLY WHEN SPEAKER MODE IS MANUAL" },
    { SET_SPK_TONE_FOLLOW, SET_SPK_TONE_FOLLOW, SET_SPK_MODE, SET_SPK_TEST, UI_V_NOT(0), UI_V_NOT(0), "GREY: NOT USED WHILE SPEAKER MODE IS OFF" },
    { SET_SPK_LIM_SPLIT, SET_SPK_LIM_SLOPE, SET_SPK_LIMITER, 0, UI_V(1) | UI_V(3) | UI_V(5), 0, "GREY: NOT USED BY THIS SPEAKER LIMITER" },
    /* LOOK-AHEAD stays white: it delays the speaker in every mode (spk_blim.c). ATTACK, HOLD and RELEASE also belong
       to VOLUME CEILING's LIMIT on the speaker (spk_vlim_step); ATTACK only without look-ahead (stage_step). */
    { SET_SPK_LIM_ATTACK, SET_SPK_LIM_ATTACK, SET_SPK_LIM_LOOK, 0, UI_V(0), 0,                  "GREY: ONLY WHEN LOOK-AHEAD IS OFF" },
    { SET_SPK_LIM_ATTACK, SET_SPK_LIM_ATTACK, SET_SPK_LIMITER, SET_AUDIO_LIMITER, UI_V(1) | UI_V(3) | UI_V(4) | UI_V(5), UI_V(1), "GREY: NO LIMITER IS SWITCHED ON" },
    { SET_SPK_LIM_CLIP, SET_SPK_LIM_CLIP, SET_SPK_LIMITER, 0, UI_V(4) | UI_V(5), 0,             "GREY: NOT USED BY THIS SPEAKER LIMITER" },
    { SET_SPK_LIM_HOLD, SET_SPK_LIM_RELEASE, SET_SPK_LIMITER, SET_AUDIO_LIMITER, UI_V(1) | UI_V(3) | UI_V(4) | UI_V(5), UI_V(1), "GREY: NO LIMITER IS SWITCHED ON" },
    { SET_SPK_LIM_BASS_OFS, SET_SPK_LIM_BASS_OFS, SET_SPK_LIMITER, 0, UI_V(1) | UI_V(3) | UI_V(5), 0, "GREY: NOT USED BY THIS SPEAKER LIMITER" },
    /* effects: EFFECTS BYPASS skips all six; an effect's own values, and the sends, need the effect ON */
    { 0x0500u, 0x055Fu, SET_FX_BYPASS, 0, UI_V(0), 0,                         "GREY: EFFECTS BYPASS IS ON" },
    { 0x0501u, 0x050Fu, 0x0500u, 0, UI_V(1), 0,                               "GREY: THE DISTORTION IS OFF" },
    { 0x0511u, 0x051Fu, 0x0510u, 0, UI_V(1), 0,                               "GREY: THE FILTER IS OFF" },
    { 0x0521u, 0x052Fu, 0x0520u, 0, UI_V(1), 0,                               "GREY: THE PHASER IS OFF" },
    { 0x0531u, 0x053Fu, 0x0530u, 0, UI_V(1), 0,                               "GREY: THE CHORUS IS OFF" },
    { 0x0541u, 0x054Fu, 0x0540u, 0, UI_V(1), 0,                               "GREY: THE DELAY IS OFF" },
    { 0x0551u, 0x055Fu, 0x0550u, 0, UI_V(1), 0,                               "GREY: THE REVERB IS OFF" },
    { SET_PART_REV_SEND, SET_PART_DLY_SEND, SET_FX_BYPASS, 0, UI_V(0), 0,     "GREY: EFFECTS BYPASS IS ON" },
    { SET_PART_REV_SEND, SET_PART_REV_SEND, 0x0550u, 0, UI_V(1), 0,           "GREY: THE REVERB IS OFF" },
    { SET_PART_DLY_SEND, SET_PART_DLY_SEND, 0x0540u, 0, UI_V(1), 0,           "GREY: THE DELAY IS OFF" },
    /* GLIDE and GLIDE TIME stay white: they work only in mono, but a song can switch mono (CC 126) and glide (CC 65) on
       in the part without changing the rows MONO and GLIDE (part_event.c, part_cc.c) */
    /* equalizer: the master switch, then per band: a band that is OFF; GAIN only for PEAK and the two shelves */
    { SET_EQ_B_TYPE(0), SET_EQ_B_Q(7), SET_EQ_ON, 0, UI_V(1), 0,              "GREY: THE EQUALIZER IS OFF" },
#define UI_GREY_BAND(b) \
    { SET_EQ_B_FREQ(b), SET_EQ_B_Q(b), SET_EQ_B_TYPE(b), 0, UI_V_NOT(0), 0,   "GREY: THIS BAND'S TYPE IS OFF" }, \
    { SET_EQ_B_GAIN(b), SET_EQ_B_GAIN(b), SET_EQ_B_TYPE(b), 0, UI_V(1) | UI_V(2) | UI_V(3), 0, "GREY: THIS BAND'S TYPE HAS NO GAIN" }
    UI_GREY_BAND(0), UI_GREY_BAND(1), UI_GREY_BAND(2), UI_GREY_BAND(3),
};
#define UI_GREY_N ((uint8_t)(sizeof s_grey / sizeof s_grey[0]))

/* ctx: MAIN */
static uint32_t grey_bit(uint16_t id, uint8_t part)
{
    int32_t v = (id & 0xFFF0u) == 0x0210u ? set_get_p(id, part) : set_get(id);   /* 0x0210..0x021F: one value per part */
    return 1u << (v < 0 ? 0 : v > 31 ? 31 : v);
}
/* The sentence that says why row id is grey, or NULL when it applies. part: for the per-part rows. ctx: MAIN */
static const char *ui_grey_why(uint16_t id, uint8_t part)
{
    uint8_t i;
    for (i = 0; i < UI_GREY_N; i++) {
        const ui_grey_t *g = &s_grey[i];
        if (id < g->lo || id > g->hi) continue;
        if (g->ctl != 0u && (grey_bit(g->ctl, part) & g->on) != 0u) continue;
        if (g->alt != 0u && (grey_bit(g->alt, part) & g->alt_on) != 0u) continue;
        return g->why;
    }
    return 0;
}
#endif
