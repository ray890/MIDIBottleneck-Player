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
/* ui_theme.h - screen colours (WP-13-4). PROVISIONAL: the colour values are placeholders for the
 * framework; the final look is the user's decision (gate G-13-1). Own code.
 *
 * RGB565 BYTE ORDER lives in this one macro. UI_PIXEL(v) turns a plain RGB565 value into the
 * 16-bit word placed in the band buffer. The host and the default device assumption keep the
 * value as is; if the device panel needs the two bytes swapped, define UI_LCD_BYTESWAP (one place,
 * no other change). Every colour below and every colour handed to ui_gfx_* is already a UI_PIXEL
 * value. */
#ifndef UI_THEME_H
#define UI_THEME_H
#include <stdint.h>

#define UI_RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xF8) >> 3)))
/* Bug fix (4 Dec 2026, user: the waveform "is normally the cyan colour", the 40 dB volume pop-up shows "purple"): the panel
   shows every colour with its two bytes swapped (pink 255,128,255 appeared cyan; yellow appeared purple; cyan appeared yellow,
   which is why the user read the volume colours as "backwards"). So the swap is on for every build. ESTIMATE from those
   reports, not yet seen on the panel by the main session. */
#define UI_LCD_BYTESWAP 1
#ifdef UI_LCD_BYTESWAP
#define UI_PIXEL(v) ((uint16_t)((((v) & 0xFF) << 8) | (((v) >> 8) & 0xFF)))
#else
#define UI_PIXEL(v) ((uint16_t)(v))
#endif

/* colour pairs: index = attr bits 0..2 */
#define UI_C_NORMAL 0
#define UI_C_DIM    1
#define UI_C_TITLE  2
#define UI_C_VALUE  3
#define UI_C_WARN   4
#define UI_C_OK     5
#define UI_C_GRAPH  6
#define UI_C_OFF    7
#define UI_PAIRS    8
/* Feature C2: settings rows with a risky value (ui_risky). PROVISIONAL: the user's to approve. The idea
 * named orange; all 8 colour pairs are taken (3 attribute bits), so the existing warning pair is used. */
#define UI_C_RISKY  UI_C_WARN

#define UI_BG_RGB     UI_PIXEL(UI_RGB565(0, 0, 0))
#define UI_FG_NORMAL  UI_PIXEL(UI_RGB565(255, 255, 255))
#define UI_FG_DIM     UI_PIXEL(UI_RGB565(128, 128, 128))
#define UI_FG_TITLE   UI_PIXEL(UI_RGB565(255, 200, 0))
#define UI_FG_VALUE   UI_PIXEL(UI_RGB565(0, 220, 255))
#define UI_FG_WARN    UI_PIXEL(UI_RGB565(255, 64, 64))
#define UI_FG_CLIP    UI_PIXEL(UI_RGB565(255, 0, 0))      /* build 36: the Home wave while it reaches full scale (pure red, RGB565 0xF800) */
#define UI_FG_OK      UI_PIXEL(UI_RGB565(64, 255, 64))
#define UI_FG_GRAPH   UI_PIXEL(UI_RGB565(24, 255, 230))   /* the cyan the user has always seen (was 255,128,255 shown byte-swapped) */
#define UI_FG_OFF     UI_PIXEL(UI_RGB565(64, 64, 64))
#define UI_BG_TILE    UI_PIXEL(UI_RGB565(40, 46, 50))      /* an effects tile that is off (docs/ui-review-1224, R249) */
#define UI_FG_VCEIL   UI_PIXEL(UI_RGB565(255, 255, 0))    /* 4 Dec (R186 Colour2, delegated): the Home wave while VOLUME CEILING acts (real yellow) */
/* the pair table (foreground, background) is in ui_draw.c: g_ui_pair_fg[], g_ui_pair_bg[] */

#endif
