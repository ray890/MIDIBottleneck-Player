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
/* fmsynth.c - the portable FM engine's API (fmsynth.h) and the board-layer stand-ins it drives (clock, MIDI in,
 * USB audio copy). Own code, GPL-3.0-only.
 *
 * Start-up mirrors the sound-relevant half of the firmware's boot_init_sequence() (src/boot/boot.c) and
 * fmx_app_init() (firmware/app.c), in the same order; each block mirrors the host tests' loop (three 1 kHz
 * pump ticks, one main pass, one audio block). fmsynth_sound_sync() is app.c's fmx_app_sound_sync(). The
 * bit-identity test (test/) proves the result equals the firmware host build sample for sample.
 * The clock is the sample count (24 MHz ticks, one block = AUDIO_BLOCK_TICKS24), never a real clock: the audio
 * thread reads no time, and the engine's own time-outs and the governor see the same time as in the host tests.
 * (12-10, PC profile only: the load measurements, and through them the governor, read a host clock when the player
 * sets one with fmsynth_set_load_clock(); event timing still reads only the sample count.)
 *
 * FM Core phase 1, the PC profile (-DFMSYNTH_PC_PROFILE=1; never in the firmware): one thread makes every call
 * (except fmsynth_stats); a plain same-thread input list replaces the cross-thread ring; no message limit (when the
 * engine's queue nears full inside one block, what is queued is applied at once and reading goes on: apply-and-
 * refill); fmsynth_event() with a frame offset and the 1.45 ms placement option (research/19 8D, conditions 2-3);
 * clean shutdown and reopen; settings, statistics, gain. Below the FM-1's limits (at most 192 messages per block)
 * the profile's sound equals the default build's sample for sample (build.sh checks it). */
#if defined(FMSYNTH_PC_PROFILE) && FMSYNTH_PC_PROFILE
#define EVQ_INTERNAL   /* the placement option sets the external queue's steady delay directly */
#endif
#include <string.h>
#include "core/fmx_types.h"
#include "core/fmx_config.h"
#include "core/spsc.h"
#include "audio_out/audio_out.h"
#include "control/control.h"
#include "event_queue/event_queue.h"
#include "midi_in/midi_in.h"
#include "parts/parts.h"
#include "mixer/mixer.h"
#include "settings/settings.h"
#include "settings/set_wire.h"
#include "fm_engine/fm_patch.h"
#include "fm_engine/fm_lfo.h"
#include "fm_engine/fm_engine.h"
#include "presets/preset_factory.h"
#include "gm/gm.h"
#include "gm/gm_hooks.h"
#include "telemetry/telemetry.h"
#include "voice_pool/voice_pool.h"
#include "governor/governor.h"
#include "hyb_engine/hyb_voice.h"
#include "fx/fx.h"
#include "fmsynth.h"
#ifdef FMX_RUNTIME_RATE
#include "fmx_rate.h"
#endif
#if FMSYNTH_PC_PROFILE && defined(FMSYNTH_STAGE_TIMES) && FMSYNTH_STAGE_TIMES
#define FMS_TIMES 1                                  /* drop 2: stage times built in (port/fmx_port.h FMX_PROBE) */
#else
#define FMS_TIMES 0
#endif
#ifndef FMX_PROBE
#define FMX_PROBE(stage) ((void)0)
#endif

void part_init_all(void);
void vpool_init(void);
int  fx_init(void);

/* ---------- board-layer stand-ins (hal.h) ---------- */
static uint64_t s_t64;                         /* 24 MHz ticks: blocks rendered x AUDIO_BLOCK_TICKS24 */
#if FMSYNTH_PC_PROFILE
static uint32_t s_stamp;                       /* placement option: the stamp the pump gives one group of messages */
static uint8_t  s_stamp_on;
uint32_t hal_ticks24(void) { return s_stamp_on ? s_stamp : (uint32_t)s_t64; }
/* 12-10, the load clock (hal.h, FMX_LOAD_CLOCK in fmx_port.h): what the engine's load measurements read (block,
   render, MIDI and pump times; the governor's prediction). No host clock set: the sample count as before, so every
   measured time is 0 and the governor never acts. Event timing never reads it. */
static uint32_t (*s_load_fn)(void *user);
static void *s_load_user;
extern uint8_t g_gov_simpler_pct;               /* governor.c (local change) */
void fmsynth_simpler_notes(uint32_t pct) { g_gov_simpler_pct = (uint8_t)(pct > 200u ? 200u : pct); }
uint32_t hal_load_ticks24(void) { return s_load_fn ? s_load_fn(s_load_user) : hal_ticks24(); }
void fmsynth_set_load_clock(uint32_t (*fn)(void *user), void *user)
{
    s_load_fn = (uint32_t (*)(void *))0;           /* never the new user with the old function */
    s_load_user = user;
    s_load_fn = fn;
}
#else
uint32_t hal_ticks24(void) { return (uint32_t)s_t64; }
#endif
uint32_t hal_ms(void)      { return (uint32_t)(s_t64 / 24000u); }

#if !FMSYNTH_PC_PROFILE                        /* the PC profile's input list and hal_midi_read(): further down */
#define FMS_MIDI_SLOTS 4096u                   /* USB-MIDI packets between the sending thread and the render */
static spsc_t   s_midi;
static uint32_t s_midi_store[FMS_MIDI_SLOTS];
int hal_midi_read(uint32_t *pkt, uint8_t *src)   /* ctx: PUMP (the render thread) */
{
    if (spsc_pop(&s_midi, pkt) != 0) return 0;
    if (src) *src = (uint8_t)SRC_USB;
    return 1;
}
#endif

static const int32_t *s_usb_copy;              /* the block's USB copy (audio_out.c hands it over every block) */
int  hal_usb_audio_take(int32_t *lr, uint32_t n) { memset(lr, 0, (size_t)n * 2u * sizeof(int32_t)); return 0; }
void hal_usb_audio_copy(const int32_t *lr)      { s_usb_copy = lr; }
int  hal_ble_enable(int on)                     { (void)on; return -7; }   /* no radio here: HAL_E_ABSENT (set_wire.c's BLUETOOTH row, R212) */

/* midi_in.c holds a weak definition of this counter; the i586 MinGW linker (PE/COFF) does not resolve a weak
 * data symbol defined only weakly, so the package gives the one strong definition (same value: 0 at start). */
volatile uint32_t g_evq_panic_gen;

/* The same for this function: set_store.c calls it, and its weak default stands in settings.c, which comes later on
 * the link line. The package has no computer link, so there is no write allowance to count: always allowed. */
int set_remote_budget(void) { return 1; }

/* boot/boot_safe.h refers to this weakly ("absent" = a normal start); the package has no start-up code and no safe
 * mode, and build.sh's hookcheck wants every such reference bound. */
int boot_safe_mode(void);
int boot_safe_mode(void) { return 0; }

/* ---------- SysEx: the sound-relevant rows of the firmware's br_route() (src/bridge/bridge_rx.c) ----------
 * bridge_task() is the MAIN task that reads complete SysEx messages; the package has no bridge, so this
 * replaces it (main_loop.c calls it at the same place). Row 3 (master volume) and row 4 (other universal
 * messages, General MIDI on/off) are kept, and so are the GS and XG messages gm_sysex() handles (GS reset,
 * GS rhythm part, XG System On, XG part mode: rows 1 and 1b of br_route(), 1 Dec, found by MIDIBottleneck);
 * Yamaha voice dumps (rest of row 1), the identity reply (row 2) and the FM-1's own remote commands (row 5)
 * are dropped: the package has no preset storage and no answer channel. */
#define FMS_SYSEX_BYTES 4104u                  /* BRIDGE_RX_BYTES */
void bridge_task(void)                          /* ctx: MAIN */
{
    static uint8_t msg[FMS_SYSEX_BYTES];
    uint8_t src;
    for (src = 0u; src < 3u; src++) {
        int r = midi_in_sysex_read(src, msg, (uint16_t)FMS_SYSEX_BYTES);
        uint16_t len;
        int32_t dev;
        if (r <= 0) continue;
        len = (uint16_t)r;
        if (len < 3u || msg[0] != 0xF0u || msg[len - 1u] != 0xF7u) continue;
        dev = set_get((uint16_t)SET_BRIDGE_DEVICE_ID);
        if (msg[1] == 0x7Fu && len == 8u && msg[3] == 0x04u && msg[4] == 0x01u && (msg[2] == 0x7Fu || (int32_t)msg[2] == dev))
            part_sysex_master_volume(msg[5], msg[6]);
        else if (msg[1] == 0x7Eu && len == 6u && msg[3] == 0x06u && msg[4] == 0x01u && (msg[2] == 0x7Fu || (int32_t)msg[2] == dev))
            continue;                           /* identity request: no answer channel */
        else if (msg[1] == 0x7Eu || msg[1] == 0x7Fu || msg[1] == 0x41u || msg[1] == 0x43u)
            (void)gm_sysex(src, msg, len);      /* universal, Roland GS, Yamaha XG (gm_sysex ignores the rest) */
    }
}

/* ---------- start-up ---------- */
static uint8_t s_started;

/* A restart (fmsynth_shutdown + fmsynth_init, fmsynth_reset, or a new rate) must equal a fresh start. The
 * FM-1 starts its engine once, from the C start-up's zeroed memory; the module init calls below do not
 * clear everything that start-up gave its first value. Measured 27 Nov (whole static memory compared after
 * a fresh init and after each kind of restart; then restoring one variable at a time): only the voice slots
 * changed the sound (a slot's leftover voice); restored as well, because they are not cleared
 * by any init call and hold load-time values: the governor, the telemetry counters (the MIDI balance and
 * statistics are made from them) and the chip-wide hybrid LFO phase. The other leftovers are scratch
 * buffers, caches marked invalid by an init call, or MAIN-loop timing that the counted clock never uses. */
const hyb_lfo_t *vp_hyb_lfo(void);                 /* vpool_render.c (no header) */
#if VP_WIDE
uint32_t vp_slot_bytes(void);                        /* vpool_render.c, wide pool only (no header) */
void    *vp_slot_get(void);
void     vp_slot_set(void *mem);
#endif
static void fms_load_state(void)
{
    static uint8_t saved;
    static gov_t gov0;
    static hyb_lfo_t lfo0;
    uint8_t *v0 = (uint8_t *)vp_voice(0u);
    if (!saved) { gov0 = g_gov; lfo0 = *vp_hyb_lfo(); saved = 1u; }   /* the first call: still the load values */
    g_gov = gov0;
    *(hyb_lfo_t *)vp_hyb_lfo() = lfo0;                 /* a non-const object: the accessor only reads */
    memset(&g_tele, 0, sizeof g_tele);
#ifdef FMX_LOAD_CLOCK
    tele_load_restart();                               /* 12-10: the previous run's last block length on the load clock */
#endif
#if VP_WIDE
    if (VP_SLOTS != 0u) memset(v0, 0, (size_t)vp_slot_bytes() * VP_SLOTS);   /* the reserved slots */
#else
    memset(v0, 0, (size_t)((uint8_t *)vp_voice(1u) - v0) * VOICE_MAX);   /* g_vp_slot: slot size x slots */
#endif
}

#if VP_WIDE
/* bigpool (b): the wide PC voice pool (VOICE_MAX 255..65535) reserves memory for the voices the voice-limit
 * setting asks for, not for VOICE_MAX (project decision of 30 Nov). Every resize runs on the sound thread between
 * two render blocks (fmsynth_init, fmsynth_set_voice_limit, render_block before the audio step), so no voice is
 * being rendered while its memory moves; a voice slot holds no pointer into itself, so moving it is safe.
 * Growing: every array is enlarged (realloc); the new slots are cleared and join the free list. Shrinking: only when
 * every slot above the new size is free (else the limit applies at once and the memory follows when those voices
 * have ended; render_block retries). Out of memory: the pool keeps its old size, nothing is lost, the limit stays
 * at the old size and the call reports -3. */
#include <stdlib.h>
#define FMS_POOL_START 32u                              /* the size reserved at the first fmsynth_init (= the setting's default) */
static int fms_arr(void **a, uint32_t n, uint32_t size)  /* 0, or -1 when the memory is not there (*a unchanged) */
{
    void *q = realloc(*a, (size_t)n * (size_t)size);
    if (!q) return -1;
    *a = q;
    return 0;
}
static int vpool_reserve(uint32_t n)                     /* 0 = done, 1 = shrink waits for voices to end, -1 = no memory */
{
    vpool_t *p = &g_vpool;
    void *a[7];
    uint32_t sz[7], i;
    const uint32_t old = p->nslots;
    if (n < 1u) n = 1u;
    if (n > VOICE_MAX) n = VOICE_MAX;
    if (n == old) return 0;
    if (n < old && !vpool_slots_shrink((vp_cnt_t)n)) return 1;
    a[0] = p->meta;       sz[0] = (uint32_t)sizeof p->meta[0];
    a[1] = (void *)p->pend_patch; sz[1] = (uint32_t)sizeof p->pend_patch[0];
    a[2] = p->vtype;      sz[2] = 1u;
    a[3] = p->pend_type;  sz[3] = 1u;
    a[4] = (void *)p->pend_rec; sz[4] = (uint32_t)sizeof p->pend_rec[0];
    a[5] = p->hpan;       sz[5] = 1u;
    a[6] = vp_slot_get(); sz[6] = vp_slot_bytes();
    for (i = 0u; i < 7u; i++) {
        if (fms_arr(&a[i], n, sz[i]) != 0) {
            if (n < old) continue;                      /* a smaller block refused: keep the larger one (still valid) */
            break;
        }
    }
    p->meta = (vp_meta_t *)a[0]; p->pend_patch = (const fm_patch_t **)a[1]; p->vtype = (uint8_t *)a[2];
    p->pend_type = (uint8_t *)a[3]; p->pend_rec = (const uint8_t **)a[4]; p->hpan = (int8_t *)a[5];
    vp_slot_set(a[6]);
    if (n > old) {
        if (i < 7u) return -1;                         /* some arrays grew, nslots did not: the pool is as it was */
        memset((uint8_t *)a[6] + (size_t)old * sz[6], 0, (size_t)(n - old) * sz[6]);   /* new slots start cleared */
        vpool_slots_grown((vp_cnt_t)n);
    }
    return 0;
}
static int fms_pool_follow(void)                         /* the setting changed: reserve its size; -1 = no memory */
{
    int r;
    if (g_vpool.want == 0u || g_vpool.want == g_vpool.nslots) return 0;
    r = vpool_reserve(g_vpool.want);
    if (r < 0) g_vpool.want = g_vpool.nslots;          /* refused cleanly: stay at the old size, no retry every block */
    else if (r == 0) vpool_set_cap(g_vpool.want);      /* the limit now gets the slots it asked for */
    return r < 0 ? -1 : 0;
}
uint32_t fmsynth_voice_pool(void) { return VP_SLOTS; }   /* slots reserved now */
#else
uint32_t fmsynth_voice_pool(void) { return VOICE_MAX; }  /* the fixed pool */
#endif
static int32_t s_blk[AUDIO_BLOCK_MAX * 2u];     /* the current block, Q23 pairs */
static uint32_t s_blk_pos, s_blk_len;           /* frames of s_blk already handed out, frames in it */

#if FMSYNTH_PC_PROFILE
/* ---------- the PC profile: input list, apply-and-refill, placement, statistics ---------- */
#ifndef FMS_PC_SLOTS
#define FMS_PC_SLOTS 16384u                    /* packets the input list holds before it is applied early (power of two) */
#endif
typedef char fms_pc_slots_ok[((FMS_PC_SLOTS & (FMS_PC_SLOTS - 1u)) == 0u && FMS_PC_SLOTS >= 2048u) ? 1 : -1];
#define FMS_BEFORE(a, b) ((uint32_t)((uint32_t)(a) - (uint32_t)(b)) >= 0x80000000u)   /* wrap-safe a < b */
typedef struct { uint32_t pkt, frame; } fms_in_t;
static fms_in_t s_in[FMS_PC_SLOTS];            /* USB-MIDI packet + the output frame it is meant for */
static uint32_t s_in_head, s_in_tail;          /* free-running counts written / read */
static uint32_t s_out_frames;                  /* frames handed out = first frame of the next render call (wraps) */
static uint32_t s_rd_end, s_blk_frame0;        /* placement: read packets before frame s_rd_end; this block's first frame */
static uint8_t  s_rd_all = 1u, s_place;
static uint32_t s_rate;
static fmsynth_stats_t s_st;                   /* the render thread's own counters */
static volatile fmsynth_stats_t s_snap;        /* the copy fmsynth_stats() reads (sequence-checked) */
static volatile uint32_t s_snap_seq;
static volatile fmsynth_auto_limit_t s_lim;    /* the copy fmsynth_auto_limit() reads (same sequence as s_snap) */

static int pc_readable(void)
{
    if (s_in_tail == s_in_head) return 0;
    return s_rd_all || FMS_BEFORE(s_in[s_in_tail & (FMS_PC_SLOTS - 1u)].frame, s_rd_end);
}
int hal_midi_read(uint32_t *pkt, uint8_t *src)    /* ctx: PUMP (the one calling thread) */
{
    const fms_in_t *e;
    if (!pc_readable()) return 0;
    e = &s_in[s_in_tail & (FMS_PC_SLOTS - 1u)];
    if (!s_rd_all && FMS_BEFORE(e->frame, s_blk_frame0)) s_st.late++;   /* its step was already rendered */
    *pkt = e->pkt;
    s_in_tail++;
    if (src) *src = (uint8_t)SRC_USB;
    return 1;
}
/* drop 2, direct hand-over (midi_in.c under MIDI_IN_DIRECT): an entry whose low 4 bits are 0 is a channel message
   stored as its own three bytes (status, data 1, data 2 in bits 8..31), not a USB-MIDI packet (those bits hold the
   packet's code, never 0 here); it becomes the engine's event exactly as midi_in_unpack() would make it. */
int hal_midi_read_direct(uint32_t *pkt, midi_ev_t *ev, uint8_t *src)
{
    uint32_t w;
    if (!hal_midi_read(&w, src)) return 0;
    if ((w & 0x0Fu) != 0u) { *pkt = w; return 1; }
    ev->status = (uint8_t)(w >> 8);
    ev->data1 = (uint8_t)(w >> 16);
    ev->data2 = (uint8_t)(w >> 24);
    ev->src = (uint8_t)SRC_USB;
    return 2;
}
static uint8_t s_direct = 1u;

/* drop 2, stage times (-DFMSYNTH_STAGE_TIMES=1): FMX_PROBE(stage) (port/fmx_port.h) adds the time since the last
   mark to that stage; the first mark of a block is taken in render_block(). Integer only. */
#if FMS_TIMES
uint32_t (*fmx_probe_clock)(void);
static uint32_t s_pr_last;
typedef char fms_stage_count_check[((int)FMX_ST_N == (int)FMSYNTH_STAGES && (int)FMX_ST_DRAIN == (int)FMSYNTH_STAGE_APPLY
    && (int)FMX_ST_CHORUS == (int)FMSYNTH_STAGE_CHORUS && (int)FMX_ST_OUT == (int)FMSYNTH_STAGE_OUTPUT) ? 1 : -1];
void fmx_probe_mark(unsigned stage)
{
    const uint32_t t = fmx_probe_clock();
    s_st.stage_ticks[stage] += (uint32_t)(t - s_pr_last);
    s_pr_last = t;
}
void fmx_probe_count(unsigned what)
{
    switch (what) {
    case FMX_CN_PROG_CHANGE:  s_st.prog_changes++;  break;
    case FMX_CN_PROG_LOAD:    s_st.prog_loads++;    break;
    case FMX_CN_PROG_REUSED:  s_st.prog_reused++;   break;
    case FMX_CN_VOICE_STOLEN: s_st.voices_stolen++; break;
    case FMX_CN_VOICE_REUSED: s_st.voices_reused++; break;
    default:                  s_st.voices_shed++;   break;
    }
}
#endif
int fmsynth_set_clock(uint32_t (*now)(void))
{
#if FMS_TIMES
    fmx_probe_clock = now;
    return 0;
#else
    (void)now;
    return -1;
#endif
}
void fmsynth_set_direct(int on) { s_direct = (uint8_t)(on != 0); }

void bridge_task(void);
/* apply now what the engine's queue holds (with no due-time check) and the SysEx received: makes room */
static void pc_apply_now(void)
{
    const uint32_t d = g_evq_ext.steady_delay_t24;
    uint32_t n;
    g_evq_ext.steady_delay_t24 = 0u;
    n = evq_drain(&g_evq_ext, 0xFFFFFFFFu);      /* the counted clock stands still: no time budget applies */
    g_evq_ext.steady_delay_t24 = d;
    bridge_task();
    s_st.refills++;
    if (s_place) s_st.early += n;
}
/* pump until nothing readable is left; whenever the queue nears full (or the pump holds a refused packet),
   apply first. Two passes without progress end it (the rest waits for the next block). */
static void pc_pump(void)
{
    uint32_t stall = 0u;
    while (pc_readable() || midi_in_state() == (uint8_t)MIDI_ST_WAITING) {
        const uint32_t t = s_in_tail;
        if (midi_in_state() == (uint8_t)MIDI_ST_WAITING
            || evq_count(&g_evq_ext) + MIDI_IN_MAX_PER_PUMP > EVQ_EXT_NORMAL)
            pc_apply_now();
        midi_in_pump();
        if (s_in_tail != t) stall = 0u;
        else if (++stall >= 2u) break;
    }
}
static void pc_intake(void)                       /* once per block, where the FM-1 pumps three times */
{
    const uint32_t q = s_blk_len / 2u, t0 = (uint32_t)s_t64;
    if (!s_place) {
        s_rd_all = 1u;
        midi_in_pump(); midi_in_pump(); midi_in_pump();   /* exactly the default build's start ... */
        pc_pump();                                        /* ... then on (only beyond 192 messages per block) */
        return;
    }
    /* 1.45 ms placement: the steady-timing drain with a delay of 1 tick applies an event stamped t at t + 1,
       at the start of the 64-sample step containing it: stamp t0 - 1 = step 0, t0 + one step - 1 = step 1 */
    s_rd_all = 0u; s_blk_frame0 = s_out_frames; s_stamp_on = 1u;
    s_rd_end = s_out_frames + q;      s_stamp = t0 - 1u;                         pc_pump();
    s_rd_end = s_out_frames + 2u * q; s_stamp = t0 + FMX_QUANTUM_TICKS24 - 1u;   pc_pump();
    s_stamp_on = 0u; s_rd_all = 1u;
    evq_set_timing((uint8_t)MIDI_TIMING_STEADY, 0u);      /* re-asserted every block (a setting may reset it) */
    g_evq_ext.steady_delay_t24 = 1u;
}
static void pc_snapshot(void)                     /* end of every block: the copy other threads may read */
{
    midi_in_bal_t b;
    uint32_t v = vpool_active();
    midi_in_balance(&b);
    s_st.played = b.played; s_st.dropped = b.dropped; s_st.ignored = b.ignored; s_st.waiting = b.waiting;
    s_st.voices = v; if (v > s_st.voices_peak) s_st.voices_peak = v;
    s_st.queue_peak = evq_peak(&g_evq_ext);
    s_st.blocks++;
#if FMS_TIMES
    s_st.timed = fmx_probe_clock != 0;
#endif
    s_snap_seq++;                                 /* odd: being written */
    FMX_COMPILER_BARRIER();
    s_snap = s_st;
    s_lim.cap = (uint32_t)g_gov.cap; s_lim.allowed = (uint32_t)g_vpool.cap_now;
    s_lim.shed = g_gov.shed_total; s_lim.enabled = (uint32_t)g_gov.enabled;
    FMX_COMPILER_BARRIER();
    s_snap_seq++;
}
static void pc_restart(uint32_t rate_hz)
{
    s_t64 = 0u; s_stamp_on = 0u; s_in_head = s_in_tail = 0u; s_out_frames = 0u;
    s_rd_all = 1u; s_place = 0u; s_rate = rate_hz; s_direct = 1u;
    s_blk_pos = s_blk_len = 0u; s_usb_copy = (const int32_t *)0;
    memset(&s_st, 0, sizeof s_st);
}
/* the input list: flush applies everything at once when it is full (no message is refused for room) */
static int pc_room(uint32_t n)
{
    if (FMS_PC_SLOTS - (s_in_head - s_in_tail) >= n) return 1;
    s_rd_all = 1u; pc_pump(); pc_apply_now();
    return FMS_PC_SLOTS - (s_in_head - s_in_tail) >= n;
}
static void pc_write(uint32_t pkt, uint32_t f)
{
    fms_in_t *e = &s_in[s_in_head & (FMS_PC_SLOTS - 1u)];
    e->pkt = pkt; e->frame = f; s_in_head++;
}
static uint32_t pc_frame(uint32_t offset)          /* never earlier than the message queued before it */
{
    uint32_t f = s_out_frames + offset;
    if (s_in_head != s_in_tail) {
        const uint32_t last = s_in[(s_in_head - 1u) & (FMS_PC_SLOTS - 1u)].frame;
        if (FMS_BEFORE(f, last)) f = last;
    }
    return f;
}
static uint32_t pk(uint8_t cin, uint8_t a, uint8_t b, uint8_t c);
/* one short message as one USB-MIDI packet; 0 = not a short message (or running status, stray data) */
static uint32_t pc_short(uint8_t s, uint8_t d1, uint8_t d2)
{
    if (s >= 0xF8u) return pk(0xFu, s, 0u, 0u);
    if (s >= 0x80u && s < 0xF0u) {
        const uint8_t two = (uint8_t)((s & 0xF0u) == 0xC0u || (s & 0xF0u) == 0xD0u);
        return pk((uint8_t)(s >> 4), s, (uint8_t)(d1 & 0x7Fu), two ? 0u : (uint8_t)(d2 & 0x7Fu));
    }
    if (s == 0xF1u || s == 0xF3u) return pk(0x2u, s, (uint8_t)(d1 & 0x7Fu), 0u);
    if (s == 0xF2u) return pk(0x3u, s, (uint8_t)(d1 & 0x7Fu), (uint8_t)(d2 & 0x7Fu));
    if (s == 0xF6u) return pk(0x5u, s, 0u, 0u);
    return 0u;
}
int fmsynth_event(uint8_t status, uint8_t d1, uint8_t d2, uint32_t offset)
{
    uint32_t p;
    if (s_direct && status >= 0x80u && status < 0xF0u) {   /* a channel message: its three bytes, no packet */
        const uint8_t two = (uint8_t)((status & 0xF0u) == 0xC0u || (status & 0xF0u) == 0xD0u);
        p = ((uint32_t)status << 8) | ((uint32_t)(d1 & 0x7Fu) << 16) | ((uint32_t)(two ? 0u : (d2 & 0x7Fu)) << 24);
    } else p = pc_short(status, d1, d2);
    if (!s_started || p == 0u || !pc_room(1u)) { s_st.refused++; return -1; }
    pc_write(p, pc_frame(offset));
    s_st.received++;
    return 0;
}
int fmsynth_events(const fmsynth_ev_t *ev, uint32_t n)
{
    uint32_t i, ok = 0u;
    if (!ev) return 0;
    for (i = 0u; i < n; i++)
        if (fmsynth_event(ev[i].status, ev[i].d1, ev[i].d2, ev[i].offset) == 0) ok++;
    return (int)ok;
}
int fmsynth_sysex(const uint8_t *m, uint32_t len, uint32_t offset)
{
    uint32_t i, f;
    if (!s_started || !m || len < 2u || m[0] != 0xF0u || m[len - 1u] != 0xF7u
        || (len + 2u) / 3u > FMS_PC_SLOTS / 2u || !pc_room((len + 2u) / 3u)) { s_st.refused++; return -1; }
    f = pc_frame(offset);
    for (i = 0u; i < len; i += 3u) {              /* CIN 4 x 3 bytes, then 5/6/7 with the last 1..3 */
        const uint32_t left = len - i;
        if (left > 3u) pc_write(pk(0x4u, m[i], m[i + 1u], m[i + 2u]), f);
        else if (left == 3u) pc_write(pk(0x7u, m[i], m[i + 1u], m[i + 2u]), f);
        else if (left == 2u) pc_write(pk(0x6u, m[i], m[i + 1u], 0u), f);
        else pc_write(pk(0x5u, m[i], 0u, 0u), f);
    }
    s_st.received++;
    return 0;
}
int fmsynth_midi(const uint8_t *m, uint32_t len)  /* the older call: offset 0 */
{
    if (!m || len == 0u) { s_st.refused++; return -1; }
    if (m[0] == 0xF0u) return fmsynth_sysex(m, len, 0u);
    if (m[0] < 0xF0u && m[0] >= 0x80u && len < (((m[0] & 0xF0u) == 0xC0u || (m[0] & 0xF0u) == 0xD0u) ? 2u : 3u)) { s_st.refused++; return -1; }
    if ((m[0] == 0xF1u || m[0] == 0xF3u) && len < 2u) { s_st.refused++; return -1; }
    if (m[0] == 0xF2u && len < 3u) { s_st.refused++; return -1; }
    return fmsynth_event(m[0], len > 1u ? m[1] : 0u, len > 2u ? m[2] : 0u, 0u);
}
void fmsynth_shutdown(void) { s_started = 0u; }
int fmsynth_reset(void)
{
    const uint32_t r = s_rate;
    if (!s_started) return -1;
    s_started = 0u;
    return fmsynth_init(r);
}
void fmsynth_set_placement(int on)
{
    s_place = (uint8_t)(on != 0);
    if (!s_place && s_started) evq_set_timing((uint8_t)MIDI_TIMING_NEXT_BLOCK, 0u);
}
int fmsynth_set(uint16_t id, int part, int32_t value)
{
    if (!s_started) return -1;
    return part < 0 ? set_put(id, value) : set_put_p(id, (uint8_t)part, value);
}
int32_t fmsynth_get(uint16_t id, int part)
{
    if (!s_started) return 0;
    return part < 0 ? set_get(id) : set_get_p(id, (uint8_t)part);
}
int fmsynth_set_voice_limit(uint32_t n)
{
    if (n < 1u || n > VOICE_MAX) return -1;
#if VP_WIDE
    if (!s_started) return -1;
    if (vpool_reserve(n) < 0) return -3;               /* the memory for n voices is not there: nothing changed */
    vpool_set_cap((vp_cnt_t)n);                        /* the limit at once (the setting's message arrives some blocks later);
                                                          also sets want, else the next fms_pool_follow() would undo the resize */
#endif
    return fmsynth_set((uint16_t)SET_VOICE_CAP, -1, (int32_t)n);
}
uint32_t fmsynth_voice_max(void) { return VOICE_MAX; }
uint32_t fmsynth_block_frames(uint32_t *after)
{
    uint32_t now, next;
    const uint32_t left = s_blk_len - s_blk_pos;          /* the part of the current block not yet handed out */
#ifdef FMX_RUNTIME_RATE
    if (left != 0u) { now = left; next = fmx_rate_peek(0u); }
    else            { now = fmx_rate_peek(0u); next = fmx_rate_peek(1u); }
#else
    now = left != 0u ? left : AUDIO_BLOCK_FRAMES; next = AUDIO_BLOCK_FRAMES;
#endif
    if (after) *after = next;
    return now;
}
/* any thread: a consistent copy of the last finished block's figures (x86 keeps stores and loads in order;
   the compiler barriers keep the compiler from reordering). 0 = ok, -1 = no consistent copy after many tries */
int fmsynth_stats(fmsynth_stats_t *out)
{
    uint32_t tries;
    if (!out) return -1;
    for (tries = 0u; tries < 100000u; tries++) {
        const uint32_t a = s_snap_seq;
        if (a & 1u) continue;
        FMX_COMPILER_BARRIER();
        *out = *(const fmsynth_stats_t *)&s_snap;
        FMX_COMPILER_BARRIER();
        if (s_snap_seq == a) return 0;
    }
    return -1;
}
/* any thread: the automatic voice limit at the last finished block's end, the same way as fmsynth_stats() */
int fmsynth_auto_limit(fmsynth_auto_limit_t *out)
{
    uint32_t tries;
    if (!out) return -1;
    for (tries = 0u; tries < 100000u; tries++) {
        const uint32_t a = s_snap_seq;
        if (a & 1u) continue;
        FMX_COMPILER_BARRIER();
        *out = *(const fmsynth_auto_limit_t *)&s_lim;
        FMX_COMPILER_BARRIER();
        if (s_snap_seq == a) return 0;
    }
    return -1;
}
#endif

int fmsynth_init(uint32_t rate_hz)
{
    uint8_t vmem[128], i;
    if (s_started) return -2;
#ifdef FMX_RUNTIME_RATE
    if (fmx_rate_set(rate_hz) != 0) return -1;   /* 8,000 .. 96,000 Hz, chosen now */
#else
    if (rate_hz != FMX_RATE_HZ) return -1;   /* one rate per build: -DFMX_RATE_HZ=22050 for 22,050 Hz */
#endif
    fms_load_state();                                    /* what the module inits leave over from a previous run */
#if FMSYNTH_PC_PROFILE
    pc_restart(rate_hz);                                 /* clock, input list, block adapter, statistics: as at load */
#else
    spsc_init(&s_midi, s_midi_store, (uint16_t)sizeof s_midi_store[0], (uint16_t)FMS_MIDI_SLOTS);
#endif
    /* boot_init_sequence(), the steps that concern the sound */
    ctlq_init();
    set_init();
    (void)set_put((uint16_t)SET_VOICE_ON_TIME, 0);       /* KEEP AUDIO BLOCK ON TIME starts OFF here (ON on the FM-1): a
                                                            player buffers, and the header promises the same sound with a load
                                                            clock while the automatic voice limit (0x0401) is off */
    part_init_all();
    if (fm_init(rate_hz) != 0) return -1;
#if VP_WIDE
    if (VP_SLOTS == 0u && vpool_reserve(FMS_POOL_START) != 0) return -3;   /* the first start: no memory for the pool */
#endif
    vpool_init();
    (void)fx_init();
    midi_in_init();
    aout_init();
    /* fmx_app_init() */
    (void)gm_init();
    if (gm_hyb_init != 0) (void)gm_hyb_init();
    part_patch_reset();
    part_main_init();
    (void)ctlq_set_handler((uint8_t)CTL_PART_PATCH_SWAP, part_ctl_swap);
    (void)ctlq_set_handler((uint8_t)CTL_PART_PARAM, part_ctl_param);
    set_wire_init();
    mixer_init();
    evq_init();
    evq_merge_init();
    if (preset_factory_decode(vmem, 128u) == 128) {     /* every part: stock's factory voice 1 (app.c) */
        for (i = 0u; i < PART_MAX; i++) {
            part_t *p = part_mut(i);
            if (!p) continue;
            (void)fm_patch_unpack(vmem, p->buf[0]);
            p->active = 0u;
            p->patch  = p->buf[0];
            fm_lfo_set(&p->lfo, p->patch);
        }
    }
    set_apply_all();                                    /* fmx_app_restore_saved(): no saved session here */
    /* Finish the start-up delivery of the settings here, before the first MIDI message can arrive (4 Dec,
       handover/gm-reset-1204.md). The settings go to the engine through the 64-slot control queue, 16 per block,
       so the delivery took about 35 blocks (some 50 to 100 ms of sound); a part row it delivered late (REVERB
       SEND, DELAY SEND, PAN, BEND RANGE ...) overwrote the matching controller a song had sent in that time, so a
       reverb send at 10 ms was lost. The FM-1 itself finishes this delivery long before USB MIDI can arrive.
       MAIN's pass and AUDIO's command step, without sound; the bound only guards against a row that never goes. */
    {
        uint32_t k;
        for (k = 0u; k < 4096u && (set_pending_count() != 0u || ctl_room() < (uint8_t)CTLQ_SLOTS); k++) {
            ctl_main_loop();
            ctlq_apply();
        }
    }
#if VP_WIDE
    (void)fms_pool_follow();                             /* a restart: back to the setting's size (all slots are free now) */
#endif
    s_started = 1u;
    return 0;
}

/* app.c fmx_app_sound_sync(): a program change that came in by MIDI is stored in the settings (set_wire.c, N29) */
static void fmsynth_sound_sync(void)
{
    uint8_t p;
    for (p = 0u; p < PART_MAX; p++) set_wire_voice_sync(p);
}

/* one block: PUMP x 3 (MIDI in), MAIN, AUDIO; then the clock moves one block */
static void render_block(void)
{
    static int32_t spk[AUDIO_BLOCK_MAX * 2u];         /* the speaker path's output: not used */
#ifdef FMX_RUNTIME_RATE
    s_blk_len = fmx_rate_block();                     /* this block's quantum (g_fmx_q) and frame count */
#else
    s_blk_len = AUDIO_BLOCK_FRAMES;
#endif
#if FMSYNTH_PC_PROFILE && FMS_TIMES
    const uint32_t loads0 = s_st.prog_loads;
    const uint64_t main0 = s_st.stage_ticks[FMSYNTH_STAGE_MAIN];
    if (fmx_probe_clock) s_pr_last = fmx_probe_clock();
#endif
#if FMSYNTH_PC_PROFILE
    pc_intake();                                      /* three pumps as below, then on until the input is read */
    FMX_PROBE(INTAKE);
#else
    midi_in_pump(); midi_in_pump(); midi_in_pump();
#endif
    ctl_main_loop();
    fmsynth_sound_sync();
#if VP_WIDE
    fms_pool_follow();                                /* bigpool (b): a changed voice limit resizes the pool here, outside the render */
#endif
#if FMSYNTH_PC_PROFILE && FMS_TIMES
    FMX_PROBE(MAIN);
    if (s_st.prog_loads != loads0) s_st.prog_load_ticks += s_st.stage_ticks[FMSYNTH_STAGE_MAIN] - main0;
#endif
    s_usb_copy = (const int32_t *)0;
    aout_render_block(spk);
    if (s_usb_copy) memcpy(s_blk, s_usb_copy, (size_t)s_blk_len * 2u * sizeof(int32_t));
    else memset(s_blk, 0, sizeof s_blk);
    s_t64 += AUDIO_BLOCK_TICKS24;
    s_blk_pos = 0u;
#if FMSYNTH_PC_PROFILE
    FMX_PROBE(END);
    pc_snapshot();
#endif
}

/* the level meter (fmsynth.h) */
uint8_t g_fmx_meter_on;
static uint32_t s_meter_peak;
void fmx_meter_tap(const int32_t *l, const int32_t *r, uint32_t n)
{
    uint32_t i, p = s_meter_peak;
    for (i = 0u; i < n; i++) {                        /* |sample| < 2^27 (EQ_SAT) */
        const uint32_t a = (uint32_t)(l[i] < 0 ? -l[i] : l[i]), b = (uint32_t)(r[i] < 0 ? -r[i] : r[i]);
        if (a > p) p = a;
        if (b > p) p = b;
    }
    s_meter_peak = p;
}
void fmsynth_meter(int on)
{
    if (on && !g_fmx_meter_on) s_meter_peak = 0u;
    g_fmx_meter_on = on ? 1u : 0u;
}
static int s_meter_limited = -1;
uint32_t fmsynth_meter_take(void)
{
    const uint32_t p = s_meter_peak;
    s_meter_peak = 0u;
    s_meter_limited = fx_limiter_copy_acted();
    return p;
}
int fmsynth_meter_limited(void) { return s_meter_limited; }

static void render_q23(int32_t *lr, uint32_t frames)
{
    while (frames) {
        uint32_t n;
        if (!s_started) { memset(lr, 0, (size_t)frames * 2u * sizeof(int32_t)); return; }
        if (s_blk_pos >= s_blk_len) render_block();
        n = s_blk_len - s_blk_pos;
        if (n > frames) n = frames;
        memcpy(lr, s_blk + 2u * s_blk_pos, (size_t)n * 2u * sizeof(int32_t));
        lr += 2u * n; frames -= n; s_blk_pos += n;
#if FMSYNTH_PC_PROFILE
        s_out_frames += n;
#endif
    }
}
void fmsynth_render_s32(int32_t *lr, uint32_t frames) { fx_limiter_copy_volume(65536u); render_q23(lr, frames); }

void fmsynth_render_s16(int16_t *lr, uint32_t frames)
{
    int32_t tmp[64u * 2u];
    while (frames) {
        uint32_t n = frames > 64u ? 64u : frames, i;
        fmsynth_render_s32(tmp, n);
        for (i = 0u; i < 2u * n; i++) {                  /* Q23 -> 16 bits, rounded, clipped */
            int32_t v = (tmp[i] + 128) >> 8;
            lr[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        lr += 2u * n; frames -= n;
    }
}

#if FMSYNTH_PC_PROFILE
/* the player's volume folded into the conversion (integer only: no floating-point unit needed). gain_q16:
   65,536 = unchanged (then equal to fmsynth_render_s16/_s32 sample for sample), at most 16 x (1,048,576). */
static int32_t gain_q23(int32_t v, uint32_t g)
{
    int64_t x = ((int64_t)v * (int64_t)g) >> 16;
    return (int32_t)(x > 8388607 ? 8388607 : x < -8388608 ? -8388608 : x);
}
void fmsynth_render_s32_gain(int32_t *lr, uint32_t frames, uint32_t gain_q16)
{
    uint32_t i;
    if (gain_q16 > 1048576u) gain_q16 = 1048576u;
    fx_limiter_copy_volume(gain_q16);   /* local change: the ceiling holds after the volume too */
    render_q23(lr, frames);
    if (gain_q16 == 65536u) return;
    for (i = 0u; i < 2u * frames; i++) lr[i] = gain_q23(lr[i], gain_q16);
}
void fmsynth_render_s16_gain(int16_t *lr, uint32_t frames, uint32_t gain_q16)
{
    int32_t tmp[64u * 2u];
    if (gain_q16 > 1048576u) gain_q16 = 1048576u;
    fx_limiter_copy_volume(gain_q16);   /* local change: the ceiling holds after the volume too */
    while (frames) {
        uint32_t n = frames > 64u ? 64u : frames, i;
        render_q23(tmp, n);
        for (i = 0u; i < 2u * n; i++) {
            int32_t v = gain_q16 == 65536u ? tmp[i] : gain_q23(tmp[i], gain_q16);
            v = (v + 128) >> 8;
            lr[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        lr += 2u * n; frames -= n;
    }
}
#endif

/* ---------- MIDI in: one whole message as USB-MIDI packets (cable 0) ---------- */
static uint32_t pk(uint8_t cin, uint8_t a, uint8_t b, uint8_t c)
{
    return (uint32_t)cin | ((uint32_t)a << 8) | ((uint32_t)b << 16) | ((uint32_t)c << 24);
}

#if !FMSYNTH_PC_PROFILE                           /* the PC profile's fmsynth_midi() is above */
int fmsynth_midi(const uint8_t *m, uint32_t len)
{
    uint32_t p[FMS_MIDI_SLOTS / 4u], n = 0u, i;
    uint8_t s;
    if (!m || len == 0u) return -1;
    s = m[0];
    if (s == 0xF0u) {                                     /* SysEx: CIN 4 x 3 bytes, then 5/6/7 with the last 1..3 */
        if (len < 2u || m[len - 1u] != 0xF7u || len > 3u * (FMS_MIDI_SLOTS / 4u)) return -1;
        for (i = 0u; i < len; i += 3u) {
            uint32_t left = len - i;
            if (left > 3u) p[n++] = pk(0x4u, m[i], m[i + 1u], m[i + 2u]);
            else if (left == 3u) p[n++] = pk(0x7u, m[i], m[i + 1u], m[i + 2u]);
            else if (left == 2u) p[n++] = pk(0x6u, m[i], m[i + 1u], 0u);
            else p[n++] = pk(0x5u, m[i], 0u, 0u);
        }
    } else if (s >= 0xF8u) {
        p[n++] = pk(0xFu, s, 0u, 0u);                     /* real time: one byte */
    } else if (s >= 0x80u && s < 0xF0u) {
        uint32_t need = ((s & 0xF0u) == 0xC0u || (s & 0xF0u) == 0xD0u) ? 2u : 3u;
        if (len < need) return -1;
        p[n++] = pk((uint8_t)(s >> 4), s, m[1], need == 3u ? m[2] : 0u);
    } else if (s == 0xF1u || s == 0xF3u) {
        if (len < 2u) return -1;
        p[n++] = pk(0x2u, s, m[1], 0u);
    } else if (s == 0xF2u) {
        if (len < 3u) return -1;
        p[n++] = pk(0x3u, s, m[1], m[2]);
    } else if (s == 0xF6u) {
        p[n++] = pk(0x5u, s, 0u, 0u);
    } else return -1;                                     /* running status and stray data bytes are refused */
    if ((uint32_t)FMS_MIDI_SLOTS - 1u - spsc_count(&s_midi) < n) return -1;   /* all or nothing */
    for (i = 0u; i < n; i++) (void)spsc_push(&s_midi, &p[i]);
    return 0;
}
#endif

void fmsynth_panic(void)
{
    uint8_t c, m[3];
    for (c = 0u; c < 16u; c++) {
        m[0] = (uint8_t)(0xB0u | c); m[2] = 0u;
        m[1] = 0x78u; (void)fmsynth_midi(m, 3u);          /* all sound off */
        m[1] = 0x79u; (void)fmsynth_midi(m, 3u);          /* reset all controllers */
        m[1] = 0x40u; (void)fmsynth_midi(m, 3u);          /* sustain off */
    }
}
