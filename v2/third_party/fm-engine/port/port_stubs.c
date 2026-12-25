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
/* port_stubs.c - what the engine needs from the parts of the firmware the package leaves out (step P1 list:
 * tools/find-undefined.sh over sources.txt). Own code, GPL-3.0-only.
 *
 * Left out, with a do-nothing stand-in: the equalizer, the speaker correction and bass management (the FM-1's
 * built-in speaker only; fixed requirements FR-SPK-0..4 stay in the firmware), flash storage (reads as erased
 * flash, as a first start of the FM-1; writes are refused), the local keys, the screen, the Home wave picture.
 * Replaced: the program source for banks 0 and 1 (preset_load / preset_load_patch, as presets/preset_bank.c does
 * for those two banks; the user's own preset slots do not exist here) and the clock, MIDI input and USB audio of
 * the board layer (hal_*), which fmsynth.c drives. */
#include <string.h>
#include "core/fmx_types.h"
#include "control/control.h"
#include "storage/storage.h"
#include "presets/presets.h"
#include "presets/preset_factory.h"
#include "fm_engine/fm_patch.h"
#include "gm/gm.h"
#include "telemetry/telemetry.h"

/* equalizer (section 12): not in the package */
void eq_process(int32_t *l, int32_t *r, uint32_t n)       { (void)l; (void)r; (void)n; }
void eq_process_copy(int32_t *l, int32_t *r, uint32_t n)  { (void)l; (void)r; (void)n; }
void eq_ctl_apply(const ctl_cmd_t *c)                     { (void)c; }
int  eq_settings_hook(uint16_t id, uint8_t part, int32_t value) { (void)id; (void)part; (void)value; return 0; }

/* telemetry's MIDI echo lines and per-channel note counts (section 16, the FM-1's status report; called from
 * midi_in.c since the 12-12 telemetry fixes): the package has no status report, so they do nothing here */
void tele_echo_push(uint32_t t24, uint8_t src, uint8_t b0, uint8_t b1, uint8_t b2) { (void)t24; (void)src; (void)b0; (void)b1; (void)b2; }
int  tele_echo_is_on(void)                                    { return 0; }   /* midi_in.c asks before it pushes (T15, 24 Dec) */
void tele_count_ch(uint8_t ch)                                { (void)ch; }

/* speaker correction and bass management (section 12, FR-SPK): the FM-1's speaker only, never in the package */
void     spk_process(int32_t *l, int32_t *r, uint32_t n)      { (void)l; (void)r; (void)n; }
void     spk_corr_copy(int32_t *l, int32_t *r, uint32_t n)    { (void)l; (void)r; (void)n; }
uint32_t spk_on_knob(uint32_t pot)                            { (void)pot; return 0u; }
void     spk_setting(uint16_t id, int32_t v)                  { (void)id; (void)v; }
uint8_t  spk_corr_active(void)                                { return 0u; }
uint8_t  spk_blim_active(void)                                { return 0u; }   /* R114 BASS mark: no bass limiter here */
uint8_t  spk_lim_over(void)                                   { return 0u; }   /* Colour3 (T12): no speaker limiter here */
void     spk_defer(uint8_t on)                                { (void)on; }
int      spk_post_setting(uint16_t id, int32_t value)         { (void)id; (void)value; return 0; }
uint8_t  spk_on_speaker(void)                                 { return 0u; }   /* no speaker here: VOLUME CEILING's speaker stage never runs */
uint8_t  spk_ceil_active(void)                                { return 0u; }

/* VOLUME CEILING (R190-R192, 4 Dec 2026): its file needs the speaker limiter's saturator (spk_blim.c), which the
   package leaves out. LIMIT (the default) is the master limiter, which the package has; since N40 (23 Dec 2026) the
   copy the package returns goes through it (fx_limiter_copy). Delegated 4 Dec: SATURATE has no saturator here (the
   master limiter is off in that mode), so on the PC it acts like OFF; the FM-1 is unaffected. */
void     aout_vceil_init(void)                                { }
void     aout_vceil_set(uint8_t mode, uint8_t final_on)       { (void)mode; (void)final_on; }
void     aout_vceil_cfg(uint16_t id, int32_t v)               { (void)id; (void)v; }
uint8_t  aout_vceil_flat(int32_t *l, int32_t *r, uint32_t n)  { (void)l; (void)r; (void)n; return 0u; }
void     aout_vceil_copy(int32_t *l, int32_t *r, uint32_t n)  { (void)l; (void)r; (void)n; }
void     aout_vceil_copy_reset(void)                          { }
int32_t  aout_vceil_flat_limit(int32_t *r52)                  { *r52 = 284341207; return 15838716; }   /* T11: CEILING OFFSET does nothing on the PC */
uint8_t  aout_vceil_spk(int32_t *l, uint32_t n)               { (void)l; (void)n; return 0u; }
void     aout_vceil_flag_tap(uint8_t flags)                   { (void)flags; }

/* local keys, screen, Home wave picture */
int  keys_setting_changed(uint16_t id, int32_t value) { (void)id; (void)value; return 0; }
void ui_input_set_accel(uint8_t on)                   { (void)on; }
void aout_scope_tap(const int32_t *dst, uint32_t frames) { (void)dst; (void)frames; }
void aout_scope_tap_spk(const int32_t *dst, uint32_t frames) { (void)dst; (void)frames; }
/* the FM-1's level meter (feature E1, build 28): the package has no meter page; read-only tap, so a no-op changes no sample */
void aout_meter_tap(const int32_t *dst, uint32_t frames, uint8_t limiting) { (void)dst; (void)frames; (void)limiting; }
/* the MONITOR page's synth peak for the one-press FM GAIN fix (R117): no MONITOR page in the package; read-only tap, so a no-op changes no sample */
void aout_fmg_tap(const int32_t *l, const int32_t *r, uint32_t n) { (void)l; (void)r; (void)n; }

/* flash storage: reads as erased flash (0xFF), so the settings start at their defaults as on a first start */
int  stor_read(stor_region_t region, uint32_t off, void *dst, uint32_t n)
{ (void)region; (void)off; memset(dst, 0xFF, n); return STOR_OK; }
int  stor_write_request_n(stor_region_t region, uint16_t sector, const void *src, uint32_t n)
{ (void)region; (void)sector; (void)src; (void)n; return STOR_ERR_RANGE; }
int  stor_busy(void)  { return 0; }
void stor_force(void) { }

/* the program source: banks 0 (stock's factory DX7 voices) and 1 (the General MIDI bank converted to DX7 voices),
   as pb_load_any() in presets/preset_bank.c; every other bank number holds no DX7 voice here */
static int port_load(uint8_t bank, uint8_t index, uint8_t vmem[128], uint8_t *mask)
{
    if (bank == BANK_FACTORY) {
        if (index > 127u) return PRESET_ERR_RANGE;
        if (preset_factory_voice(index, vmem) != 128) return PRESET_ERR_CORRUPT;
        if (mask) *mask = 0x3Fu;
        return PRESET_OK;
    }
    if (bank == BANK_GM) {
        const fm_patch_t *p = index < 128u ? gm_program_patch(index) : gm_drum_patch((uint8_t)(index - 128u));
        if (!p) return PRESET_ERR_RANGE;
        fm_patch_pack(p, vmem);
        if (mask) *mask = p->b[155];
        return PRESET_OK;
    }
    return PRESET_ERR_RANGE;
}
int preset_load(uint8_t bank, uint8_t index, uint8_t vmem[128]) { return port_load(bank, index, vmem, 0); }
int preset_load_patch(uint8_t bank, uint8_t index, fm_patch_t *dst)
{
    uint8_t vmem[128], mask = 0x3Fu;
    int rc = port_load(bank, index, vmem, &mask);
    if (rc != PRESET_OK) return rc;
    if (fm_patch_unpack(vmem, dst)) tele_count(TELE_PRESET_CLAMPED, 1u);
    dst->b[155] = mask;
    return PRESET_OK;
}
/* the DX7 edit copy (the panel editor and dump requests): not in the package. Banks 0 and 1 carry no wave
   shapes, so the voice's extension stays plain, as preset_edit_loaded() leaves it for those banks. */
void preset_edit_loaded(uint8_t part, uint8_t bank, uint8_t index, const fm_patch_t *p)
{ (void)part; (void)bank; (void)index; (void)p; }
