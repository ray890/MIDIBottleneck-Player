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
/* fmsynth.h - the portable FM engine's plain C API (research/16 section 5). Own code, GPL-3.0-only.
 *
 * One synthesizer per process (the engine keeps its state in static memory). Threads: fmsynth_midi() may be
 * called from one sending thread while fmsynth_render_*() runs on one audio thread; it never blocks (a lock-free
 * single-writer, single-reader ring). Everything else runs inside the render call: MIDI parsing, the engine's
 * "main" work (program changes, settings) and the sound, block by block, exactly as the FM-1 does.
 *
 * The sound is the FM-1's own sound as a computer receives it over USB (the copy taken before the equalizer and
 * the volume knob, with the SysEx master volume): no speaker correction, no bass management, no equalizer (those
 * belong to the FM-1's built-in speaker). */
#ifndef FMSYNTH_H
#define FMSYNTH_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Sample rates: any whole number of hertz from FMSYNTH_RATE_MIN to FMSYNTH_RATE_MAX (in the package's normal
   build, FMX_RUNTIME_RATE). The usual ones, for a menu: FMSYNTH_RATE_PRESETS. The engine works in steps of
   1.451 ms (128 frames per block at 44,100 Hz; at other rates a block holds 2 x about 64 x rate / 44,100
   frames, varying by one or two so the timing stays exact); fmsynth_render_*() take any frame count. */
#define FMSYNTH_RATE_MIN 8000u
#define FMSYNTH_RATE_MAX 96000u
#define FMSYNTH_RATE_PRESETS { 11025u, 16000u, 22050u, 32000u, 44100u, 48000u, 88200u, 96000u }
#define FMSYNTH_BLOCK_FRAMES 128u   /* frames per block at 44,100 Hz (fixed-rate builds: always) */

/* 0 = ok; -1 = sample rate not supported (outside 8,000 .. 96,000 Hz; a fixed-rate build, -DFMX_RATE_HZ, takes
   only its own rate); -2 = already started. Call once, before any other function. */
int  fmsynth_init(uint32_t rate_hz);
/* One whole MIDI message (channel message, system message, or a complete SysEx F0 ... F7). Returns 0 = queued,
   -1 = not queued (queue full, empty or malformed message). Never blocks. */
int  fmsynth_midi(const uint8_t *msg, uint32_t len);
/* frames stereo frames, interleaved left/right, any count (a block adapter keeps the rest of a block for the
   next call). 16-bit: rounded and clipped. 32-bit: the engine's own form, 24-bit values (-8388608..8388607). */
void fmsynth_render_s16(int16_t *lr, uint32_t frames);
void fmsynth_render_s32(int32_t *lr, uint32_t frames);
/* all notes off at once (all sound off, reset controllers, sustain off, on all 16 channels) */
void fmsynth_panic(void);

/* ---------- FM Core phase 1: the PC profile (build switch -DFMSYNTH_PC_PROFILE=1; never in the FM-1) ----------
 * One-thread contract: every call comes from one thread (the player's sound thread), except fmsynth_stats(),
 * which any thread may call. No artificial message limit: when the engine's queue (or the input list) fills,
 * what it holds is applied at once and reading goes on; only the processor's speed limits the rate. With
 * the PC profile, fmsynth_midi() (above) is the same as fmsynth_event()/fmsynth_sysex() with offset 0, and
 * fmsynth_init() may be called again after fmsynth_shutdown(). No floating point in any call below.
 * Build switch -DFMSYNTH_QUEUE_ONE_THREAD=1 (12-11; default 0 = barriers kept, as on the FM-1): the engine's event
 * queue drops its memory barriers (plain 32-bit loads and stores; no fence per message). Same sound, bit for bit.
 * Safe exactly when the contract above holds: no two calls run at the same time (fmsynth_stats() and
 * fmsynth_auto_limit() excepted), and calls from different threads are handed over through a lock or another
 * synchronisation that orders memory. Needs the PC profile; see README.md. */
#ifndef FMSYNTH_PC_PROFILE
#define FMSYNTH_PC_PROFILE 0
#endif
#if FMSYNTH_PC_PROFILE
/* the stages of one engine block, in order (fmsynth_stats_t.stage_ticks): MIDI intake (reading the input list);
   the engine's main work (settings, program changes, preparing sounds); applying the messages (note starts and
   their envelopes, controllers); planning (voice budget); the voice loop; the chorus (drop 3: the insert chain,
   chorus with distortion, filter and phaser, all off by default); the delay; the reverb; the rest of the effects
   (the DC blocker); output (FM gain, equalizer, master volume, limiter, conversion); the end (statistics, copying
   the block out). Drop 2 had one effects stage: its time is now CHORUS + DELAY + REVERB + EFFECTS. */
enum { FMSYNTH_STAGE_INTAKE, FMSYNTH_STAGE_MAIN, FMSYNTH_STAGE_APPLY, FMSYNTH_STAGE_PLAN, FMSYNTH_STAGE_VOICES,
       FMSYNTH_STAGE_CHORUS, FMSYNTH_STAGE_DELAY, FMSYNTH_STAGE_REVERB, FMSYNTH_STAGE_EFFECTS,
       FMSYNTH_STAGE_OUTPUT, FMSYNTH_STAGE_END, FMSYNTH_STAGES };
typedef struct { uint8_t status, d1, d2, pad; uint32_t offset; } fmsynth_ev_t;
typedef struct {
    uint32_t received;     /* messages accepted by fmsynth_event / _events / _sysex / _midi */
    uint32_t refused;      /* not accepted: malformed, not started, or no room even after applying */
    uint32_t played, dropped, ignored, waiting;   /* the engine's own balance (counted per message) */
    uint32_t voices, voices_peak;                 /* voices sounding at the last block's end; the most seen */
    uint32_t queue_peak;   /* most events the engine's queue held at once (its size: 256) */
    uint32_t refills;      /* times the queue was applied early to make room (floods only) */
    uint32_t early, late;  /* placement option: events applied before their 1.45 ms step (refills), and
                              packets whose step was already rendered (applied at the next step instead) */
    uint32_t blocks;       /* engine blocks rendered since fmsynth_init */
    /* drop 2. Counts and times since fmsynth_init; a player takes two copies and subtracts (64-bit: no wrap). */
    uint32_t prog_changes; /* program changes the engine applied (counted with -DFMSYNTH_STAGE_TIMES=1 only) */
    uint32_t prog_loads;   /* of those, sounds prepared anew by the engine's main work (a DX7 bank load) */
    uint32_t timed;        /* 1 = this build times its stages and a clock is set (fmsynth_set_clock) */
    /* drop 3 (counted with -DFMSYNTH_STAGE_TIMES=1 only, like prog_changes) */
    uint32_t prog_reused;  /* of prog_changes, those that needed no sound prepared (GM mode, a built-in bank): the
                              rest asked for a DX7 bank load, prog_loads of which were done (a newer one may replace
                              a load not yet done) */
    uint32_t voices_stolen;   /* sounding voices cut off (faded in 2.9 ms) for a new note at the voice limit */
    uint32_t voices_reused;   /* voices taken over for a new note that were already silent (or a DX7-mode slot) */
    uint32_t voices_shed;     /* voices faded out by the voice budget (the engine was short of time) */
    uint32_t pad2;
    uint64_t prog_load_ticks;   /* the main stage's time in blocks that prepared a sound (the host's clock ticks) */
    uint64_t stage_ticks[FMSYNTH_STAGES];   /* time per stage, FMSYNTH_STAGE_* below, in the host's clock ticks */
} fmsynth_stats_t;
/* offset: frames from the start of the next render call. Offsets never decrease between calls (an earlier
   one is moved up to the previous message's); an offset at or beyond that call's length is carried to the
   following call. Used only with the placement option on; otherwise every message takes effect at the next
   engine block (as the FM-1). 0 = queued, -1 = refused. Status bytes 0x80..0xFF; running status refused. */
int  fmsynth_event(uint8_t status, uint8_t d1, uint8_t d2, uint32_t offset);
int  fmsynth_events(const fmsynth_ev_t *ev, uint32_t n);     /* returns how many were queued */
int  fmsynth_sysex(const uint8_t *msg, uint32_t len, uint32_t offset);   /* F0 ... F7 */
/* gain_q16: 65,536 = unchanged (identical to the calls above); at most 1,048,576 (16 x). Above 65,536 the limiter's
   ceiling is lower by as much, so with the limiter on (0x0804) the louder sound is not cut either. */
void fmsynth_render_s16_gain(int16_t *lr, uint32_t frames, uint32_t gain_q16);
void fmsynth_render_s32_gain(int32_t *lr, uint32_t frames, uint32_t gain_q16);
void fmsynth_shutdown(void);        /* afterwards fmsynth_init() may start it again, at any rate */
int  fmsynth_reset(void);           /* a fresh start at the same rate (settings back to their defaults) */
/* 1.45 ms placement (off by default): each message takes effect at the start of the engine's 64-sample step
   (1.451 ms) that holds its offset: at most one step early, never late, except a message whose step the
   previous render call already produced (counted in stats.late) */
void fmsynth_set_placement(int on);
/* the engine's settings by number (settings/settings.h SET_*); part -1 = a global setting. 0 = ok */
int     fmsynth_set(uint16_t id, int part, int32_t value);
int32_t fmsynth_get(uint16_t id, int part);
/* The level meter (local change; the rendering thread only). on != 0: from the next block on the highest
   sample is kept as it was just before the limiter and the cut to full scale (16,777,216 = full scale; the engine holds
   it below 8 times that). fmsynth_meter_take gives it and starts again at 0. fmsynth_meter_limited: what the limiter
   did in the time that last take covers: 1 = turned the sound down, 0 = did not, -1 = it is off (0x0804). The sound is
   the same on and off; off by default. */
void     fmsynth_meter(int on);
uint32_t fmsynth_meter_take(void);
int      fmsynth_meter_limited(void);
int      fmsynth_set_voice_limit(uint32_t n);   /* 1 .. fmsynth_voice_max(); default 32 */
uint32_t fmsynth_voice_max(void);               /* the build's voice pool (build option VOICE_MAX, default 32) */
/* bigpool (b): the voice slots reserved now. A fixed pool (VOICE_MAX <= 254): VOICE_MAX. A wide pool
   (-DVOICE_MAX=255..65535, PC only): memory is reserved for the voices the limit asks for; fmsynth_set_voice_limit()
   reserves it at once and returns -3 (nothing changed) when the memory is not there; a lower limit gives its memory
   back once the voices above it have ended. */
uint32_t fmsynth_voice_pool(void);
int  fmsynth_stats(fmsynth_stats_t *out);       /* any thread; 0 = ok */
/* Whole engine blocks (drop 2). The engine's block is two 1.45 ms steps: 128 frames at 44,100 Hz, at other rates
   2 x about 64 x rate / 44,100 frames; both steps of a block are equally long, so it varies by two (48,000 Hz:
   138 or 140, on average 139.3). Returns the frames the next
   render call must produce to end exactly at an engine block's end: the rest of the current block if a render
   call stopped inside one, else the whole next block. after (may be 0) receives the length of the block that
   follows. A player that renders exactly these pieces never splits a block, so with the placement option on no
   message is applied late (stats.late stays 0) at any rate. Cheap: two divisions, nothing changes. */
uint32_t fmsynth_block_frames(uint32_t *after);
/* Direct hand-over (drop 2): channel messages (0x80..0xEF) given to fmsynth_event() reach the engine as they are,
   without being packed into USB-MIDI packets and unpacked again; the sound is identical (test_pc check h). On by
   default; 0 = the drop 1 way (packets), kept for that check. System messages and SysEx always go as packets. */
void fmsynth_set_direct(int on);
/* Stage times (drop 2; builds with -DFMSYNTH_STAGE_TIMES=1 only). now: the host's clock, any steady counter that
   counts up (32 bits, may wrap; for example QueryPerformanceCounter's low half); 0 = off (the default: then each
   timing point costs one test). Called from the render thread only. 0 = ok, -1 = this build has no stage times. */
int  fmsynth_set_clock(uint32_t (*now)(void));
/* The load clock (12-10): the clock the automatic voice limit (the engine's "governor", setting 0x0401, on by
   default) and the engine's time measurements use to see how long a block took. Without it they read the sample
   count, which stands still inside a block: every measured time is 0 and the automatic voice limit never acts.
   fn returns the time now from a real, steady (monotonic) clock, scaled to 24,000,000 ticks per second, as a 32-bit
   number that wraps (every 178.9 s; the engine only subtracts two readings a few milliseconds apart). For example
   (uint32_t)(QueryPerformanceCounter x 24,000,000 / its frequency), computed in 64 bits. user is handed back to fn
   unchanged. fn is called from inside the render calls, many times per engine block (37 on average in the package's
   test song, more while many messages arrive), so it must be quick and must not block.
   fn = 0 (the default) restores the behaviour without a load clock; the output is then bit-identical to earlier
   packages. Set or clear it while no render call is running (before the first render, or from the render thread
   between two calls). It stays set across fmsynth_init, fmsynth_reset and fmsynth_shutdown.
   What stays repeatable with a clock set: everything except the automatic voice limit's own action. When and where
   a message takes effect never depends on the load clock, so as long as no block comes near the limit (and always
   with setting 0x0401 = 0) the output is bit-identical to the output without a clock. When blocks take too long
   (predicted above 90 % of a block's playing time, or the previous block over 100 %), the engine fades out voices
   and lowers its own voice cap for a while; which voices, and when, then depends on the computer's speed. From
   87 % on, new notes start with at most 2 operators (24 Dec).
   Setting 0x0404 (KEEP AUDIO BLOCK ON TIME) starts at 0 here and at 1 on the FM-1. At 1, builds with at most 32
   voices also leave voices out inside a block that would be late, whatever 0x0401 says, and the two marks above are 97 % and 94 %. */
void fmsynth_set_load_clock(uint32_t (*fn)(void *user), void *user);
/* MIDIBottleneck local change (25 Dec 2026): new notes that would lift the predicted block above pct % of its playing time start with
   at most 2 operators, without the engine's own automatic voice limit (0x0401 = 0): for a player that limits the voices itself.
   0 = off (at first). Needs a load clock. Render thread, between two calls. */
void fmsynth_simpler_notes(uint32_t pct);
/* The automatic voice limit's state (12-11), for a player's statistics panel: the figures at the end of the last
   finished engine block. Any thread may call it, like fmsynth_stats(); read only, it changes nothing. 0 = ok,
   -1 = out is 0 or no consistent copy (as fmsynth_stats). Before the first block of a run the figures are the
   previous run's (all 0 before the first block ever). */
typedef struct {
    uint32_t cap;       /* the automatic voice limit's own cap: fmsynth_voice_max() while it is not limiting (also with
                           setting 0x0401 = 0); lower (at least 4) for a while after it acted, then back up by one voice
                           per 8 calm blocks (about 23 ms) */
    uint32_t allowed;   /* voices allowed now: the lower of the voice limit (fmsynth_set_voice_limit) and cap */
    uint32_t shed;      /* voices it has faded out since fmsynth_init (or fmsynth_reset); always counted. In builds with
                           -DFMSYNTH_STAGE_TIMES=1 fmsynth_stats_t.voices_shed counts the same fades */
    uint32_t enabled;   /* 1 = on (setting 0x0401, the default), 0 = off */
} fmsynth_auto_limit_t;
int  fmsynth_auto_limit(fmsynth_auto_limit_t *out);
#endif

#ifdef __cplusplus
}
#endif
#endif
