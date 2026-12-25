# FM engine (portable package of the FM-1 firmware's synthesizer)

Copied unchanged on 25 November 2026 (about 9:45 PM EST) from the FM1 project's portable package (`export/fm-engine-portable`),
for the trial output "Built-in synth (FM)". Only the files the engine needs are here; built by `v2/synths/win-integrated/fm.cmake`.

## Licences

Copyright (C) 2026 Ray890

This package is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 3 of the License (GPL-3.0-only). It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details. The full licence text is in the file [COPYING](COPYING).

| Files | Origin | Licence |
|---|---|---|
| `port/*`, `test/*`, `sources.txt`, and every engine file that names no other licence (core, event queue, control, MIDI input, voice pool, parts, General MIDI code, effects, mixer, settings, telemetry, equalizer, hybrid engine, headers) | the FM1 project (same owner as this repository) | GPL-3.0-only (the package's statement in `port/fmsynth.h`, `port/fmx_port.h`) |
| `engine/src/fm_engine/fm_engine.h`, `fm_env.*`, `fm_lfo.*`, `fm_kernel.h`, `fm_voice.c`, `engine/src/core/fmx_mem.h`, `engine/third_party/mvave_dx7/apache/*` (including `fm_factory.inc`, the FM-1's factory DX7 bank) | ports of M-VAVE's FM1 Open (github.com/m-vave/fm1_open, commit 4c7496d), which comes from Google's music-synthesizer-for-android and Dexed (Copyright 2012, 2013 Google Inc.; 2016-2025 Pascal Gauthier; modified by M-VAVE 2026) | Apache-2.0 (`LICENSE-Apache-2.0.txt`); M-VAVE states the factory bank is Apache-2.0 (from its V15 recovery image) |
| `engine/src/fm_engine/fm_math.*`, `fm_tables_gen.c`, `fm_kernel.c` (also Apache-2.0) | ports of M-VAVE's `dx7math.c` and `fixed.c` | GPL-3.0-only with M-VAVE's linking exception (`LICENSE-M-VAVE-FM1-Open.md`) |
| `engine/src/gm/bank/gm_bank.c`, `engine-gen/hyb_banks_public.c`, the Sonivox tables in `engine/src/hyb_engine/hyb_env.c` | converted from Sonivox's FM bank `eas_fmsndlib.c` (github.com/EmbeddedSynth/sonivox, commit bb8668b), Copyright (c) 2005 Sonic Network, Inc. | Apache-2.0 (derived work) |
| `engine/src/gm/hyb/hyb_banks.c`, `hyb_banks.h` (the DMXOPL, private and Sonivox native banks), copied unchanged from the FM1 package | DMXOPL GENMIDI.op2 (github.com/sneakernets/DMXOPL, commit e83c144), "Copyright (c) 2017" (no holder named); Sonivox part as above | DMXOPL: MIT (`LICENSE-DMXOPL.txt`); Sonivox part: Apache-2.0. Cleared by the user for FM test builds (11-25) on the strength of FM1's licence record |
| `engine-gen/hyb_banks_apogee.c` (the Apogee Sound System General MIDI bank as hybrid patch records; sha256 aa6a5ba8f863a22af61b60cbe3b923b2980112de94da3f2affcc63fc27cbd5b9), licence text `LICENSE-Apogee-GPL-2.0.txt` | ADLIB_TimbreBank[] of GMTIMBRE.C, github.com/jimdose/Apogee_Sound_System, "Copyright (C) 1994-1995 Apogee Software, Ltd.", GPL-2.0-or-later (the file header says: version 2, or at your option any later version) | converted by our own tools (own code plus FM1's hybconv); may go into the public player (project decision of 11-30); compiled into FM builds, which are private-only for now |


**Public builds (30 Nov 2026):** the release tree and public builds contain none of the private banks described in this paragraph and in the hyb_banks.c row above (hyb_banks.c, the private sound set, the private DMXOPL variants, Freedoom); they use hyb_banks_public.c, FM1's MIT-only DMXOPL set (dmxopl-public.c) and the Apogee bank. The text below describes private test builds only.

Not copied: the package's build outputs, Windows 98 timing programs and disc image.

Because some parts are GPL-3.0-only, a player built with this engine is distributable under GPL version 3 (not "or later").

Engine copy updated 11 Dec 2026 to FM1 main commit f3bf8bc (FM1's ready notice of 4:05 PM 12-11: the queue barriers switch and the automatic voice limit's read call; source archive fm-core-drop3-sources.tar.gz, SHA-256 0055fd9cd5562d9a5de6b077f54907ff4dcf10aa28ed02c5ad68b6d7f65fb949, verified; the export folder's files are the archive's text without the licence heading, checked for the files below). Copied whole: engine/src/event_queue/event_queue.h, port/fmsynth.c, port/fmsynth.h, new test/test_pcq.c; port/fmx_port.h took FM1's two added blocks by hand (the #error for the switch without the PC profile, FMX_EVQ_ONE_THREAD), keeping the local one-lookup sine table. New: build define FMSYNTH_QUEUE_ONE_THREAD=1 (with the PC profile; default unset = barriers kept, sound bit-identical either way; safe only while no two engine calls overlap and cross-thread hand-overs go through a lock): CMake option MIDIBN_FM_QUEUE_ONE_THREAD (fm.cmake, default OFF); new call fmsynth_auto_limit() (cap, allowed, shed, enabled; any thread). New test midibn-fm-pcq-test.

