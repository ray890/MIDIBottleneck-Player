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
/* ui.h - screens, menus, lights (section 13). */
#ifndef UI_H
#define UI_H
#include "../core/fmx_types.h"
#include "../core/fmx_attrs.h"
typedef struct { uint8_t type; uint8_t id; int16_t value; } ui_ev_t;   /* 4 bytes (13-ui.md) */
void ui_init(void);                           /* ctx: INIT */
void ui_task(void);                           /* ctx: MAIN */
void ui_show_parts(void);                     /* ctx: MAIN. opens the Parts page on the selected channel's part (no button of its own since R249) */
void ui_show_eq(void);                        /* ctx: MAIN. opens the Equalizer page (no button of its own since R249) */
uint8_t ui_channel(void);                     /* ctx: MAIN. the selected channel 0..15 (channel monitor step 2) */
uint8_t ui_played_part(void);                 /* ctx: MAIN. the part the keys play (first part on the selected channel), 0xFF = none */
int     ui_select_channel(uint8_t ch);        /* ctx: MAIN. the Channels page calls it; 0 ok, -1 refused; shows NO PART when none listens */
const char *ui_mon_line(uint8_t n);           /* ctx: MAIN. line n (0..11) of the monitor page's small text, for tests */
uint8_t ui_page_id(uint8_t *count);           /* ctx: MAIN. the page shown and how many there are. For tests */
uint8_t ui_help_line(uint8_t n, char *out);   /* ctx: MAIN. line n of the help panel's small text into out (SET_HELP_COLS + 1 bytes); 0 = none. For tests */
FMX_RAMCODE int ui_input_push(ui_ev_t ev);               /* ctx: PUMP. 0 = queued, -1 = full */
void ui_confirm(uint8_t what);                /* ctx: MAIN */

/* ---- WP-13-4: display framework (ui_draw.c). Added only; nothing above changed. ---- */
#include "ui_theme.h"
#define UI_COLS 30u
#define UI_ROWS 15u
#define UI_PIX_W 240u
#define UI_PIX_H 240u
#define UI_BAND_H 16u
#define UI_FONT_GLYPHS 111u
/* cell attribute: bits 0..2 colour pair, bit 3 inverse, bits 4..6 large-text quarter
 * (0 = normal; 4 top-left, 5 top-right, 6 bottom-left, 7 bottom-right) */
#define UI_A_INV 0x08u
#define UI_A_BIG_TL 0x40u
#define UI_A_BIG_TR 0x50u
#define UI_A_BIG_BL 0x60u
#define UI_A_BIG_BR 0x70u
/* symbol character codes (font table index 95 + (code - 0x80)) */
#define UI_SYM_UP 0x80
#define UI_SYM_DOWN 0x81
#define UI_SYM_LEFT 0x82
#define UI_SYM_RIGHT 0x83
#define UI_SYM_BOX_FULL 0x84
#define UI_SYM_BOX_EMPTY 0x85
#define UI_SYM_STAR 0x86
#define UI_SYM_NOTE 0x87
#define UI_SYM_BATTERY 0x88
#define UI_SYM_SPEAKER 0x89
#define UI_SYM_PHONES 0x8A
#define UI_SYM_BAR1 0x8B
#define UI_SYM_BAR2 0x8C
#define UI_SYM_BAR4 0x8D
#define UI_SYM_BAR6 0x8E
#define UI_SYM_BAR8 0x8F
/* ui_fmt_int flags */
#define UI_FMT_ZERO 0x01u   /* pad with zeros instead of spaces */
#define UI_FMT_SIGN 0x02u   /* always write the sign (+ or -)   */
#define UI_FMT_LEFT 0x04u   /* left-align, pad on the right     */

typedef struct { uint8_t ch; uint8_t attr; } ui_cell_t;   /* 2 bytes; 450 cells = 900 bytes */
extern const uint8_t ui_font8x16[UI_FONT_GLYPHS][16];     /* generated: ui_font8x16.c */

void ui_draw_init(void);                                    /* ctx: INIT. clears all cells, marks all 15 rows dirty */
void ui_puts(uint8_t col, uint8_t row, const char *s, uint8_t attr);      /* ctx: MAIN. clips at column 30 */
void ui_puts_big(uint8_t col, uint8_t row, const char *s, uint8_t attr);  /* ctx: MAIN. rows row and row + 1, 2 cells per character */
void ui_put_val(uint8_t col, uint8_t row, uint8_t width, int32_t v, uint8_t attr);   /* ctx: MAIN. right-aligned integer; the set_desc_t form waits for the settings service */
void ui_clear_rows(uint8_t first, uint8_t last);            /* ctx: MAIN. blank (space, normal) rows first..last */
void ui_fmt_int(char *dst, int32_t v, uint8_t width, uint8_t flags);      /* ctx: ANY. width characters + NUL; '#' fill if too long */
void ui_set_cell(uint8_t col, uint8_t row, uint8_t ch, uint8_t attr);     /* ctx: MAIN. one cell; no change = no dirty mark */
ui_cell_t ui_get_cell(uint8_t col, uint8_t row);            /* ctx: MAIN. blank cell for out-of-range */
uint16_t ui_dirty_rows(void);                               /* ctx: MAIN. 15-bit mask, bit n = row n */
void ui_mark_dirty(uint8_t row);                            /* ctx: MAIN. e.g. a page whose graphic changed */
void ui_set_gfx(uint16_t gfx_rows, void (*draw_band)(uint8_t row, uint16_t *band));   /* ctx: MAIN. graphic rows and their callback (NULL = text only) */
/* "Not yet saved" cue (R113; R208, user: "Lets replace the dot with an asterisk, in the same row."): a grey
 * asterisk character "*" (8 x 16 pixels) in text row 0, just left of the TEST mark (column 25), drawn over the
 * cells by the composer itself (not a character cell, not the page's graphic callback). ui_screen.c shows it
 * from a change until the automatic save has written it. The names keep "dot" for history. */
#define UI_DOT_W 8
#define UI_DOT_X ((int16_t)((UI_COLS - 5u) * 8u))         /* pixels 200..207, directly left of the TEST mark */
#define UI_DOT_Y 0
void ui_set_dot(uint8_t on);                                /* ctx: MAIN. no change = no dirty mark */
uint8_t ui_dot(void);                                       /* ctx: MAIN. 1 = the dot is shown */
void ui_compose_row(uint8_t row, uint16_t *band);         /* ctx: MAIN. 30 cells to 240 x 16 pixels, then draw_band() if the row is graphic */
int  ui_draw_flush(void);                                   /* ctx: MAIN. lowest dirty row (four strips), or about as many pixels of marked tiles, in turns; returns a row it sent, -1 if nothing waits */
/* tiles of 16 x 4 pixels, for a live picture that changes only in places: strip = pixel row / 4, bit n = pixel columns
 * 16 n .. 16 n + 15. A tile is composed like its text row (cells, then the row's graphic callback). */
#define UI_TILE_W   16u
#define UI_TILES    (UI_PIX_W / UI_TILE_W)                  /* 15 */
#define UI_TILES_ALL ((uint16_t)((1u << UI_TILES) - 1u))
#define UI_STRIPS   (UI_PIX_H / 4u)                         /* 60 */
void ui_mark_tiles(uint8_t strip, uint16_t tiles);          /* ctx: MAIN */
int  ui_tiles_pending(void);                                /* ctx: MAIN. 1 = marked tiles are still waiting to be sent */
void ui_gfx_spans(uint16_t *band, uint8_t row, const uint8_t lo[UI_PIX_W], const uint8_t hi[UI_PIX_W], uint16_t rgb);   /* ctx: MAIN. for each pixel column x the screen rows lo[x]..hi[x] (lo > hi: none); clipped to the piece being composed */
void ui_gfx_line(uint16_t *band, uint8_t row, int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t rgb);   /* ctx: MAIN. screen pixels, clipped to band row */
void ui_gfx_box(uint16_t *band, uint8_t row, int16_t x, int16_t y, int16_t w, int16_t h, uint16_t rgb);       /* ctx: MAIN. filled; clipped to band row */
/* small text: 5 x 7 glyphs in 6 x 8 cells (ui_font6x8.c), 40 columns x 30 rows on the screen */
#define UI_FONT6X8_GLYPHS 95u
extern const uint8_t ui_font6x8[UI_FONT6X8_GLYPHS][8];   /* flash; bits 4..0 = columns, bit 4 leftmost */
void ui_gfx_text(uint16_t *band, uint8_t row, int16_t x, int16_t y, const char *s, uint16_t rgb);             /* ctx: MAIN. the same with the 8 x 16 font (the effects tiles) */
void ui_gfx_text_small(uint16_t *band, uint8_t row, int16_t x, int16_t y, const char *s, uint16_t rgb);       /* ctx: MAIN. (x,y) = top-left of the first cell, screen pixels; only set pixels are drawn; clipped to the strip being composed */

/* live wave picture (ui_wave.c): UI_WAVE_N points, one per 2 screen pixels, each -127..127, made from
 * UI_WAVE_SNAP scope samples (the newest samples of the output, oldest first). The first UI_WAVE_SEARCH
 * samples are searched for rising crossings (with hysteresis); UI_WAVE_SNAP = UI_WAVE_SEARCH + UI_WAVE_N + 1.
 * The search spans 23 ms, so a tone down to 44 Hz always has a crossing in it. prev = the trace now on
 * screen (or NULL): of several crossings, the one whose trace matches prev best is taken, so a rich tone
 * does not jump between them. */
#define UI_WAVE_N 120u
#define UI_WAVE_SEARCH 256u
#define UI_WAVE_SNAP (UI_WAVE_SEARCH + UI_WAVE_N + 1u)
void ui_wave_trace(const int16_t snap[UI_WAVE_SNAP], const int16_t *prev, int16_t out[UI_WAVE_N]);   /* ctx: MAIN. pure */

/* ---- WP-13-5: input layer (ui_input.c). Added only; nothing above changed. ---- */
#include "ui_panel.h"
enum { UI_EV_NONE = 0, UI_EV_KEY_DOWN = 1, UI_EV_KEY_UP = 2,   /* id = key index 0..26          */
       UI_EV_BTN_DOWN = 3, UI_EV_BTN_UP = 4,                   /* id = UI_BTN_*                 */
       UI_EV_ENC = 5,                                          /* id = UI_ENC_*, value = clicks */
       UI_EV_BTN_HOLD = 6 };                                   /* made in MAIN, never queued    */
#define UI_Q_LEN        64u      /* g_uiq: spsc ring of ui_ev_t, 256 bytes, PUMP -> MAIN (rule R3) */
#define UI_Q_ENC_LIMIT  48u      /* encoder events are pushed only while fewer are waiting         */
#define UI_HOLD_MS      600u
#define UI_ACCEL_WINDOW_MS 100u
#define UI_ACCEL_CLICKS    8u
#define UI_ACCEL_FACTOR    4
/* value of a UI_EV_BTN_UP made by ui_input_next() (open choice of WP-13-5, see its report):
 * 0 = a plain press, run the press action; 1 = the button was used as a modifier (a key or
 * knob event arrived while it was down), no press action; 2 = a hold event was already made. */
enum { UI_UP_PLAIN = 0, UI_UP_MODIFIER = 1, UI_UP_AFTER_HOLD = 2 };

#include "../core/spsc.h"
extern spsc_t g_uiq;                 /* the ring itself (64 slots of ui_ev_t); PUMP pushes, MAIN pops */
extern volatile uint32_t g_ui_btn;   /* debounced button word of 13.2 (bit = UI_BTN_*), written by ui_scan_tick() (PUMP) */
FMX_RAMCODE uint32_t ui_keys_modifier(void);     /* ctx: PUMP. g_ui_btn & UI_MOD_MASK (13.2). A plain function, not inline: section 7's test defines its own */

void ui_input_init(void);                 /* ctx: INIT. empties g_uiq, clears all input state; ui_init() must call it (WP-13-6) */
void ui_scan_tick(void);                  /* ctx: PUMP. buttons and encoders; once per 1 kHz tick after keys_scan_tick() */
int  ui_input_pop(ui_ev_t *ev);           /* ctx: MAIN. raw pop of g_uiq: 0 = got one, -1 = empty */
int  ui_input_next(ui_ev_t *ev);          /* ctx: MAIN. next event for the pages: pops g_uiq, makes UI_EV_BTN_HOLD, applies the modifier rule and acceleration; 0 = got one, -1 = none */
uint32_t fmx_app_pot_get(void);           /* ctx: MAIN. defined in app.c: the volume knob (0..4096) as the pump last read it; one aligned word */
void ui_input_set_accel(uint8_t on);     /* ctx: MAIN. SET_UI_ACCEL: 0 switches acceleration off everywhere */
void ui_input_enc_accel(uint8_t enc, uint8_t on);   /* ctx: MAIN. a page field switches acceleration off (0) or on (1) for one encoder */
#endif
