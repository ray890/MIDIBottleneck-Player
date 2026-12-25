// The offline Help text of MIDIBottleneck Player v2, written by hand for v2.
// It keeps v1's eight topics and their order, and v2's F1 mapping uses the same topics.
// The text is in the small markup described in help_text.h (# heading, ## section, - bullet, 1. step, **bold**).
// Keep sections short, prefer lists and numbered steps to paragraphs, and bold the names the user sees on screen.
// Plain ASCII only (the markup parser itself is UTF-8 safe).
#include "midibn/app/help_text.h"

namespace midibn {
namespace app {
namespace {

const char kHelpOverview[] = R"HELP(# Overview
MIDIBottleneck Player plays MIDI files and shows what happens when a very dense file meets an output that can take only so many messages per second, or a queue that can hold only so much.

## Quick start
1. Open a MIDI file with **Open MIDI...**, or drag it onto the main window.
2. Choose a **MIDI output**. **Built-in synth (Sonivox)** and **Built-in synth (FM)** make sound by themselves; **None** makes no sound and is the choice for studying timing and the Analysis.
3. Press **Play**. Press it again to pause.
4. Leave the **Rate model** on **None** (no artificial delay) until you want to try a slowdown or a gate.
5. Press **F1** on any control to open the Help topic for it.

## Help topics
- **Overview** - this page.
- **File and output** - opening files, outputs, Track routing.
- **Rate model** - slowdowns and gates.
- **Queue and overflow** - queue limits and what is dropped.
- **Playback** - Play, Pause, Stop, seeking and related options.
- **Analysis** - the prediction graph.
- **Statistics** - the live numbers.
- **Channels** - the 16-channel window.

## The title-bar menu
Click the program icon in the title bar, press **Alt+Space**, or use the menu button when the title bar is hidden. It holds **About**, **Help**, **Songs in this zip** or **Songs in this file** (only while a zip holding several MIDI files, or a MIDI file holding several songs, is loaded, see **File and output**) and **Track routing**, then two groups, each a submenu:
- **Window**: **Always on top**, **Borderless main window** (on/off and its styles), **Show Processing model**, **Show Statistics** and **Application scale**.
- **Playback**: **MIDI In** (play live from a connected MIDI instrument, see **Playback**), **Chase MIDI state on Play/Seek**, **Preserve playback queue on Pause and Seek**, **Output-paced timeline**, **Apply queue limit without slowdown**, **Limit queue by waiting time** (the menu shows its unit, microseconds) and **Scale note interval by note traffic**. You can switch any of them while a song plays. Chase and Preserve take effect at the next Play, Pause or Seek; the other four restart playback at the same place.
- On a PC with only one processor core (a Hyper-Threaded core counts as one), **Playback** also holds **Let other programs run while playback is behind**. While it is ticked and playback falls behind, the window and other programs stay responsive, because playback gives some of its time away. It is ticked at first on such a PC, and your choice is remembered. With a built-in synth or **KDMAPI** as the output, playback runs at normal instead of above-normal priority and lets other programs run after every 2 ms it is behind. With any other output, playback keeps its above-normal priority and pauses for about 1 ms after every 16 ms it is behind.
- **Playback** also holds **Timer mode...**, which opens a small window to choose how exactly notes are timed against how much processor time that costs (see **Playback**, "Timer mode").

## Window size and look
- **Application scale** makes the program's windows larger or smaller, from 50% to 200%, on top of the scaling Windows already uses for your screen. At 50% everything is small but nothing is cut off, and the text uses a small pixel font that stays sharp (text with characters it lacks, such as accented letters or other scripts, is shown in the normal font).
- **Borderless main window** > **On** removes the Windows frame. It is on the first time you run the program. The styles below it in the same menu set how the window looks without the frame; choosing one also turns borderless on:
- **Classic strip** - a strip with the window buttons, in three variants:
- Classic strip, **Modern title bar** - a strip with modern flat buttons, as high as the title bars of your other windows.
- Classic strip, **Retro title bar** - a Windows 2000-style title bar with the program's small icon at the left and raised buttons, on a dark blue bar. It follows the Application scale. It looks the same on every Windows version and theme; it does not follow the system's title-bar colours.
- Classic strip, **Bevelled strip** - the strip at the system's title-bar height, with raised 3D buttons.
- **Integrated header** - the window buttons are built into the File and output heading.
- **Auto-hide overlay** - the window buttons lie over the top of the window. They show while the mouse pointer is over the window and hide when it leaves, so nothing in the window has to make room for them.
- Every style keeps the taskbar button, moving and snapping, Alt+Space, and keyboard access to minimize, maximize and close. You can resize from any edge or corner, and double-clicking the window-menu button closes the window. Turning borderless off restores the earlier frame, size and position.
- **Show Processing model** and **Show Statistics** hide or show those two parts of the window.

## Good to know
- The program **remembers** the choices in the title-bar menu, the **Output**, the **KDMAPI** and **Direct WinMM** ticks, and the **MIDI In** inputs you ticked (MIDI In itself starts off), and starts with them next time. A remembered output that is no longer connected is replaced by the usual one. It does not remember the window position or size, the loaded file, or the values in the main window (except how long **Effective speed** averages over), Analysis, Channels (except the presets you save) and Track routing.
- They are kept in a small text file, **settings.ini**, in the folder **MIDIBottleneck Player** under your Application Data folder (%APPDATA%). To keep them next to the program instead, put an empty file named **MIDIBottleneck Player.ini** in the program's folder. Delete the file to go back to the standard settings. Some of them change how a song is played, not only how the program looks: the **MIDI output**, **KDMAPI**, **Direct WinMM** and the playback and queue options in the title-bar menu.
- Live numbers, timeline and graphs are redrawn once per refresh of your monitor (60 times a second on a 60 Hz monitor). On Windows XP, with the classic look, and over a remote connection it is a steady 60 times a second. Nothing is redrawn while the player is idle.
- Analysis, Channels, Track routing, Help, About and every prompt open on the same monitor as the main window.
- The full user guide is in the public repository.
)HELP";

const char kHelpFileAndOutput[] = R"HELP(# File and output

## Opening a file
- Open a **.mid**, **.midi**, **.kar** or RIFF/RMID **.rmi** file, or a **.zip** archive that holds a MIDI file (if it holds several, the largest is opened), or drag one file anywhere onto the main window.
- A song opened from a **.zip** is shown as its name followed by the zip's name, for example "song.mid (in songs.zip)". When the zip holds several MIDI files, **Songs in this zip** in the title-bar menu lists them all in the zip's order, with their sizes, and ticks the one loaded; choose another to load it (like opening a file, it stops the song that is playing).
- Some MIDI files (format 2) hold several separate songs. The first one with notes opens, shown as its name followed by the file's name. **Songs in this file** in the title-bar menu lists them; choose another to load it.
- Loading runs in the background with two progress bars. You can cancel at any time; no half-loaded song is left behind.
- A large file is inspected first and may show a memory warning. **Cancel** there prevents the risky load.
- A damaged file is repaired while it loads where that can be done, and the file information line says what was repaired (a repair can mean leaving out a damaged part of a track). A file that cannot be repaired is refused with a plain message saying what is wrong.

## Output
- **MIDI devices and synthesizers** - every one that Windows knows is in the list under its own name. The player reaches them through Windows' own MIDI system, called WinMM.
- **KDMAPI** - a faster, direct way into a synthesizer that supports it, such as OmniMIDI. The synthesizer at the other end is called the provider; you install it yourself.
- When more than one KDMAPI provider is found (for example OmniMIDI installed on the PC and another copy beside the player)HELP"
R"HELP(), ticking **KDMAPI** opens a small window where you choose one. The choice is remembered; the window comes back only when the providers found change.
- Any DLL file beside the player that has the KDMAPI functions is offered too, listed under its product name (for example a synth's own KDMAPI DLL copied there under another name). Other DLL files are left out.
- While more than one provider is found, a **Provider...** button sits beside the **KDMAPI** tick. Click it at any time to switch: the output opens again with the new provider at once, and a song that is playing goes on from the same place.
)HELP"
R"HELP(- **Built-in synth (Sonivox)** - the program plays the notes itself, through your computer's normal sound output, with no MIDI driver and nothing to install. The sound is plain General MIDI (the same synthesizer as the Android player). A **Synth...** button appears next to the output list while it is selected.
- **None** - makes no sound. For studying timing and the Analysis.

## Unplugging the output device
The output list updates by itself when a MIDI device is plugged in or unplugged, also while a song plays; the selection stays on the same device and the song is not interrupted by the list changing.
- If the selected output is unplugged while a song plays, no error box appears. The song carries on from where it was, silently. The list ends with an extra selected entry, the device's name followed by "(unplugged)", and the status line reads "Playing - <name> unplugged; no sound until it is plugged in again". The entry stays after Stop, and the saved output setting keeps the device's name.
- When the device is listed again, the player selects it by itself. While a song plays it carries on from the same place on that device. The device is first told to end all notes and is given the song's settings so far, so no note keeps sounding. While stopped, it is only selected, and the next Play uses it. Choosing any other output ends the waiting.
- If you press Play while the "(unplugged)" entry is selected, the song plays silently, and the sound comes back when the device is plugged in again; no other device is used in its place. A device that fails while it is still listed (a bad cable) shows an error instead.
- **Stop** and closing the window always work, also when the device no longer answers.

## Outputs that are slow to open
Some outputs, such as a synthesizer program that first loads its sounds, take a few seconds to open. The player opens them in the background, so its window stays usable meanwhile.
- An action that needs the output while it is still opening says "The MIDI output is still opening. Try again in a moment."
- After playback stops, the output gets a last reset before it is opened again or closed; closing the window waits for it. If the output has not finished that reset within 15 seconds, it is not opened again and a message says the synthesizer may have stopped answering.

## Direct WinMM driver access
On Windows 8 and later the normal WinMM path is slow: only a few tens of thousands of messages a second. Tick the **Direct WinMM** box, next to **KDMAPI**, to play a WinMM device by talking to the installed synthesizer driver directly, which is many times faster. It is off by default; once ticked, it stays ticked the next time the program starts.
- Hover over the box to read, in plain words, whether Direct mode is in use or why not. When it is in use, the tooltip names the driver and says whether it has been tested (OmniMIDI and CoolSoft VirtualMIDISynth have been tested; any other driver is allowed but not tested).
- The box is greyed out, with its tick kept, when Direct mode cannot be used: while **KDMAPI** is ticked, when the output is **None**, and for a device that cannot be driven this way, such as Microsoft GS Wavetable Synth or the MIDI Mapper. Such a device plays through normal WinMM, and the tooltip says so and why. The program checks this as soon as you choose the output, without opening the device; if a driver refuses only when playback starts, the box turns grey then, and choosing another output and then this one tries again. The path is never switched by itself in the middle of a song.
- If a synthesizer stops answering when it is stopped or closed, the player gives up waiting after a short time and says so instead of freezing. Notes that were sounding in that driver cannot be silenced by this program.
- If you hear anything wrong, untick the box.

## Built-in synth (Sonivox)
Choose **Built-in synth (Sonivox)** in the output list, then press **Synth...** to open its page. Most changes are heard at once; **Sound buffer**, **Fixed delay** and **Keep up under heavy load** restart the sound for a moment, and so do **Mono (faster)** and **16,000 Hz (faster, duller)**. All are remembered for the next time.
- A value shown in orange is extreme: it works, but it costs a lot or loses messages; the line about that box below says why.
- **Sounds** - which instruments the synth plays with: the built-in sounds, **Open soundfont...** for a sound bank of your own (DLS, SF2 or SFZ), or **Windows' own gm.dls**, which reads Microsoft's sound file from your Windows folder where it is (it is never copied; the button is greyed out when your PC has no such file). You can also drag a soundfont file into this window. The banks you open are listed under **Recent banks**. If a chosen bank cannot be loaded, the built-in sounds play for now and the page says so; your choice stays saved and the bank is tried again the next time the synth starts.
- **Volume** - how loud the synth is, from 0 to 200 % (100 % is the normal level).
- **Limiter** (a tick box) - turns very loud passages down smoothly instead of letting them distort.
- **Reverb** - the room sound added to the music; **Off** is one of the types.
- **Amount** - how strong the reverb is, from 0 to 100 %; it does nothing while Reverb is Off.
- **Stop all sound** - silences every note that is sounding right now; the music itself carries on.
- **Reset counters** - puts the PEAK, **Clipped blocks** (with the limiter on, **Limited blocks**) and CLIP readings back to zero.
- **Reset all settings...** - after a Yes or No question, puts every setting on this page back to its starting value, those under **ADVANCED** too; **Mono** and **16,000 Hz** follow the processor again. The sound bank and the recent banks are not settings of this kind and are kept. The sound output restarts for a moment while it is open.
- **Keep up under heavy load** - when the PC falls behind, fading notes are cut short instead of the sound stuttering. On by default. The synth cuts short, a few at a time, notes that are already fading out; it never cuts a held note, and it counts every one (**Cut short**).
- **Per-block time limit in Wait** (ADVANCED, a tick box, off by default; for testing) - used only with **When full** = **Wait** while **Keep each audio block on time** is off. On, each audio block stops handing messages to the synth when its time runs out; the rest waits for the next block, in order, and nothing is skipped. The sound may stay smoother, but the song falls behind instead.
- **Cheaper voice cutting when behind** (ADVANCED, a tick box, on by default) - when every voice is busy and the synth is falling behind (in dense passages), choosing the note to cut takes less work, so the sound stays much closer to real time in big bursts. With **Least audible** the quietest note is still cut, but at most a quarter of the voices in one block of sound; further new notes are left out (counted under **Not started**). With the other rules a released note is cut first, else the note held longest. Off, the rule chosen under **Voice cutting** is always used. It takes effect at once, also while playing.
- **Voice cutting** (ADVANCED) - which sounding note is cut when every voice is busy and a new note starts: **Least audible** (the default) cuts the quietest note, or leaves the new note out if that one would be no louder; **Sonivox original** is Sonivox's own rule, which often cuts notes a moment after they begin, and loud ones as well; **Oldest note** cuts the note that started longest ago; **Quietest** cuts the quietest note, but one that has only just begun last. It takes effect at once and changes nothing while voices are free.
- **Voice limit** is how many notes can sound at once, up to 65535 (1024 on Windows 95, 98 and ME). Values above 16384 are shown in orange: they are extreme and can slow the PC down a lot.
- **Automatic voice limit** (a tick box, off by default): when the PC falls behind, the voice limit is lowered for a while (the oldest notes end); it rises again up to your **Voice limit**. Stop, a jump and a new song start again from your limit. While it is lowered, the statistics show "(limit now ...)" beside the voices figure. While it is off and more voices sound than the PC can mix in time, messages wait and notes can be heard late, on a slow PC by a second or more; a lower **Voice limit**, or a **Lateness limit** with a Drop choice, keeps this short.
- **Voices per key** - what happens when a key is struck again while its earlier note still sounds. **No limit** (at first) lets the notes pile up, louder and using voices faster. **2** is Sonivox's own limit: from the third strike on, the oldest note of that key is cut. **1** lets every new strike cut the one before; a higher number lets more notes of one key ring together. **Custom...** takes any whole number from 1 to 65535. It works with the built-in sounds and with DLS sound banks, except for sounds that the DLS file itself lets overlap; with an SF2 or SFZ soundfont it does nothing, and the notes of one key always ring together.
- **Stop and jump** - **Cut at once** (at first) silences the notes immediately at a stop or a jump; **Let notes fade out** lets each note end with its own release. In some modes Pause and a cleared backlog follow the same choice.
- **Sound buffer** is the sound kept ready for the speaker: smaller answers sooner but needs a faster PC. Tick **Automatic** beside it and the player raises the value by itself, one step at a time up to 300 ms, when the sound keeps breaking up. It never lowers the value; you can always set it yourself.
- **Fixed delay** - how long every note waits so that notes keep their exact spacing; **One buffer** is the usual choice.
- **Catch up evenly when behind** (a tick box, off by default) - when the PC falls behind, notes keep their spacing and the song catches up 25 % faster, instead of piling up. The song sounds a little later until it is back on time (on a slow PC, a tenth of a second or more). Off, late notes are played together as soon as possible. It takes effect at once, also while playing.
- **Mono (faster)** (a tick box) - plays the built-in synth in mono: no stereo and no reverb, for about 40 to 50 % less processor time. Changing it restarts the synth (playing notes stop). Until you change it, it follows the processor: it is on only on a 386-class processor.
- **16,000 Hz (faster, duller)** (a tick box) - plays the built-in synth at 16,000 Hz instead of 22,050 Hz: duller treble, for about 25 % less processor time. Changing it restarts the synth (playing notes stop). Until you change it, it follows the processor: it is on only on a 386 or 486-class processor.
- **Event buffer** - the MIDI messages wait here for the synth. It is the first queue in front of the synth; the synth then has a second queue of its own, set by **Synthesizer queue size** below.
- **Event buffer size** (1 and up, usually 4096): size N holds N-1 waiting messages. Sizes 1 and 2 both hold one waiting message and follow the chosen "When full" rule like every other size: with Wait the music waits and nothing is lost. They are shown in orange and are extreme: almost every burst of notes is lost or makes the music wait.
- Under the box the player shows how much memory the size takes.
- From one eighth of the computer's memory the player warns you how much is left for Windows; above one quarter it refuses the size. The 32-bit programs refuse anything over 64 MB.
- A size of zero, or something that is not a number, cannot be applied.
- A new size counts after **Apply** (also while a song plays); **Reset** puts 4096 back.
- **When full, Drop newest events** keeps the tempo and skips the new messages that do not fit.
- **When full, Drop oldest events** (the default) throws away the longest-waiting message instead, so the freshest ones play.
- The two "events" choices are the fastest. Under heavy overload either one may leave a note sounding, because a message it throws away can be the one that ends a note.
- **When full, Drop newest notes** is like Drop newest events, but releases (note-offs, sustain off, all notes off) use a small reserve, so every note ends.
- **When full, Drop oldest notes** is like Drop oldest events, but a release it throws away is still played, so every note ends.
- The two "notes" choices make sure every note ends; keeping the releases costs a little more work, so they can be slightly slower under heavy overload.
- **When full, Wait so nothing is missed** holds the player instead, so the music slows down and nothing is skipped.
- **Wait limit** (**0.5 s**, **1 s**, **2 s** (the default), **5 s**, **10 s** or **Custom...** from 50 ms to 10 s; the **No limit** tick box beside it means no limit) is how long one wait lasts; Stop, Pause and closing always end it at once. It is used only by Wait and shows only while Wait is chosen.
- **Lateness limit** shows in the Wait limit's place while a Drop choice is chosen (**50 ms**, **100 ms**, **200 ms**, **500 ms**, **1 s** or **Custom...** from 10 ms to 10 s; the tick box beside it, unticked by default, means no lateness limit). Ticked, a MIDI message that is more than this late is dropped instead of played (and counted), so the sound catches up with the song. It counts at once.
)HELP"
R"HELP(- **Faster release fade** (a tick box, off by default) under **PERFORMANCE**: released notes fade out 4 times faster, so they give their voice back sooner. That saves processor time in dense passages and leaves more voices for new notes, but the tails of notes are shorter (most audible on piano, strings and pads). It works with the built-in sounds and with a loaded DLS bank, takes effect at once, also while playing, and **Stop and jump** with **Let notes fade out** fades 4 times faster too. A held sustain pedal is not affected until it is lifted. The page shows it in its own **PERFORMANCE** group after **EVENT BUFFER**.
- **Keep each audio block on time** (a tick box, on by default; used with every **When full** choice): it keeps the sound on time when there are more messages than the synth can mix in time. On, each piece of sound hands messages to the synth only while there is still time left to mix that piece; the first few always go, so the song never stops. With Wait the song slows down instead and nothing is skipped. With a Drop choice what does not fit waits for the next piece, and when more than the **Synthesizer queue size** is waiting the Drop choice drops the extra (counted under **Not played**). Off, everything that is due is handed over at once, even when the sound then comes late or breaks up.
- **Synthesizer queue size** - the most MIDI messages that may wait past their time to play inside the synth itself, behind the event buffer (usually 380,000). In the Drop choices of **When full**, a message that finds more than this size waiting is dropped by the chosen rule; in **Wait** nothing is dropped, the message waits in the event buffer. A new size counts after **Apply** and is put in force at once, also while a song plays; the messages already waiting are kept. The line under the box shows the size in use. **Reset** puts the usual size back.
- **Take events, immediately** (usual).
- **Take events, once per audio block**: the synth takes them once per piece of sound, a much stronger slowdown with a small buffer.
- **Take events, steadily, every** 0.5 to 50 ms: a precise timer takes at most size minus one messages in every step. The player shows the ceiling, for example "At most 4,095 events every 2 ms = about 2.0 million per second".
- **Timing**: **Even** (at first) spreads a slowed passage evenly; **Bursts** plays each take at once, at the moment it is taken.
- The statistics show the buffer's fill, the messages dropped because it was full, how long the player waited and the waits that hit the limit.
- The **LEVEL** bar shows how loud the sound is now and **PEAK** the highest level reached; above 0 dB the number is red. **Clipped blocks** counts the pieces of sound (blocks) that were too loud and got cut; **CLIP** keeps a red outline while any are counted.
- Click **CLIP** after a loud part: if blocks clipped, the volume goes down just enough. Right-click it when nothing clipped: the volume is set so the loudest part comes to just under full scale. After clipping, a right-click does what a click does.
- With the **Limiter** on, **CLIP** becomes **LIMIT**. **LEVEL** and **PEAK** then show the level before the limiter (above 0 dB, in red, is how much it turns the sound down), and **Limited blocks** counts the short pieces of sound it turned down. Click **LIMIT** after a loud part to turn the volume down just enough that the limiter need not work; right-click it as for **CLIP**.
- **The status line**, right above the figures, says in a few words how playback is going, worked out from the figures below it; while the song is paused or stopped it says **Stopped** (grey). The figure that explains it gets a coloured ring.
- **Stopped** (grey): the song is stopped or paused.
- **Playing normally** (green): nothing below needs attention.
- **Synth busy** (amber): with **When full, Wait so nothing is missed**, the event buffer is full, or the player waited for it 20 ms or more within the last second. **Event buffer** gets the ring.
- **Synth too slow** (red): making the sound takes longer than playing it - **Render time** at or above 100 %, or **Slow blocks** went up. Each figure that shows it gets a ring: **Render time**, **Slowest block** while it reads 100 % or more, **Slow blocks**, **Sound gaps** while gaps are being counted, and **Late messages** while it goes up.
- **Sound gaps** (red): the sound ran dry for a moment (the **Sound gaps** figure went up), or the sound output stopped because the playback device was removed or changed (the sound output line gets the ring).
)HELP"
R"HELP(- When several apply, the first in this order is shown: too slow, sound gaps, busy. A state stays for at least three quarters of a second, so the line does not flicker. What was counted while the page was closed or minimized is not shown as happening now.
- The statistics come in groups. A figure in red needs attention; nothing is hidden.
- **VOICES**: voices **Sounding** now, the **Most at once**, and **Notes stolen** (notes that took over a voice).
- **LOAD**: the **Render time**, how much of the time one piece of sound lasts the synth needs to make it (near 100 % the sound stutters), and the **Slowest block**; **Sound gaps** (the sound device ran dry), **Slow blocks** (blocks that took longer to make than they last) and **Late messages** (events played after their place); **Lateness** (how late the sound is now: the worst of about the last half second, **0 ms** when it is on time; with a **Lateness limit**, notes later than the limit are not played, but note endings always are, so it can still be above the limit), **Cut short** (fading notes that "Keep up under heavy load" ended early, never a held note), and synth **Errors**.
- **QUEUE**: **Not played** counts every message lost, with where it was lost; how full the synthesizer queue and the event buffer are; and how long the player waited.
- **NOT PLAYED**: notes that could not start, and instruments missing from the sound bank (**Not in bank**, **No variation**, **No sound**).
- **SOUND OUT**: the sample rate and the sound device, the sound buffer Windows really gave (**Buffer in use**; the size asked for is in the **Sound buffer** box), and the fixed delay in force.
- **Compact view** (the tick box next to **Show details**, ticked at first) shows the figures as a compact table; untick it to show them as boxes. The choice is remembered.
- **Show details** opens the rarely needed figures in a column to the right: the parts of **Not played** (under **NOT PLAYED**), the note-offs kept, **Released by Stop** (senders that Stop or Pause let go of while they waited; these are not lost messages and are not counted in Not played), what was received and handed to Sonivox, the average render time and its parts, clipped samples, the highest clip, limited blocks and the synthesizer queue. "(N to check)" on the button says how many of them are red.
- The figures move at the screen's rate while the player plays, and slow down together with the main window when the display rate steps down.
- The synth is Sonivox, under the Apache License 2.0; the licence text is under **About**, **Licences...**.

## Built-in synth (FM)
Choose **Built-in synth (FM)** in the output list to play with the FM synthesizer. It is a software copy of an FM (operator) sound chip, in the style of 1990s FM sound cards: the program plays the notes itself, through your computer's normal sound output, with no MIDI port and nothing to install.
- **Sounds** - the choice of sound set. The General MIDI sets come first: **Sonivox native FM sounds** (the starting choice), **Sonivox sounds as DX7 voices**, **DMXOPL** and **Apogee Sound System**. **From a file...** plays a bank of FM sounds that was made for the Sound Blaster's FM chip: a WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL file. What the file lacks is played by the default set, and the last file stays in the list. It also plays a file of **DX7** voices (SYX), one voice for each program number; such a file is not General MIDI, so it is listed below the divider. Below a divider are the **FM-1 factory DX7 voices**, which are not General MIDI: they have no drum channel, so channel 10 plays an ordinary voice. Picking a set also sets whether General MIDI is on.
- **Synth...** opens a window of its own for this synth: the settings are on its **Sound**, **Effects**, **Performance** and **Advanced** tabs, the live figures on its **Statistics** tab.
- **Automatic voice limit** (a tick box, off by default): when making the sound takes nearly all the time there is, new notes start in a simpler form (at most 2 operators), so that fewer notes have to end; notes already sounding do not change. While the computer cannot make the sound in time (for longer than a moment: a single interruption changes nothing), the synth fades out voices, and it lets the limit come back when the load falls, never above your **Maximum notes at once**. Every Stop, jump and new song starts again from your own limit. The statistics show a line with the cap, the voices allowed now and the voices it has faded out. Off, every note plays in full, up to **Maximum notes at once**.
- **Sound buffer** is the sound kept ready for the speaker: smaller answers sooner but needs a faster PC. Tick **Automatic** beside it and the player raises the value by itself, one step at a time up to 300 ms, when the sound keeps breaking up. It never lowers the value; you can always set it yourself.
- The level meter is on the **Sound** tab of the synth window. **LEVEL** and its bar show how loud the sound is now, **PEAK** the highest level reached. Above 0 dB, in red, is how much too loud the sound is before the limiter turns it down. The light **LIMIT** comes on when that happens, and **Limited blocks** counts the short pieces of sound turned down. With the limiter off they read **CLIP** and **Clipped blocks**, for sound that was cut. If the light comes on often, lower **FM gain** on the **Advanced** tab. **Reset counters** starts the highest level and the counts again; so does jumping to another place in the song.
- **Limiter (prevents clipping)** (on by default) turns loud passages down smoothly, to just under full level, instead of cutting them, which distorts them; quieter sound is not changed. **FM gain** sets how loud the sound goes into the limiter: higher makes quiet passages louder, and loud ones are turned down more often. **Volume** comes after both.
- The FM synthesizer is under the GNU General Public License, version 3. Its sound sets keep their own licences (Apache License 2.0, MIT, GPL); all of them are under **About**, **Licences...**.

## Track routing
Use it when your output plays fewer instruments at once than the song has parts. A part is one track on one MIDI channel (a track that uses several channels gives several parts). Track routing shares the parts out over the channels your output can use.
1. Load a file and stop playback.
2. Choose **Track routing** in the title-bar menu, or press the **Track routing...** button at the right end of the top row of the Channels window. Both are hidden while routing cannot be changed (no file loaded, a file loading, or playback running).
3. Answer **How many channels can your output use?**: set **Channels for instruments** with the arrows or by typing, and leave **Keep channel 10 for drums** ticked unless your output has no drum channel. **More choices** opens the 16 boxes of **Channels it may use**; channels the current plan uses are bold and marked with a dot.
4. Answer **When parts don't fit, what may change?**: **Keep every sound exact** (parts share a channel only where nothing sounds different), **Allow similar instruments** (a part may play with a similar instrument's sound), or **Fit at any cost** (balances the whole song; small parts may be left out).
5. Read the coloured result under the questions: green means everything fits and nothing sounds different, yellow that some parts play with a similar instrument, orange that some notes are left out, and red that it doesn't fit. A red result offers buttons that fix it, such as **Allow similar instruments** or **Show the parts**.
6. If you wish, check the **Parts of the song** list and change where a part **Plays on**: click that cell (or select the row and press **F2** or **Space**) and pick **Automatic** or a channel. Parts you set show **Set by you**.
7. When the plan changes sounds or leaves notes out, a tick box above **Apply** says exactly what you accept. Tick it, then press **Apply**.

The plan is worked out in the background, so the window stays usable. Meanwhile the result shows **Working out the plan...** with the seconds so far, and **Apply** waits for the new plan.

### Things to know
- The buttons above the list show **All**, **Changed**, **Left out** or **Problems** parts, with their counts. Point at a part's **Instrument**, **Notes** or **What happens** to see the program and bank, the MIDI events, or the warning for that part.
- **Full plan details**, folded under the list, shows the complete plan as text, with the technical terms.
- **Fit at any cost** may leave a minor part out (**Left out**) when sharing a channel would damage the music more. This is not an error: the plan works, but some notes are not played.
- A part keeps its instrument even when the song stores that setting in another track. Each output channel changes its instrument when the parts that share it need that.
- Playback, Analysis, Channels and Statistics all use the routed song.
- Routing lasts only for the session; the MIDI file is never changed. **Turn routing off** goes back to the song's own channels while playback is stopped; it is greyed when no routing is active.
- The window starts with the choices of the routing in use.
- Trying out a plan makes no second copy of the song in memory, so it works with very large songs too.

## Lists of common values
Many number boxes (the tempo, the queue and processing settings in the main window, and the voice limit, reverb amount, queue and buffer sizes and steps on the synth page) offer a list of usual values.
- **Double-click** the box, or press **F4** or **Alt+Down** while the cursor is in it, to open the list. In the list, the starting value is marked "(default)"; a value in use that is not in the list is marked "(current)"; an extreme value is marked "(extreme)". Only values the box accepts are listed.
- Pick a value, and it is put into the box just as if you had typed it. **Custom...** at the end starts typing your own value.
)HELP";

const char kHelpRateModel[] = R"HELP(# Rate model
The Rate model decides how the player imitates a slower output or limits what is sent. Pick one; the settings below it change with the choice.

## None
Every message is sent as soon as it is due, with no delay. This is the choice at start-up.

## Slowdown models: the work is kept
**Processing time per event**, **MIDI serial bitrate** and **Events per second** imitate a slower output.
- Events that come too fast wait in a queue.
- A processing time of 0, or 0 events per second, means no slowdown.
- A new rate chosen while a song plays counts from the next event.

## Note-interval gates: fewer note messages
- **Per-note interval gate** lets each pitch start or end one note in each interval.
- **Delayed NoteOff** lets each pitch sound for a shortest time, then rest for a moment before it may sound again. One note that arrives during the rest is kept and played after it, so a repeated melody note is not lost.
- Notes that do not fit are dropped completely, with their start and their end. The ends of notes already sent are always kept.

## Note start rate gate: limit note starts
Counts only the starts of notes, not the other MIDI messages.
- In any rolling second it never lets through more than the maximum you set.
- A small fixed tolerance keeps ordinary chords and passages below the limit intact. Quiet time cannot be saved up as extra allowance. At the maximum setting normal chords are unchanged.
- When several notes compete, the player prefers the outer notes of chords and gives every part a fair share.
- A note that does not fit is dropped completely. The ends of notes that were played, and the messages that set instruments, volume and the like, are always sent.

## Output rate gate: limit all messages sent
**Maximum output rate** keeps the number of ordinary messages sent in any rolling second at or below the maximum, with the same small tolerance. Unlike the Events per second slowdown, it does not make anything wait: notes that do not fit are dropped and never played later.
- Each note that is let through also takes the room for its end. Pedal, volume and instrument messages count too.
- What is sent to silence the output (at Stop, for example) may go over the limit and is counted separately. A message that had to be sent although there was no room is reported as **required messages sent over target**.
- When there is too little room, whole notes are dropped, the less important ones first.
- Analysis shows the ideal result for an output that never blocks. Live playback uses the real time each output call takes, so a driver that blocks can change later decisions.

## Reading the graph
The Analysis graph shows events per second averaged over the chosen interval, which is not the exact rolling-second count. A short interval can briefly read above **Maximum output rate** because of the tolerance, even though every rolling second stays within the target. The number of dropped notes can appear one second later.

## Scale note interval by note traffic
After a batch of notes, waits longer when the batch held more notes, so a big chord is followed by a proportionally longer pause.

Off by default. It can be prepared under any Rate model, and only the two note-interval gates use it. Switching it while a song is playing restarts playback at the same place.
- Example: if a batch sends 3 note messages, the next batch waits 3 intervals.
- A chord can still be one burst followed by proportional waiting, so this is not an events-per-second ceiling.

## Delays inside and outside the player
- A note that does not fit into its interval is not moved to a later one. There are two exceptions: the one note that Delayed NoteOff keeps, and note ends that Interval polyphony has to move.
- With an interval of 0 the gates add no delay.
- When the PC or the MIDI output is held up, that delay is not part of the Rate model: the events that are due are kept and may be sent close together afterwards. Analysis shows the planned timing, without such delays.

Switching to or from None or a gate safely silences the output and restarts playback at the same position.
)HELP";

const char kHelpQueueAndOverflow[] = R"HELP(# Queue and overflow
When the output is slower than the music, events wait in a queue. These settings say how long that queue may grow and what is dropped when it is full.

## Queue limit
**Queue length limit** sets how many events may wait.
- You can change the number during normal limited playback.
- A higher number counts at once.
- A lower number drops nothing that is already waiting; it counts for new events.
- Ticking or unticking **Queue length limit** while a song is playing restarts playback at the same place.

## Limit queue by waiting time
Limits the queue by how long an event has waited, instead of by how many events are waiting.

In the title-bar menu (**Playback** group), **Limit queue by waiting time** replaces the event count by a time: the queue may not hold an event that has already waited longer than the number you give, in microseconds (millionths of a second). Example: 100000 means 0.1 second. Switching it while a song is playing restarts playback at the same place.

Overflow then offers three choices:
- **Clear buffer and jump to realtime** (the first, and the default for this mode)
- **Drop oldest complete note** (a soft limit)
- **Drop oldest events**

## Overflow choices (with a queue length limit)
The list is: **Drop incoming complete notes**, **Drop oldest complete note**, **Drop newest events** (the default), **Drop oldest events**, **Clear buffer and jump to realtime**, **Drop background notes**.
- **Drop newest events** and **Drop oldest events** remove single waiting events. A single event can be a Note Off, so with **Apply queue limit without slowdown** one of these can leave a note sounding. The complete-note choices avoid this.
- The complete-note choices keep a note start and its matching release together.
- **Clear buffer and jump to realtime** discards what is waiting and continues with the music as it is now.
- **Drop background notes** drops the notes that are heard least, and keeps bass, melody and a fair share of every track.
- The ends of notes already sent and other needed messages are always kept, so the queue can go a little over its limit.

## Apply queue limit without slowdown
Makes the queue limit a strict rule: events that are too many are dropped instead of waiting.

The others are sent on time, so nothing is slowed down. With it on, only the overflow choices **Drop incoming complete notes** and **Drop newest events** can work; another choice is refused with a message. Switching it while a song is playing restarts playback at the same place.
- While it is on, changing the **Queue length limit** number during playback also restarts playback at the same place.
- **Drop incoming complete notes** and **Drop newest events** can be swapped during playback; they apply at once. Any other overflow choice is refused while a song plays or is paused, with the message that Play gives, and the choice stays.
- The same happens the other way round: while an overflow choice that drops older events is chosen, a change that would need this option to work with it (**Apply queue limit without slowdown**, ticking **Queue length limit**, or another rate model) is refused, and playback goes on.

## Interval polyphony
With **Per-note interval gate** or **Delayed NoteOff** selected, the same controls become a separate **Interval polyphony** limit. It is off by default and allows 1 to 128 note messages in one interval. It is not the synthesizer's own limit on sounding voices.
- The ends of sounding notes come before new notes.
- If note ends alone fill an interval, those left over move to the next one.
- No interval goes over the number; new notes that do not fit are dropped, not played later.
- Changing the number while a song is playing restarts playback at the same place.

## The queue bar
**Queue now / maximum** shows how many events are waiting.
- **Green**, **amber** and **red** show how full the queue is.
- **Purple** means that note ends and other needed messages have gone over the limit.
)HELP";

const char kHelpPlayback[] = R"HELP(# Playback

## The basics
- **Play** starts the loaded song; the same button pauses and resumes.
- **Stop** silences the output and clears the notes that are still waiting.
- Use the **timeline** or the **five-second buttons** to seek.
- The state (**Stopped**, **Paused**, **Playing** or **Completed**) is shown at the right end of the Playback heading.

## Tempo scale
The **Tempo** line at the top of the Playback frame makes the song play faster or slower, from **10 %** to **400 %**. **100 %** plays the song exactly as written and is where the player starts every time; the choice is never saved.
- At **200 %** the song plays twice as fast, so its notes arrive twice as often. The rate settings, the queue limits and the statistics are not changed: they apply to the faster (or slower) song as it is, so a busy song may need a higher rate or may drop more.
- Drag the number sideways, or click it and type a value, as with the other number boxes.
- You can change it while the song plays. Playback carries on from the same spot, with nothing skipped or played twice; notes already waiting keep their times, and the notes after them follow the new speed.
- While you drag the number during playback, the speed follows it up to twenty times a second; as soon as you stop, the number in the box is the speed you hear.
- After a **Seek** the song carries on from the target at the number in the box, with or without **Preserve playback queue on Pause and Seek**.
- The readout next to the box shows the tempo the file has at the current position and the tempo you get, for example **120 BPM -> 180 BPM (150 %)**.
- The Analysis shows the scaled song, so its time axis is shorter at a higher setting. When you change the tempo, it calculates again. Seeking and the position bar still use the song's own time.

## Chase MIDI state on Play/Seek
Before playing from a later point, puts back the instruments and controls the song had set by then.

On by default (title-bar menu, **Playback** group). When playback starts or seeks to a point after the beginning, it first restores the instrument, controller, pitch-bend and pressure settings the song had set before that point. It does not replay earlier notes. It can be switched while a song is playing; the change counts from the next Play or Seek.

This option does not decide everything. A device that has not heard the song so far always gets the song's instrument and controller settings first, whatever the option says:
- when you change the output while a song is playing, paused, or waiting at a later position;
- when an output reports that it is ready (for example a synthesizer app that has just finished loading its sounds).

When a new song starts on a device that stayed open from the last one, the channels the last song used first go back to the standard settings, so its instruments do not carry over.

## Preserve playback queue on Pause and Seek
Keeps the waiting notes on Pause and Seek instead of clearing them straight away.

Off by default. Pause and Seek normally silence the output and clear the waiting notes. With this option the waiting notes are kept instead:
- **Pause** stops the song where it is; the waiting notes stay for when you go on.
- **Seek** first plays what is waiting, silences all notes, then sets instruments, volumes and pedals as they are at the new place and goes on from there.
- This can take a long time and does not guarantee instant silence.
- While **Queue length limit** is unticked and the Rate model is **None** or one of the slowdown models (the song waits and nothing is dropped), Pause keeps the waiting notes even with this option off, so nothing is missed. With **Queue length limit** ticked, Pause clears them as described above.
- It can be switched while a song is playing; the change counts from the next Pause or Seek.

## Output-paced timeline
Slows the song down while the output is busy, so later events keep their spacing.

Off by default. The song waits while the output is busy taking a message, or while the slowdown of the **Rate model** holds one back. Later events keep their spacing instead of catching up in a burst. The Analysis takes the Rate model into account, but it cannot know how long a real output will make the song wait. Switching it while a song is playing restarts playback at the same place.
- **Output-paced timeline allowance** (0 to 1,000 ms; 125 ms at first; 0 is shown as **None**; remembered): how late a message may become while the output is busy before the song waits. Only lateness beyond the allowance delays the song, and that delay is never won back.
- With the 125 ms it starts with, the song runs on through short bursts, with notes up to 125 ms late, and waits only when the output falls further behind. A smaller allowance keeps notes closer to their time but makes the song wait more often. With **None** the song waits for every group of messages, which can slow busy passages even when the output keeps up. When the output takes messages quickly, this is worked out once for each group of messages sent together, not for every message.
- Ticking **Output-paced timeline** in the title-bar menu opens a small window with the same tick and the allowance box: drag the box to change the value, click it to type any value, or double-click it (or press F4) for the common values 0 (None), 5, 10, 20, 50, 100 and 125 ms. Unticking it there turns the option off; the window stays open until you close it.

## Timer mode
Chooses how exactly the player times each note, against how much processor time that costs. Open it with **Timer mode...** in the **Playback** submenu of the title-bar menu: a small window with a **Timer mode** list and, below it, what the chosen mode costs and gains. A choice applies at once, also while a song plays, and is remembered.

How it works: the player lets Windows' timer wake it shortly before each note, then watches the clock for the exact last part of the wait. The timer often wakes a little late; starting that last part earlier makes the note more exact but keeps a processor core busy for longer.
- **Steady**: starts the last part earlier only in busy passages, and spends at most a tenth of one processor core on it. Half of the notes are no more than about 0.06 to 0.2 ms late; little extra processor time.
- **Light on processor** (the standard choice): starts the last part earlier everywhere, but never for longer than a quarter of the time between notes. About as exact as Steady, and on dense songs it uses about a fifth of Steady's processor time.
- **Most precise (heavy on processor)**: starts the last part earlier everywhere, with no limit. Half of the notes are no more than about 0.002 ms late, but it can keep a processor core busy: up to about 27 seconds of processor time for a dense 33-second song.
- **Original**: the player's earlier timer, a fixed 0.2 ms last part everywhere. For comparison, or if another mode gives trouble.
- All four send equally fast when a song asks for more than the output can take. The figures were measured on one PC with the notes sent to no device; yours will differ.
- On a PC where the player may use only one processor, and while a synth that times the notes itself is in use (SVMS through **KDMAPI**), every mode waits the **Original** way.

## MIDI In
Play live from a connected MIDI instrument or interface. It is off every time the program starts; the inputs you tick are remembered by name.
- Open the title-bar menu, choose **Playback**, then **MIDI In**, tick one or more input devices, then choose **Use MIDI In**.
- MIDI In can be on with no input device chosen: it then says it is waiting for an input device, and starts listening as soon as you tick one. Unplugging the last chosen device leaves it on, waiting.
- **Live notes skip the song's queue** (a tick box in the MIDI In window; on at first, remembered): keys you play sound at once, without the song's fixed delay. On, with another output than the built-in synth, the notes join that output's one queue.
- With the tick off, while a song plays, the keys you play are treated like notes of the song: they wait in the same queue, in exact order with the song, with the same Rate model slowdown and the same rule for a full queue. They follow the Channels window (channels switched off and forced values) and are counted in Statistics. Track routing cannot apply to them, because played keys belong to no track.
- While no song plays, and while it is paused, keys sound on their own at once, still follow the Channels window and are counted in Statistics.
- With **Preserve playback queue on Pause and Seek** on, keys join the kept queue too (behind a Seek that is still waiting in it). From a Pause until Resume they sound on their own at once, and the release of a key already in the queue follows it there.
- Changing the tick during a song takes effect in the song's queue at the next Play, Seek or Pause; for keys that sound on their own, the Channels window and Statistics follow it at once.
- Keys still waiting in the song's queue at a Pause, Seek or Stop sound on their own at once, in order, when the settings let the song wait and drop nothing. With settings that drop events, they are dropped like the song's own waiting events.
- What you play goes to the output you chose, through the same processing settings as a song (rate model, queue limits, overflow), with or without a song playing. While MIDI In is on, the output stays open even when stopped.
- Live notes that sound on their own have a queue of their own with the same settings as the song, so when both play at once each keeps to the limits on its own. Two kinds of messages that instruments send all the time (clock and active sensing) are left out; everything else, including System Exclusive, is passed on.
- **Live in** shows how many messages arrived, were played and were dropped. With the box ticked, live notes are counted only here; the song's figures do not change. Unticked, keys that join the song's queue (while a song plays) are counted here as received only and are played or dropped in the song's own Statistics; keys that sound on their own (no song playing, or paused) are counted here and also in the song's Statistics (played and dropped, from its last reset).
- If a device is chosen as both the input and the output, you are asked whether you are sure, because it could play endlessly if it sends back what it receives. You can answer Yes or No; it is never refused.
- Turning MIDI In off ends the notes it started. Track routing does not change live notes that sound on their own; the Channels window applies to them while **Live notes skip the song's queue** is off.

## Direct WinMM driver access
A box next to **KDMAPI**, described under **File and output**. It is off the first time; once ticked, it stays ticked.
)HELP";

const char kHelpAnalysis[] = R"HELP(# Analysis
Analysis examines the song without sending anything to an output.

## What it shows
- With **None** or a slowdown model: how much the song asks of the output, how full the queue gets, what is dropped, and when the output will finish.
- With a note gate or the output rate gate: which messages the gate would let through, at their planned times. The output rate gate is an ideal prediction for an output that never blocks.
- With **Output-paced timeline** on, the song waits while the simulated output is busy. How long a real output will make it wait cannot be predicted.
- The graph of the song itself can appear before the prediction for the queue, which takes longer.
- It does not predict the delay of a synthesizer, or channels you switch off while the song plays. The overflow choices have the same names as the main window.

## Using the graph
- Point at the graph to read the numbers at that time; click to pin the time, double-click to go there. Drag the bar between the report and the graph to give either more room.
- Zoom the graph with **Zoom in** and **Zoom out** (no scroll wheel needed), with the mouse wheel, or by pinching on a touchpad or touch screen (or Ctrl + wheel); the buttons zoom around the middle of the graph, the wheel and pinching around the pointer or your fingers. **Reset zoom** shows the whole song again.
- **Seek to pin** moves the player to the time you pinned.
- The window's title-bar menu can show whole event counts per range instead of events per second. The graph is redrawn without recalculating.
- **Custom...** in the **Resolution** list lets you type a range length of your own.
- On a touch screen: drag one finger sideways on the graph to move along the song (the song follows the finger), pinch with two fingers to zoom, tap to pin a time, tap twice to seek there.

## Reading the numbers
- The inspection box is a small table with a **Cursor** or **Pinned** time and the figures for the stretch of the song under it. Times are shown as minutes and seconds with milliseconds, for example 2:19.645 (1:02:19.645 after an hour).
- **Range** is the stretch of the song that one column of the graph covers, from its start to its end (for example 2:19.645 to 2:19.700, with a dash between); a range whose two ends are the same shows that one time. Its length is the chosen **Resolution**.
- **Events/sec** and **MIDI bytes/sec** are the rates in that range. When the graph shows event counts instead of rates, **Events in range** is the whole number of events in it. With a gate the table shows **Source events/sec** and **Gate output/sec** (or **Source events in range** and **Gate output in range**).
- **Most simultaneous events** is the largest number of events that share one time stamp. The report counts the events that sit in such groups of 2, 10, 50 and 100 or more; the magenta diamonds on the graph mark groups of 50 or more.
- **Queue usage** is how many events are waiting in the modeled queue at its fullest during the range (for example 8 of 40); with a waiting-time limit the table shows **Queue wait**, the longest wait, and the limit below it. **Dropped** is how many events the modeled queue would have dropped in the range. These three come from the simulation, not from a measurement; **Predicted buffer clear in this range** appears when the modeled queue is emptied there. The report's **Peak queue usage**, **Dropped** and **Most simultaneous events** rows use the same names.

## Include values set in Channels
Off by default. Shows how the song would look with the values that are forced in the Channels window at the moment you switch it on. They are applied after Track routing, and the messages they add are counted apart from the song's own. It affects only the Analysis window and never sends MIDI.
)HELP";

const char kHelpStatistics[] = R"HELP(# Statistics
The live numbers under the timeline.

## What each number means
- **Timeline / output** - the song's current position, and the position of the last message sent to the output.
- **Queue now / maximum** - work waiting to be sent, including while an output call is blocked, and the most the queue may hold.
- **Maximum rate** - the most the chosen model can take, in events per second (bits per second with a MIDI bitrate). With no slowdown it is the highest rate seen since the numbers were reset, not a limit of your computer.
- **Output rate** - the recent rate of sending.
- **Events sent / dropped** - the messages sent, and the messages not played. Events left out because you muted their channel or set the value yourself are in neither figure. Dropped is the events dropped by the queue plus the events rejected by a gate, added together. With the output **None**, sent means handled: nothing leaves the program.
- **Effective speed** - the progress of the song compared with real time. Right-click it to choose how long a stretch of the song the figure averages over (Instantaneous, 100 ms, 250 ms, 500 ms, 1.5 s or a Custom time); the choice is remembered.
- While **Built-in synth (Sonivox)** is the output, four more rows show **Render time** (how much of real time the synth needs), **Voices** (the notes playing against the voice limit), **Queue fill** (how full the event buffer and the synth's queue are) and **Lateness** (how late the sound is now, with the worst so far).
- While **Built-in synth (FM)** is the output, the four rows are **Render time**, **Voices**, **Queued** (messages still waiting for the synth) and **Late messages**.
- **Maximum lag** and **Current lag** - how late a message was sent compared with its original MIDI time: the worst so far, and the latest. This does not measure the latency of your sound device.

## Good to know
- With the **Output rate gate**, messages that must be sent (such as the ends of notes) may go over its limit. They are reported on their own and are not counted as dropped.
- **Reset statistics** clears the counters without changing playback.
)HELP";

const char kHelpChannels[] = R"HELP(# Channels
Open **Channels** from Analysis to look at the 16 MIDI channels.

## Reading the values
- Normal values - those the player has seen sent.
- **Blue bold** values - the ones you set here yourself, or changed with **Adjust channels**; they replace the song's own.
- **Gray italic** values - what the song or an earlier output had set before; it may not be what you hear now.
- Program numbers stay visible. Melodic channels show General MIDI instrument names.
- Channel 10 uses the displayed Bank and Program to name recognized GM2, GS and XG drum kits; an unknown combination is shown as a numbered drum kit. Names can differ on particular devices.

## With the mouse
- **Click** a value to type it or drag it.
- On a touch screen, touch a value and drag sideways: the value follows your finger the way it follows the mouse (about one step for every eight pixels, or sixteen for a Program number; Pitch bend changes by 16 for every pixel; it stops when your finger stops). Touch it and let go without moving to type.
- **Right-click** a forced value to hand it back to Auto.
- **Right-click** a gray value to have the song's own value sent once, in order with the other messages.
- **Click the Ch cell** to mute or unmute a channel. Muting ends the channel's sounding notes and does not send its later ones.

## Adjust channels
The **Adjust channels** button in the top row opens a small window that changes the song's notes and values on the channels you choose. It stays open while you work in the other windows, and every change is heard at once.
- **Middle-click** a value in the grid to open the window on that channel and value, or to move the open window there.
- **Channels** - click the numbers to choose one or several channels; **All** takes every channel. A change goes to all chosen channels.
- **Transpose** moves the notes by semitones; 12 is one octave up.
- **Value** picks what the four boxes below it change: Velocity, Volume, Expression, Pan, Pitch bend or Aftertouch.
- **Scale** makes the value larger or smaller, **Shift** adds or takes away a fixed amount, **Minimum** and **Maximum** keep it between two limits.
- An empty box means that the chosen channels have different numbers there.
- Double-click a box for its list; the entry marked "(default)" undoes that box. **Right-click** a changed volume, pan and so on in the grid to give it back to the song.
- A forced value wins over these changes. The song's file is never changed.
- The player forgets these changes, forced values and muted channels when you open a song, apply or remove Track routing, or close the player.

## Presets
The **Presets** button in the top row applies a saved set of forced values in one step.
- Two presets are built in: **Release all forces** and **Mute all channels except 1**.
- **Save current as...** stores the forced values and channel on/off states as they are now under a name you type. While several channels are selected, only those channels are saved. Presets are saved only when you choose this.
- **Manage...** renames, deletes, imports and exports saved presets.
- The last two menu choices decide what happens to forced values the preset does not mention: release them first (the default) or leave them and add the preset on top.

## Selecting several channels
- **Ctrl+click** a channel number (the Ch column) to add that channel to the selection or take it out again. **Shift+click** a channel number to select every channel from the one you selected last to the one you clicked.
- **Click the Ch heading** to select all channels; click it again to clear the selection. **Escape** also clears it. A selected channel's number is shown in the system's selection colours.
- While channels are selected, a change to a value, or handing a value back to Auto, applies to all of them. **Save current as...** then becomes **Save selected channels as...**.

## Song values
- **Show song values**, a tick box in the top row, shows a second line, "song" and a value, under each forced value: what the song itself has set at the playing position (a dash when that is not known). Only a cell with a forced value, or one changed by **Adjust channels** (its line also says what the change is), gets this line, and only its row becomes taller.
- A circle before "song" means the forced value is still waiting to be sent; a cross means the output refused it (hold the pointer over it for the details).
- It is ticked every time you open the window; the choice is not remembered.

## With the keyboard
- **Arrow keys** move between cells. **Home** and **End** go to the first and last column; **Ctrl+Home** and **Ctrl+End** to the first and last cell; **Page Up** and **Page Down** move a page.
- **Enter** or **F2** types a value into the current cell (on the Ch cell they mute or unmute the channel).
- **Space** mutes or unmutes the channel of the current row.
- **Delete** does what right-click does.
- **Escape** cancels an edit.
- The dotted focus mark appears after the first key press in the grid.
)HELP";

// ---- Linux wording (DD-126). The Windows topics above are used as they are; the Linux text is made from them by
// ---- swapping the few parts that talk about Windows. "@MENU@" is the menu button's label (the three-bar sign).
const char kHelpOverviewLinux[] = R"HELP(# Overview
MIDIBottleneck Player plays MIDI files and shows what happens when a very dense file meets an output that can take only so many messages per second, or a queue that can hold only so much.

## Quick start
1. Open a MIDI file with **Open MIDI...**, or drag it onto the main window.
2. Choose a **MIDI output**. **Built-in synth (Sonivox)** and **Built-in synth (FM)** make sound by themselves; **None** makes no sound and is the choice for studying timing and the Analysis. The other entries are MIDI ports of the Linux sound system (ALSA).
3. Press **Play**. Press it again to pause.
4. Leave the **Rate model** on **None** (no artificial delay) until you want to try a slowdown or a gate.
5. Press **F1** on any control to open the Help topic for it.

## Help topics
- **Overview** - this page.
- **File and output** - opening files, outputs, Track routing.
- **Rate model** - slowdowns and gates.
- **Queue and overflow** - queue limits and what is dropped.
- **Playback** - Play, Pause, Stop, seeking and related options.
- **Analysis** - the prediction graph.
- **Statistics** - the live numbers.
- **Channels** - the 16-channel window.

## The menu
Click the **@MENU@** button next to the file name. It holds **About**, **Help**, **Songs in this zip** or **Songs in this file** (only while a zip holding several MIDI files, or a MIDI file holding several songs, is loaded, see **File and output**) and **Track routing**, then two groups, each a submenu:
- **Window**: **Always on top**, **Show Processing model**, **Show Statistics** and **Application scale**.
- **Playback**: **MIDI In** (play live from a connected MIDI instrument, see **Playback**), **Chase MIDI state on Play/Seek**, **Preserve playback queue on Pause and Seek**, **Output-paced timeline** (its **Output-paced timeline allowance...** is the entry below it), **Apply queue limit without slowdown**, **Limit queue by waiting time** (the menu shows its unit, microseconds) and **Scale note interval by note traffic**. All of them can be switched while a song is playing: Chase and Preserve take effect at the next Play, Pause or Seek; the other four restart playback at the same place.
- On a PC with one processor core only, **Playback** also holds **Let other programs run while playback is behind**. Your choice is remembered.

## Window size and look
- **Application scale** makes the program's windows larger or smaller, from 50% to 200%, on top of the font size your desktop already uses.
- **Show Processing model** and **Show Statistics** hide or show those two parts of the window.
- **Always on top** asks your window manager to keep the window above the others. Some window managers ignore the request.
- The window frame, its buttons and its menu belong to your desktop.

## Good to know
- The program **remembers** the choices in the menu, the **Output**, and the **MIDI In** inputs you ticked (MIDI In itself starts off), and starts with them next time. A remembered output that is no longer there is replaced by the usual one. It does not remember the window position or size, the loaded file, or the values in the main window (except how long **Effective speed** averages over), Analysis, Channels (except the presets you save) and Track routing.
- They are kept in a small text file, **settings.ini**, in the **midibottleneck** folder of your configuration folder (usually ~/.config, or $XDG_CONFIG_HOME). To keep them next to the program instead (for example on a USB stick), put an empty file named **MIDIBottleneck Player.ini** in the folder that holds the program file **midibn-gtk**, or, in the downloaded package, in its main folder next to **start-player.sh**. Delete the file to go back to the standard settings. Some of them change how a song is played, not only how the program looks: the **MIDI output** and the playback and queue options in the menu.
- Live numbers, timeline and graphs are redrawn in step with your screen, and only while there is something to show. Nothing is redrawn while the player is idle.
- The full user guide is in the public repository.
)HELP";

const char kHelpOutputLinux[] = R"HELP(## Output
- **None** - makes no sound. For studying timing and the Analysis.
- The entries that are not **None** or a built-in synth are MIDI ports of the ALSA sequencer: a hardware MIDI device, or a software synthesizer such as FluidSynth or TiMidity++, or **Midi Through**, which only passes the messages on to other programs. Start the synthesizer first, then choose its port.
- If the list shows only **None** and the built-in synths, no usable MIDI port was found. If the program cannot open the sequencer, it says so and suggests joining the **audio** group.
- **Built-in synth (Sonivox)** - the program plays the notes itself, through your computer's normal sound output (ALSA), with no MIDI port, no synthesizer program to start and nothing to install. The sound is plain General MIDI (the same synthesizer as the Android player). A **Synth...** button appears next to the output list while it is selected.
- Messages are sent to the port at once, the moment they are due. Long System Exclusive messages are sent in pieces.

## Outputs that are slow to open
Some outputs, such as a synthesizer program that first loads its sounds, take a few seconds to open. The player opens them in the background, so its window stays usable meanwhile.
- An action that needs the output while it is still opening says "The MIDI output is still opening. Try again in a moment."
- After playback stops, the output gets a last reset before it is opened again or closed; closing the window waits for it. If the output has not finished that reset within 15 seconds, it is not opened again and a message says the synthesizer may have stopped answering.

## Built-in synth (Sonivox)
Choose **Built-in synth (Sonivox)** in the output list, then press **Synth...** to open its page. Most changes are heard at once; **Sound buffer**, **Fixed delay** and **Keep up under heavy load** restart the sound for a moment, and so do **Mono (faster)** and **16,000 Hz (faster, duller)**. All are remembered for the next time, in the file **synth.ini** next to **settings.ini** (in portable use: **MIDIBottleneck Player synth.ini** next to the program).
- A value shown in orange is extreme: it works, but it costs a lot or loses messages; the line about that box below says why.
- **Sounds** - which instruments the synth plays with: the built-in sounds, or **Open soundfont...** for a sound bank of your own (DLS, SF2 or SFZ; the file is read where it is and never copied). You can also drag a soundfont file into this window. The banks you open are listed under **Recent banks**. If a chosen bank cannot be loaded, the built-in sounds play for now and the page says so; your choice stays saved and the bank is tried again the next time the synth starts.
- **Volume** - how loud the synth is, from 0 to 200 % (100 % is the normal level).
- **Limiter** (a tick box) - turns very loud passages down smoothly instead of letting them distort.
- **Reverb** - the room sound added to the music; **Off** is one of the types.
- **Amount** - how strong the reverb is, from 0 to 100 %; it does nothing while Reverb is Off.
- **Stop all sound** - silences every note that is sounding right now; the music itself carries on.
- **Reset counters** - puts the PEAK, **CLIPPED BLOCKS** (with the limiter on, **LIMITED BLOCKS**), CLIP and **Slowest block** readings back to zero.
- **Keep up under heavy load** - when the computer falls behind, fading notes are cut short instead of the sound stuttering. It is on by default. In detail: the synth cuts short, a few at a time, the notes that are already fading out; it never cuts a held note, and it counts every one.
- **Per-block time limit in Wait** (ADVANCED, a tick box, off by default; for testing) - used only with **When full** = **Wait** while **Keep each audio block on time** is off. On, each audio block stops handing messages to the synth when its time runs out; the rest waits for the next block, in order, and nothing is skipped. The sound may stay smoother, but the song falls behind instead.
- **Cheaper voice cutting when behind** (ADVANCED, a tick box, on by default) - when every voice is busy and the synth is falling behind (in dense passages), choosing the note to cut takes less work, so the sound stays much closer to real time in big bursts. With **Least audible** the quietest note is still cut, but at most a quarter of the voices in one block of sound; further new notes are left out (counted under **Not started**). With the other rules a released note is cut first, else the note held longest. Off, the rule chosen under **Voice cutting** is always used. It takes effect at once, also while playing.
- **Voice cutting** (ADVANCED) - which sounding note is cut when every voice is busy and a new note starts: **Least audible** (the default) cuts the quietest note, or leaves the new note out if that one would be no louder; **Sonivox original** is Sonivox's own rule, which often cuts notes a moment after they begin, and loud ones as well; **Oldest note** cuts the note that started longest ago; **Quietest** cuts the quietest note, but one that has only just begun last. It takes effect at once and changes nothing while voices are free.
- **Voice limit** is how many notes can sound at once, up to 65535. Values above 16384 are shown in orange: they are extreme and can slow the computer down a lot.
- **Automatic voice limit** (a tick box, off by default): when the computer falls behind, the voice limit is lowered for a while (the oldest notes end); it rises again up to your **Voice limit**. Stop, a jump and a new song start again from your limit. While it is lowered, the statistics show "(limit now ...)" beside the voices figure. While it is off and more voices sound than the computer can mix in time, messages wait and notes can be heard late, on a slow computer by a second or more; a lower **Voice limit**, or a **Lateness limit** with a Drop choice, keeps this short.
- **Voices per key** - what happens when a key is struck again while its earlier note still sounds. **No limit** (at first) lets the notes pile up, louder and using voices faster. **2** is Sonivox's own limit: from the third strike on, the oldest note of that key is cut. **1** lets every new strike cut the one before; a higher number lets more notes of one key ring together. **Custom...** takes any whole number from 1 to 65535. It works with the built-in sounds and with DLS sound banks, except for sounds that the DLS file itself lets overlap; with an SF2 or SFZ soundfont it does nothing, and the notes of one key always ring together.
- **Stop and jump** - **Cut at once** (at first) silences the notes immediately at a stop or a jump; **Let notes fade out** lets each note end with its own release. In some modes Pause and a cleared backlog follow the same choice.
- **Sound buffer** is the sound kept ready in the sound output: smaller answers sooner but needs a faster computer. Tick **Automatic** beside it and the player raises the value by itself, one step at a time up to 300 ms, when the sound keeps breaking up. It never lowers the value; you can always set it yourself.
- **Fixed delay** - how long every note waits so that notes keep their exact spacing; **One buffer** is the usual choice.
- **Catch up evenly when behind** (a tick box, off by default) - when the computer falls behind, notes keep their spacing and the song catches up 25 % faster, instead of piling up. The song sounds a little later until it is back on time (on a slow computer, a tenth of a second or more). Off, late notes are played together as soon as possible. It takes effect at once, also while playing.
- **Mono (faster)** (a tick box) - plays the built-in synth in mono: no stereo and no reverb, for about 40 to 50 % less processor time. Changing it restarts the synth (playing notes stop). Until you change it, it follows the processor: it is on only on a 386-class processor.
- **16,000 Hz (faster, duller)** (a tick box) - plays the built-in synth at 16,000 Hz instead of 22,050 Hz: duller treble, for about 25 % less processor time. Changing it restarts the synth (playing notes stop). Until you change it, it follows the processor: it is on only on a 386 or 486-class processor.
- **Event buffer** - the MIDI messages wait here for the synth. It is the first queue in front of the synth; the synth then has a second queue of its own, set by **Synthesizer queue size** below.
- **Event buffer size** (1 and up, usually 4096): size N holds N-1 waiting messages. Sizes 1 and 2 both hold one waiting message and follow the chosen "When full" rule like every other size: with Wait the music waits and nothing is lost. They are shown in orange and are extreme: almost every burst of notes is lost or makes the music wait.
- Under the box the player shows how much memory the size takes.
- From one eighth of the computer's memory the player warns you how much is left for the system; above one quarter it refuses the size.
- A size of zero, or something that is not a number, cannot be applied.
- A new size counts after **Apply** (also while a song plays); **Reset** puts 4096 back.
- **When full, Drop newest events** keeps the tempo and skips the new messages that do not fit.
- **When full, Drop oldest events** (the default) throws away the longest-waiting message instead, so the freshest ones play.
- The two "events" choices are the fastest. Under heavy overload either one may leave a note sounding, because a message it throws away can be the one that ends a note.
- **When full, Drop newest notes** is like Drop newest events, but releases (note-offs, sustain off, all notes off) use a small reserve, so every note ends.
- **When full, Drop oldest notes** is like Drop oldest events, but a release it throws away is still played, so every note ends.
- The two "notes" choices make sure every note ends; keeping the releases costs a little more work, so they can be slightly slower under heavy overload.
- **When full, Wait so nothing is missed** holds the player instead, so the music slows down and nothing is skipped.
- **Wait limit** (**0.5 s**, **1 s**, **2 s** (the default), **5 s**, **10 s** or **Custom...** from 50 ms to 10 s; the **No limit** tick box beside it means no limit) is how long one wait lasts; Stop, Pause and closing always end it at once. It is used only by Wait and shows only while Wait is chosen.
- **Lateness limit** shows in the Wait limit's place while a Drop choice is chosen (**50 ms**, **100 ms**, **200 ms**, **500 ms**, **1 s** or **Custom...** from 10 ms to 10 s; the tick box beside it, unticked by default, means no lateness limit). Ticked, a MIDI message that is more than this late is dropped instead of played (and counted), so the sound catches up with the song. It counts at once.
- **Faster release fade** (a tick box, off by default) under **PERFORMANCE**: released notes fade out 4 times faster, so they give their voice back sooner. That saves processor time in dense passages and leaves more voices for new notes, but the tails of notes are shorter (most audible on piano, strings and pads). It works with the built-in sounds and with a loaded DLS bank, takes effect at once, also while playing, and **Stop and jump** with **Let notes fade out** fades 4 times faster too. A held sustain pedal is not affected until it is lifted. The page shows it in its own **PERFORMANCE** group after **EVENT BUFFER**.
- **Keep each audio block on time** (a tick box, on by default; used with every **When full** choice): it keeps the sound on time when there are more messages than the synth can mix in time. On, each piece of sound hands messages to the synth only while there is still time left to mix that piece; the first few always go, so the song never stops. With Wait the song slows down instead and nothing is skipped. With a Drop choice what does not fit waits for the next piece, and when more than the **Synthesizer queue size** is waiting the Drop choice drops the extra (counted under **Not played**). Off, everything that is due is handed over at once, even when the sound then comes late or breaks up.
- **Synthesizer queue size** - the most MIDI messages that may wait past their time to play inside the synth itself, behind the event buffer (usually 380,000). In the Drop choices of **When full**, a message that finds more than this size waiting is dropped by the chosen rule; in **Wait** nothing is dropped, the message waits in the event buffer. A new size counts after **Apply** and is put in force at once, also while a song plays; the messages already waiting are kept. The line under the box shows the size in use. **Reset** puts the usual size back.
- **Take events, immediately** (usual).
- **Take events, once per audio block**: the synth takes them once per piece of sound, a much stronger slowdown with a small buffer.
- **Take events, steadily, every** 0.5 to 50 ms: a precise timer takes at most size minus one messages in every step. The player shows the ceiling, for example "At most 4,095 events every 2 ms = about 2.0 million per second".
- **Timing**: **Even** (at first) spreads a slowed passage evenly; **Bursts** plays each take at once, at the moment it is taken.
- The statistics show the buffer's fill, the messages dropped because it was full, how long the player waited and the waits that hit the limit.
- The **LEVEL** bar shows how loud the sound is now; **PEAK** is the highest level reached; **CLIPPED BLOCKS** counts the pieces of sound (blocks) that were too loud and got cut. Above 0 dB the number is red. **CLIP** keeps a red outline while clipped blocks are counted.
- Click **CLIP** after a loud part: if blocks clipped, the volume goes down just enough. Right-click it when nothing clipped: the volume is set so the loudest part comes to just under full scale. After clipping, a right-click does what a click does.
- With the **Limiter** on, **CLIP** becomes **LIMIT** and the count becomes **LIMITED BLOCKS**, the short pieces of sound it turned down. **LEVEL** and **PEAK** then show the level before the limiter (above 0 dB, in red, is how much it turns the sound down). Click **LIMIT** after a loud part to turn the volume down just enough that the limiter need not work; right-click it as for **CLIP**.
)HELP"
R"HELP(- The figure at the top of the statistics is the **render time as a share of the buffer**: how much of the time one piece of sound lasts the synth needs to make it. Near 100 % the sound stutters. **Not played**, **Late messages**, **Sound gaps** and **Clipped blocks** should stay at 0; anything else is counted here and never hidden.
- The other figures come in groups. A figure in red needs attention.
- **VOICES**: voices **Sounding** now, the **Most at once**, and **Notes stolen** (notes that ended early because a new note needed their voice).
- **SOUND OUT**: the samples per second and the sound device in use, the **Buffer in use** (how much sound is prepared ahead) and the fixed delay in force.
- **QUEUE**: how full the synth's own queue is.
- **LOAD**: the **Render time** and the **Slowest block**; **Slow blocks** (pieces of sound that took longer to make than to play), **Sound gaps** (the sound ran dry for a moment) and **Late messages** (played after their exact time); **Lateness** (how late the sound is now: the worst of about the last half second, **0 ms** when it is on time; with a **Lateness limit**, notes later than the limit are not played, but note endings always are, so it can still be above the limit), **Cut short** (fading notes that **Keep up under heavy load** ended early, never a held note), and **Errors**.
- **EVENT BUFFER**: the messages that wait now, the size and the highest number so far; **Player waited** is how often and how long the song was held because the buffer was full.
- **NOT PLAYED**: every message lost, with where it was lost; notes that could not start (**Not started**), and instruments missing from the sound bank (**Not in bank**, **No variation**, **No sound**).
- **Compact view** (a tick box, ticked at first) shows the figures as a compact table; untick it to show them as boxes. The choice is remembered.
- **Show details** adds the rarely needed figures, as grey lines inside their groups; **Hide details** closes them again.
- **Reset all settings...** - after a Yes or No question, puts every setting on this page back to its starting value, those under **ADVANCED** too; **Mono** and **16,000 Hz** follow the processor again. The sound bank and the recent banks are kept.
- If the sound output cannot be opened (for example no sound card, or another program has it exclusively), the player says so in plain words and nothing plays. The ALSA device **default** is used; to use another, start the player with the environment variable **MIDIBN_ALSA_PCM** set to its name (for example plughw:1,0).
- The synth is Sonivox, under the Apache License 2.0; the licence text is under **About**, **Licences...**.

## Built-in synth (FM)
Choose **Built-in synth (FM)** in the output list to play with the FM synthesizer. It is a software copy of an FM (operator) sound chip, in the style of 1990s FM sound cards: the program plays the notes itself, through your computer's normal sound output (ALSA), with no MIDI port and nothing to install.
- **Sounds** - the choice of sound set. The General MIDI sets come first: **Sonivox native FM sounds** (the starting choice), **Sonivox sounds as DX7 voices**, **DMXOPL** and **Apogee Sound System**. **From a file...** plays a bank of FM sounds that was made for the Sound Blaster's FM chip: a WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL file. What the file lacks is played by the default set, and the last file stays in the list. It also plays a file of **DX7** voices (SYX), one voice for each program number; such a file is not General MIDI, so it is listed below the divider. Below a divider are the **FM-1 factory DX7 voices**, which are not General MIDI: they have no drum channel, so channel 10 plays an ordinary voice. Picking a set also sets whether General MIDI is on.
- **Synth...** opens a window of its own for this synth: the settings are on its **Sound**, **Effects**, **Performance** and **Advanced** tabs, the live figures on its **Statistics** tab.
- **Automatic voice limit** (a tick box, off by default): when making the sound takes nearly all the time there is, new notes start in a simpler form (at most 2 operators), so that fewer notes have to end; notes already sounding do not change. While the computer cannot make the sound in time (for longer than a moment: a single interruption changes nothing), the synth fades out voices, and it lets the limit come back when the load falls, never above your **Maximum notes at once**. Every Stop, jump and new song starts again from your own limit. The statistics show a line with the cap, the voices allowed now and the voices it has faded out. Off, every note plays in full, up to **Maximum notes at once**.
- **Sound buffer** is the sound kept ready in the sound output: smaller answers sooner but needs a faster computer. Tick **Automatic** beside it and the player raises the value by itself, one step at a time up to 300 ms, when the sound keeps breaking up. It never lowers the value; you can always set it yourself.
- The level meter is on the **Sound** tab of the synth window. **LEVEL** and its bar show how loud the sound is now, **PEAK** the highest level reached. Above 0 dB, in red, is how much too loud the sound is before the limiter turns it down. The light **LIMIT** comes on when that happens, and **LIMITED BLOCKS** counts the short pieces of sound turned down. With the limiter off they read **CLIP** and **CLIPPED BLOCKS**, for sound that was cut. If the light comes on often, lower **FM gain** on the **Advanced** tab. **Reset counters** starts the highest level and the counts again; so does a new song or jumping to another place in the song.
- **Limiter (prevents clipping)** (on by default) turns loud passages down smoothly, to just under full level, instead of cutting them, which distorts them; quieter sound is not changed. **FM gain** sets how loud the sound goes into the limiter: higher makes quiet passages louder, and loud ones are turned down more often. **Volume** comes after both.
- The FM synthesizer is under the GNU General Public License, version 3. Its sound sets keep their own licences (Apache License 2.0, MIT, GPL); all of them are under **About**, **Licences...**.

)HELP";

// ---- Android wording. The phone app has a file picker instead of drag and drop, USB MIDI devices instead of ALSA ports
// ---- or Windows drivers, the built-in Sonivox synthesizer and its Synth settings, no window frame, and the menu of the
// ---- top bar (three bars) instead of a title-bar menu.
const char kHelpOverviewAndroid[] = R"HELP(# Overview
MIDIBottleneck Player plays MIDI files and shows what happens when a very dense file meets an output that can take only so many messages per second, or a queue that can hold only so much.

## Quick start
1. Press **Open MIDI...** and pick a MIDI file in the player's own file picker (see **File and output**).
2. Choose an **Output**. **None** makes no sound; it is the safe choice for studying timing and the Analysis. **Sonivox (Built-in)** and **Built-in synth (FM)** play through the phone's speaker or headphones; the other entries are USB MIDI devices or Bluetooth MIDI devices that are connected.
3. Press **Play**. Press it again to pause.
4. Leave the **Rate model** on **None** (no artificial delay) until you want to try a slowdown or a gate.
5. Plugged in a device after the program started? It appears in the output list by itself.

## Help topics
- **Overview** - this page.
- **File and output** - opening files, outputs, Track routing.
- **Rate model** - slowdowns and gates.
- **Queue and overflow** - queue limits and what is dropped.
- **Playback** - Play, Pause, Stop, seeking and related options.
- **Analysis** - the prediction graph.
- **Statistics** - the live numbers.
- **Channels** - the 16-channel view.

## The tabs and the Pages and options button
Three tabs at the top of the main screen split the numbers and settings:
- **Setup** - **Open MIDI...** and the **Output**; then, under the heading **Processing model**, the **Rate model**, the **Queue length limit** and **Overflow**; below them a small **Playback statistics** box with the four most important figures (**Output rate**, **Player queue**, **Current lag**, **Events dropped**; a tap opens the **Live** tab with all of them). While MIDI In is on, a **Live in** line sits under the output list.
- **Live** - the statistics tiles, the queue pressure bar, **Reset statistics** and **Analysis**.
- For **Sonivox (Built-in)** only, below them: a short level line (**Level**, **Peak** and **Clipped blocks**) with the level bar and the **CLIP** light (**LIMIT** with the limiter on) and a volume slider. For both built-in synths, a **Synth statistics** box (render time, voices, queue fill and lateness, or late messages with the other synths; the same box is on Setup). It opens **The synth tab**, where the full meter and all the figures are.
- When the output is a synth app that reports its own figures, the Live tab also shows them in the same kind of tiles (what is waiting in the synth, delay, late notes, load, voices, and what was not played).
- If nothing arrives from that synth for 2 seconds, the Live tab says so instead of showing old numbers.
- While that synth says it is busy, the player holds its sending for up to 2 seconds.
- **Synth** - one tab for the synth, with its settings and its live statistics together. Its title is greyed **SYNTH** when no synth is the output, **SONIVOX** for **Sonivox (Built-in)**, **FM** for **Built-in synth (FM)**)HELP"
R"HELP( (see **The synth tab**). With the FM synth, tapping the tab opens the **FM synth** page instead.
The playback bar (position bar, the **TEMPO** button, **Play**, **Stop** and the five-second buttons) stays at the bottom on every tab, and also on the Analysis, Channels and Track routing pages. It is the same player everywhere. The **TEMPO** button shows the current percentage and opens the tempo panel (10 to 400 %).

The grid button at the top left opens the **Pages and options** sheet. It holds:
- **Open MIDI...** (the first row): the same as the **Open MIDI...** button on the Setup tab. It closes the sheet and opens the file picker (while a file is loading it reads **Cancel loading**).
- **Songs in this zip** or **Songs in this file**, with their number (only while a zip holding several MIDI files, or a MIDI file holding several songs, is loaded; see **File and output**).
- The pages: **Analysis** - the prediction graph (available once a file is loaded; see **Analysis**); **Channels** - the 16 MIDI channels, where values can be forced (available once a file is loaded; see **Channels**); **Track routing** - available with a file loaded and playback stopped (see **File and output**); **Help** - this help; **About** - the licences.
- **Playback options**, as tick boxes: **Apply queue limit without slowdown**, **Limit queue by waiting time (us)**, **Chase MIDI state on Play/Seek**, **Preserve playback queue on Pause and Seek**, **Output-paced timeline**, **Scale note interval by note traffic** (all can be switched while a song is playing: Chase and Preserve count from the next Play, Pause or Seek, and the other four restart playback at the same place); **Pause when headphones are pulled out** (on at first: a song on a built-in synth)HELP"
R"HELP( pauses when wired or Bluetooth headphones are disconnected, instead of going on through the speaker; **Play** goes on; a song sent to a MIDI device or to another app is not paused); the row **Output-paced timeline allowance** under that switch (a small dialog with a number box and the common values; remembered); then two rows that open a small dialog: **MIDI In** (see **Playback**) and the Android-only **USB sending**.

## Screen and look
- The text size and display size are the ones set in your phone's settings. There is no window frame to change and no application scale.
- Turn the phone sideways if you want more room: the three tabs move into the top bar, each tab shows its groups side by side (the synth tab in two columns, pair by pair), and the player keeps playing.
- The playback bar stays at the bottom of every page (see above); sideways it takes one line.

## Playing with the screen off
- While a song plays or is paused, the program shows a notification and keeps playing when the screen turns off or you switch to another app. Its **Stop** button stops the song.
- If you refuse the notification, the music still plays; only the notification is hidden. Android may stop a program with no notification sooner.
- When nothing plays, the program holds nothing.

## Good to know
- The program **remembers** the MIDI output, the playback options in the Pages and options sheet (**USB sending** too), the **MIDI In** inputs you ticked (MIDI In itself starts off), the synth settings and the sound bank, and the file picker's lists of recent files, the last folder and the bookmarked folders (you can switch that off and clear it in the picker), and starts with them next time. It does not remember the MIDI file or the tab you were on, and never opens a file by itself. Some of them change how a song is played or sounds, not only how the program looks: the MIDI output, the playback options, the synth settings and the sound bank.
- On the Analysis, Track routing, Help and About pages, tap a group's heading to fold it away; tap it again to open it.
- Number boxes: tap to type, or drag sideways on the box to change the value (the further you drag, the faster it goes). **Done**, closing the on-screen keypad or a tap outside the box applies the value.
- Live numbers are redrawn in step with your screen while a song plays or loads, less often when the phone is busy, otherwise only when something changes.
- The built-in synthesizer is Sonivox, Android's own, under the Apache License 2.0; the licence text is in the app.
- The full user guide is in the public repository.
)HELP";

const char kHelpOpenAndOutputAndroid[] = R"HELP(## Opening a file
- Press **Open MIDI...** to open the player's own file picker.
- **Recent** lists the files you opened lately (newest first; press and hold a file to show its folder, bookmark the folder or remove it from the list).
- **Latest** opens the folder you used last.
- **Faves** lists the folders you bookmarked with the star beside a folder's name.
- **Browse** shows the phone's internal storage, the SD card and USB storage, with the free space of each.
- Only folders and MIDI files (**.mid**, **.midi**, **.kar**, **.rmi**, **.smf**, **.zip**) are shown.
- From a **.zip** that holds several MIDI files, the largest is opened. **Songs in this zip** in the Pages and options sheet lists them all with their sizes; tap another to load it (like opening a file, it stops the song that is playing).
- Some MIDI files (format 2) hold several separate songs. The first one with notes opens, shown as its name followed by the file's name. **Songs in this file** in the same sheet lists them; tap another to load it.
- The magnifier searches for a text in the file names of the current folder and every folder below it, with a **Stop** button.
- The first time, the picker asks you to switch on **All files access** for this program in Android's settings (Android 10 and older: a normal permission box). It only reads: it never changes or deletes a file, copies nothing, and reads a file only when you open it. The program has no internet permission. The menu at the top right of the picker holds **Remember recent files** (on by default; nothing is ever reopened by itself), **Clear recent list** and the access settings.
- **Open any other way...** (in the picker's menu and at the end of **Browse**) shows Android's own chooser: the phone's file picker or another installed file app such as File Manager+, which needs no permission. You can also open a MIDI file from another app with **Open with** or **Share**.
- Loading runs in the background with two progress bars. You can cancel at any time; no half-loaded song is left behind.
- A large file is inspected first and may show a memory warning. **Cancel** there prevents the risky load.
- A damaged file is repaired while it loads where that can be done, and the file information line says what was repaired (a repair can mean leaving out a damaged part of a track). A file that cannot be repaired is refused with a plain message saying what is wrong.

## Output
- **None** - makes no sound. For studying timing and the Analysis.
- **Sonivox (Built-in)** - the phone plays the notes itself, through its speaker or headphones, with Android's own plain general-purpose sound. The sound comes a little after each note is sent: about 0.04 seconds with the Normal **Sound buffer** and the **Mode** "Lowest delay, no FX", more with the larger buffers, and longer again (on some phones about a tenth of a second) with the **Mode** "Low delay w/ effects", which is the starting choice. It is Sonivox, under the Apache License 2.0; the licence text is in the app.
- Every entry that is not **None** or a synth is a USB MIDI device or a Bluetooth MIDI device that is connected to the phone (directly or through an adapter); a hardware synthesizer or sound module sounds better than the built-in synth.
- Devices come and go. The list updates by itself; the song and all options stay as they are. If the device you were using is unplugged, it stays in the list in red until it comes back (see **Unplugging the device** below).
- Messages are sent to the device at once, the moment they are due. Long System Exclusive messages are sent in pieces.
- **Entries ending in (direct USB)** - the player talks to the USB device itself and sends one message at a time, waiting until the device has taken it. A slow device (a cheap USB cable, a small synthesizer) therefore slows the player down, and the statistics show the real speed and lag; nothing is hidden. Other players on a computer behave the same way.
- **When Android asks for permission** - plugging in a USB device shows nothing; the device just appears in the output list (and, while the player is stopped, becomes the output). Android's "Allow the app to access the USB device?" box appears only when you actually use a **(direct USB)** entry: when you pick it in the list or press **Play** with it selected. If you say no, nothing is opened; press **Play** to be asked again. While the player is stopped and you leave the app, it lets the device go so other apps can use it, and **Play** takes it back.
- **Unplugging the device** - if the output device is unplugged, it shows in red and the song carries on silently until you plug it back in. Details: the Output list and the header show the device's name in red, followed by "(unplugged)"; nothing is played to it (the output works as None), there is no error box, and the song goes on from the same place. The red entry stays after Stop and at the end of the song, until the device comes back or you choose another output; choosing another output ends the wait. When the same device is plugged in again, the player chooses it again by itself, in any state. With a **(direct USB)** device, Android's permission box is shown once each time it is plugged in; if you say no, it is not shown again until the next time it is plugged in, and you can try again by choosing the device in the Output list.
- **Bluetooth MIDI devices** (for example a sound module with Bluetooth) - choose **Connect a Bluetooth MIDI device...**, the last entry of the Output list. On Android 8 and newer, Android's own device picker opens and lists the Bluetooth devices near the phone, which can include devices that are not MIDI devices; choose yours. The player asks for no permission for this: Android does the search and does not give the player your location. The search needs Bluetooth switched on, and on some phones also Location. On Android 6 and 7 (the Android 6+ build) a list of the devices paired in Android's Bluetooth settings opens instead; pair the device there first. The device then appears as an ordinary entry ending in **(Bluetooth)** and becomes the output; nothing is asked when the app starts.
- **Next time** the Output list has a **Connect <name> (Bluetooth)** entry for each device connected before, which connects it again without the picker. **Disconnect**, beside the Output list while a Bluetooth device the player connected is the output, ends the Bluetooth connection and makes the output None. Choosing another output keeps the connection while the app runs, so going back is quick. A device that another Bluetooth MIDI app has connected appears in the list by itself.
- **When a Bluetooth device is switched off or out of range** while it is the output, it shows in red as "(disconnected)" (a USB device shows "(unplugged)"), and the player tries to connect it again every few seconds for 3 minutes; when it is back it becomes the output again by itself. After 3 minutes, choose its **Connect** entry to try again.
- **Bluetooth is slower than USB.** It carries far fewer messages per second, and Android keeps a buffer of its own between the player and the device, so in a dense song Stop and Pause may be heard a little late. Nothing is lost: the player waits for Bluetooth as it does for any other device. The MIDI In dialog has the same **Connect a Bluetooth MIDI device...** button, for playing in from a Bluetooth instrument.
- **The output when the app starts** - the player never picks an output you did not choose. It puts back the output you chose last time only if that same entry is in the list; if it is not (for example its USB device is unplugged), the output is None and the status line says "<name> is not connected; the output is None". With nothing remembered the output is the built-in synthesizer, or None.
- **MIDI In and a USB cable used both ways** - the MIDI In list has a **(direct USB)** entry for every USB MIDI device, next to Android's own entries.
- The player reads such an input itself, over the same connection as the **(direct USB)** output, so one cable can send and receive at once (for example a digital piano plugged in with a USB MIDI cable).
- Use the **(direct USB)** entry for a cable whose Android entry does not answer.
- Android's own entry of the same device is a different route, and one USB device is used through one route at a time.
- So if you tick Android's entry of a device that is also the **(direct USB)** output, turning MIDI In on lets that output go first (the output becomes None and the status line says so).
- The first time you use a **(direct USB)** input Android asks for permission; choose Allow and turn MIDI In on again.
- If Android's MIDI service does not answer when an input or output is opened, the message says "The MIDI input did not answer." or "The MIDI output did not answer." and the app stays usable.
- **Other device entries (through Android's MIDI service)** - Android's MIDI service takes everything at once, so the player cannot see how fast the device really is, and what the device cannot take is lost without the player knowing. For USB devices choose the (direct USB) entry.
- Playback option **USB sending** (the last row of the playback options; it shows the present choice, for example "USB sending: Honest", and opens a small dialog) - how the direct USB entries hand messages to a USB MIDI device.
- Every change applies at once, also to a device that is already open and while a song plays (so you can hear the difference while you adjust), and it is remembered; the dialog has one button, **Close**.
- While a direct USB device is the output, the **Live** tab shows **Messages per transfer** (the real average of the last seconds and since the device was opened), so you can see that batching really happens.
- **Honest** (default): one message per transfer; the phone waits until the device has taken it. The statistics show the device's real speed and lag, and nothing is hidden.
- **Adaptive**: the player measures how fast the device really is, then tries 2, 4, 8, 16 ... messages per transfer (up to what the device says it takes in one transfer, at most 128).
- It keeps a size only while the device really gets at least 10 % faster, then tries the sizes in between; its speed is capped a little above what the last kept size measured, so it cannot run far ahead of the device.
- A device that takes messages only as fast as an ordinary MIDI cable carries them gets no faster this way, so it stays at one message per transfer.
- It needs a moment of dense playback to measure; if the device gets slower it starts again.
- Adaptive cannot tell a device that silently drops messages (a cheap cable) from a fast one: for such a device use the tick **This device loses notes when several messages share a transfer** (below).
- **Classic**: the original way of direct USB sending.
- Every transfer takes everything that is waiting, up to one whole packet of the device (8 messages for a 32-byte packet, 16 for 64 bytes, up to 128 for a high-speed device), and never waits for more; one transfer at a time.
- It is usually much faster than **Honest** and keeps up with dense music, but it can hide how slow the device really is, so the statistics may look better than the device is.
- It is here to compare with **Large batches** and to use until **Large batches** is improved.
- **Messages per transfer** works as for the others, and the dialog also shows how many messages the device takes in one transfer.
- **Large batches**: your own numbers: messages per transfer (the device's packet size limits it: 8 for a 32-byte packet, 16 for 64 bytes, up to 128 for a high-speed device), how long to wait to fill a transfer (0 to 10 ms), and transfers in flight (1 to 8; more than one needs Android 8 or later).
- With Large batches the statistics look faster and show hardly any lag, but a device that cannot keep up may lose notes without any sign, so the numbers can make it look faster than it is. It exists for comparison.
- **Wait to fill a transfer** matters only in sparse music (in a dense passage the messages are already waiting, so it changes nothing; in sparse music it only adds delay).
- **Transfers in flight** matters only when the phone, not the device, is the slow part; when the device itself is the limit, more transfers just wait in line.
- **Messages per transfer** at the bottom: **now** is the average over the last second or two (it follows a setting you just changed), **overall** is the average since the device was opened. Every block of the window has a **?** button with a short help.
- **This device loses notes when several messages share a transfer** (a tick at the top, available while a direct USB device is open): some cheap MIDI cables accept a transfer with several messages but play only the first. Tick it for that device. A ticked device keeps its own choice (it starts at **Honest**, one message per transfer); every other device keeps the normal choice. The player remembers the tick by the device's USB numbers and name, and has no list of devices: only you mark one. The row in the Pages and options sheet then shows "(marked device)".
- Two more switches in the MIDI In dialog: **Show Android's own entries too** (off: a USB device that has a direct USB entry shows only that entry in the MIDI In list) and **Smaller sound queue while playing live** (on at first; a shorter wait for the keys you play, at the price of possible crackle. With **Low latency while playing live**, MIDI In on and the built-in synth on AAudio, the sound queue is 16 ms instead of 32 ms).

)HELP"
// split in two: MSVC limits one string literal to about 16 KB (C2026); adjacent literals join up to 64 KB
R"HELP(## The synth tab
The third tab of the main screen belongs to the synth.
- Its name follows the output: **SYNTH** (greyed) when no synth is chosen, **SONIVOX** for **Sonivox (Built-in)**, **FM** for **Built-in synth (FM)**)HELP"
R"HELP(.
- For Sonivox, settings and live figures share the tab, in this order: **Voices**, **Sound**, **Queue**, **Load**, **Event buffer**, **Performance**, **Not played**, then **Show details**. The FM synth has a page of its own (see **Built-in synth (FM)**).
- Changes are heard at once while playing and are remembered for the next time.
- A value shown in orange is extreme: it works, but it costs a lot or loses messages; the line about that box below says why.
- The figures start afresh with **Reset statistics** on the Live tab, with a new playback and with a jump in the song, like the Live figures.
- In landscape the groups stand in two columns, pair by pair.
- **The status line** at the top says in a few words how playback is going, worked out from the figures below; while the song is paused or stopped it says **Stopped** (grey). The box that explains it gets a coloured outline.
- **Stopped** (grey): the song is stopped or paused.
- **Playing normally** (green): nothing below needs attention.
)HELP"
R"HELP(- **Synth busy** (amber): )HELP"
R"HELP(with **Wait so nothing is missed** the built-in synth's event buffer is full (**Waiting**).
- **Synth too slow** (red): making the sound takes longer than playing it - the **Render time** at or above 100 %, or a new slow block. **Late messages** is outlined too.
- **Sound gaps** (red): the sound ran dry for a moment (the **Sound gaps** count went up), or Android stopped the sound output.
- When several apply, the first in this order is shown: too slow, sound gaps, busy)HELP"
R"HELP(. A state stays for at least three quarters of a second, so the line does not flicker.
- **Boxes.** A box with a coloured fill, the colour of the bottom buttons, can be changed: tap it to type a number (**Done**, closing the typing panel or a tap elsewhere applies it; a value outside the allowed range is brought to the nearest end) or to open a short list, and drag sideways on a number to scrub it.
- While you type, a **?** button shows what the setting does and an arrow button puts back its starting value; a list has **Help** and **Reset** in its pop-up.
- In a list, the starting choice has **(default)** after its name in the pop-up; the box itself shows just the name.
- A box with a quiet grey fill only shows a figure: tap it and its **?** button appears, which explains the figure.
- A figure that means something went wrong is shown in red with a frame; a zero is shown quietly.
- **Open soundfont...** and **Built-in sounds** (Sonivox) - the first opens a pop-up with the recently loaded sound banks (tap one to load it again) and an **Open file...** button, which opens the player's file picker for DLS sound banks and SF2 soundfonts (it remembers its own last folder; **Open any other way...** there opens Android's picker). Instruments the bank does not have keep the built-in sounds. **Built-in sounds** goes back to the built-in ones. The line under the buttons says which sounds are in use.
- **The level meter** - above the bar, on the left, **LEVEL** is the loudness right now in decibels (0 dB is the loudest the synth can output; the number turns red above it).
- On the right, **PEAK** is the highest level reached since the meter was last cleared and **Clipped blocks** counts the audio blocks that were cut flat at full scale.
- The bar turns from green to amber to red as the level rises.
- **CLIP** is bright on a screen update in which clipping happened, then a lighter red for about a second, and keeps a red outline for as long as the count is above 0.
- **Tap CLIP** to lower the volume so the loudest cut level just fits and clear the count.
- **Hold CLIP** for a second to raise a too-quiet volume so the loudest level heard just reaches 0 dB.
- **Limiter** (a tick box) - on at first. It is the last stage of the synth (after the reverb and the volume): a loud passage is turned down smoothly (within a fraction of a millisecond, and back up over about half a second) instead of being cut flat. While it is on, the meter shows the limiter: the light reads **LIMIT**, **LEVEL** and **PEAK** show how much it turns down as a positive number of decibels while it works (the normal level otherwise), and the count is **Limited blocks**. When off, the sound is exactly as without this setting.
- **Voices** - **Voice limit** (editable): how many notes can sound at once; the synth starts with 512 and the build maximum is 65,535. Values above 16,384 are shown in orange and are extreme: the phone may fall behind, with crackles or late notes; they are for experiments. When the limit is reached, a note is cut off to make room: at first the one heard least; **Voice cutting** in **Advanced...** changes the rule. **Automatic voice limit** (off by default) lowers the limit for a while when the phone falls behind (the oldest notes end) and lets it rise again up to your **Voice limit**. Stop, a jump and a new song start again from your limit. While it is lowered, the statistics show "(limit now ...)" beside the voices figure. While it is off and more voices sound than the phone can mix in time, messages wait and notes can be heard late, on a slow phone by a second or more; a lower **Voice limit**, or a **Lateness limit** with a Drop choice, keeps this short. **Voices per key** (**No limit** at first) is how many notes of one key may ring together when the key is struck again; with a number, the oldest is cut (2 is Sonivox's own limit). It works with the built-in sounds and with DLS sound banks, except for sounds that the DLS file itself lets overlap; with an SF2 or SFZ soundfont it does nothing. Then **Sounding**, **Most at once** and **Notes stolen**: notes that took over a sounding voice because the limit was reached.
- **Sound** - **Reverb** (**Off** is one of the types, then Large hall, Hall, Chamber and Room) and its **Amount**.
- **Sound buffer** (Normal, Larger or Largest, with the delay each one adds in brackets: larger can stop crackling, notes sound a little later). Tick **Automatic** beside it and the app raises the value by itself, one step at a time up to Largest, when the sound keeps breaking up; each step stops the sound for a moment. It never lowers the value; you can always set it yourself. A step that would give no more sound than Android already keeps ready is skipped, and the box does nothing while **Low latency while playing live** is in use.
- **Output** (the **Sound output**): **AAudio** or **OpenSL ES** (the starting choice is the recommended one; on Android 7.1 and older only OpenSL ES exists; if the choice cannot be used, the box says which output is used in brackets).
- Changing the buffer or the output while a song plays restarts the sound output for a moment.
- **Mode**: whether sound effects, such as an equalizer app, work on the synth. **Low delay w/ effects** (the starting choice): equalizer apps and other effects work, and the notes sound later. **Lowest delay, no FX**: the shortest path to the speaker; effects are skipped (some phones apply them anyway; the statistics show what happened). Changing it restarts the sound output for a moment.
- Both sound outputs can work with equalizer apps (see **Mode**). Only AAudio, on Android 9 or newer, also tells equalizer apps that attach to one app's sound (for example Poweramp Equalizer) which sound to shape.
- Lists of common values: **touch and hold** a number box (for example the tempo, the voice limit, the reverb amount, the queue and buffer sizes) to open a list of usual values; the starting value is marked "(default)", a value in use that is not listed is marked "(current)", and an extreme value is marked "(extreme)". Pick one, or choose **Custom...** to type your own.
- **Fixed delay**: a list in milliseconds; file playback waits this many audio blocks so the notes keep their exact spacing (live MIDI In never waits for it).
- **Catch up evenly when behind** (a tick box, off by default) - when the phone falls behind, notes keep their spacing and the song catches up 25 % faster, instead of piling up. The song sounds a little later until it is back on time (on a slow phone, a tenth of a second or more). Off, late notes are played together as soon as possible. It takes effect at once, also while playing.
- **Mono (faster)** (a tick box) - plays the built-in synth in mono: no stereo and no reverb, for about 40 to 50 % less processor time. Changing it restarts the synth (playing notes stop). It is off at first.
- **16,000 Hz (faster, duller)** (a tick box) - plays the built-in synth at 16,000 Hz instead of 22,050 Hz: duller treble, for about 25 % less processor time. Changing it restarts the synth (playing notes stop). It is off at first.
- All of these are editable.
- **Queue** - **Size** (editable), **Fill** (how full the queue of MIDI messages waiting for the synth is) and **Not played** (messages dropped because the queue was full).
- **Load** - **Render time**, the figure to watch: how much of one audio buffer the synth needs right now to make the sound (the latest buffers, our own measurement), and **Slowest block**.
- Well below 100 % the synth keeps up; a buffer at or above 100 % is late and is shown in red.
- Then **Slow blocks** (and how many blocks there were), **Sound gaps** as counted by Android, **Late messages** (messages that reached the audio too late for their exact place), **Lateness** (how late the sound is now: the worst of about the last half second, **0 ms** when it is on time; with a **Lateness limit**, notes later than the limit are not played, but note endings always are, so it can still be above the limit), **Cut short** (fading notes that **Keep up under heavy load** ended early, never a held note) and **Errors**.
- When the phone cannot keep up with real time, the synth cuts short a few notes that are already fading out - never a note that is still held - and counts every one; when the phone keeps up it does nothing.
- **Event buffer** - where the MIDI waits for the synth, in front of the queue: its **Size** (messages that can wait, editable).
- **When full**: **Drop newest events**, **Drop oldest events** (the default), **Drop newest notes** or **Drop oldest notes** skip and count what does not fit, and the music keeps its tempo.
- The two "events" choices are the fastest, but under heavy overload they may leave a note sounding; the two "notes" choices make sure every note ends.
- **When full**: **Wait so nothing is missed** makes the player wait for room, so nothing is missed and the music plays slower.
- The **Wait limit** for Wait (**0.5 s**, **1 s**, **2 s**, **5 s**, **10 s** or **Custom...**; a tick box beside it means no limit; Stop, Pause and a seek always end a wait).
- The **Lateness limit** for the Drop choices, in the Wait limit's place (**50 ms**, **100 ms**, **200 ms**, **500 ms**, **1 s** or **Custom...** from 10 ms to 10 s; the tick box beside it, unticked by default, means no limit): a message more than this late is dropped instead of played, and counted.
- **Faster release fade** (a tick box, off by default) under **PERFORMANCE**: released notes fade out 4 times faster, so they give their voice back sooner. That saves processor time in dense passages and leaves more voices for new notes, but the tails of notes are shorter (most audible on piano, strings and pads). It works with the built-in sounds and with a loaded DLS bank, takes effect at once, also while playing, and **Stop and jump** with **Let notes fade out** fades 4 times faster too. A held sustain pedal is not affected until it is lifted. The Sonivox tab shows it in its own **PERFORMANCE** group after **EVENT BUFFER**.
- **Keep each audio block on time** (a tick box, on by default; used with every **When full** choice): it keeps the sound on time when there are more messages than the synth can mix in time. On, each audio block hands messages to the synth only while there is still time left to mix that audio block; the first few always go, so the song never stops. With Wait the song slows down instead and nothing is skipped. With a Drop choice what does not fit waits for the next audio block, and when more than the **Synthesizer queue size** is waiting the Drop choice drops the extra (counted under **Not played**). Off, everything that is due is handed over at once, even when the sound then comes late or breaks up.
)HELP"
R"HELP(- **Stop and jump** - **Cut at once** (at first) silences the notes immediately at a stop or a jump; **Let notes fade out** lets each note end with its own release. In some modes Pause and a cleared backlog follow the same choice.
- **Take events** (**Immediately**, **Per audio block**, or **Steadily** every **Steady step** microseconds, with the **Timing** **Even** or **Bursts**).
- Then how many are **Waiting**, the **Most waiting**, **Not played** and how often the **Player waited**.
- **Not played** - **Not started** (notes that could not start at all), **Not in bank** and **No variation** (instrument changes the sound bank could not answer; a built-in or basic sound was used) and **No sound** (no sound existed at all).
- **Show details** - compact boxes for the figures that rarely change or matter less: the sample rate, the queue delay, what was received, given to the synth or discarded, clipped samples and the highest clip, the limiter's blocks, the averages (render time, parsing, mixing), the measured delays, the synth version and more. When one of them shows a problem, the button says how many (**Show details (1 to check)**, in red), so a closed fold never hides it.
- **Advanced...** - **Compact view** (off at first: the settings first, then the figures as a table), **Keep up under heavy load**, **Per-block time limit in Wait** and **Cheaper voice cutting when behind** (tick boxes), **Voice cutting** and the button that resets every synth setting to its starting value. **Voice cutting** chooses which sounding note is cut when every voice is busy and a new note starts: **Least audible** (the default) cuts the quietest note, or leaves the new note out if that one would be no louder; **Sonivox original** is Sonivox's own rule, which often cuts notes a moment after they begin, and loud ones as well; **Oldest note** cuts the note that started longest ago; **Quietest** cuts the quietest note, but one that has only just begun last. It takes effect at once.
)HELP"
R"HELP(
## Built-in synth (FM)
Choose **Built-in synth (FM)** in the output list to play with the FM synthesizer. It is a software copy of an FM (operator) sound chip, in the style of 1990s FM sound cards: the phone plays the notes itself, through its speaker or headphones, with no MIDI device and nothing to install.
- **Sounds** - the choice of sound set. The General MIDI sets come first: **Sonivox native FM sounds** (the starting choice), **Sonivox sounds as DX7 voices**, **DMXOPL** and **Apogee Sound System**. **From a file...** plays a bank of FM sounds that was made for the Sound Blaster's FM chip: a WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL file. What the file lacks is played by the default set, and the last file stays in the list. It also plays a file of **DX7** voices (SYX), one voice for each program number; such a file is not General MIDI, so it is listed below the divider. Below a divider are the **FM-1 factory DX7 voices**, which are not General MIDI: they have no drum channel, so channel 10 plays an ordinary voice. Picking a set also sets whether General MIDI is on.
- The settings and the live figures are on a page of their own, **FM synth**: tap the **FM** tab to open it. It has the tabs **Sound**, **Effects**, **Performance**, **Advanced** and **Statistics**.
- **Automatic voice limit** (off by default): when making the sound takes nearly all the time there is, new notes start in a simpler form (at most 2 operators), so that fewer notes have to end; notes already sounding do not change. While the phone cannot make the sound in time (for longer than a moment: a single interruption changes nothing), the synth fades out voices, and it lets the limit come back when the load falls, never above your **Maximum notes at once**. Every Stop, jump and new song starts again from your own limit. The statistics show a line with the cap, the voices allowed now and the voices it has faded out. Off, every note plays in full, up to **Maximum notes at once**.
- **Limiter (prevents clipping)** (on by default) turns loud passages down smoothly, to just under full level, instead of cutting them, which distorts them; quieter sound is not changed. **FM gain** sets how loud the sound goes into the limiter: higher makes quiet passages louder, and loud ones are turned down more often. **Volume** comes after both.
- **Sound buffer** (**Performance** tab) is the sound kept ready for the speaker: more can stop crackling, notes sound a little later. Tick **Automatic** below it and the app raises the value by itself, one step at a time up to 300 ms, when the sound keeps breaking up; each step stops the sound for a moment. It never lowers the value; you can always set it yourself.
- The FM synthesizer is under the GNU General Public License, version 3. Its sound sets keep their own licences (Apache License 2.0, MIT, GPL); all of them are under **About and licences**.

)HELP";

const char kHelpChannelsTouchAndroid[] = R"HELP(## With touch
- The table has a clear line around every cell.
- The buttons above it choose which columns show: **Mix** (Volume, Expr, Pan, Sustain, Pitch bend, Aftertouch), **Sound** (Bank MSB, Bank LSB, Program), **Activity** (the counts and Position) or **All**.
- Drag the table to see more of it; the Ch column and the headings stay in place. The **Fit to screen** tick box shows the whole table at once, with everything around it smaller; it is remembered.
- A forced value is blue and bold, with a blue background and a bar at its left edge; a gray italic value is history; the row of a channel that is off is darker and its Ch chip is outlined.
- A soft glow and a small dot on a channel's number show that notes are sounding on that channel now (it fades out a moment after the last note), whichever columns are on show.
- **Tap** a value to open the editor (under the table, or beside it when the phone is on its side). Drag the slider, or press **-** and **+** for one step (the **Fine** switch, offered for Pitch bend, makes the steps one unit instead of sixteen), or press **Type a value**, type it and press **Apply**. For Sustain press **Off** or **On**. A value is sent as soon as it changes. The arrows at the top of the editor go to the same value of the previous or next channel.
- **Touch and hold** a forced value, or press **Return to Auto** in the editor, to hand it back to Auto.
- **Touch and hold** a historical value, or press **Restore source value** in the editor, to ask for one value taken from the song, sent in order with the rest of the output.
- **Tap the Ch cell** (while no channels are selected; or the channel name at the top of the editor) to open that channel: a switch mutes or unmutes it (muting ends the channel's sounding notes and does not send its later ones), and a button undoes its forced values and what **Adjust channels** changed on it.
- **Reset all** at the top appears while a value is forced or **Adjust channels** has changed something; after a question it undoes all of that. Channels that are off stay off.
- **Tap a heading (other than Ch) or a value that cannot be edited** to read what it means; the line under the column buttons explains the colours.
- **Done** closes the editor, and so does **Back**; **Back** again leaves the page.

## Selecting several channels
- **Touch and hold** a Ch cell to select that channel; then **tap** other Ch cells to add or remove them. A selected channel has a blue frame and wash on its Ch cell.
- **Tap the Ch heading** to select all channels (tap it again while all are selected to clear the selection).
- While channels are selected, a change to a value, or **Return to Auto**, applies to all of them. **Clear selection**, on the line above the table, ends the selection; that line also says how many channels are selected, or how to start selecting.

## Channel presets
- The **Presets** button above the table applies a saved set of forced values in one step. The button never shows a preset name.
- Two presets are built in: **Release all forces** and **Mute all channels except 1**.
- **Save current as...** stores the forced values and channel on/off states as they are now under a name you type; while channels are selected, only those channels are saved. **Manage saved presets...** renames or deletes them, and has **Import...** and **Export...** buttons: Export writes all saved presets to a text file you choose, and Import reads such a file (the same file format as the desktop players). A preset in the file with the name of a saved one replaces it; the others are added, up to 64 presets in all, and a short message says how many were added, replaced and could not be read.
- Under the list in the menu, **When you apply a preset** decides what happens to forced values the preset does not mention: **Release other forced values first** (the default) or **Keep the forced values already set**. The change shows at once and the menu stays open.

## Song values
- **Show song values**, above the table, shows under each forced value what the song itself has set. It is ticked each time you open the page.

## Adjust channels
The **Adjust channels** button above the table opens a sheet that changes the song's notes and values on the channels you choose. The table and the playback bar stay usable, and every change is heard at once.
- **1 to 16** and **All** choose the channels. A tap on a cell of the table moves the sheet to that channel and value.
- **Transpose** moves the notes by semitones; 12 is one octave up.
- **Value** picks what **Scale**, **Shift**, **Minimum** and **Maximum** change: velocity, volume, expression, pan, pitch bend or aftertouch. The scale comes first, then the shift, then the limits.
- Tap a number, then drag the slider or press **-** and **+**. Tap it again, or **Type a value**, to type it or to pick a common one; the entry marked **(default)** undoes it.
- A number in bold is changed. An empty one differs on the chosen channels.

The song's file is never changed. A forced value wins until you release it. The player forgets these changes, forced values and channels that are off when you open a song, apply or remove Track routing, or close the player.
)HELP";

std::string replace_all(std::string text, const std::string& from, const std::string& to)
{
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
    return text;
}

// Replaces everything from the first "begin" up to (not including) the first "end" after it. Without "end", up to the end of the text.
std::string replace_between(const std::string& text, const char* begin, const char* end, const std::string& with)
{
    const size_t b = text.find(begin);
    if (b == std::string::npos) return text;
    const size_t e = end ? text.find(end, b) : std::string::npos;
    return text.substr(0, b) + with + (e == std::string::npos ? std::string() : text.substr(e));
}

const char kMenuButtonLabel[] = "\xE2\x89\xA1";   // U+2261, the label of the menu button

std::string windows_help_text(HelpTopic topic)
{
    switch (topic) {
    case HelpTopic::FileAndOutput: return std::string(kHelpFileAndOutput, sizeof kHelpFileAndOutput - 1);
    case HelpTopic::RateModel: return std::string(kHelpRateModel, sizeof kHelpRateModel - 1);
    case HelpTopic::QueueAndOverflow: return std::string(kHelpQueueAndOverflow, sizeof kHelpQueueAndOverflow - 1);
    case HelpTopic::Playback: return std::string(kHelpPlayback, sizeof kHelpPlayback - 1);
    case HelpTopic::Analysis: return std::string(kHelpAnalysis, sizeof kHelpAnalysis - 1);
    case HelpTopic::Statistics: return std::string(kHelpStatistics, sizeof kHelpStatistics - 1);
    case HelpTopic::Channels: return std::string(kHelpChannels, sizeof kHelpChannels - 1);
    case HelpTopic::Overview: break;
    }
    return std::string(kHelpOverview, sizeof kHelpOverview - 1);
}

std::string linux_help_text(HelpTopic topic)
{
    std::string text;
    switch (topic) {
    case HelpTopic::FileAndOutput:
        // The Output list and the Direct WinMM section are Windows-only; they are replaced by the ALSA wording.
        text = replace_between(windows_help_text(topic), "## Output", "## Track routing",
                               std::string(kHelpOutputLinux, sizeof kHelpOutputLinux - 1));
        break;
    case HelpTopic::Playback:
        text = replace_between(replace_between(windows_help_text(topic), "## Timer mode", "## MIDI In", std::string()),   // Windows only
                               "## Direct WinMM driver access", nullptr, std::string());
        break;
    case HelpTopic::RateModel:
    case HelpTopic::QueueAndOverflow:
    case HelpTopic::Analysis:
    case HelpTopic::Statistics:
    case HelpTopic::Channels:
        text = windows_help_text(topic);
        break;
    case HelpTopic::Overview:
    default:   // an out-of-range topic gives the Overview, as on Windows
        text = std::string(kHelpOverviewLinux, sizeof kHelpOverviewLinux - 1);
        break;
    }
    // the Channels window has the same top row as on Windows (Presets, Show song values, Track routing), and MIDI In is a window.
    // the GTK player's Output-paced timeline tick opens no window (its menu item "Output-paced timeline allowance..." opens a
    // dialog, main_window.cpp).
    text = replace_between(text, "- Ticking **Output-paced timeline** in the ", "\n## MIDI In",
                           "- The menu item **Output-paced timeline allowance...** opens a small dialog with the allowance box: type any value from 0 to 1,000 ms, or pick a common value (0 (None), 5, 10, 20, 50, 100 or 125 ms).\n");
    text = replace_all(text, "at the right end of the Playback heading", "next to the output list");
    text = replace_all(text, "button at the right end of the top row of the Channels window", "button near the right end of the top row of the Channels window");   // the menu button is the last one there
    text = replace_all(text, "press **F2** or **Space**", "press **Enter** or **Space**");   // GTK's list has no F2
    text = replace_all(text, "title-bar menu", "@MENU@ menu");
    // MIDI In on Linux: the inputs are ports of the ALSA sequencer, named as in the output list.
    text = replace_all(text, "tick one or more input devices, then choose **Use MIDI In**.",
                       "tick one or more input devices in the window that opens, then tick **Use MIDI In**. The inputs are the readable ports of the ALSA sequencer, named as in the output list; the player's own ports are not offered.");
    return replace_all(text, "@MENU@", kMenuButtonLabel);
}

std::string android_help_text(HelpTopic topic)
{
    std::string text;
    switch (topic) {
    case HelpTopic::FileAndOutput:
        // Opening, Output and the Windows-only Direct WinMM section are replaced by the Android wording.
        text = replace_between(windows_help_text(topic), "## Opening a file", "## Track routing",
                               std::string(kHelpOpenAndOutputAndroid, sizeof kHelpOpenAndOutputAndroid - 1));
        break;
    case HelpTopic::Playback:
        text = replace_between(replace_between(windows_help_text(topic), "## Timer mode", "## MIDI In", std::string()),   // Windows only
                               "## Direct WinMM driver access", nullptr, std::string());
        break;
    case HelpTopic::Channels:
        text = replace_between(windows_help_text(topic), "## With the mouse", nullptr,
                               std::string(kHelpChannelsTouchAndroid, sizeof kHelpChannelsTouchAndroid - 1));
        break;
    case HelpTopic::RateModel:
    case HelpTopic::QueueAndOverflow:
    case HelpTopic::Analysis:
    case HelpTopic::Statistics:
        text = windows_help_text(topic);
        break;
    case HelpTopic::Overview:
    default:   // an out-of-range topic gives the Overview, as on Windows
        text = std::string(kHelpOverviewAndroid, sizeof kHelpOverviewAndroid - 1);
        break;
    }
    // the phone has no Output-paced timeline window or "..." menu item (a bullet about its row and dialog takes their place).
    text = replace_between(text, "- Ticking **Output-paced timeline** in the ", "\n## MIDI In",
                           "- To change it, tap the row **Output-paced timeline allowance** under the **Output-paced timeline** switch in the Pages and options sheet. A small dialog opens: type any value from 0 to 1,000 ms, or tap a common value (None, 5, 10, 20, 50, 100 or 125 ms).\n");
    text = replace_all(text, "is shown at the right end of the Playback heading", "is shown in the **Playback** cell of the Statistics");
    text = replace_all(text, "The **Tempo** line at the top of the Playback frame makes the song",
                       "The **TEMPO** button in the playback bar shows the tempo and opens the tempo panel. The panel makes the song");
    text = replace_all(text, "- Drag the number sideways, or click it and type a value, as with the other number boxes.",
                       "- In the panel, drag the number sideways, or tap it and type a value, as with the other number boxes. The **100 %** button puts the tempo back to normal; a tap outside the panel closes it.");
    text = replace_all(text, " Right-click it to choose how long a stretch of the song the figure averages over (Instantaneous, 100 ms, 250 ms, 500 ms, 1.5 s or a Custom time); the choice is remembered.", "");   // no speed-window menu on the phone
    // Where the options are on the phone (the option names are the same as on Windows).
    text = replace_all(text, "Off by default. It can be prepared under any Rate model",
                       "Off by default. Switch it on in the **Pages and options** sheet, under **Playback options**. It can be prepared under any Rate model");
    text = replace_all(text, "the queue and processing settings in the main window,", "the queue and processing settings on the main page,");
    text = replace_all(text, "- **Double-click** the box, or press **F4** or **Alt+Down** while the cursor is in it, to open the list.", "- **Touch and hold** the box to open the list.");
    text = replace_between(text, "- While **Built-in synth (Sonivox)** is the output, four more rows", "- **Maximum lag**", std::string());
    // Statistics on the phone: the tiles of the Live tab.
    text = replace_all(text, "The live numbers under the timeline.", "The live numbers are tiles on the **Live** tab.");
    text = replace_all(text, "## What each number means\n- **Timeline / output**",
                       "## What each number means\n- **Playback** - the state of the player: **Stopped**, **Paused**, **Playing** or **Completed**.\n- **Timeline / output**");
    text = replace_all(text, "- **Maximum lag** and **Current lag** - how late a message was sent compared with its original MIDI time: the worst so far, and the latest.",
                       "- **Lag current / maximum** - how late a message was sent compared with its original MIDI time: the latest, and the worst so far.");
    text = replace_all(text, " (**Playback** group)", "");   // the Android option names are the same, in one sheet
    text = replace_all(text, "The readout next to the box", "The readout beside the box");
    text = replace_all(text, "(title-bar menu, **Playback** group)", "(Pages and options sheet)");
    text = replace_all(text, "in the title-bar menu", "in the Pages and options sheet");
    text = replace_all(text, "In the title-bar menu", "In the Pages and options sheet");
    text = replace_all(text, "The window's title-bar menu", "The Analysis page's menu");
    // Analysis page on the phone (Android only): the touch wording, the page's layout and what is not there.
    text = replace_all(text,
                       "- Point at the graph to read the numbers at that time; click to pin the time, double-click to go there. Drag the bar between the report and the graph to give either more room.\n"
                       "- Zoom the graph with **Zoom in** and **Zoom out** (no scroll wheel needed), with the mouse wheel, or by pinching on a touchpad or touch screen (or Ctrl + wheel); the buttons zoom around the middle of the graph, the wheel and pinching around the pointer or your fingers. **Reset zoom** shows the whole song again.\n",
                       "- Drag the graph sideways to move along the song, or up and down to scroll the page; pinch to zoom with two fingers in any direction (the **+** and **-** buttons on the graph do the same, the circular-arrow button **Reset zoom** shows the whole song), tap to pin a time and read its numbers in the **Inspection** box, double-tap to pin a time and seek there. Tap the Playback statistics box on the graph to read all its lines.\n"
                       "- Above the graph is a row of small buttons: **Follow**, **Resolution**, **Stats** and **Channels...**. The buttons that show a choice (**Follow** and **Resolution**) open a short list when tapped.\n"
                       "- **Follow** keeps the graph on the playback timeline or on the MIDI output position; its button reads Follow Off, Follow Playback or Follow MIDI output. **Resolution** is the length of one range of the graph, the stretch of the song each column covers; its button shows the choice, for example Resolution Auto (25 ms). **Auto** picks one that suits the zoom.\n"
                       "- **Stats** draws the live numbers over the graph. **Seek to pin** sits beside the **Inspection** box, and the **Report** under it lists the song and the figures of the analysis.\n"
                       "- On the right edge of the graph is a small bar with four buttons: **+** and **-** to zoom, the circular arrow to reset the zoom, and the corner brackets to show the graph alone, full screen and turned sideways, to read it better. The same bracket button, or **Back**, returns to the page.\n"
                       "- While a calculation runs the page shows its progress and a **Cancel** button; it stays usable, and changing a value starts the calculation again with the new value.\n"
                       "- The graph is always drawn on a dark panel, as in the desktop versions, because the legend names its colours.\n");
    text = replace_all(text, "- **Custom...** in the **Resolution** list lets you type a range length of your own.", "- **Custom...** in the **Resolution** list lets you type a range length of your own. The **Inspection** box is a table that shows one fact per row: **Range**, **Events/sec**, **MIDI bytes/sec**, **Most simultaneous events**, **Queue usage** and **Dropped** (the last two only with a queue limit).");
    text = replace_all(text, "It affects only the Analysis window and never sends MIDI.", "It affects only the Analysis window and never sends MIDI. Values are forced in the Channels page, which you can open with the **Channels...** button on this page or from the Pages and options sheet.");
    text = replace_all(text, "Open **Channels** from Analysis to look at the 16 MIDI channels.",
                       "Open **Channels** from the Pages and options sheet, or with the **Channels...** button on the Analysis page, to look at the 16 MIDI channels.");
    // MIDI In on the phone (Pages sheet row and dialog; the phone's own MIDI inputs)
    text = replace_all(text, "- Open the title-bar menu, choose **Playback**, then **MIDI In**, tick one or more input devices, then choose **Use MIDI In**.",
                       "- Open the Pages and options sheet, tap the **MIDI In** row, tick one or more input devices, then switch on **Use MIDI In**.\n"
                       "- The devices are the ones Android's MIDI service lists, including USB instruments and interfaces.\n"
                       "- **Live notes skip the song's queue** (on at first): keys you play sound at once, without the song's fixed delay. Off: while a song plays, they wait in the song's queue, in exact order with the song, with the same delay and the same full-queue rule, with every output; they follow the Channels page and are counted in the statistics, also while no song plays. On, with another output than the built-in synth, the notes join that output's one queue.\n"
                       "- **Low latency while playing live** (below the switch) makes a key you play sound sooner. While MIDI In is on and the built-in synth is the output, the synth uses its smallest sound buffer (**Normal**), **AAudio** (where the phone has it) and no fixed delay.\n"
                       "- When MIDI In stops, when you turn the switch off or when you choose another output, your own synth settings come back exactly as they were; the settings saved on the synth tab are never changed by it, and a setting you change on the synth tab meanwhile is kept as your own.\n"
                       "- A very busy song may drop out with the smallest buffer, so turn it off for those.\n"
                       "- It is off at first and is remembered. It does nothing for other outputs.");
    // the desktop bullets of "Live notes skip the song's queue" are not used here: the phone has its own bullet above.
    // removed as one block (the desktop text is now several bullets), up to the next desktop bullet.
    text = replace_between(text, "- **Live notes skip the song's queue** (a tick box in the MIDI In window", "- What you play goes to the output you chose", std::string());
    text = replace_all(text, "- **Live in** shows how many", "- The **Live in** line under the output list shows how many");
    text = replace_all(text, "so the window stays usable", "so the page stays usable");
    text = replace_all(text, "the same names as the main window", "the same names as the main page");
    text = replace_all(text, "Channels window", "Channels page");
    text = replace_all(text, "Analysis window", "Analysis page");
    text = replace_between(text, "## Presets", "## With the keyboard", std::string());   // channel presets exist on Windows only
    // (Every page of the desktop versions now exists on Android: no "Not on Android yet" notes are left.)
    // Track routing page on the phone: a section of its own in the redesign's words, so it does not depend
    // on the desktop paragraph's wording.
    text = replace_between(text, "## Track routing", "## Lists of common values",
        "## Track routing\n"
        "Your output plays up to 16 instruments at once. When a song has more parts than that, Track routing chooses how they share the channels. The song file is never changed.\n"
        "1. Load a file and stop playback.\n"
        "2. Choose **Track routing** in the Pages and options sheet.\n"
        "3. Answer **How many channels can your output use?** with the **-** and **+** buttons next to **Channels for instruments:**. **Keep channel 10 for drums** keeps drums on their own channel. Under **More choices** (folded at first) you can untick channels in **Channels it may use**; channels the plan uses are shown in bold with a dot.\n"
        "4. Answer **When parts don't fit, what may change?** by tapping one of the three cards: **Keep every sound exact**, **Allow similar instruments** or **Fit at any cost**.\n"
        "5. Read the coloured result box: green when everything fits exactly, yellow when some parts change, orange when some parts are left out, red when the plan does not fit. Its buttons offer quick fixes.\n"
        "6. If the bottom of the page shows a tick box, read it and tick it. Then press **Apply**.\n"
        "\n"
        "### Things to know\n"
        "- **Parts of the song** lists every part as a card: the part, its instrument and number of notes, where it **Plays on** and **What happens** to it. The buttons **All**, **Changed**, **Left out** and **Problems** filter the list.\n"
        "- Tap a part to choose where it plays: **Automatic**, or a channel of your choice. A part you set yourself shows **Set by you**.\n"
        "- The plan is calculated in the background, so the page stays usable; **Apply** stays off until the new plan is ready. The line at the bottom of the page repeats the result; tap it to go back to the result box.\n"
        "- **Full plan details** (folded at first) shows the complete plan as text.\n"
        "- Nothing changes in the player until you press **Apply** or **Turn routing off**. **Cancel** or **Back** drops your changes. **Turn routing off** plays the song's own channels again; it is available only while routing is on.\n"
        "- Playback, Analysis, Channels and Statistics all use the routed song. Routing lasts only for the session.\n"
        "\n");
    return text;
}

} // namespace

const char* help_topic_title(HelpTopic topic)
{
    switch (topic) {
    case HelpTopic::Overview: return "Overview";
    case HelpTopic::FileAndOutput: return "File and output";
    case HelpTopic::RateModel: return "Rate model";
    case HelpTopic::QueueAndOverflow: return "Queue and overflow";
    case HelpTopic::Playback: return "Playback";
    case HelpTopic::Analysis: return "Analysis";
    case HelpTopic::Statistics: return "Statistics";
    case HelpTopic::Channels: return "Channels";
    }
    return "Overview";
}

std::string help_text(HelpTopic topic, HelpPlatform platform)
{
    switch (platform) {
    case HelpPlatform::Linux: return linux_help_text(topic);
    case HelpPlatform::Android: return android_help_text(topic);
    case HelpPlatform::Windows: break;
    }
    if (topic == HelpTopic::Statistics)   // the way without a mouse
        return replace_all(windows_help_text(topic), "Right-click it to choose how long", "Right-click it, or press Shift+F10 in the main window, to choose how long");
    // on Windows the MIDI In entry of the title-bar menu opens a small window (Linux and Android keep the wording they derive from the base text).
    return replace_all(windows_help_text(topic), "- Open the title-bar menu, choose **Playback**, then **MIDI In**, tick one or more input devices, then choose **Use MIDI In**.",
        "- Open the title-bar menu, choose **Playback**, then **MIDI In...**: a small window opens that stays beside the player. Tick one or more input devices in its list, then tick **Use MIDI In**. You can also tick **Use MIDI In** first with no device chosen: it then waits, and the window says so. A device that is unplugged, switched off or stops answering is opened again by itself when it is back.");
}

std::string help_text(HelpTopic topic)
{
    return help_text(topic, kNativeHelpPlatform);
}

namespace {

// Splits one line into plain and bold runs. "**" toggles bold; a "**" that is never closed stays literal text.
std::vector<HelpRun> parse_runs(const std::string& line)
{
    std::vector<HelpRun> runs;
    std::string current;
    bool bold = false;
    size_t i = 0;
    // Find where the last unmatched "**" is, by counting the markers first.
    size_t markers = 0;
    for (size_t k = 0; k + 1 < line.size(); ++k)
        if (line[k] == '*' && line[k + 1] == '*') { ++markers; ++k; }
    const bool odd = (markers % 2) == 1;
    size_t seen = 0;
    auto flush = [&]() {
        if (current.empty()) return;
        if (!runs.empty() && runs.back().bold == bold) runs.back().text += current;
        else { HelpRun r; r.text = current; r.bold = bold; runs.push_back(r); }
        current.clear();
    };
    while (i < line.size()) {
        if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '*') {
            ++seen;
            if (odd && seen == markers) { current += "**"; i += 2; continue; }   // the unclosed marker is literal
            flush();
            bold = !bold;
            i += 2;
            continue;
        }
        current += line[i++];
    }
    flush();
    if (runs.empty()) { HelpRun r; runs.push_back(r); }
    return runs;
}

bool starts_with(const std::string& s, const char* prefix)
{
    size_t n = 0;
    while (prefix[n]) ++n;
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

} // namespace

std::vector<HelpBlock> parse_help_markup(const std::string& markup)
{
    std::vector<HelpBlock> blocks;
    size_t pos = 0;
    while (pos <= markup.size()) {
        size_t end = markup.find('\n', pos);
        if (end == std::string::npos) end = markup.size();
        std::string line = markup.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.empty()) continue;
        HelpBlock block;
        std::string body;
        if (starts_with(line, "## ")) { block.kind = HelpBlockKind::Subheading; body = line.substr(3); }
        else if (starts_with(line, "### ")) { block.kind = HelpBlockKind::Subheading; body = line.substr(4); }
        else if (starts_with(line, "# ")) { block.kind = HelpBlockKind::Heading; body = line.substr(2); }
        else if (starts_with(line, "- ")) { block.kind = HelpBlockKind::Bullet; body = line.substr(2); }
        else {
            size_t d = 0;
            while (d < line.size() && line[d] >= '0' && line[d] <= '9') ++d;
            if (d > 0 && d <= 4 && d + 1 < line.size() && line[d] == '.' && line[d + 1] == ' ') {
                block.kind = HelpBlockKind::Step;
                block.number = std::stoi(line.substr(0, d));
                body = line.substr(d + 2);
            } else {
                block.kind = HelpBlockKind::Paragraph;
                body = line;
            }
        }
        block.runs = parse_runs(body);
        blocks.push_back(block);
    }
    return blocks;
}

} // namespace app
} // namespace midibn
