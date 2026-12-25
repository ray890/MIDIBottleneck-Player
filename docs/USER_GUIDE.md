# MIDIBottleneck Player 3.0: user guide

This guide is the same material as the program's built-in Help (press **F1**), with a few more explanations. Words in **bold** are names you see on screen.

## 1. What it does

The player reads a MIDI file and sends its messages on time to an output. You can make the output behave as if it were slower or smaller than it is (a "bottleneck"), and see how many messages wait, are dropped or arrive late. It is meant for very dense MIDI files, but it plays ordinary files too.

**Sound:** the player has built-in synthesizers (**Built-in synth (Sonivox)** and **Built-in synth (FM)** in the output list), so it can play on its own. You can also send the music to a MIDI synthesizer or driver that you install yourself (a hardware device, or a software synthesizer); none is supplied with the player. With the output **None** the player works fully but silently.

## 2. The two programs

- **MIDIBottleneck Player x64.exe**: for 64-bit Windows 7 or newer.
- **MIDIBottleneck Player x86.exe**: for 32-bit Windows, when your MIDI driver is 32-bit, and for Windows XP SP3 and Vista. It runs on any Pentium-class processor (it does not need SSE2, and uses it for parts of the Analysis when the processor has it) and on every Windows from XP SP3 to 11.

For Windows 95, 98 and ME there is a separate program, **MIDIBottleneck Player 9x.exe**, in a folder of its own on the release page. It has no **KDMAPI** and no **Direct WinMM**, so those boxes are not shown there. There are also a **Linux** player and an **Android** app. This guide describes the Windows programs and names the larger differences; what the Linux player does not have is listed in the [known limitations](KNOWN_LIMITATIONS.md).

The Windows programs all look and behave the same. A program can only use a MIDI driver of its own kind (64-bit with 64-bit, 32-bit with 32-bit).

## 3. Quick start

1. Open a MIDI file with **Open MIDI...**, or drag it onto the main window. Files ending in `.mid`, `.midi`, `.kar` or `.rmi` are accepted, and a `.zip` that holds a MIDI file.
2. Choose an **Output**. **Built-in synth (Sonivox)** and **Built-in synth (FM)** make sound by themselves; **None** makes no sound.
3. Press **Play**. Press it again to pause.
4. Leave the **Rate model** on **None** (no artificial delay) until you want to try a slowdown or a limit.
5. Press **F1** on any control to open its Help topic.

## 4. Opening a file

- Loading runs in the background with two progress bars. You can cancel at any time; nothing half-loaded is left behind.
- A very large file is looked at first and may show a memory warning with the estimated size. Choose **Cancel** to avoid the risky load. When the 32-bit player runs out of memory, it loads the first part of the song and says how much of it was loaded; the 64-bit player can load the whole song.
- From a `.zip` that holds several MIDI files, the largest is opened. **Songs in this zip** lists them all with their sizes; choose another to load it. You find it in the title-bar menu on Windows, under the menu button (three lines) on Linux, and under **Open MIDI...** in the **Pages and options** sheet on Android.
- A damaged file is repaired while it loads where that can be done, and the file information line says what was repaired (a repair can mean leaving out a damaged part of a track). A file that cannot be repaired is refused with a plain sentence saying what is wrong. Every error box starts with one such sentence; if technical details help (an error code, a position in the file), they follow below under "Details:".
- A MIDI file of format 2 can hold several separate songs. The first one with notes opens, and **Songs in this file** lists them all, in the same place as **Songs in this zip**; choose another to load it. Long names are shortened in the menu on Windows and Linux: rest on one to see it in full (not on Windows 95 without Internet Explorer 3 or later).
- Supported: standard MIDI files of format 0, format 1 and format 2 with the usual "pulses per quarter note" timing, bare or inside a RIFF/RMID wrapper. Not supported: SMPTE time division.

## 5. Choosing an output

- **WinMM**: Windows' standard MIDI output.
- **KDMAPI**: the direct interface of synthesizers such as OmniMIDI. You install the synthesizer yourself. If the player finds more than one KDMAPI provider on your PC, ticking KDMAPI opens a small window asking which one to use; your choice is remembered, and if that file is gone later the player says so by name instead of quietly using another. Any DLL file in the player's folder that has the KDMAPI functions is found too and listed under its product name (or its file name when it has none); other DLL files are left out.
- **Built-in synth (Sonivox)** and **Built-in synth (FM)**: the player's own synthesizers (see below). A thin line in the output list separates them from your MIDI devices.
- **None**: no sound; for studying timing and the Analysis.

The output list updates by itself when a MIDI device is plugged in or unplugged, also while a song plays. If the device you play to is unplugged, the song carries on silently and the device is shown as "(unplugged)"; when it comes back, playback goes on on it from the same place. If several KDMAPI providers are found, a **Provider...** button beside the KDMAPI tick switches between them at any time.

WinMM and KDMAPI outputs stay open between Stop and the next Play (as Direct WinMM does), so the next Play starts at once; Stop still silences everything. The device is released when you change the output or close the player.

If an output is slow to open, the window shows "Opening (output name)…" and **Play** is greyed out until it is open; **Stop** calls the start off. **Stop**, **Pause** and a seek do not wait for a slow synthesizer's final reset: a **Play** pressed meanwhile starts as soon as the reset is over. Closing the player waits for it too: the window stays with its controls greyed and says "Closing: waiting for (synthesizer) to finish…", and closes when the reset is over (after 15 seconds at the most).

### Direct WinMM

**Direct WinMM** is a checkbox next to the KDMAPI checkbox. It is off the first time you run the program; after that the program remembers your choice (see "Remembered settings").

Why it exists: on Windows 8 and later, the standard WinMM path handles only a few tens of thousands of messages per second. With the box ticked, the player talks to the installed synthesizer driver directly, which is many times faster for very dense files.

- It has been tested with OmniMIDI and CoolSoft VirtualMIDISynth. Any other synthesizer driver is allowed, but has not been tested.
- It is greyed out as soon as you choose an output that cannot use it: Windows' own synthesizer (Microsoft GS Wavetable Synth) and anything else served by Windows' own MIDI driver (including Windows MIDI Services in Windows 11), the MIDI Mapper, hardware and USB ports, a device with no driver found, and **None**. Those play through normal WinMM. You do not have to press Play first.
- It has no effect while KDMAPI is ticked, so it is greyed out then too (it keeps its tick).
- Hover over the checkbox: its tooltip says in plain sentences whether Direct mode is in use, or why not. A greyed-out box cannot be unticked; choose another output first.
- The path is never switched in the middle of a song.
- If a synthesizer stops answering when it is stopped or closed, the player gives up waiting after a short time and tells you instead of freezing. Notes that were sounding in that synthesizer cannot be silenced by this program.
- If you hear anything wrong, untick it.

### Built-in synth (Sonivox)

Choose **Built-in synth (Sonivox)** in the Output list and the player makes sound itself through your PC's normal sound output (WASAPI on Windows 7 and newer, the old waveOut on Windows XP and Vista). Sonivox is the software synthesizer of Android (Apache License 2.0). It is plain General MIDI sound, light and fast; no MIDI driver and nothing else needs installing.

While it is chosen, a **Synth...** button appears beside the Output list and opens its window beside the player. Most changes are heard at once; **Sound buffer**, **Fixed delay** and **Keep up under heavy load** restart the sound for a moment. A value shown in orange is extreme: it works, but it costs a lot or loses messages.

- **Sounds:** the built-in sounds, **Open soundfont...** (a sound bank of your own: DLS, SF2 or SFZ; the banks you open are listed under **Recent banks**), and **Windows' own gm.dls** (the file is read where Windows keeps it and never copied; the button is greyed out if your PC has no such file). A soundfont too large for the free memory is loaded in part: the player says how many instruments were loaded and names some of those left out.
- **Volume** (0 to 200 %), **Limiter**, **Reverb** with its **Amount**, **Stop all sound**, **Reset counters** and **Reset all settings...**.
- **Voice limit:** how many notes can sound at once, up to 65,535, or 1,024 on Windows 95, 98 and ME (1,024 at first, 512 on Android, 64 on Windows 95, 98 and ME; above 16,384 shown in orange: it can slow the PC down a lot). **Voices per key:** what happens when a key is struck again while its earlier note still sounds: **No limit** (the start value) lets the notes of one key ring together (louder, and it uses voices faster), 2 (Sonivox's own limit) cuts the oldest note of that key from the third strike on, 1 lets every new strike cut the one before, and a higher number lets more notes ring together; **Custom...** takes any whole number from 1 to 65,535. It works with the built-in sounds and with DLS sound banks, except for sounds that the DLS file itself lets overlap; with an SF2 or SFZ soundfont it does nothing, and the notes of one key always ring together. **Sound buffer:** how much sound is kept ready for the speaker, 20 to 500 ms (40 ms at first, 200 ms on Windows 95, 98 and ME): drag the box, type a number, or double-click it for a list of common values. A smaller one answers sooner but needs a faster PC. Tick **Automatic** beside it (off at first) and the player raises the value by itself when the sound keeps breaking up: after three gaps within a minute, by about half each time, up to 300 ms (in the Android app one choice at a time: Normal, Larger, Largest). Each step stops the sound for a moment. It never lowers the value; you can always set it yourself. It does not help when the PC is too slow for the song, because a larger buffer cannot repair that. **Fixed delay:** how long every note waits so that notes keep their exact spacing (**One buffer** is the usual choice; on Windows 95, 98 and ME it is 200 ms at first).
- **Automatic voice limit** (off by default): when the PC falls behind, the voice limit is lowered for a while (some notes end early) instead of the sound breaking up; it rises again, up to your **Voice limit**, when there is time to spare. A single short interruption changes nothing. Stop, a jump and a new song start again from your limit. While it is lowered, the statistics show "(limit now ...)" beside the voices figure.
- **Event buffer:** the MIDI messages wait here for the synth. Its size (usually 4,096), and **When full**: **Drop oldest events** (the default) or **Drop newest events** keep time and skip messages; **Drop oldest notes** and **Drop newest notes** do the same but make sure every note ends; **Wait so nothing is missed** slows the player down instead, for at most the **Wait limit** (2 s at first; 50 ms to 10 s, or **No limit**). Stop, Pause and closing always end a wait at once. **Take events** sets whether the synth takes the messages immediately (usual), once per audio block, or steadily every 0.5 to 50 ms. **Timing** sets how a slowed passage is played: **Even** (at first) spreads it evenly, **Bursts** plays each group of messages at the moment it is taken.
- **Lateness limit** (off by default) stands in the place of the **Wait limit** while a Drop choice is chosen. Ticked, a message that is more than this late (50 ms to 1 s, or **Custom...** from 10 ms to 10 s) is dropped and counted instead of played, so the sound catches up with the song.
- **Stop and jump:** **Cut at once** (at first) silences the notes immediately when you stop or jump to another place in the song; **Let notes fade out** lets each note end in its own time.
- **Keep each audio block on time** (on by default): when there are more messages than the synth can mix in time, the sound stays on time; with a Drop choice what does not fit waits for the next block or is dropped and counted, with Wait the song slows down instead. **Synthesizer queue size** sets how many messages may wait inside the synth itself.
- **PERFORMANCE:** **Faster release fade** (off by default): released notes fade out four times faster, which saves processor time in dense passages but shortens the tails of notes.
- For slow PCs, in the **SOUND** group: **Mono (faster)** plays the synth in mono (no stereo and no reverb), and **16,000 Hz (faster, duller)** plays it at 16,000 Hz instead of 22,050 Hz (duller treble); both save processor time. Changing either restarts the synth: notes that are playing stop. Left untouched, each follows the processor: Mono is on only on a 386-class processor, 16,000 Hz only on a 386 or 486-class processor.
- **Catch up evenly when behind** (off by default), beside **Fixed delay**: when the PC falls behind, notes keep their spacing and the song catches up 25 % faster, instead of the late notes being played together as soon as possible. The song sounds a little later until it is back on time.
- **ADVANCED** (folded away at first): **Keep up under heavy load** (on by default: when the PC falls behind and the sound is late, notes that are already fading out are cut short, and counted, instead of the sound stuttering; while the sound is in time they are left alone, however busy the PC is); **Cheaper voice cutting when behind** (on by default: when every voice is busy and the synth is falling behind, choosing the note to cut takes less work; with **Least audible** at most a quarter of the voices are cut in one block of sound and further new notes are left out, with the other rules a released note goes first, else the note held longest); **Voice cutting** (which sounding note is cut when every voice is busy and a new note starts: **Least audible**, the default, **Sonivox original**, **Oldest note** or **Quietest**); **Per-block time limit in Wait** (off by default, for testing).
- **Status line:** a few words on how playback is going (**Playing normally**, **Synth busy**, **Synth too slow**, **Sound gaps** or **Stopped**); the figure that explains it gets a coloured ring.
- **LEVEL**, **PEAK** and **CLIP:** click **CLIP** after a loud part and the volume goes down just enough; right-click it when nothing clipped and the volume is set so the loudest part comes just under full scale. With the limiter on, CLIP becomes **LIMIT**.
- **Statistics,** in groups: voices, load (how much of each sound buffer the synth needs; near 100 % the sound stutters), queue, notes not played and the sound output in use. **Compact view** shows them as a table or as boxes; **Show details** opens the rarely needed figures.

The settings are remembered in `synth.ini` beside `settings.ini`.

### Built-in synth (FM)

In the Windows, Linux and Android players. Choose **Built-in synth (FM)** in the Output list: a built-in FM synthesizer, with the sound of classic FM sound cards and DX7-style keyboards. In the Windows programs **Synth...** opens its window with five tabs; the Linux player and the Android app have the same kinds of settings on their own synth pages, and the Android app also shows the FM synth's key figures under **Synth statistics**. Every change applies at once, also while a song plays.

- **Sound:** one sound list: the General MIDI sets first (**Sonivox native FM sounds**, the starting choice, **Sonivox sounds as DX7 voices**, **DMXOPL** or **Apogee Sound System**, for MIDI files with a drum channel), then a divider, then the other sets (DX7-style keyboard voices, no drum channel); your pick also sets the mode; **Volume**, reverb and chorus for the General MIDI sounds, the level meter with its **LIMIT** or **CLIP** light, and **General MIDI Reset**. **From a file...** in the list plays FM sounds from a file of your own: a bank made for the Sound Blaster's FM chip (WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL), in which the default set plays whatever the file lacks, or the voices of a Yamaha DX7 (SYX), one voice for each program number. A DX7 file is not General MIDI, so it stands below the divider and has no drum channel. The line under the list says what the file holds, and the last file you chose stays in the list.
- **Effects:** reverb, chorus, delay, phaser, distortion and a filter, each with its settings, and **Bypass all effects** (their settings are kept).
- **Performance:** **Maximum notes at once** (1 to 65,535, or 1 to 254 on Windows 95, 98 and ME; 256 at first, 128 on Android, and on Windows 95, 98 and ME 16, or 4 on a 386 or 486; more notes need a faster PC, and values above 2,048 are shown in orange; when the limit is reached, notes that are already fading out make room for new ones first, and a drum hit is kept longer than another fading note of the same loudness), **Automatic voice limit** (off by default: when on, new notes start in a simpler form, with at most 2 operators, when making the sound takes nearly all the time there is, and the synth fades out voices while the computer cannot make the sound in time (for longer than a moment: a single interruption changes nothing), and lets the limit come back when the load falls; when off, every note plays in full, up to **Maximum notes at once**), **Sample rate** (22,050 to 96,000 Hz, 44,100 Hz at first; on Windows 95, 98 and ME 11,025 to 48,000 Hz, 22,050 Hz at first, or 11,025 Hz on a 386 or 486; a change restarts the sound: notes that are sounding stop, and play on from the next note), **Sound buffer** (the same kind of box as in the Sonivox window, with an **Automatic** tick box too) and **Fixed delay**.
- **Advanced:** whether songs may switch the mode or change the master volume, **FM gain** (how loud the sound goes into the limiter), the **Limiter**, and two choices that save processor time by leaving out parts of a sound.
- **Statistics:** voices playing and the most so far, the engine load, **Behind now** (how far the synth is behind the song), and "Automatic voice limit: off", or, when it is on, its cap, the voices allowed now and the voices it has faded out.

The FM synth follows the **When full** choice of the Sonivox window's event buffer. With a Drop choice, notes that are already too late to play on time are skipped, and counted, so the synth catches up; with **Wait** the player slows down and nothing is skipped. With **Drop oldest events** or **Drop newest events**, a skipped instrument, controller, pressure or pitch-bend change is not remembered and sent later, so a part can go on with its earlier value until the song changes it again; the two "notes" choices make sure every note ends. About names both synths, and its **Licences...** button shows the notices and licences of both built-in synths (Sonivox and FM), of the FLAC reader used for SFZ soundfonts, and of the player itself.

## 6. Track routing

Use it when your output plays fewer instruments at once than the song has parts. A part is one track on one MIDI channel. Track routing shares the parts out over the channels your output can use.

1. Load a file and stop playback.
2. Choose **Track routing** in the title-bar menu, or press **Track routing...** in the Channels window.
3. Answer **How many channels can your output use?**: set **Channels for instruments**, and leave **Keep channel 10 for drums** ticked unless your output has no drum channel. **More choices** lets you pick exactly which channels it may use.
4. Answer **When parts don't fit, what may change?**: **Keep every sound exact** (only parts with the same instrument share a channel), **Allow similar instruments**, or **Fit at any cost** (balances the whole song; small parts may be left out).
5. Read the coloured result: green means everything fits and nothing sounds different, yellow that some parts play with a similar instrument, orange that some notes are left out, and red that it doesn't fit. A red result offers buttons that fix it.
6. If you wish, change where a part **Plays on** in the **Parts of the song** list. Parts you set show **Set by you**.
7. When the plan changes sounds or leaves notes out, tick the box above **Apply** that says what you accept, then press **Apply**.

Good to know:
- The plan is worked out in the background, so the window stays usable.
- **Full plan details**, folded under the list, holds the complete plan.
- **Fit at any cost** may leave a minor part out (**Left out**) when sharing a channel would damage the music more. This is a valid plan that loses some notes, not an error.
- Playback, Analysis, Channels, filtering and statistics all use the routed view.
- Routing lasts only for the session; the MIDI file is never changed. **Turn routing off** clears the plan while playback is stopped.

## 7. Rate model

The Rate model decides how the player imitates a slower output or limits what is sent. Pick one; the settings under it change with the choice.

- **None**: every message is sent as soon as it is due. This is the start-up choice.
- **Processing time per event**, **MIDI serial bitrate**, **Events per second**: imitate a slower output. Work that cannot be served in time waits in a queue; nothing is lost unless you also set a queue limit.
- **Per-note interval gate** and **Delayed NoteOff**: let fewer note messages through. Unused note starts are dropped together with their matching releases. Releases of notes already sent are always kept.
- **Note start rate gate**: limits how many notes may start in any rolling second.
- **Output rate gate**: limits how many messages of any kind are sent in any rolling second. Rejected work never waits in a catch-up queue.
- **Scale note interval by note traffic** (title-bar menu, off by default): the next interval waits as long as the number of note messages just sent.

Switching to or from None or a gate safely silences the output and restarts playback at the same position.

## 8. Queue and overflow

When the output is slower than the music, work waits in a queue. These settings say how long it may grow and what is thrown away when it is full.

- **Queue length** limits the queue by number of events. You can change it during playback.
- **Limit queue by waiting time** (title-bar menu) limits by how long an event has waited instead (in microseconds; 100000 is 0.1 second).
- **Overflow choices**: **Drop incoming complete notes**, **Drop oldest complete note**, **Drop newest events** (default), **Drop oldest events**, **Clear buffer and jump to realtime**, **Drop background notes**. The "complete note" choices keep a note start and its release together, so no note is left hanging. Dropping single events can drop a Note Off.
- **Apply queue limit without slowdown**: new events beyond the limit are rejected and accepted output is never delayed. While a song plays, changing the **Queue length** number then restarts playback at the same place (once, at the end of a drag), and **Drop incoming complete notes** and **Drop newest events** can be swapped at once; other overflow choices are refused with Play's message.
- A change during playback that would leave a queue that only moves forward together with an overflow choice that drops the oldest events (**Apply queue limit without slowdown**, ticking the queue limit, or changing the rate model) is refused with Play's message, and playback goes on.
- **Interval polyphony**: with the note-interval gates, the same controls limit note messages per interval (1 to 128). Changing the number during playback restarts playback at the same place; when you drag the number, playback restarts once, at the end of the drag.
- Required releases and safety messages are always kept, so a limit can be exceeded slightly.
- The queue bar shows pressure in green, amber and red. Purple means protected releases or safety work beyond an ordinary soft limit.

## 9. Playback

- **Play** starts or resumes; **Stop** silences the output and clears pending work. Use the timeline or the five-second buttons to seek.
- **Chase MIDI state on Play/Seek** (on by default): when starting in the middle, the player first restores the instruments, controllers, pitch bend and pressure the song had set before that point. It does not replay earlier notes. When you switch to a different output, or play a new song on a device that stayed open, the new device first gets the instruments, volumes and controllers the song needs, even if this option is off.
- **Preserve playback queue on Pause and Seek** (off by default): keeps queued work instead of a safe reset. This can take a long time.
- **Output-paced timeline** (off by default): holds back the song while the output is busy, so later events keep their spacing instead of catching up in a burst. With an output that takes messages quickly, the hold is worked out once for each group of messages sent together, not once for each message. Ticking it opens a small window with its **allowance** (in the Linux player, the menu item **Output-paced timeline allowance...** opens it instead) (0 to 1,000 ms; 125 ms at first; 0 is shown as **None**; remembered): how late a message may become before the song waits. With 125 ms the song runs on through short bursts with notes up to 125 ms late; a smaller allowance keeps notes closer to their time but makes the song wait more often; with **None** the song waits for every group of messages, which can slow busy passages even when the output keeps up.
- **Tempo** (the first line of the Playback group): a number box from 10 to 400 % that makes the song play faster or slower. 100 % plays the song as written; the player starts at 100 % every time and never remembers the number. You can change it while a song plays; it carries on from the same place, with nothing skipped or played twice. The readout beside the box shows the file's tempo and the tempo you get, for example "120 BPM -> 180 BPM (150 %)". The rate and queue settings, the statistics and the Analysis simply follow the faster or slower stream.
- **Timer mode...** (title-bar menu, **Playback**) chooses how exactly each note is timed against how much processor time that costs: **Steady**, **Light on processor** (the standard choice), **Most precise (heavy on processor)** or **Original**. It applies at once, also while a song plays, and is remembered. The Help explains each mode.
- **Let other programs run while playback is behind** appears on a PC with a single processor core only, and is ticked at first on every such PC (Hyper-Threaded single cores such as the Pentium 4 included); your own choice is remembered. While it is ticked, playback runs at normal instead of above-normal priority, so the window and other programs stay responsive when the player cannot keep up, at the cost of falling a little further behind. With a WinMM output it gives away less: playback keeps its above-normal priority and pauses for 1 ms for every 16 ms it is behind.

## 10. Analysis

Analysis looks at the song without sending anything to an output. It shows the workload, queue pressure, overflow and when the output will finish. With a note gate or the output rate gate it shows which messages the gate would let through. Drag the divider, or click to inspect a time; zoom with the mouse wheel, by pinching on a touchpad or touch screen (Windows 7 or later), or with Ctrl + wheel, around the pointer or your fingers (**Reset zoom** shows the whole song again); **Seek to pin** moves the player to the selected point. **Custom...** in the **Resolution** list lets you type a range length of your own. The numbers use these words: **Range** is the stretch of the song that one column of the graph covers, **Most simultaneous events** is the largest number of events with the same time, and **Queue usage** is how many events wait in the queue at its fullest during the range. It does not predict synthesizer delay or live channel mutes.

## MIDI In (live playing)

**MIDI In...** in the **Playback** submenu of the title-bar menu opens a small window. Tick the MIDI inputs you want (a keyboard or an interface), then tick **Use MIDI In**: what they send is played live to the selected output, through the same rate, queue and overflow settings as a song, with or without a song playing. Clock and active-sensing messages are left out; SysEx passes. The line "Live in: N received, N played, N dropped" shows the real counts (played plus dropped always equals received). If an input has the same name as the output, a box asks before going on. MIDI In is off at every start; the inputs you ticked are remembered. **Live notes skip the song's queue** (on at first, remembered) lets the keys you play sound at once, without the song's fixed delay. Track routing does not apply to live notes; the Channels window's mute and override apply to them only while that box is off.

## 11. Statistics

The live numbers under the timeline: **Timeline / output** (song position and position of the last message sent), **Queue now / maximum**, **Maximum rate** (the most events per second the chosen rate model can take; without a slowdown, the highest rate seen since the last reset), **Output rate** (the recent rate of sending), **Events sent / dropped** (dropped counts queue drops and gate rejections together), **Effective speed** (the progress of the song compared with real time; right-click it to choose how long a stretch of the song it averages over), and **Maximum lag** and **Current lag** (how late a message was sent compared with its original MIDI time, the worst so far and the latest; they do not measure your sound device). **Reset statistics** clears the counters without changing playback.

While **Built-in synth (Sonivox)** is the output, the Windows and Linux players show four more rows below a thin line: how much of real time the synth needs to make the sound, the notes playing against the voice limit, how full the event buffer and the synth's own queue are, and how late the sound is now, with the worst so far.

## 12. Channels

Open **Channels** from Analysis to see the 16 MIDI channels. Normal values are what the player has sent; **blue bold** values are forced overrides; **gray italic** values are history and not proof of what sounds now. Click a value to type or drag it; right-click a forced value to return it to Auto; click the **Ch** cell to mute or unmute a channel. The grid works with the keyboard too (arrow keys, Enter or F2 to edit, Space to mute, Delete to clear, Escape to cancel).

- **Several channels at once:** Ctrl+click a channel number to add that channel to the selection or take it out, Shift+click to select a range, or click the **Ch** heading for all of them (on Android, touch and hold a channel number, then tap others). A change then applies to every selected channel. Escape clears the selection.
- **Presets:** the **Presets** button applies a saved set of forced values in one step. Two are built in, **Release all forces** and **Mute all channels except 1**; **Save current as...** keeps the present forced values and muted channels under a name you type.
- **Show song values** (ticked every time the window opens) shows, under each value you have forced, what the song itself has set there.
- **Adjust channels** (Windows, Linux and Android): a button in the top row or a middle click on a value opens a small window (on Android, the button above the table opens a sheet under it, and a tap on a value then moves the sheet to that channel and value) that changes the song's own notes and values on the channels you choose: **Transpose**, and **Scale**, **Shift**, **Minimum** and **Maximum** for Velocity, Volume, Expression, Pan, Pitch bend or Aftertouch. Changes are heard at once. A forced value wins over them. The player forgets these changes, forced values and muted channels when you open a song, apply or remove track routing, or close the player.

## 13. Window, size and look

Open the title-bar menu by clicking the program icon, pressing **Alt+Space**, or using the menu button when the title bar is hidden.

- **Application scale** (50% to 200%) makes everything larger or smaller on top of Windows' own scaling. At 50% everything is small but nothing is cut off.
- **Borderless main window** removes the Windows frame. It is on, with the **Modern title bar**, the first time you run the program; a choice you have saved before is kept. The styles below it in the same menu are **Classic strip** (**Modern title bar**, **Retro title bar** or **Bevelled strip**), **Integrated header** and **Auto-hide overlay**. You can resize from any edge or corner. The mouse pointer changes to a resize arrow at the edges and corners.
- **Show Processing model** and **Show Statistics** hide or show those parts of the window.
- **Always on top** keeps the window above others.

The playback state (Stopped, Paused, Playing, Completed) is shown at the right end of the Playback group's heading.

## 14. Remembered settings

The player remembers the output you chose, the KDMAPI and Direct WinMM ticks and every option of the window menu (scale, borderless style, Always on top, the playback and queue options, the timer mode, the Effective-speed window, and on a PC with one processor core the option "Let other programs run while playback is behind"), the KDMAPI provider you chose, and the MIDI In inputs you ticked. The built-in synths keep their settings in a file of their own, `synth.ini`, beside the settings file. It does not remember the window position or the loaded file. The choices are kept in `%APPDATA%\MIDIBottleneck Player\settings.ini`; to keep them next to the program instead, put an empty file named `MIDIBottleneck Player.ini` in the program's folder. (The Linux player keeps them in `~/.config/midibottleneck/settings.ini`, or in a file of that same name in its own folder. It also remembers the folder you last opened a song from, in `last-folder.txt` beside the settings.) Delete the file to return to the standard settings. The program writes no registry entries. Some of these choices change how a song is played the next time you start the program: the output, KDMAPI, Direct WinMM, the timer mode and the playback and queue options. If a song suddenly plays differently from what you expect, look at those first.

If the file is damaged, the program starts with the standard settings for the damaged options and says so once in the file-information area of the main window; the next change you make saves a fresh file. Before that, on Windows and Linux, the damaged file is copied to `settings (damaged copy).ini` beside it. If the file is there but cannot be read (another program holds it, for example), or was written by a newer version of the player, it is left as it is.
