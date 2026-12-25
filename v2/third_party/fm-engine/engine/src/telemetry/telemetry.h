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
/* telemetry.h - counters, block timing, status report (section 16).
   WP-16-1: the counter table and the three write calls. Other WP-16 packages add the rest. */
#ifndef TELEMETRY_H
#define TELEMETRY_H
#include "../core/fmx_types.h"
#include "tele_ids_gen.h"   /* generated from tele_ids.def: TELE_AUDIO_BLOCKS ... and TELE_MAX_WRITER_INIT */

#define TELE_ID_COUNT      0xA0
#define TELE_MAX_FIRST     0x70
#define TELE_MAX_COUNT     16
#define TELE_GAUGE_FIRST   0x80
#define TELE_TOTAL2_FIRST  0x90

/* The one table of counters. Each word has exactly one writing context (rules R3, R4). */
typedef struct {
    volatile uint32_t c[TELE_ID_COUNT];
    volatile uint32_t reset_gen;   /* bumped by tele_reset() (16.4); writers clear their max words when it changes */
    volatile uint32_t win_bank;    /* window bank (16.3) */
    volatile uint32_t block_seq;   /* +1 at every tele_block_end() (16.2); written by AUDIO only */
    /* WP-16-3 (16.3, 16.4). Each cell is written by the context that writes the counter. */
    volatile uint32_t win[2][TELE_MAX_COUNT]; /* window cells: peaks of each bank */
    volatile uint8_t  win_ack[3];  /* [TELE_W_*] the bank that writer uses; written by that writer */
    volatile uint8_t  reset_ack[3];/* [TELE_W_*] low byte of reset_gen that writer has handled */
} tele_t;
extern tele_t g_tele;
extern const uint8_t tele_max_writer[TELE_MAX_COUNT];   /* TELE_W_* of each max counter 0x70..0x7F */

typedef struct tele_snapshot tele_snapshot_t; /* 104 bytes; defined by section 16 (16.5) */
void tele_init(void);                         /* ctx: INIT */
void tele_block_begin(void);                  /* ctx: AUDIO */
void tele_block_end(void);                    /* ctx: AUDIO */
void tele_snapshot(tele_snapshot_t *out);     /* ctx: MAIN */
void tele_task(void);                         /* ctx: MAIN */
void tele_reset(void);                        /* ctx: MAIN */

/* ctx: the counter's writer. A total: g_tele.c[id] += add (wraps at 2^32). id < 0x70 or >= 0x90. */
static inline FMX_ALWAYS_INLINE void tele_count(uint8_t id, uint32_t add) { g_tele.c[id] += add; }
/* ctx: the gauge's writer. Stores the value now. id 0x80..0x8F. */
static inline FMX_ALWAYS_INLINE void tele_set(uint8_t id, uint32_t v) { g_tele.c[id] = v; }
void tele_max(uint8_t id, uint32_t v);        /* ctx: the counter's writer. Raises a max word 0x70..0x7F, never lowers it */

/* WP-16-2: block and PUMP timing (16.2). */
#define TELE_PUMP_LIMIT_T24  720u             /* 30 us at 24 MHz (section 1.2) */
uint32_t tele_block_t0(void);                 /* ctx: AUDIO. the stamp tele_block_begin() took (sections 8, 9) */
uint32_t tele_prev_block_ticks(void);         /* ctx: AUDIO. the previous block's measured length */
uint32_t tele_block_lead(void);               /* ctx: AUDIO. time of this block already gone when tele_block_begin() ran, and time lost unseen */
uint8_t  tele_prev_block_late(void);          /* ctx: AUDIO. 1 = the previous block came too late for the audio hardware */
/* The same two on the load clock (hal.h), for the governor. Without FMX_LOAD_CLOCK they are the two above. */
#ifdef FMX_LOAD_CLOCK
uint32_t tele_load_block_t0(void);            /* ctx: AUDIO. hal_load_ticks24() at this block's start */
uint32_t tele_load_prev_block_ticks(void);    /* ctx: AUDIO. the previous block's length on the load clock */
void tele_load_restart(void);                 /* ctx: INIT. a port's restart: forget the previous block's length */
#else
#define tele_load_block_t0 tele_block_t0
#define tele_load_prev_block_ticks tele_prev_block_ticks
#endif
void tele_pump_begin(void);                   /* ctx: PUMP. first call of the PUMP hook */
void tele_pump_end(void);                     /* ctx: PUMP. last call of the PUMP hook */

/* WP-16-3: windows, reset, snapshot (16.3, 16.4, 16.5). */
#define TELE_WRITERS      3u                  /* TELE_W_AUDIO, TELE_W_PUMP, TELE_W_MAIN */
#define TELE_WIN_MS       10u                 /* tele_task() runs tele_win_collect() this often */
#define TELE_WIN_SKIP_MS  100u                /* a writer silent this long is skipped */
#define TELE_WIN_USERS    5u                  /* 0..3 = BR_T_USB, BR_T_TRS, BR_T_BLE, BR_T_CDC */
#define TELE_WIN_UI       4u                  /* the screen's "last full second" user */
#define TELE_AVG_MAX_MS   170000u             /* average load valid below this gap (16.2) */

void tele_win_enter(uint8_t writer);          /* ctx: the writer (AUDIO, PUMP or MAIN). follows a bank change of 16.3 */
void tele_win_collect(void);                  /* ctx: MAIN. every TELE_WIN_MS, from tele_task() */
void tele_win_take(uint8_t user, uint32_t out[TELE_MAX_COUNT]); /* ctx: MAIN. copies and zeroes the row */
uint32_t tele_get(uint8_t id);                /* ctx: MAIN. total minus baseline; max since reset; gauge now */
void tele_get_range(uint8_t first, uint8_t n, uint32_t *dst); /* ctx: MAIN. n <= 32, one consistent copy */
uint16_t tele_pct_x10(uint32_t ticks);        /* ctx: MAIN. ticks * 1000 / AUDIO_BLOCK_TICKS24, capped 9,999 */
void tele_second(void);                       /* ctx: MAIN. every 1,000 ms from tele_task(): last-second figures */
void tele_second_clear(void);                 /* ctx: MAIN. used by tele_reset() */

struct tele_snapshot {
    uint32_t seq;              /* g_tele.block_seq at the copy */
    uint32_t uptime_ms;        /* hal_ms() */
    uint32_t queue_depth;      /* evq_count(&g_evq_ext) */
    uint32_t queue_peak;       /* TELE_EVQ_PEAK since reset */
    uint32_t rx_total;         /* sum of TELE_MIDI_RX_NOTE_ON .. _RX_SYSEX */
    uint32_t accepted;         /* TELE_EVQ_ACCEPTED */
    uint32_t handled;          /* TELE_EVQ_HANDLED */
    uint32_t drop_note_on;     /* TELE_MIDI_DROP_NOTE_ON */
    uint32_t drop_release;     /* TELE_MIDI_DROP_RELEASE (0 under the note-based rules) */
    uint32_t drop_other;       /* TELE_MIDI_DROP_OTHER + TELE_MIDI_DROP_PAIRED_OFF */
    uint32_t drop_local;       /* TELE_EVQ_LOCAL_FULL */
    uint32_t sysex_damaged;    /* TELE_MIDI_SYSEX_DAMAGED */
    uint32_t midi_seen_ms;     /* hal_ms() when rx_total last changed */
    uint16_t voices, voice_cap, voice_peak;  /* TELE_VOICE_ACTIVE, TELE_GOV_CAP, TELE_VOICE_PEAK */
    uint16_t slow_pct;         /* TELE_SLOW_PCT */
    uint32_t stolen;           /* TELE_VOICE_STOLEN (an audible voice was cut off) */
    uint32_t reused;           /* TELE_VOICE_REUSED (a silent tail was taken over) */
    uint32_t gov_shed;         /* TELE_GOV_SHED */
    uint32_t late_blocks;      /* TELE_AUDIO_OVERRUN */
    uint32_t gaps;             /* TELE_AUDIO_GAP + TELE_AUDIO_UNDERRUN */
    uint16_t block_1s_x10;     /* slowest block of the last full second */
    uint16_t block_avg_x10;    /* mean block time of the last full second */
    uint16_t block_worst_x10;  /* slowest block since reset */
    uint16_t load_1s_x10;      /* peak processor load of the last full second */
    uint16_t load_avg_x10;     /* average processor load of the last full second */
    uint16_t pump_max_us;      /* TELE_PUMP_MAX_T24 / 24 */
    uint32_t main_pass_max_us; /* TELE_MAIN_PASS_MAX_US */
    uint32_t stack_free_min;   /* bytes; 0xFFFFFFFF = not available */
    uint32_t ram_static;       /* bytes of static data, from the link (16.7) */
    uint16_t log_count;        /* entries in the error log */
    uint16_t log_newest_code;  /* 0 = none */
};
typedef char tele_snapshot_size_check[(sizeof(struct tele_snapshot) == 108u) ? 1 : -1];   /* 104 before TELE_VOICE_REUSED */

/* WP-16-5: error log in RAM and the watch list (16.9). */
#define TELE_LOG_ENTRIES_MAX  40u
#define TELE_LVL_INFO   0u
#define TELE_LVL_WARN   1u
#define TELE_LVL_ERROR  2u
#define TELE_LOG_CODE(level, comp, num) ((uint16_t)(((level) << 14) | ((comp) << 8) | (num)))
#define TELE_LOG_LEVEL(code)  ((uint8_t)((code) >> 14))
#define TELE_LOG_ARG_TEST     0x80000000u   /* bit 31 of arg: made while the test load was on */
#define TELE_WATCH_MIN_MS     10000u        /* one entry per watched code per 10 s */
#define TELE_MAIN_PASS_WARN_US 5000u

enum {
#define TELE_LOG(code, name, text) name = (code),
#include "tele_log_codes.def"
#undef TELE_LOG
    TELE_LOG_CODE_END_
};

typedef struct { uint32_t uptime_ms; uint16_t code; uint16_t boot_id; uint32_t arg; } tele_log_entry_t; /* 12 bytes */
typedef char tele_log_entry_size_check[(sizeof(tele_log_entry_t) == 12u) ? 1 : -1];

void     tele_log(uint16_t code, uint32_t arg);        /* ctx: MAIN. AUDIO and PUMP never log; they count */
uint16_t tele_log_count(void);                         /* ctx: MAIN. entries held, at most TELE_LOG_ENTRIES_MAX */
int      tele_log_read(uint16_t i, tele_log_entry_t *out); /* ctx: MAIN. i = 0 is the oldest; 0 = ok, -1 = no such entry */
uint16_t tele_log_newest_code(void);                   /* ctx: MAIN. 0 = none */
void     tele_log_set_boot_id(uint16_t id);            /* ctx: MAIN. stored in every new entry */
void     tele_log_set_hook(void (*fn)(const tele_log_entry_t *e)); /* ctx: MAIN. called for each WARN or ERROR entry (BR_EV_LOG) */
uint32_t tele_log_errors_new(void);                    /* ctx: MAIN. ERROR entries made since tele_log_errors_seen() (WP-16-6's flash write) */
void     tele_log_errors_seen(void);                   /* ctx: MAIN. */
int      tele_log_known(uint16_t code);                /* ctx: MAIN. 1 when the code is in tele_log_codes.def */
/* WP-16-6: the flash copy (tele_log_store.c). */
void     tele_log_load(const tele_log_entry_t *src, uint16_t n); /* ctx: MAIN or INIT. fills the ring, oldest first */
uint32_t tele_log_seq(void);                           /* ctx: MAIN. counts every entry made and every clear */
uint32_t tele_log_err_total(void);                     /* ctx: MAIN. ERROR entries made since start */
uint32_t tele_log_clears(void);                        /* ctx: MAIN. times the log was cleared since start */
void     tele_log_set_poll(void (*fn)(void));          /* ctx: MAIN or INIT. the flash copy's task */
void     tele_log_poll(void);                          /* ctx: MAIN. runs that task; tele_task() step 5 */
int      tele_log_flush(void);                         /* ctx: MAIN. writes the log to flash now if anything is new and LOG IN FLASH is on; 0 = nothing to do or queued, else a STOR_ERR_* */
void     tele_watch_second(void);                    /* ctx: MAIN. once a second from tele_task(): the watch list */
void     tele_watch_bind(uint8_t (*release_drop_ok)(void)); /* ctx: MAIN or INIT. while it answers 1, dropped note-offs are counted but are no error (event-based dropping) */

/* WP-16-4: tele_task() and the status figures (16.6). The bridge side supplies the two calls
   through tele_task_bind() so telemetry does not depend on bridge_status_t. */
enum { TELE_TRANSPORTS = 4 };                          /* BR_T_USB, BR_T_TRS, BR_T_BLE, BR_T_CDC */
typedef struct {                                       /* the fields of 14.8 that section 16 owns */
    uint32_t queueDepth, queuePeak, droppedNoteOn, droppedRelease, droppedOther;
    uint16_t voices, voiceLimit;
    uint32_t voicesStolen, slowBlocks;
    uint16_t renderPeakTenthPct, renderWorstTenthPct;
    uint32_t handledMessages;
    uint16_t cpuTenthPct;
    uint32_t accepted, blockedMs, refused, late;
    uint32_t maxLateTenthMs;
    uint16_t renderAvgTenthPct, voicePeak;
    uint32_t sysexDamaged;
    uint8_t  testLoadPct;
    uint8_t  flagGovShed;      /* flags bit 3 */
    uint8_t  flagReset;        /* flags bit 6 */
} tele_status_t;
void tele_status_fill(uint8_t transport, tele_status_t *out);  /* ctx: MAIN. takes that transport's window row */
void tele_task_bind(uint8_t (*wanted)(void), void (*emit)(uint8_t transport, const tele_status_t *st)); /* ctx: MAIN */

/* WP-16-7: the "slow synth" test load (16.8). */
#define TELE_LOAD_SECS_MAX      600u
#define TELE_LOAD_SECS_HIGH_MAX 60u            /* limit while the percent is above 90 */
#define TELE_LOAD_SPIN_CAP      400000u        /* reads of the timer per block: the loop can never run on */
void     tele_ctl_setting(uint16_t id, uint32_t value);  /* ctx: AUDIO. CTL_SETTING id 0x0A00, value = pct | (blocks << 8) */
void     tele_load_burn(uint32_t t0);                    /* ctx: AUDIO. step 1 of tele_block_end() */
uint32_t tele_prev_burn_ticks(void);                     /* ctx: AUDIO. 0 when no test load ran in the previous block */
uint32_t tele_load_pack(uint8_t pct, uint16_t secs);     /* ctx: MAIN. the CTL_SETTING value, with the 60 s limit above 90 % */
int      tele_load_ended(void);                          /* ctx: MAIN. 1 once after the load ran out by itself */

/* WP-16-8: echo of received messages and per-channel counts (16.8, aids 3 and 4). */
#define TELE_ECHO_RING   64u
#define TELE_ECHO_DRAIN  16u
#define TELE_ECHO_LINE   20u                             /* TTTTTTTT S BB BB BB\n */
void     tele_echo_push(uint32_t t24, uint8_t src, uint8_t b0, uint8_t b1, uint8_t b2); /* ctx: PUMP */
void     tele_count_ch(uint8_t ch);                      /* ctx: PUMP. a note-on on channel 0..15 */
void     tele_channel_counts(uint32_t out[16]);          /* ctx: MAIN */
int      tele_echo_is_on(void);                          /* ctx: PUMP. 1 = tele_echo_push() keeps what it gets */
int      tele_echo_set(uint8_t on, uint8_t cdc_in_use);  /* ctx: MAIN. 0 = done, -1 = refused (SET_BRIDGE_CDC is 0) */
void     tele_echo_bind(int (*write)(uint8_t stream, const char *s, uint16_t n)); /* ctx: MAIN. bridge_stream_write */
uint32_t tele_echo_drain(uint32_t max);                  /* ctx: MAIN. lines handed over */

/* WP-16-9: memory figures (16.7). */
void     tele_stack_init(uint32_t *lo, uint32_t *hi);    /* ctx: INIT. fills the unused stack with 0xA5A5A5A5 */
void     tele_stack_scan(uint32_t words);                /* ctx: MAIN. one slice of the scan; sets TELE_STACK_FREE_MIN */
int      tele_stack_setup(void);                         /* ctx: INIT. hal_stack_bounds() then tele_stack_init(); 1 = measuring, 0 = the board does not know its stack */
int      tele_stack_measured(void);                      /* ctx: MAIN. 1 once a stack is being watched */

/* The static memory figures (16.7) from the linker's symbols of device/app_packed.ld, the same arithmetic as
   tools/mem_report.py (sizes.json): ram_static = RAM code + .data + .bss, ram_total = that + the pool,
   prog_bytes = the program image (.text, then the RAM code and .data load images). Addresses in bytes. */
typedef struct {
    uint32_t image_base, rt_start, rt_end, data_start, data_end, data_load, bss_end, pool_start, pool_end;
} tele_link_t;
typedef struct { uint32_t ram_static, ram_total, prog_bytes; } tele_static_mem_t;
void     tele_mem_calc(const tele_link_t *l, tele_static_mem_t *o);   /* ctx: ANY. all 0 when an end lies below its start */
const volatile uint8_t *tele_mem_area(uint8_t area, uint32_t *size);  /* ctx: MAIN. RC_TEST_AREA's fixed areas: 1 the fixed variables, 2 the large buffers; NULL = no such area */
void     tele_mem_static(tele_static_mem_t *o);        /* ctx: MAIN. the device's figures; a host build answers 0 (or tele_mem_test_link's) */
#if !defined(FMX_DEVICE_BUILD)
void     tele_mem_test_link(const tele_link_t *l);       /* ctx: MAIN. host tests only: the link figures tele_mem_static() uses; NULL = none */
#endif

/* WP-16 glue for the bridge's info commands (tele_info.c) */
const char *tele_id_name(uint8_t id);                    /* ctx: MAIN. the counter's name from tele_ids.def, NULL = no such counter */
uint8_t  tele_id_writer(uint8_t id);                     /* ctx: MAIN. 0 AUDIO, 1 PUMP, 2 MAIN (the .def's writer column) */
void     tele_log_clear(void);                           /* ctx: MAIN. empties the RAM error log */
#endif
