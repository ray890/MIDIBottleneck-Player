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
/* set_store.c - settings load and save (13.7, WP-13-3).
 *
 * The four sectors of STOR_SETTINGS hold snapshots in rotation (not a journal):
 *    0 "FMXS"   4 u16 version (2)   6 u16 count   8 u32 seq   12 u32 crc32
 *   16 count entries { u16 id; i32 value; }, 6 bytes each, little endian, packed, ascending ID.
 * The crc32 of version 2 covers bytes 4..11 (version, count, seq) and then the entries, so a torn
 * header is caught (review M5); every later version must keep that rule. Version 1 (older builds:
 * crc32 of the entries alone) is still read; this build writes only version 2. A seq of
 * 0xFFFFFFFF, a version of 0 or 0xFFFF are erased-looking and count as damaged; a save never
 * writes a seq above SNAP_SEQ_TOP, so seq never wraps. A queued write counts as stored only after it reads back
 * (set_settle, review H1); a failed one makes the settings dirty again and is retried to the same sector.
 * Only global values that differ from their default are stored, so a later firmware's changed
 * default reaches an untouched setting. Per-part rows (section 5 stores them) and run-time rows
 * (SET_F_NOSAVE) are never stored. The payload ends below byte 0xF00: bytes 0xF00..0xF07 of every
 * sector stay 0xFF (the update loader's record slot; storage refuses data there). The request is
 * made with stor_write_request_n(), so the rest of the sector is 0xFF as well.
 *
 * Load: the valid sector with the highest seq. A sector counts as valid when the magic, the
 * version (1 or 2) and the crc agree. A sector of a higher version is not read; if it is the newest, the
 * defaults are used (a newer firmware wrote it). Unknown IDs are skipped, values are clamped.
 * Save: the next sector in rotation gets seq + 1. A snapshot equal to the newest stored one is not
 * written (a per-part change alone does not wear the flash).
 *
 * Autosave: SET_SYS_AUTOSAVE = 1 and dirty: SET_SAVE_DELAY_MS after the last change one request.
 * An explicit save (set_save_request()) requests at once and calls stor_force(); O-13-8: storage
 * has no "immediate" flag in the request, so this is the autosave path plus stor_force().
 * The settings service never posts group 0x03 (keys_setting_changed() is that path). */
#include "settings.h"
#include "../storage/storage.h"
#include "../core/crc32.h"
#include "../core/fmx_attrs.h"
#include "../boot/boot_safe.h"
#include "../hal/hal.h"

#define SNAP_HDR   16u
#define SNAP_ENT    6u
#define SNAP_BYTES (SNAP_HDR + SNAP_ENT * SET_SNAP_MAX)   /* 3,838 */
#define SNAP_READ  3840u                                  /* = 0xF00 */

enum { K_BAD = 0, K_GOOD, K_FUTURE };   /* K_GOOD: version 1 or 2, readable here */

static uint8_t  s_buf[SNAP_READ] FMX_POOL;
static uint8_t  s_newest;          /* sector of the newest valid snapshot (3 when none: first save uses 0) */
static uint32_t s_seq;             /* its seq (0 when none) */
static uint8_t  s_have;            /* 1 = s_cur_* describe a stored snapshot */
static uint16_t s_cur_count;
static uint32_t s_cur_crc;
static int      s_status;
static uint16_t s_skipped;
static uint8_t  s_armed;
static uint32_t s_seen_chg, s_t0;
static uint8_t  s_pend, s_pend_sector;     /* a queued write not yet confirmed written (review H1) */
static uint16_t s_pend_count;
static uint32_t s_pend_seq, s_pend_crc;

/* ctx: MAIN */
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
/* ctx: MAIN */
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
/* ctx: MAIN */
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
/* ctx: MAIN */
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* ctx: MAIN. crc32 of the entries alone (the equality test of a save compares this). */
static uint32_t entries_crc(uint16_t n) { return crc32_update(0u, s_buf + SNAP_HDR, (uint32_t)n * SNAP_ENT); }

/* ctx: MAIN. crc32 of header bytes 4..11 (version, count, seq) and then the n entries: the check
   value of version 2 and of every later version (a later version keeps this rule, so a sector it
   wrote can be told from a torn one without knowing its layout). */
static uint32_t header_crc(uint16_t n)
{
    return crc32_update(crc32_update(0u, s_buf + 4, 8u), s_buf + SNAP_HDR, (uint32_t)n * SNAP_ENT);
}

/* ctx: MAIN. Classifies the sector image in s_buf; *crc is the crc of the entries alone.
   Erased-looking header fields (seq 0xFFFFFFFF, version 0 or 0xFFFF) are a torn write: bad
   (review M5). Version 1 (older builds): crc of the entries alone. Version 2 and later: crc over
   the header too; only a sector that passes it may count as "written by newer firmware". */
static int snap_kind(uint16_t *count, uint32_t *seq, uint32_t *crc)
{
    uint16_t ver, n;
    if (s_buf[0] != 'F' || s_buf[1] != 'M' || s_buf[2] != 'X' || s_buf[3] != 'S') return K_BAD;
    ver = rd16(s_buf + 4);
    n = rd16(s_buf + 6);
    *seq = rd32(s_buf + 8);
    if (*seq == 0xFFFFFFFFu || ver == 0u || ver == 0xFFFFu || n > SET_SNAP_MAX) return K_BAD;
    if (ver == 1u) {
        if (entries_crc(n) != rd32(s_buf + 12)) return K_BAD;
    } else {
        if (header_crc(n) != rd32(s_buf + 12)) return K_BAD;
        if (ver > SET_SNAP_VERSION) return K_FUTURE;
    }
    *crc = entries_crc(n);
    *count = n;
    return K_GOOD;
}

/* The highest seq a save may write (as preset_bank.c): seq never wraps and never reaches the
   erased word 0xFFFFFFFF. At one save per second this is 136 years away. */
#define SNAP_SEQ_TOP 0xFFFFFF00u

/* ctx: INIT. Defaults, then the newest valid snapshot. Needs stor_init() done. */
int set_init(void)
{
    uint8_t kind[SET_SNAP_SECTORS];
    uint32_t seqs[SET_SNAP_SECTORS], crcs[SET_SNAP_SECTORS];
    uint16_t counts[SET_SNAP_SECTORS];
    uint32_t i, best = SET_SNAP_SECTORS;
    int damaged = 0;
    int8_t old_bl = -1, old_ce = -1;           /* build 30/31 entries BASS LIMIT / SPEAKER CEILING: -1 = none */
    uint8_t lim_seen = 0u;                     /* the snapshot carries a SPEAKER LIMITER entry */
    uint8_t old_all = 0u;                      /* the snapshot stored QUEUE FULL = DROP ALL (before version 4) */
    uint16_t ver;                              /* the snapshot's format version (below 3: four SPEAKER LIMITER modes) */

    set_fill_defaults();
    g_set_dirty = 0; g_set_chg = 0; s_armed = 0;
    s_newest = (uint8_t)(SET_SNAP_SECTORS - 1u); s_seq = 0u; s_have = 0u; s_skipped = 0u; s_pend = 0u;
    s_status = SET_LOAD_NO_SNAPSHOT;
    if (boot_is_safe()) return 0;              /* safe mode (17.5): the stored settings are not read */

    for (i = 0; i < SET_SNAP_SECTORS; i++) {
        kind[i] = K_BAD; seqs[i] = 0u; crcs[i] = 0u; counts[i] = 0u;
        if (stor_read(STOR_SETTINGS, i * STOR_SECTOR_BYTES, s_buf, SNAP_READ) != STOR_OK) { damaged = 1; continue; }
        kind[i] = (uint8_t)snap_kind(&counts[i], &seqs[i], &crcs[i]);
        if (kind[i] == K_BAD) {
            if (s_buf[0] == 'F' && s_buf[1] == 'M' && s_buf[2] == 'X' && s_buf[3] == 'S') damaged = 1;
        } else if (best == SET_SNAP_SECTORS || seqs[i] > seqs[best]) {
            best = i;
        }
    }
    if (best == SET_SNAP_SECTORS) return 0;
    s_newest = (uint8_t)best; s_seq = seqs[best];
    if (kind[best] == K_FUTURE) { s_status = SET_LOAD_FUTURE; return 0; }

    if (stor_read(STOR_SETTINGS, best * STOR_SECTOR_BYTES, s_buf, SNAP_READ) != STOR_OK) {
        s_status = SET_LOAD_NO_SNAPSHOT; s_newest = (uint8_t)(SET_SNAP_SECTORS - 1u); s_seq = 0u;
        return 0;
    }
    ver = rd16(s_buf + 4);
    for (i = 0; i < counts[best]; i++) {
        const uint8_t *e = s_buf + SNAP_HDR + i * SNAP_ENT;
        uint16_t id = rd16(e);
        int32_t v = (int32_t)rd32(e + 2);
        const set_desc_t *d = set_desc(id);
        if (id == (uint16_t)SET_SPK_BASS_LIMIT) { old_bl = (int8_t)(v != 0); continue; }   /* build 30/31 rows: mapped below */
        if (id == (uint16_t)SET_SPK_CEILING)    { old_ce = (int8_t)(v != 0); continue; }
        if (id == (uint16_t)SET_SPK_LIMITER) {
            lim_seen = 1u;
            if (ver < 3u && v >= 2 && v <= 3) v += 2;   /* R193: four-mode FULL RANGE / MULTI-BAND are 4 / 5 now */
        }
        if (ver < 4u && id == (uint16_t)SET_MIDI_FULL_MODE && v == 2) { v = 1; old_all = 1u; }   /* T15: the old DROP ALL, see below */
        if (ver < 4u && id == (uint16_t)SET_MIDI_NOTEOFF_PROT) { s_skipped++; continue; }        /* a test switch then: not kept */
        if (!d || (d->flags & (SET_F_PER_PART | SET_F_NOSAVE))) { s_skipped++; continue; }
        if (v < d->min) { v = d->min; s_skipped++; }
        if (v > d->max) { v = d->max; s_skipped++; }
        g_set_val[d - g_set_desc] = set_clamp(d, v);       /* also rounds to the allowed steps (L2, L3) */
    }
    /* T15 (project decision of 24 Dec): QUEUE FULL's old DROP ALL dropped the newest messages, note-offs too: that is DROP NEW with
       NOTE-OFF PROTECT off now (2 is DROP OLD since version 4). */
    if (old_all) {
        const set_desc_t *dp = set_desc(SET_MIDI_NOTEOFF_PROT);
        if (dp) g_set_val[dp - g_set_desc] = 0;
    }
    /* Build 32: SPEAKER LIMITER replaces BASS LIMIT and SPEAKER CEILING. A snapshot of build 30/31 that stored either
       (the user had switched one on; off was their default) gives the mode from them: BASS LIMIT as stored, else off;
       SPEAKER CEILING as stored, else as BASS LIMIT (R118: before the split BASS LIMIT switched both, and the build 31
       saver stored the ceiling while BASS LIMIT was on). A snapshot with neither keeps the default (MULTI-BAND). */
    if (!lim_seen && (old_bl >= 0 || old_ce >= 0)) {
        const set_desc_t *dm = set_desc(SET_SPK_LIMITER);
        int32_t bl = old_bl > 0 ? 1 : 0;
        int32_t ce = old_ce >= 0 ? (int32_t)old_ce : bl;
        if (dm) g_set_val[dm - g_set_desc] = set_spk_lim_mode(bl, ce);   /* ce 1 = the ceiling's LIMIT */
    }
    set_spk_lim_sync(0);
    s_have = 1u; s_cur_count = counts[best]; s_cur_crc = crcs[best];
    s_status = damaged ? SET_LOAD_FALLBACK : SET_LOAD_OK;
    return 0;
}

/* ctx: MAIN */
int set_load_status(void) { return s_status; }
/* ctx: MAIN */
uint16_t set_load_skipped(void) { return s_skipped; }

/* ctx: MAIN. Settles a queued write once storage is idle (the pattern of preset_session.c
   settle_pending): the target sector becomes the newest only if it reads back as a valid snapshot
   with the queued seq and entries; otherwise the old newest stays and the settings are dirty again,
   so the retry goes to the same sector, never over the good one. 1 = still pending. */
static int set_settle(void)
{
    uint16_t cnt = 0u;
    uint32_t seq = 0u, crc = 0u;
    if (!s_pend) return 0;
    if (stor_busy()) return 1;
    s_pend = 0u;
    if (stor_read(STOR_SETTINGS, (uint32_t)s_pend_sector * STOR_SECTOR_BYTES, s_buf, SNAP_READ) == STOR_OK &&
        snap_kind(&cnt, &seq, &crc) == K_GOOD &&seq == s_pend_seq && cnt == s_pend_count && crc == s_pend_crc) {
        s_newest = s_pend_sector; s_seq = s_pend_seq; s_have = 1u; s_cur_count = cnt; s_cur_crc = crc;
    } else {
        g_set_dirty = 1;
    }
    return 0;
}

/* ctx: MAIN. 1 while a settings change is not yet confirmed written (dirty, or a queued write not
   yet read back). Settles a finished write first. */
int set_save_pending(void)
{
    if (boot_is_safe()) return 0;       /* nothing is stored in safe mode, so nothing waits to be */
    (void)set_settle();
    return (g_set_dirty || s_pend) ? 1 : 0;
}

/* ctx: MAIN. Builds the snapshot and requests the write. 0 = nothing more to do (queued or equal
   to the stored one), else retry later (storage busy, refused, an earlier write still pending). */
static int set_snapshot_write(void)
{
    uint16_t i, n = 0u;
    uint32_t crc, len, seq;
    uint8_t sector;
    int rc;
    if (set_settle()) return STOR_ERR_BUSY;     /* one settings write at a time */
    for (i = 0; i < g_set_desc_count && n < SET_SNAP_MAX; i++) {
        const set_desc_t *d = &g_set_desc[i];
        uint8_t *e;
        if (d->flags & (SET_F_PER_PART | SET_F_NOSAVE)) continue;
        if (set_val_saved(i) == d->def) continue;          /* a temporary row is written with its kept value (O-15-3) */
        e = s_buf + SNAP_HDR + (uint32_t)n * SNAP_ENT;
        wr16(e, d->id); wr32(e + 2, (uint32_t)set_val_saved(i));
        n++;
    }
    crc = entries_crc(n);
    if (s_have && n == s_cur_count && crc == s_cur_crc) { g_set_dirty = 0; return 0; }
    sector = (uint8_t)((s_newest + 1u) % SET_SNAP_SECTORS);
    if (s_seq >= SNAP_SEQ_TOP) return STOR_ERR_RANGE;   /* stays dirty; see SNAP_SEQ_TOP */
    seq = s_seq + 1u;
    s_buf[0] = 'F'; s_buf[1] = 'M'; s_buf[2] = 'X'; s_buf[3] = 'S';
    wr16(s_buf + 4, SET_SNAP_VERSION); wr16(s_buf + 6, n);
    wr32(s_buf + 8, seq); wr32(s_buf + 12, header_crc(n));
    len = SNAP_HDR + (uint32_t)n * SNAP_ENT;
    rc = stor_write_request_n(STOR_SETTINGS, sector, s_buf, len);
    if (rc != STOR_OK) return rc;
    /* promoted to s_newest / s_seq / s_cur_* only after the read-back (set_settle) */
    s_pend = 1u; s_pend_sector = sector; s_pend_seq = seq; s_pend_count = n; s_pend_crc = crc;
    g_set_dirty = 0;
    return 0;
}

/* ctx: MAIN. Explicit save (SAVE SETTINGS): requests at once if there is something to save, then
   asks storage to write without waiting for silence. Not dirty: no request. */
void set_save_request(void)
{
    if (boot_is_safe()) return;
    (void)set_settle();
    if (g_set_dirty) (void)set_snapshot_write();
    stor_force();
}

/* ctx: MAIN. Every setting to its default, all pending for the engine, dirty (autosave follows). */
void set_defaults(void)
{
    set_fill_defaults();
    set_apply_all();
    g_set_dirty = 1; g_set_chg++;
}

/* ctx: MAIN. Autosave timer: one request SET_SAVE_DELAY_MS after the last change. */
void set_store_task(void)
{
    uint32_t now;
    if (boot_is_safe()) { g_set_dirty = 0; s_armed = 0u; g_set_remote &= (uint8_t)~1u; return; }   /* a change lasts until the restart (17.5) */
    (void)set_settle();                 /* confirms or rejects a finished write even when nothing is dirty */
    if (!g_set_dirty) { s_armed = 0u; return; }   /* machine settings are always kept (project decision of 2026-11-23); SET_SYS_AUTOSAVE is no longer read */
    now = hal_ms();
    if (!s_armed || g_set_chg != s_seen_chg) { s_armed = 1u; s_seen_chg = g_set_chg; s_t0 = now; return; }
    if ((uint32_t)(now - s_t0) < SET_SAVE_DELAY_MS) return;
    s_armed = 0u;                       /* a refused request is retried after another delay */
    if ((g_set_remote & 1u) && !set_remote_budget()) return;   /* an allowed computer's save counts against its allowance (O-15-3) */
    if (set_snapshot_write() == 0) g_set_remote &= (uint8_t)~1u;
}
