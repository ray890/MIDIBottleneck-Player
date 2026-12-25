# Roadmap

This is a direction of travel, not a promise of dates. Correct MIDI behavior, deterministic results, the same behavior on every platform, and safe output lifecycles take priority over feature count.

## Current status

- **The current version is 3.0.0**, for Windows (an x64 program for Windows 7 or newer, and an x86 program for Windows XP SP3 to 11), Windows 95, 98 and ME (a program of its own), Linux and Android 10 or newer. Version 2 was a rewrite of version 1 as a native C++17 program and keeps every feature of version 1.0.44; version 3 builds on it. See [CHANGELOG.md](CHANGELOG.md) for what is new and [docs/KNOWN_LIMITATIONS.md](docs/KNOWN_LIMITATIONS.md) for the boundaries.
- **Version 1 is no longer maintained.** Its last release is `v1.0.44`. Its files are kept unchanged in [`archive/v1`](archive/v1) (history in `archive/v1/CHANGELOG.md`) and on the `v1-maintenance` branch.

## Version 2 plan: done in 2.0

The decisions recorded for the rewrite have been carried out:

- **Goal:** all v1.0.44 features, with bug fixes, performance and quality improvements: better timing precision, lower memory and processor cost per MIDI event for very large files, clearer messages, and cleaner code. Version 2 is never made worse just to match v1. Every difference is listed with its reason and evidence in [v2/docs/DIFFERENCES_FROM_V1.md](v2/docs/DIFFERENCES_FROM_V1.md).
- **Design:** one portable, optimized C++17 core shared by thin frontends for each platform. The core never calls the operating system directly; a small platform layer supplies timers, threads, file access, and MIDI output.
- **Checking against v1:** a comparison harness plays the same deterministic test files through v1 and v2, records every emitted MIDI message and its timing, and compares the results. Every difference must be an intended, recorded improvement; an unexplained difference is a failure.
- **Windows first, with a plain Win32 interface**; version 2.0.0 came as three programs: x64, x86 and XP.
- **Windows XP SP3:** supported; the x86 program is the one for Windows XP, and it needs no SSE2. XP support continues only while recorded evidence shows it causes no meaningful harm elsewhere; its cost is logged in [v2/docs/XP_COST_LOG.md](v2/docs/XP_COST_LOG.md).
- **Version 1 archived:** the v1 files moved to `archive/v1`.
- **Requirements found while testing v1.0.44:** the Integrated header redesign and resize-cursor feedback in borderless mode are done in version 2 (see the changelog and `v2/docs/UI_DIFFERENCES.md`).
- **New in 2.0 beyond v1:** Direct WinMM output, remembered settings, a Windows XP build, and the improvements listed in the changelog.

## New platforms and features in 3.0.0

- **Android:** a player for Android 10 and later with the standard Android MIDI system, direct USB MIDI device support and the same two built-in synthesizers (Sonivox and FM) as the Windows and Linux players. It is offered only as an APK file on the GitHub releases page, not through Google Play (at least for now).
- **Linux:** a GTK 3 player with an ALSA output.
- **Windows 95, 98 and ME:** a player of its own (MIDIBottleneck Player 9x). The core is never degraded for it.
- **Tempo scale:** a Tempo box, 10 to 400 %, on Windows, Linux and Android.

## Planned next

- **macOS**, and possibly a web version.
- **Helper-process MIDI isolation:** may be reconsidered as part of the output backend, because it changes timing, SysEx ownership, and output lifetime.
- **Compositor-synchronized rendering** and **producer/consumer output separation** (which would redefine queue and lag semantics) remain design questions.
- **Channel rules** (scale, shift, or keep a controller's values between two limits) are planned. Rules that change notes (velocity, key shift) need a product decision.

Detailed engineering notes remain in [Opportunities.md](Opportunities.md). User-visible boundaries are listed in [docs/KNOWN_LIMITATIONS.md](docs/KNOWN_LIMITATIONS.md).
