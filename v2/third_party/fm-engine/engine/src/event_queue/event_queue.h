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
/* event_queue.h - the MIDI event queue with reserved space for releases (section 8). */
#ifndef EVENT_QUEUE_H
#define EVENT_QUEUE_H
#include "../core/fmx_types.h"

/* Event classes (section 8.3), WP-08-1. */
typedef enum { EVC_OTHER = 0, EVC_NOTE_ON = 1, EVC_MERGE = 2, EVC_RELEASE = 3 } evq_class_t;
#define EV_SRC_MASK    0x07   /* bits 2..0 of midi_ev_t.src: SRC_* of section 1.5          */
#define EV_CLASS_SHIFT 3      /* bits 4..3: evq_class_t, written by midi_in_pump/keys      */
#define EV_CLASS_MASK  0x18
#define EV_FLAG_MERGED 0x20   /* bit 5: this slot was overwritten by a later value (8.5)   */
                              /* bits 7..6: reserved, written as 0                         */
#define EVQ_MERGE_KEY_NONE 0xFFu  /* EVQ_CC_MERGE_KEY value for a controller that never merges */
/* Controller number -> merge key 2..15, or EVQ_MERGE_KEY_NONE (8.5). Keys 0 and 1 are pitch
 * bend and channel pressure and are not controllers. 128 bytes, 8-bit entries. */
extern const uint8_t EVQ_CC_MERGE_KEY[128];
/* Looks only at the event itself, never at the queue. Returns evq_class_t. */
uint8_t  evq_classify(const midi_ev_t *ev);   /* ctx: ANY */

/* The queue (section 8.5), WP-08-2. One writer (PUMP), one reader (AUDIO), no locks (R3).
 * count = head - tail (32-bit, wrap-safe, 0..slots). A non-release event fits while
 * count < push_cap (normal_cap unless note-off protection is off, R110); an EVC_RELEASE event
 * fits while count <= mask. The class is read from
 * the event's own EV_CLASS bits (src bits 4..3), which the writer sets before the push. */
typedef struct {
    midi_ev_t ev;      /* 4 bytes: unchanged type of section 1.5                          */
    uint32_t  t24;     /* 4 bytes: hal_ticks24() stamp taken once per pump call           */
} evq_slot_t;          /* 8 bytes */

#ifndef EVQ_EXT_SLOTS            /* build options only for the PC package (FM Core phase 1; at most 256 while the merge
                                    index is 8-bit, evq_merge.c checks it); the FM-1 never defines them */
#define EVQ_EXT_SLOTS     256u   /* 2,048 bytes */
#endif
#ifndef EVQ_EXT_NORMAL
#define EVQ_EXT_NORMAL    192u   /* reserve = 64 slots for EVC_RELEASE                     */
#endif
#define EVQ_LOCAL_SLOTS    64u   /*   512 bytes */
#define EVQ_LOCAL_NORMAL   48u   /* reserve = 16                                           */
#define EVQ_MERGE_KEYS     16u   /* merge table = 16 channels * 16 = 256 bytes (ext only)  */

typedef struct evq evq_t;
/* T15 (project decision of 24 Dec 2026): DROP OLD, event-based. 1: the external queue takes every event and simply runs over; the
 * reader then goes on with the newest 255. Wins over evq_set_release_protect(). Survives evq_init(). */
void     evq_set_overrun(uint8_t on);          /* ctx: MAIN; one aligned 32-bit store */
uint32_t evq_overrun_total(void);              /* ctx: ANY. Events lost that way since switch-on; written by AUDIO */
#define EVQ_CAP_OVERRUN 0xFFFFFFFFu            /* push_cap while the queue may run over */
/* T15: DROP OLD, note-based. 1: while more than EVQ_SKIM_AT external events wait, the drain leaves out the oldest one
 * unless it is a release. Everything DROP OLD loses, either way, is counted in TELE_EVQ_DROP_OLD (by the drain). */
void     evq_set_skim(uint8_t on);             /* ctx: MAIN; one aligned 32-bit store */
#define EVQ_SKIM_AT 128u                       /* PROVISIONAL (T15): half of the 256 places */
#ifdef EVQ_INTERNAL
extern volatile uint32_t g_evq_skim;           /* ctx: MAIN writes, AUDIO reads. EVQ_SKIM_AT, or 0xFFFFFFFF = off */
extern volatile uint32_t g_evq_overrun_n;      /* ctx: AUDIO writes. evq_overrun_total() */
#endif
/* The members are visible only where EVQ_INTERNAL is defined (the queue's own files and
 * their tests); every other module uses the functions below. This keeps the telemetry
 * tests' stand-in definition of struct evq compiling. */
#ifdef EVQ_INTERNAL
struct evq {
    evq_slot_t *slot;            /* storage, slots = mask + 1 (a power of two)             */
    uint8_t    *merge_slot;      /* 16 * EVQ_MERGE_KEYS bytes, or NULL (no merging)        */
    uint32_t    mask;            /* slots - 1                                              */
    uint32_t    normal_cap;      /* most slots non-release events may fill                 */
    volatile uint32_t head;      /* free-running count of pushes; written by PUMP only     */
    volatile uint32_t tail;      /* free-running count of pops;   written by AUDIO only    */
    uint32_t    peak;            /* high-water mark of (head - tail); written by PUMP      */
    uint32_t    steady_delay_t24;/* 0 = next block; else fixed delay in ticks (8.8)        */
    uint32_t    min_events;      /* events the drain handles regardless of the budget: 16 for the local queue, 0 for ext */
    uint32_t    push_cap;        /* R110: most slots a non-release event may fill: normal_cap, or all slots
                                    (mask + 1) on the external queue with note-off protection off. Written
                                    by MAIN (one aligned store), read by PUMP (push) and AUDIO (drain).   */
    uint32_t    stop_at;         /* R249: the head at the last evq_stop_waiting(); events before it are older than the
                                    user's ALL NOTES OFF. Written and read by AUDIO only.                  */
};                               /* 44 bytes on the 32-bit target */

/* 32-bit ordering macros, shared by evq.c and evq_merge.c (moved here from evq.c for WP-08-3).
 * The 16-bit SPSC_LOAD_ACQUIRE / SPSC_STORE_RELEASE of core/spsc.h are not usable on the
 * 32-bit counters; these are their twins on the same SPSC_FENCE() (device) and GCC __atomic
 * builtins (host). EVQ_FENCE() is a full barrier: the merge needs store-then-load order on both
 * sides (PUMP: slot store, then tail load; AUDIO: tail store, then the next slot load). */
#include "../core/spsc.h"
#if defined(FMX_DEVICE_BUILD) && defined(FMX_EVQ_ONE_THREAD)
#error "event_queue.h: FMX_EVQ_ONE_THREAD (no queue barriers) is for the PC package only, never the FM-1"
#endif
typedef uint32_t evq_word_t __attribute__((__may_alias__));   /* a midi_ev_t as one 32-bit word */
#ifdef FMX_DEVICE_BUILD
  #define EVQ_LOAD_ACQUIRE(p)      evq_load_acq_dev_(p)
  #define EVQ_STORE_RELEASE(p, v)  do { SPSC_FENCE(); *(p) = (uint32_t)(v); } while (0)
  #define EVQ_FENCE()              SPSC_FENCE()
  #define EVQ_WORD_LOAD(p)         (*(const volatile evq_word_t *)(const void *)(p))
  #define EVQ_WORD_STORE(p, w)     (*(volatile evq_word_t *)(void *)(p) = (w))
  static inline FMX_ALWAYS_INLINE uint32_t evq_load_acq_dev_(const volatile uint32_t *p)
  {
      uint32_t v = *p;
      SPSC_FENCE();
      return v;
  }
#elif defined(FMX_EVQ_ONE_THREAD) && FMX_EVQ_ONE_THREAD
  /* PC package only (port/fmx_port.h sets it from -DFMSYNTH_QUEUE_ONE_THREAD=1; never on the FM-1): the queue's
   * writer (PUMP) and reader (AUDIO) never run at the same time, so the barriers order nothing and are left out.
   * Plain accesses; volatile keeps each one a single 32-bit load or store, as in the branches above. */
  #define EVQ_LOAD_ACQUIRE(p)      (*(const volatile uint32_t *)(p))
  #define EVQ_STORE_RELEASE(p, v)  (*(volatile uint32_t *)(p) = (uint32_t)(v))
  #define EVQ_FENCE()              ((void)0)
  #define EVQ_WORD_LOAD(p)         (*(const volatile evq_word_t *)(const void *)(p))
  #define EVQ_WORD_STORE(p, w)     (*(volatile evq_word_t *)(void *)(p) = (w))
#else
  #define EVQ_LOAD_ACQUIRE(p)      __atomic_load_n((p), __ATOMIC_ACQUIRE)
  #define EVQ_STORE_RELEASE(p, v)  __atomic_store_n((p), (uint32_t)(v), __ATOMIC_RELEASE)
  #define EVQ_FENCE()              __atomic_thread_fence(__ATOMIC_SEQ_CST)
  #define EVQ_WORD_LOAD(p)         __atomic_load_n((const evq_word_t *)(const void *)(p), __ATOMIC_RELAXED)
  #define EVQ_WORD_STORE(p, w)     __atomic_store_n((evq_word_t *)(void *)(p), (w), __ATOMIC_RELAXED)
#endif

/* The oldest valid event and its stamp, left in the queue (evq_pop and the drain). */
FMX_RAMCODE int evq_front(evq_t *q, uint32_t *w, uint32_t *t24);   /* ctx: AUDIO */
/* The plain push (no merging): room check, slot write, head + 1. evq_push_t() calls it, or
 * the merge, which falls back to it. */
FMX_RAMCODE int evq_push_plain(evq_t *q, const midi_ev_t *ev, uint32_t t24);   /* ctx: PUMP */
/* Set by evq_merge_init(); NULL until then. evq_push_t() calls it for an EVC_MERGE event on a
 * queue with a merge table. A pointer, so evq.c links without evq_merge.c (test_evq). */
extern int (*g_evq_merge_push)(evq_t *q, const midi_ev_t *ev, uint32_t t24);   /* ctx: PUMP */

/* Test hooks (host tests only, -DEVQ_TEST_HOOKS): g_evq_pop_hook runs inside evq_pop() between
 * the copy of the slot and the tail store; g_evq_merge_hook runs inside the merge between the
 * usability check and the store into the old slot. */
#ifdef EVQ_TEST_HOOKS
extern void (*volatile g_evq_pop_hook)(void);     /* ctx: AUDIO */
extern void (*volatile g_evq_merge_hook)(void);   /* ctx: PUMP */
  #define EVQ_HOOK(h) do { void (*f_)(void) = (h); if (f_) f_(); } while (0)
#else
  #define EVQ_HOOK(h) ((void)0)
#endif
#endif

/* Controller merging (8.5), WP-08-3. evq_merge_init() attaches the 256-byte merge table to
 * g_evq_ext; call it after every evq_init() (which detaches it). Merge modes for
 * evq_set_merge_mode() (setting SET_MIDI_MERGE): */
enum { EVQ_MERGE_NEVER = 0, EVQ_MERGE_UNDER_PRESSURE = 1, EVQ_MERGE_ALWAYS = 2 };
void     evq_merge_init(void);                /* ctx: INIT */
/* 0 never; 1 (default) while count >= normal_cap / 2; 2 always. Other values are ignored. */
void     evq_set_merge_mode(uint8_t m);       /* ctx: MAIN; one byte read by PUMP */
uint8_t  evq_merge_mode(void);                /* ctx: ANY */

extern evq_t g_evq_ext, g_evq_local;          /* defined in evq.c */
/* Both queues empty, peak 0, no merge table (WP-08-3 attaches it). Before PUMP and AUDIO run. */
void     evq_init(void);                      /* ctx: INIT */
/* R110 (project decision of 25 Nov), note-off protection (PROVISIONAL row SET_MIDI_NOTEOFF_PROT, default 1 = on). 1: the
   external queue keeps its last 64 slots for releases (as before). 0: every class may fill all 256 slots
   and the drain's R92 step-aside is off. The keys' queue always keeps its reserve. Survives evq_init().
   Called by midi_in.c (reserve_sync): off only while dropping is event-based, that is a drop mode with NOTE-OFF
   PROTECT off (N28, T15). */
void     evq_set_release_protect(uint8_t on);  /* ctx: MAIN; one aligned 32-bit store read by PUMP and AUDIO */
/* Stamps the event with hal_ticks24(). 0 = queued, -1 = no room for this class (dropped). */
FMX_RAMCODE int evq_push(evq_t *q, const midi_ev_t *ev);       /* ctx: PUMP */
/* Same, with the caller's stamp (one stamp per pump call, 8.5). */
FMX_RAMCODE int evq_push_t(evq_t *q, const midi_ev_t *ev, uint32_t t24); /* ctx: PUMP */
/* Slots free for an event of class cls (evq_class_t), as PUMP sees it; never more than true. */
int      evq_room(const evq_t *q, uint8_t cls);  /* ctx: PUMP */
/* Oldest event into *ev. 0 = event returned, -1 = empty (*ev untouched). */
int      evq_pop(evq_t *q, midi_ev_t *ev);              /* ctx: AUDIO */
uint32_t evq_drain(evq_t *q, uint32_t budget_ticks24);  /* ctx: AUDIO. Events handled (WP-08-7) */
/* The user's ALL NOTES OFF (R249): marks what waits in both queues now as older than the stop. Two loads and stores;
   the drains then take those events out in order inside their usual time budget: what plays or ends notes is left out,
   settings (controllers, program changes) are applied. See evq_drain.c. The caller stops the voices itself. */
FMX_RAMCODE void evq_stop_waiting(void);      /* ctx: AUDIO */
/* Events waiting, 0..slots. Exact from PUMP or AUDIO; from another context a recent value. */
uint32_t evq_count(const evq_t *q);           /* ctx: ANY */
/* High-water mark of the count since evq_init(). Written by PUMP. Not kept while the queue may run over (DROP OLD,
   event-based; T15). Only tests read it: what the user sees comes from evq_count(), which stops at 256. */
uint32_t evq_peak(const evq_t *q);            /* ctx: ANY */

/* Drain, per-block budget and timing (8.7, 8.8), WP-08-7, evq_drain.c. Constants wait for
 * gate G-08-3. Step 3 of the block pipeline:
 *     b = evq_block_budget(); evq_drain(&g_evq_local, b); evq_drain(&g_evq_ext, evq_budget_left());
 * and with steady timing vpool_render_quantum() calls evq_drain_quantum(k) at the start of
 * step 5a for each 64-sample step k >= 1 of the block. */
#include "../core/fmx_config.h"
#define EVQ_BUDGET_MARGIN    (AUDIO_BLOCK_TICKS24 / 8u)    /* 8,704 ticks at 128 frames      */
#define EVQ_BUDGET_MIN       (AUDIO_BLOCK_TICKS24 / 20u)   /* 3,481 ticks                    */
#define EVQ_BUDGET_MAX_PCT_DEFAULT 50u                      /* SET_MIDI_BUDGET_MAX_PCT        */
#define EVQ_BUDGET_MAX_PCT_MIN     10u
#define EVQ_BUDGET_MAX_PCT_MAX     60u
#define EVQ_BUDGET_MAX       (AUDIO_BLOCK_TICKS24 * EVQ_BUDGET_MAX_PCT_DEFAULT / 100u) /* 34,816 at the default */
#define EVQ_TIME_CHECK_EVERY 4u                            /* events between clock reads; and after every note-on */
enum { MIDI_TIMING_NEXT_BLOCK = 0, MIDI_TIMING_STEADY = 1 };   /* SET_MIDI_TIMING */
#define EVQ_TICKS_PER_0_1MS  2400u                         /* SET_MIDI_STEADY_DELAY unit      */
/* Steady delay: 4.0 .. 20.0 ms, and never under one block plus 1 ms. */
#define EVQ_STEADY_DELAY_MIN ((AUDIO_BLOCK_TICKS24 + 24000u > 40u * EVQ_TICKS_PER_0_1MS) \
                              ? AUDIO_BLOCK_TICKS24 + 24000u : 40u * EVQ_TICKS_PER_0_1MS)
#define EVQ_STEADY_DELAY_MAX (200u * EVQ_TICKS_PER_0_1MS)

/* Once per block, before the drains: this block's budget in ticks (8.7). Uses
   tele_prev_block_ticks() and the MIDI time the drains measured in the previous block. */
uint32_t evq_block_budget(void);              /* ctx: AUDIO */
/* This block's budget minus the time all drains of this block have used; 0 when spent. */
uint32_t evq_budget_left(void);               /* ctx: AUDIO */
/* The previous block's MIDI time (all its drains), for the governor (section 9). */
uint32_t evq_prev_midi_ticks(void);           /* ctx: AUDIO */
/* Steady timing only (else nothing): handles external events due before the end of 64-sample
   step quantum_index of this block (index 0 is handled by step 3's evq_drain). */
void     evq_drain_quantum(uint32_t quantum_index);         /* ctx: AUDIO */
/* mode MIDI_TIMING_*; delay in ticks (SET_MIDI_STEADY_DELAY * EVQ_TICKS_PER_0_1MS), clamped to
   EVQ_STEADY_DELAY_MIN..MAX. Other modes are ignored. Applied by CTL_SETTING at step 2. */
void     evq_set_timing(uint8_t mode, uint32_t delay_t24);  /* ctx: AUDIO */
/* SET_MIDI_BUDGET_MAX_PCT, clamped to 10..60. Applied by CTL_SETTING at step 2. */
void     evq_set_budget_max_pct(uint8_t pct);               /* ctx: AUDIO */
/* R92, processing time per event (PROVISIONAL rows SET_MIDI_PROC_MODEL, SET_MIDI_PROC_TIME): ticks per
   external event, 0 = off; clamped to EVQ_PROC_TIME_MAX. Restarts the model's clock at now. Applied by
   CTL_SETTING at step 2. See the evq_drain.c header. */
#define EVQ_TICKS_PER_10US   240u                          /* SET_MIDI_PROC_TIME unit         */
#define EVQ_PROC_TIME_MAX    (1000u * EVQ_TICKS_PER_10US)  /* 10 ms                           */
void     evq_set_proc_time(uint32_t t24);                   /* ctx: AUDIO */
/* R110 (PROVISIONAL row SET_MIDI_PROC_PROTECT, default 0 since R113): 1 = the model steps aside while only releases
   fit (as R92); 0 = it keeps pacing strictly and the full-queue rules of midi_in act. Applied at step 2. */
void     evq_set_proc_protect(uint8_t on);                  /* ctx: AUDIO */
#endif
