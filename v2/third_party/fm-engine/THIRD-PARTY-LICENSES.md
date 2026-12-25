# Third-party parts of the FM engine package

The package as a whole is licensed under the GNU General Public License, version 3 only (file [COPYING](COPYING)).
This list names every part that comes from, or is derived from, someone else's work, with its source, its licence,
where the licence text is, and whether it may be combined with GPL version 3. Paths are those of the source archive
(`fm-core-drop3-sources/`). The licence texts are in its folder `LICENSES/`. Checked 2026-11-30 against the licence
files kept in the project.

Compatibility follows the Free Software Foundation's list (<https://www.gnu.org/licenses/license-list.html>):
Apache License 2.0 and the MIT (Expat) licence are compatible with GPL version 3; GPL version 3 with an added
permission (section 7) is GPL version 3, and the added permission may be kept or removed.

## Included

| Part | Files in the archive | Source | Licence | Licence text | GPLv3-compatible? |
|---|---|---|---|---|---|
| M-VAVE FM1 Open: DX7 engine headers | `engine/third_party/mvave_dx7/apache/dx7core.h`, `dx7ctrl.h`, `dx7env.h`, `dx7lfo.h`, `dx7note.h`, `dx7pitchenv.h` (unchanged copies) | github.com/m-vave/fm1_open, commit 4c7496d, `web/synth/`; Copyright 2012, 2013 Google Inc., 2016-2025 Pascal Gauthier, modified by M-VAVE 2026 | Apache-2.0 | `LICENSES/FM1_Open-THIRD_PARTY.md` (Apache-2.0 text) | Yes: Apache-2.0 is compatible with GPLv3. |
| M-VAVE FM1 Open: factory DX7 sound bank (128 voices) | `engine/third_party/mvave_dx7/apache/fm_factory.inc` (unchanged); decoded by our own `engine/src/presets/preset_factory.c` | FM1 Open commit 4c7496d, `app/fm_factory.inc`, "extracted ... from the bundled M-VAVE V15 recovery image (Apache-2.0)" | Apache-2.0 (M-VAVE's statement) | `LICENSES/FM1_Open-THIRD_PARTY.md` | Yes, on M-VAVE's Apache-2.0 grant (see the note below the table). |
| Engine files ported from FM1 Open's Apache files | `engine/src/fm_engine/fm_engine.h`, `fm_env.c`, `fm_env.h`, `fm_kernel.h`, `fm_lfo.c`, `fm_lfo.h`, `fm_voice.c`; `engine/src/hyb_engine/hyb_xvoice.c`, `hyb_xvoice.h` | ports of `dx7core.c`, `dx7env.c`, `dx7pitchenv.c`, `dx7lfo.c`, `dx7note.c` (FM1 Open 4c7496d) | Apache-2.0 (each file's own SPDX line) | `LICENSES/FM1_Open-THIRD_PARTY.md` | Yes: Apache-2.0 is compatible with GPLv3. |
| Engine files ported from FM1 Open's GPL files | `engine/src/fm_engine/fm_math.c`, `fm_math.h`, `fm_tables_gen.c`, `fm_ctrl.c`, `fm_ctrl.h`, `fm_kernel.c` (also Apache-2.0); `engine/src/hyb_engine/hyb_env.*`, `hyb_kernel.*`, `hyb_kernel6.*`, `hyb_voice.*`, `hyb_wave.*`, `hyb_xpatch.*` | ports of `dx7math.c`, `fixed.c`, `dx7synth.c` (FM1 Open 4c7496d) and our own code built on them | GPL-3.0-only, most with M-VAVE's GPLv3 section 7 linking exception (each file's SPDX line) | `LICENSES/FM1_Open-LICENSE.md` (GPLv3 text with the exception) | Yes: it is GPL version 3; the exception only adds a permission. |
| Sonivox General MIDI FM sound bank | `engine/src/gm/bank/gm_bank.c`, `gm_bank.h`; the Sonivox part of `engine-gen/hyb_banks_public.c` | converted from `eas_fmsndlib.c`, github.com/EmbeddedSynth/sonivox, commit bb8668b; Copyright 2005 Sonic Network, Inc. | Apache-2.0 | `LICENSES/Sonivox-LICENSE` | Yes: Apache-2.0 is compatible with GPLv3. |
| DMXOPL OPL3 General MIDI sound bank (credit: **DMXOPL3 by Sneakernets**, https://github.com/sneakernets/DMXOPL) | the DMXOPL part of `engine-gen/hyb_banks_public.c` (`g_hyb_dmx_data`, `g_hyb_dmx_prog`, `g_hyb_dmx_drum`); the same bytes as the FM-1's own DMXOPL bank | `GENMIDI.op2`, github.com/sneakernets/DMXOPL, commit e83c144; "Copyright (c) 2017" (no holder named in its LICENSE). Adapted: 14 of the 175 instruments (GENMIDI numbers 38, 78, 112, 113, 123, 129, 158, 159, 162, 168, 169, 170, 173, 174) replaced by newly designed sounds; all converted to this project's hybrid patch records with loudness trims | MIT (the author's README also states CC BY-SA 4.0) | `LICENSES/DMXOPL-LICENSE` | Yes: MIT is compatible with GPLv3 (CC BY-SA 4.0 is one-way compatible with GPLv3). |
| Sonivox envelope and scale tables (numbers) | inside `engine/src/hyb_engine/hyb_env.c` and `hyb_voice.c` (marked in comments) | `eas_fmtables.c`, Sonivox commit bb8668b | Apache-2.0 | `LICENSES/Sonivox-LICENSE` | Yes: Apache-2.0 is compatible with GPLv3. |
| Byte copy helper | `engine/src/core/fmx_mem.h` | this project's own file, labelled Apache-2.0 | Apache-2.0 | `LICENSES/FM1_Open-THIRD_PARTY.md` (Apache-2.0 text) | Yes: Apache-2.0 is compatible with GPLv3. |

Sonivox NOTICE file (Apache-2.0 section 4(d); copied unchanged from github.com/EmbeddedSynth/sonivox, commit bb8668b, file `NOTICE`):

    Copyright (c) 2004-2006 Sonic Network Inc.

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

Note on the factory sound bank: M-VAVE states the bank was taken unchanged from its own recovery firmware and licenses
it under Apache-2.0. The voices are in the style of the classic DX7 factory sounds; the package relies on M-VAVE's
licence statement for them.

Every other file in the archive (the rest of `engine/src/`, `port/`, `test/`, `win98/`, `build.sh`) is this
project's own work under GPL version 3 only; the archive's copies of our own C files carry the standard GPLv3 notice.

## Not included / needs the user

| Part | Why it is not in the public package |
|---|---|
| One further private sound set | Licence statement unclear: left out of the public bank file, out of the settings table of public builds, and out of every file of this archive. |
