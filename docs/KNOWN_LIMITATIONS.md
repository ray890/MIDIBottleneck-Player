# Known limitations (3.0)

## Sound and drivers

- **The only synthesizers included are the two built-in ones.** Sonivox is plain General MIDI sound at 22,050 Hz, made for phones: light and fast, but not as rich as a large sound font. The FM synth sounds like a classic FM sound card, with four General MIDI sound sets. For other sounds, load a soundfont or sound bank of your own into Sonivox (DLS, SF2 or SFZ), load a file of FM sounds into the FM synth (a Sound Blaster FM bank, or Yamaha DX7 voices as a SYX file), or use a MIDI synthesizer or driver that you install yourself (hardware or software). No driver and no separate sound bank file is shipped with the player.
- **FM synth:** on Windows it has been checked on Windows 10, and tried with a short song on Windows Vista in a virtual machine; it has not yet been tried on a real Windows XP PC. Many notes at once cost a lot of processor time: a voice limit above 2,048 is shown in orange, and a dense song can fall behind (with a Drop choice late notes are then skipped and counted; with Wait the song slows down). Changing the sample rate restarts the sound: the notes sounding at that moment stop. **FM sounds from a file** do not always sound exactly as on the machine they were made for: for example, a bank's sounds that use the chip's own drum mode are only approximated (the line under the sound list then says so). A file of DX7 voices has no drum channel, so channel 10 plays an ordinary voice. Without any output, use **None**, which makes no sound.
- **Built-in synth (Sonivox):** it has been checked on Windows 10. On Windows XP and Vista the x86 program plays it through the old waveOut interface (it needs no SSE); it has not yet been tried on a real Windows XP PC. On Vista at least 200 ms of sound is kept ready, also when **Sound buffer** is set lower. **Windows' own gm.dls** can be used only when that file exists on your PC; the player reads it where it is and never copies it. The sound is only as good as the sound bank. A soundfont too large for the free memory is loaded in part: the player says how many instruments were loaded and names some of those left out. With **When full** set to **Wait so nothing is missed**, a small event buffer deliberately slows the player down. A very high voice limit costs processor time on a dense file; the Synth page shows how much.
- **Automatic voice limit** (Sonivox and FM, off by default): it was measured with both synths on one Android phone (an LG G6), not yet on a slow PC or on Linux. While it is on, some notes of a dense passage can end early, and when a very heavy passage begins suddenly, a short moment of sound (up to about a quarter of a second in those measurements) can still be missing before the limit is low enough.
- **Automatic** beside **Sound buffer** (Sonivox and FM, off by default): it was tested with sound gaps made on purpose, not yet with a sound card or phone that really stutters. It raises the buffer to at most 300 ms (Sonivox on Android: to **Largest**) and never lowers it again, so the delay stays longer until you set a smaller value. It does nothing when the PC is too slow for the song.
- **Several programs and the device:** WinMM, Direct WinMM and KDMAPI outputs stay open between Stop and the next Play, so another program cannot use a one-user synthesizer in that time (it is released when you change the output or close the player).
- The 64-bit program works only with 64-bit drivers, the 32-bit program (x86) only with 32-bit drivers. Drivers are never distributed by this project, and the tests cannot cover every driver.
- **Direct WinMM** (off until you tick it) has been tested with OmniMIDI and CoolSoft VirtualMIDISynth on Windows 10, and its speed gain was also seen on two Windows 11 PCs, one of them with Windows MIDI Services. Other drivers are allowed but untested. It cannot be used with None, the MIDI Mapper, Microsoft GS Wavetable Synth or any other device that Windows' own MIDI driver serves (including Windows MIDI Services), hardware or USB ports. The checkbox is greyed out as soon as you choose such an output, and its tooltip explains. Choosing an output does not open the device or play anything to find this out.
- A synthesizer driver can occasionally fail to answer when it is stopped or closed (seen with OmniMIDI after a very heavy flood of messages). The player gives up waiting after a short time and says so instead of freezing, but notes still sounding in that driver cannot be silenced by this program, and the player opens no KDMAPI or Windows MIDI device again until you close it and start it again.
- Closing the player waits for a slow synthesizer's final reset, for up to 15 seconds; meanwhile the window stays with its controls greyed and says what it is waiting for.
- A call into a driver that never returns cannot be interrupted by any program. Stop, Pause, Seek and output changes avoid starting a second call at the same time.
- KDMAPI needs a provider that supports the whole prepare/send/unprepare contract for long (SysEx) messages; unsupported combinations fail with a message.

## Windows versions

- Tested: Windows 10, Windows 11 (two PCs) and Windows XP SP3 (x86 program). Windows 7 (both programs) and Windows Vista (x86 program) were tried in virtual machines. Windows 8 and 8.1 are not tested.
- The x64 program needs Windows 7 or newer; it does not work on Windows Vista. Use the x86 program there.
- **Windows 95, 98 and ME** have a program of their own, MIDIBottleneck Player 9x.exe. It was tested on Windows 95 and Windows 98 SE test machines, not on Windows ME.
- **Linux:** the Linux player was tested on a test desktop on Windows' Linux (WSL), not yet on a real Linux computer. It has both built-in synths, but no Direct WinMM or KDMAPI, no **Timer mode...** and no borderless window styles.
- When the PC goes to sleep while a song plays, the song goes on where it was only on Windows 7 and later. On Windows XP and Vista everything it "missed" is sent at once.
- The x86 program is built for any Pentium-class processor (SSE2 is used only for parts of the Analysis, and only when the processor has it) and is somewhat slower than the x64 program on the same machine.
- The programs are not signed. Windows SmartScreen and some antivirus programs may warn about a newly downloaded, unknown program.
- Windows 8 and later have a slow standard WinMM path (a few tens of thousands of messages per second). Direct WinMM and KDMAPI avoid it.

## MIDI files

- Supported: format 0, format 1 and format 2 files with pulses-per-quarter-note timing, bare or in a RIFF/RMID wrapper. A format 2 file holds separate songs; one is loaded at a time. A song in it that does not say its tempo plays at 120 beats per minute, the MIDI standard. The menu lists at most 1,000 songs on Windows and Linux. Not supported: SMPTE time division, damaged RIFF wrappers, and files whose running status cannot be recovered unambiguously.
- Very large files can still exhaust the memory of your computer. The 32-bit program can use up to 4 GiB on 64-bit Windows (2 GiB on 32-bit Windows) and warns earlier. When it runs out of memory, it loads the first part of the song and says how much of it was loaded. The large-file memory figures are estimates, not guarantees; a load can still fail cleanly if the system cannot give more memory.
- There is a limit of 2,147,483,647 events per file.

## What the models can and cannot do

- Analysis is a prediction from the file and your settings. It does not know about synthesizer delay, live channel mutes (unless you ask it to project the current forced values), or a driver that blocks.
- The Output rate gate's Analysis shows the ideal result for an output that never blocks; live playback uses the real time each call takes.
- Dropping oldest events needs a simulated delayed rate model, because already-sent MIDI cannot be taken back.
- Queue limits are soft for required releases and safety messages: the queue can briefly exceed its limit (purple on the queue bar).
- Dropping single events can drop a Note Off and leave a note sounding; the "complete note" choices avoid this.
- The Chase option restores ordinary channel state when starting in the middle. It deliberately does not restore notes, key pressure, SysEx, system and meta messages, or channel-mode commands.
- **Per-note Maximum rate** counts interval frames per second, not total MIDI traffic.
- "Limit queue by waiting time" measures the player's own modelled waiting, not buffering inside a driver.

## Tempo scale, MIDI In and touch

- The tempo scale (10 to 400 %) is never remembered; the player starts at 100 % every time.
- MIDI In plays live notes through the chosen output only; Track routing does not apply to them, and the Channels window's mute and override apply only while **Live notes skip the song's queue** is off (it is on at first). MIDI In is off at every start.
- Touch support (finger drags, pinch zoom in the Analysis graph) needs Windows 7 or later and has been tested with simulated input; it has not yet been confirmed on every touch screen. Windows XP and Vista are unchanged.

## Window and display

- Application scale sits on top of Windows' own display scaling. Very large percentages can be limited by the size of your screen; the Analysis and Channels windows then shrink to fit.
- With Application scale at 50%, text is very small but nothing is cut off.
- Live displays follow your monitor's refresh. On Windows XP, without desktop composition, and in remote sessions, a steady 60 times a second is used.
- The Channel Monitor window costs a little playback speed while it is open (about 1.7 times the cost of playback with it closed in the engine's no-sound test, down from about 10 times earlier in the rewrite).

## Not remembered

- Not remembered, on purpose: the window position and size, the loaded file, and the values on the main window (queue limit, Overflow, Rate model, processing values) and in Analysis, Channels and Track routing. What is remembered (the output, the KDMAPI and Direct WinMM ticks, the KDMAPI provider you chose, the MIDI In inputs you ticked, the window menu options; the built-in synth's settings are in their own file, `synth.ini`, beside it) is kept in `%APPDATA%\MIDIBottleneck Player\settings.ini`, or in `MIDIBottleneck Player.ini` next to the program for a portable copy; the two files are not shared.

## Version 1

- Version 1.0.44 stores very short SysEx messages (1 to 3 bytes) as zeros. Version 2 does not have this defect.
