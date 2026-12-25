# MIDIBottleneck Player

[![License: GPL version 3](https://img.shields.io/badge/license-GPL%20version%203-blue.svg)](LICENSE)

MIDIBottleneck Player plays MIDI files and shows what happens when a very dense file meets an output that can only take so many messages per second, or a queue that can only hold so much. You can slow the output down on purpose, limit the queue, thin out note traffic, and watch the result live and in a prediction graph.

Version 2.0 is a complete rewrite of version 1 as a native Windows program. It keeps every feature of version 1.0.44 and improves on them (see [what is new](CHANGELOG.md)). This release is version 3.0.0; the About box reads "Release 3.0.0 • version 3.0.0.0".

**[Download the latest release](https://github.com/ray890/MIDIBottleneck-Player/releases/latest)**

Looking for version 1? It is kept unchanged in [`archive/v1`](archive/v1) and on the `v1-maintenance` branch. The last version 1 release is [v1.0.44](https://github.com/ray890/MIDIBottleneck-Player/releases/tag/v1.0.44).

![The MIDIBottleneck Player main window, playing a short test file with the output set to None](docs/images/main-window.png)

## Sound: built-in synthesizers, or your own

The player has two **built-in synthesizers**. Choose one as the output and the player makes sound by itself through your PC's normal sound output: nothing to install, no MIDI driver needed. A **Synth...** button opens its window with its settings and live figures.

- **Built-in synth (Sonivox)**: the software synthesizer of Android (Apache License 2.0). Plain General MIDI sound; you can load a soundfont or sound bank of your own into it (DLS, SF2 or SFZ), or use Windows' own `gm.dls` (read where Windows keeps it, never copied).
- **Built-in synth (FM)** (in the Windows, Linux and Android players): a built-in FM synthesizer, with the sound of classic FM sound cards, four General MIDI sound sets (Sonivox native FM sounds, Sonivox sounds as DX7 voices, DMXOPL, Apogee Sound System) and other sets of DX7-style keyboard voices.

You can also send the music to something else you provide yourself:

- a hardware synthesizer or a USB MIDI device, or
- a software synthesizer or driver for Windows that you download from its own author (or the one that comes with some versions of Windows).

With the output **None** the player still reads the file, keeps time, runs the queue and the statistics and draws the Analysis; it just makes no sound. This project does not distribute any MIDI driver or sound bank file; the only sounds included are the ones built into the two synthesizers.

## What you get

Two Windows programs. Download the one you need; each is a single file with nothing to install:

| Program | Use it on |
|---|---|
| **MIDIBottleneck Player x64.exe** | 64-bit Windows 7 or newer (the normal choice on Windows 10 and 11) |
| **MIDIBottleneck Player x86.exe** | 32-bit Windows, when the MIDI driver you use is 32-bit, and Windows XP (Service Pack 3) or Vista. It does not need SSE2, so it runs on any Pentium-class processor; where the processor has SSE2, parts of the Analysis use it. It runs on every Windows from XP to 11 |

Pick the program that matches your MIDI driver: a 64-bit driver needs the x64 program, a 32-bit driver needs the x86 program.

A version for **Windows 95, 98 and ME** (MIDIBottleneck Player 9x.exe, for any processor from a 386 on, with both built-in synths) is part of the same release, also as a single file. It was tested on Windows 95 and Windows 98 SE test machines with a 386, a 486 and a Pentium processor.

A **Linux** version (MIDIBottleneck-Player-3.0.0-linux-x86_64.tar.gz, with both built-in synths) is part of the same release. It was tested on a test desktop on Windows' Linux (WSL), not yet on a real Linux computer.

An **Android** version (an APK on the releases page, for Android 10 or newer; a second APK for Android 6 or newer; both with both built-in synths) is part of the same release.

## Requirements

- The x64 program needs 64-bit Windows 7 or newer; the x86 program needs Windows XP SP3 or newer (Vista included). On 64-bit Windows Vista, use the x86 program. Windows 8 and 8.1 have not been tested. Windows 11 has been checked on two PCs, one of them with Windows MIDI Services.
- For sound: the built-in synth (nothing to provide), or a MIDI output that you provide (see above). With **None** the player is silent.
- Nothing else: no runtime, no installer, no extra files.

## Quick start

1. Download the program for your system; the table above says which one. On Linux, unpack the package first. If you like, check your file against `SHA256SUMS.txt` from the same release page.
2. Double-click it. Windows may show "Windows protected your PC" because the programs are not signed with a paid certificate: choose **More info**, then **Run anyway**. Some antivirus programs can also warn about a program they have not seen before; the checksums let you confirm that your file is the one published here.
3. Choose an **Output**. **Built-in synth (Sonivox)** and **Built-in synth (FM)** make sound by themselves; a MIDI output plays on your own device or driver; **None** is silence.
4. Open a `.mid`, `.midi`, `.kar` or `.rmi` file, or a `.zip` that holds one, with **Open MIDI...**, or drag it onto the window.
5. Press **Play**. Press it again to pause.
6. Leave **Rate model** on **None** for ordinary playback. Try a slowdown or a limit when you want to study how a dense file behaves.
7. Press **F1** on any control to open the built-in Help for it. It works offline.

The full walk-through is in the [user guide](docs/USER_GUIDE.md).

## Output choices

- **WinMM**: Windows' standard MIDI output. Works with any installed MIDI device.
- **KDMAPI**: a fast direct interface offered by some software synthesizers. You install the synthesizer yourself.
- **Built-in synth (Sonivox)** and **Built-in synth (FM)**: the player's own synthesizers, played through your PC's sound output (see above). A thin line in the output list separates them from your MIDI devices.
- **None**: no sound; for studying timing and the Analysis.
- **Direct WinMM** (a checkbox next to KDMAPI, off by default): when the chosen WinMM device belongs to a synthesizer driver that allows it, the player talks to that driver directly instead of using Windows' slower standard path. On Windows 8 and later this can be many times faster for very dense files. It has been tested with OmniMIDI and CoolSoft VirtualMIDISynth; other drivers are allowed and may or may not work. The checkbox is greyed out as soon as you choose an output that cannot be driven this way: **None**, the MIDI Mapper, Microsoft GS Wavetable Synth and any other device that Windows' own MIDI driver serves (this includes the newer Windows MIDI Services in Windows 11), hardware and USB ports, and a device with no suitable driver. Those play through normal WinMM. A tick you had set is kept. Hover over the checkbox to see whether Direct mode is in use, or why it is greyed out.

## Remembered settings

The player remembers the output you chose, the KDMAPI and Direct WinMM ticks, the KDMAPI provider you chose, and every option of the window menu (scale, borderless style, Always on top, the playback and queue options, the timer mode, the Effective-speed window, and on a PC with one processor core the option "Let other programs run while playback is behind"), and the MIDI In inputs you ticked. The built-in synths keep their settings in a small file of their own, `synth.ini`, beside the settings file. It does not remember the window position or the loaded file. The choices are kept in `%APPDATA%\MIDIBottleneck Player\settings.ini`; to keep them next to the program instead, put an empty file named `MIDIBottleneck Player.ini` in the program's folder. Delete the file to return to the standard settings. The program writes no registry entries.

## Learn more

- [User guide](docs/USER_GUIDE.md): controls, outputs, rate models, queue limits, Analysis, Channels, Track routing.
- [What is new](CHANGELOG.md)
- [Known limitations](docs/KNOWN_LIMITATIONS.md)
- The complete list of differences from version 1, with the reason and the evidence for each, is the improvement register `v2/docs/DIFFERENCES_FROM_V1.md`.
- Building from source: `v2/BUILDING.md`.

## Third-party software

The third-party code in the players (Windows, Linux and Android) is in the two built-in synthesizers:

- **Sonivox** (Apache License 2.0; source folder `v2/android/third_party/sonivox`).
- The **FM synthesizer** (source folder `v2/third_party/fm-engine`): the FM synthesizer engine (GPL version 3 only), with parts of M-VAVE's FM1 Open, which come from Google's music-synthesizer-for-android and Dexed (Apache License 2.0, or GPL version 3 only), and its sound sets: Sonivox's FM sounds (Apache License 2.0), DMXOPL (MIT License) and the Apogee Sound System bank (GPL version 2 or later, used under version 3). The list of the engine's parts, with their licences, is `v2/third_party/fm-engine/THIRD-PARTY-LICENSES.md`.

All the notices and licence texts are in the program's About window under **Licences...**, and in the file `LICENSES.txt` on the release page. Apart from that the Windows programs use only Microsoft's compiler (the C runtime is linked into the program) and Windows itself. No MIDI driver, separate sound bank file or replacement system file is included, and none will ever be. The Direct WinMM option only loads a driver that is already installed on your computer, and Windows' own `gm.dls` is only read in place if you choose it.

## Contributing, security and licence

Read [CONTRIBUTING.md](CONTRIBUTING.md) before submitting a change. Report security issues privately as described in [SECURITY.md](SECURITY.md).

MIDIBottleneck Player is free software under **GPL version 3** (version 3 only: the FM synthesizer in the Windows, Linux and Android players includes parts that are GPL version 3 only). Copyright (c) 2026 Ray890. See [LICENSE](LICENSE).

## Development transparency

Version 1 was developed with Codex. Version 2 was developed with Claude Code; its commits carry the co-author lines. The improvement register records every deliberate difference from version 1 with its evidence.
