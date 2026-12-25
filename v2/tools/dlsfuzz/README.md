# Damage tests for DLS sound banks and two small readers

Sister of `v2/tools/readfuzz` (songs, zip files, SF2, SFZ, settings). Windows only; nothing here goes into a program we ship.

| Test | What it reads |
| --- | --- |
| `dls` | a DLS sound bank: `DlsBank::load_memory` (v2/platform/android/synth/dls_bank.cpp) and Sonivox's reader (`eas_mdls.c`), a check of the loaded lists, then up to 24 instruments with 3 notes each, in one of the four synth builds (stereo or mono, 22,050 or 16,000 Hz) |
| `dll` | a DLL's list of functions: `exports_kdmapi_from` in `kdmapi_midi_output.cpp` (no DLL is loaded) |
| `start` | where the synth is and whether its "start by itself" box is ticked: `bridge_autostart.h` (the registry is not read, nothing is started) |

## Use

    v2\tools\dlsfuzz\build.bat <work folder> [another v2 folder: its readers are tested instead]
    node v2/tools/dlsfuzz/run.js <work folder> <seed> <cases per test> [dls,dll,start] [asan,ub] [first case]

`build.bat` (about 1.5 minutes) makes `asan.exe` and `smallasan.exe` (32-bit, address sanitizer), and `ub.exe` and `smallub.exe` (64-bit,
undefined-behaviour checks, every memory block ends at an unreadable page).

`run.js` ends with `RESULT: PASS` (exit 0), `FAIL` (1: any fault, also an `UNDEFINED` line) or `ERROR` (2: something did not run). Before the
damaged files it checks that faults put in on purpose are reported, that a missing file gives ERROR, that the healthy files load, and that the
known files are handled. A run stops itself after 9 minutes, at most 4 processes side by side, each below normal priority and under 1 GB.
Results: `<work folder>/result-<seed>.txt`, one damaged file per kind of fault in `<work folder>/found`.

One file or case by itself:

    asan.exe file <bank.dls>                  as one case, in all four synth builds
    asan.exe sound <bank.dls>                 checksums of its sound, to compare two builds of the reader
    asan.exe save <healthy folder> <seed> <case> <out.dls>
    asan.exe names | known <name> | save-known <name> <out.dls>
    asan.exe convert <in.sf2> <out.dls>       with the programs' own converter
    smallasan.exe dll|start known <work folder>

## Files

`makedls.h` makes the banks: valid ones, hostile ones, one per known fault, and extreme but valid ones (names beginning `valid-`) that no limit
of the reader may refuse. `damage.h`, `guard.h` and `ubsan_handlers.cpp` come from readfuzz. `prep.js` copies Sonivox with the replacements of
`v2/synths/win-integrated/sonivox.cmake`, and takes the DLL reader out of its source file; it stops with ERROR when either has moved.

A new fault: `save` the case, find the cause, add a small file for it to `known_bank`, fix it, run again with another seed.
