# 3.0.0 (2026-12-25)

What changed since version 2.0.0 in the Windows and Linux players. The Android app has its own section below. Every detail, with the numbers of the register entries, is in the [full technical list](v2/docs/CHANGELOG_FULL_3.0.0.md).

## Highlights

- The player makes its own sound: two synthesizers are built in.
- It also runs on Linux, Windows 95/98/ME and Android.
- Large songs load 2.6 to 5.5 times faster and need less than half the memory.
- You can change the tempo, play a MIDI keyboard live, and transpose or adjust single channels.
- The window no longer freezes when a synthesizer is slow or stuck.
- No feature was removed.

## New

### Built-in synthesizers

Choose one as the output. No MIDI driver is needed.

- **Sonivox** is Android's own synthesizer: plain General MIDI sound, light and fast. It can load your DLS, SF2 and SFZ files, or use the gm.dls that comes with Windows.
- **FM** sounds like classic FM sound cards and DX7-style keyboards. It comes with four General MIDI sound sets and several sets of DX7-style voices. It can also load FM sound banks (WOPL, OP2, SBI and others) and Yamaha DX7 voices (SYX).
- **Effects:** both have reverb. FM also has chorus, delay, phaser, distortion and a filter.
- **For songs that are too dense for your PC,** each synth has a voice limit. **Automatic voice limit** lowers it for a while when the PC can't keep up, so that some notes end early instead of the sound breaking up. It is off at first.
- **Late messages:** you choose whether they are dropped and counted, or whether the song slows down so that nothing is missed.
- **Sound buffer:** adjustable, and it can raise itself when the sound keeps breaking up.
- **Slow PCs:** Sonivox can play in mono or at a lower sample rate to save processor time.
- **Live figures** show the level, the voices, the load and what was not played.

### Playing

- **Tempo scale:** play a song at 10 to 400 % of its speed. You can change it while the song plays.
- **MIDI In:** play a connected keyboard live through any output, with or without a song.
- **Timer mode** (Windows): choose between more exact notes and less work for the processor.
- **Unplugged devices:** the list of devices updates by itself. On Windows, if the device you play to is unplugged, the song goes on silently, and the sound returns when you plug it in again.
- **Several KDMAPI synthesizers:** if you have more than one, you can choose which to use, even during a song.

### Channels and Track routing

- **Adjust channels** transposes the channels you choose, or changes their velocity, volume, expression, pan, pitch bend or aftertouch. Your file is never changed.
- **Presets** save a set of forced values and mutes, and apply it with one click.
- **Several channels at once:** select them with Ctrl or Shift, then change them together.
- **Show song values** shows what the song itself wants under each value you forced.
- **Track routing** has a new window. It asks how many channels your output has and what may change when the parts don't fit, then shows the result in color.

### Files

- ZIP files open like songs. If one holds several songs, you can pick from a list.
- MIDI files that hold several separate songs (format 2) open too.
- If a song is too large for the 32-bit player, it loads the first part and tells you how much.

### New programs

- **Linux,** 64-bit. It was tested in the Linux inside Windows, not yet on a real Linux computer.
- **Windows 95, 98 and ME,** for any processor from a 386 on. It was tested on emulated 386, 486 and Pentium PCs.
- **Windows XP and Vista** now use the normal x86 program. The separate XP program is gone.

## Better

### Speed and memory

Loading now uses up to 32 processors at once. These times are from the author's PC:

| Song | 2.0.0 | 3.0.0 |
|---|---|---|
| 485 million events | 20.9 s | 3.8 s |
| 349 million events | 13.5 s | 5.1 s |
| 159 million events | 6.6 s | 1.2 s |
| 119 million events | 4.8 s | 1.8 s |
| 17 million events | 0.47 s | 0.16 s |

- A song whose notes are all in one track gains less.
- 100 million events take about 1 GB of memory instead of 2.4 GB.
- Sending to KDMAPI, WinMM and Direct WinMM takes less processor time. You may notice it in extremely dense passages; ordinary songs play as before.

### Everyday use

- **Damaged files:** many now load. The player repairs them in memory and tells you what it repaired. Your file is not changed.
- **Switching outputs:** the new output gets the right instruments and volumes at once.
- **During a song,** more settings can be changed: the playback options in the window menu, and the **Queue length** in the modes where it was greyed out.
- **Analysis** uses plainer words and has a wider graph. You can zoom with two fingers.
- **Touch screens:** dragging a value now follows your finger.
- **Number boxes:** many offer a list of common values. Double-click the box to open it.
- **Looks:** the window menu is shorter, and there are more title bar styles, including a retro one.
- **Help** is updated and easier to read.
- **Error messages** say in plain words why a file could not be opened.

## Changed on purpose

- **After a Pause,** messages that were still waiting are now played instead of thrown away, if your settings say that nothing may be dropped.
- **Output-paced timeline** now lets notes be up to 125 ms late before it holds the song. You can change this.
- **MIDI devices stay open after Stop,** until you change the output or close the player.
- **Program numbers** in the Channels window change half as fast when you drag them, so they are easier to hit.
- **On a PC with one processor core,** "Let other programs run while playback is behind" is now on at first.
- **License:** the programs are now under the GNU General Public License, version 3 only, because parts of the FM synthesizer require it.

## Fixed

### Freezes and crashes

- The window could freeze on Play, on Stop or when closing, if the synthesizer driver was slow or stuck.
- Some KDMAPI synthesizers with their own windows could crash the player.
- Closing the player while the Analysis window's box for a custom resolution was open could crash it.

### Missing or wrong notes

- Notes could go missing after a jump.
- Messages were lost when you changed the output or the rate model while the song was behind.
- Notes could stay stuck, or start and end late, with some queue settings.
- One song could leave the next one out of tune.
- After the PC had slept, everything missed was sent at once. The song now goes on where it was (Windows 7 and later).

### Channels, Track routing and Analysis

- Forced values and mutes were lost in some cases.
- Routed songs turned into pianos when the song reset the synthesizer in the middle.
- With some queue and rate settings, the Analysis showed wrong waiting times or wrong numbers of dropped messages.

### Settings

- A settings file that could not be read is no longer overwritten.

# Android 3.0.0 (first release)

The first Android app. It is an APK that you install yourself, not from Google Play. One file is for Android 10 and newer, the other for Android 6 to 9.

- **Sound without another app:** the same two synthesizers, Sonivox and FM, are built in. Sonivox can load your DLS and SF2 files.
- **MIDI devices:** plays to USB and Bluetooth MIDI devices. **MIDI In** plays a connected keyboard live.
- **The desktop tools:** slowdown and queue limits, live statistics, Analysis, Channels with presets and **Adjust channels**, Track routing and the tempo scale.
- **Opening songs:** a file picker with recent files, bookmarks and search. It also opens songs that other apps share, ZIP files and MIDI files that hold several songs.
- **Screen off:** the song goes on, with a Stop button in the notification.
- **Headphones:** a song played by a built-in synthesizer pauses when you pull them out. You can turn this off.
- **Sideways:** the pages have their own layouts for a phone held sideways.
- **Bluetooth trouble:** a device that stops answering does not freeze the song.
- **Privacy:** no internet permission. The app only reads your files.

# 2.0.0 (2026-10-25)

Version 2.0 is a complete rewrite of MIDIBottleneck Player as a native Windows program. **Every feature of version 1.0.44 is kept.** Nothing is removed. The sections below list what is new or better. Each item has an entry with its evidence in the improvement register (`v2/docs/DIFFERENCES_FROM_V1.md`); the entry numbers are in brackets.

Speed and size figures were measured on the author's development PC, with no sound device involved; yours will differ.

## Three programs, no runtime

- **MIDIBottleneck Player x64.exe**, **MIDIBottleneck Player x86.exe** and **MIDIBottleneck Player XP.exe** (Windows XP SP3 and any Pentium-class processor, no SSE2 needed). Single files, nothing to install. The .NET Framework that version 1 needed is no longer required.
- The 32-bit programs can use up to 4 GiB of memory on 64-bit Windows, so larger files load (about 150 million events, against about 76 million without it) (DD-060).
- The programs are not signed. See the README for the Windows warning and the checksums.
- This release is version 2.0.0; the About box reads "Release 2.0.0 • version 2.0.0.0".

## New

- **Direct WinMM** checkbox next to KDMAPI (off by default): plays a WinMM device by talking to the installed synthesizer driver directly, many times faster than Windows' standard path on Windows 8 and later. Tested with OmniMIDI and CoolSoft VirtualMIDISynth. It is greyed out as soon as you choose an output that cannot use it (None, the MIDI Mapper, Windows' own MIDI driver including Windows MIDI Services, a device with no suitable driver), with its tick kept, and its tooltip says in plain sentences whether Direct mode is in use or why not (DD-085, DD-094, DD-110, DD-111, DD-127, DD-130).
- **Windows XP is supported** by a dedicated build (DD-095, DD-117).
- An optional menu item, "Let other programs run while playback is behind", appears on a PC with a single processor core (on by default only when exactly one logical processor is usable; the choice is remembered) (DD-112).
- The state of playback (Stopped, Paused, Playing, Completed) is shown at the right end of the Playback heading in every window style and stays visible while a file loads (DD-128).
- F1 works inside the Analysis, Channels and Track routing windows (DD-120).
- The Channels grid can be used entirely from the keyboard (DD-031).
- The KDMAPI search also looks where the installed driver is registered (DD-119).

## Better

- **Notes arrive on time.** The final approach to each event no longer sleeps, so notes and controller changes go out within microseconds of their time instead of up to 15 milliseconds late (DD-002).
- **Dense playback clears about four times faster** (a burst of events already due is sent back to back; 4.3 times on the x64 program in a quiet-PC test) (DD-065).
- **Loading** uses about half the memory and about half the time; events take 24 bytes instead of 40 (DD-021, DD-022, DD-056).
- Track routing is planned faster; the Analysis queue projection is two to four times faster (DD-023, DD-075).
- The Analysis queue projection with a limited queue and "Drop background notes" is far faster on very large files (a 10.4-million-event file: 22 minutes before, 3.5 seconds now; v1 took 32 minutes), with the same results; changing a value stops the running projection within about a millisecond (DD-160).
- An open Channels window costs far less playback speed than it did earlier in the rewrite (DD-092); it is still a little slower than with the window closed.
- The window appears sooner (DD-057); resizing repaints cleanly (DD-090).
- Live numbers are redrawn in step with your monitor and only while something changes; drawing never takes more than a set share of the interface thread (DD-035, DD-109).
- Application scale also works at 50% and 75% without anything being cut off; check boxes are drawn at the chosen scale (DD-099, DD-100, DD-101).
- Every secondary window opens on the same monitor as the main window (DD-098).
- Error messages start with one plain sentence saying what went wrong. Below it, after a blank line, comes "Details:" with the technical information (an error code, a position in the file, the driver's or Windows' own text) for bug reports, only where it helps (DD-003, DD-012, DD-129).
- A built-in Help written for easy reading, with the same eight topics (DD-108).

## Fixed (defects in version 1.0.44)

- **Very short SysEx messages** (1 to 3 bytes) were stored as zeros; they are now sent exactly as written (DD-001).
- With a forced override or a muted channel, a very large backlog could freeze the player; it now stays responsive (DD-093).
- The first Play after plugging in a USB MIDI device no longer fails when Windows refuses that device's first session: the player opens the device once more (DD-178).
- The "Interval polyphony" label no longer changes back to "Queue length limit" in a narrow window (UI differences, item 5).
- "Clear buffer" at a full queue no longer counts muted channels' events as dropped (DD-041).
- Several statistics of the Per-note and Delayed NoteOff modes were corrected (DD-009), and a Pause or restart exactly on an event's time no longer sends that event twice (DD-007).
- A manual routing destination outside channels 1 to 16 no longer breaks the dialog (DD-005).

## Changed on purpose

- **Settings are remembered between sessions** in a small text file: `%APPDATA%\MIDIBottleneck Player\settings.ini`, or, for a portable copy, an empty file named `MIDIBottleneck Player.ini` placed next to the program (it is then used instead). Remembered: the output, the KDMAPI and Direct WinMM ticks, every option of the window menu (scale, borderless style, Always on top, the playback and queue options, the Effective-speed window) and the few-processor option. Never remembered: the window position and size and the loaded file. A missing or damaged file never stops the program from starting; delete it to return to the standard settings. Version 1 remembered only the Effective-speed window and did not read or write this file; version 2 never touches the registry (DD-026, DD-153).
- Overflow choices have clearer names and the complete-note choices come first; with a waiting-time limit, "Clear buffer and jump to realtime" is first (DD-025, DD-086).
- A provider that never answers the readiness probes now fails to open with a clear message (DD-010).
- Borderless-mode resize arrows: the pointer now changes at every edge and corner (UI differences, item 2).
- Scrub boxes (the draggable number fields) drag logarithmically without Shift (DD-104).

## Removed

Nothing.

