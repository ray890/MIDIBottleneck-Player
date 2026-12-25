# Measurements at a glance

The easy-to-read version of [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), the full technical record. When a number changes there, this page is updated in the same change.

The figures are of their dates (October to 12 December 2026). One thing has changed since: where a table says "32-bit build", it means the older Visual Studio 32-bit player, which is no longer released. Today's only 32-bit Windows player is the one built for Windows XP, which has not been measured in these tables' 32-bit rows.

This page follows a song through the player. It starts with how quickly v2 opens the song and how much memory it takes. Next comes how many events v2 can send, and how close to the right time it sends them. Then come the changes that brought those gains, how MIDIBottleneck compares with other players, and how it runs on phones. The last sections hold specialist detail on the synths and the Windows XP self-test.

## The short answer

- v2 loads the three test songs about 48 to 260 times faster than v1 and needs about 4.7 to 6 times less memory (v2 build of 12-07 against v1 measured in October).
- v2 sends 4 to 6 times more MIDI messages per second than v1 on the fast outputs.
- In the dense test passage v2 stays within 1.3 to 1.9 ms of the right time on a normal PC and within 6.2 ms on a deliberately slowed PC; v1 is 72.0 to 169.7 ms late on a normal PC and over a second late on the slowed one.
- The send shortcuts of 12-06 and 12-07 (the player's engine calls the output's send step directly instead of going through extra layers) mostly lower the player's processor use. They make a visible difference only in the densest passage measured and on a slowed PC.
- On the phones, the Sony stays a few milliseconds late where the LG G6 is 6 to 15 ms late with the built-in synth and 21 to 36 ms with BASSMIDI.

## What was measured, and the words this page uses

The tables compare versions of the player on the same machines and the same songs. These are the names and units they use.

- **v1** is the old player (the .NET version 1.0.44). **v2 (October)** and **v2 (November)** are the v2 builds of those months. **v2 (12-07)** is the build of 7 December 2026.
- **Dates** are month-day, 2026 (12-07 is 7 December). Where the record gives only the month, the month is named.
- **The songs** are private test songs, called "user file N". User file 1: 40 MB, 10.4 million events. User file 2: 809 MB, 227 million events. User file 3: 1,849 MB, 485 million events. The other user files are described where they appear.
- **Events** are MIDI messages (notes, controllers and so on). **M/s** means million events per second. **ms** is a thousandth of a second, **ns** a billionth.
- **Lag** is how late the player sends an event, compared with the song's own time. **Maximum lag** (or worst lag) is the worst case in the passage played.
- **Outputs:** None means no device at all, which shows the player's own limit. KDMAPI is OmniMIDI's fast connection. Direct WinMM (v2 only) skips Windows' MIDI library and talks to the driver directly. Standard Windows MIDI (WinMM) is Windows' own MIDI library. The "third-party WinMM replacement" is a separately installed program that stands in for that library on the test PC; it is not part of the player.
- **Synths:** Sonivox and FM are the player's built-in synths. BASSMIDI is the synth of the separate MIDIBottleneck Synth app (on the PC, and as the companion app on Android).
- **Quiet PC** is the development PC (6-core Xeon laptop processor, 63 GB of memory, Windows 10) with nothing else running. **Busy PC** means other programs were running, which makes numbers slower and less steady. Compare numbers measured in the same state only.
- **Power plans:** Balanced is the PC's normal setting. "subthrottle" and Throttle slow the processor down on purpose, to show what happens on a slower PC (their speeds are in "Why the same measurement can give different numbers" below).
- **The measuring tool** is the project's own test program that runs the player's engine without its window: it can load a song only, or send it with no timing to find the top speed.
- **Bars** are drawn to scale within their own table only.
- **"Read with care"** lines under a table give the one caveat that applies to it.

## How the player opens and plays a song

Opening a song takes two steps. The player first reads each track of the MIDI file (parsing). Then it puts the events of all tracks together.

- "Merge" is the step that combines all tracks into one list in time order.

The finished list stays in memory while the song is loaded, so the memory needed grows with the number of events. The load time grows with the song's size and also with its largest track (section 2).

Playing a song means sending each event through an output at the moment the song asks for it. Each output takes a different amount of time per message: Windows' own MIDI library is far slower than the fast connections (section 4). When a passage holds more events than the player and its output can send in time, events go out late, and that lateness is the lag measured throughout this page.

- "Wait" and "Drop" are the player's two choices for when it falls behind: Wait sends every event late, Drop skips some to stay on time.

The built-in synths and BASSMIDI turn events into sound in short blocks of audio. A synth keeps up while it mixes each block in less time than the block lasts. When too many notes sound at once, blocks run late and gaps can be heard (sections 11 and 12).

## Why the same measurement can give different numbers

Four things change the figures, so every table says which of them applied.

**How busy the PC was.** A busy PC gives slower and less steady numbers than a quiet one. Section 1 shows the same way of loading taking about three times longer on a busy PC.

**The power plan.** The PC's three power plans change how fast the processor runs.

| Plan | Processor speed (% of nominal) |
|---|---|
| Balanced | 122 to 146 % (the counter reads above 100 % when the processor boosts) |
| "subthrottle" | about 74 % |
| Throttle | about 25 % |

**The measuring tool or the real player.** The measuring tool sends as fast as it can, with no timing, to find the top speed. A song played in time asks for far less, so a gain in top speed often changes nothing a listener can notice (section 6).

**Which builds were compared, and how often.** A comparison of one change alone, before against after, measures that change. A comparison of two builds covers everything that changed between them. A single play can be thrown off by one stall, while a median of several plays is steadier (an example is at the end of section 5).

## At a glance

The main comparisons side by side. Each table names the section with the full figures.

**Load time** (quiet PC; lower is better; section 1)

| Song | v1 (October) | v2 (October) | v2 (12-07) | v1 against v2 (12-07) |
|---|---|---|---|---|
| User file 1 | 5.75 s | 0.30 s | 0.11 to 0.12 s | about 48 to 52 times faster |
| User file 2 | 204.7 s | 6.94 s | 1.09 to 1.26 s | about 160 to 190 times faster |
| User file 3 | 598.7 s | 15.46 s | 2.30 to 2.79 s | about 215 to 260 times faster |

**Peak memory while loading** (quiet PC; lower is better; section 3)

| Song | v1 (October) | v2 (October) | v2 (12-07) | v1 against v2 (12-07) |
|---|---|---|---|---|
| User file 1 | 776 MB | 241 MB | 120 to 128 MB | about 6 times less |
| User file 2 | 13,348 MB | 5,229 MB | 2,219 to 2,220 MB | about 6 times less |
| User file 3 | 22,336 MB | 11,182 MB | 4,739 MB | about 4.7 times less |

Read with care: v1 was not run again on 12-07, so the last column compares two different days. The 12-07 figures come from the measuring tool that only loads the song, not from the player with its window.

**Playback speed per output** (quiet PC, October, one generated test file; higher is better; section 4)

| Output | v1 | v2 (October) | v2 against v1 |
|---|---|---|---|
| None (no device) | 5.82 M/s | at least 25.0 M/s | at least 4.3 times |
| KDMAPI | 4.04 M/s | 24.4 M/s | about 6 times |
| Third-party WinMM replacement | 4.19 M/s | 18.5 M/s | about 4.4 times |
| Direct WinMM (v2 only) | not available | 17.6 M/s | - |
| Standard Windows MIDI | 0.053 to 0.057 M/s | 0.053 to 0.057 M/s | the same |

**Maximum lag** (user file 1, passage 2:03 to 2:06; lower is better; section 5)

| Power plan | Output | v1 (11-22) | v2 (12-07) |
|---|---|---|---|
| Balanced | None | 72.0 ms | 1.7 and 1.9 ms |
| Balanced | KDMAPI | 169.7 ms | 1.5 and 1.3 ms |
| Throttle | None | 1,631.6 ms | 6.2 ms |
| Throttle | KDMAPI | 1,185.5 ms (v1 only reached 28 % speed) | 5.2 ms |

**The newest changes, one line each** (section 6)

| Change | What it gave |
|---|---|
| Send shortcuts for KDMAPI and Direct WinMM (12-06, 12-07) | No visible difference on Balanced except in the densest passage (worst lag 450 ms to 20 ms on KDMAPI, 707 ms to 127 ms on Direct WinMM); shorter lag on Throttle, but the two densest passages stay 4.1 to 6.8 s behind (7.9 to 12.8 s before). Lower processor use everywhere. |
| The same shortcut for standard WinMM, and the player setting "Output-paced timeline" no longer switching it off (12-10) | Worst lag 1,123 ms to 175 ms through a third-party WinMM replacement (densest passage, Balanced); the gain for "Output-paced timeline" is not measured. |
| Built-in Sonivox and FM synths take a group of messages in one step (12-10, 12-11) | Worst lag in the densest passage on Balanced: Sonivox 1,192 ms to 142 ms, FM 2,755 ms to 311 ms. On Throttle the FM synth now plays at real speed (64-bit) but stays 8.9 to 10.5 s behind. |

## 1. Loading a song: v1 against v2

Time from opening the file until it is ready to play. Lower is better.

**Quiet PC, the three songs, smallest first.** How long each version takes to open the three test songs.

| Song | v1 (October) | v2 (October) | October: v2 faster by | v2 (12-07), three loads |
|---|---|---|---|---|
| User file 1 | 5.75 s | 0.30 s | 19 times | 0.12, 0.12, 0.11 s |
| User file 2 | 204.7 s | 6.94 s | 29.5 times | 1.26, 1.10, 1.09 s |
| User file 3 | 598.7 s (about 10 minutes) | 15.46 s | 38.7 times | 2.79, 2.34, 2.30 s |

- On 12-07: quiet PC, Balanced plan, 64-bit build, the tool that only loads the song.
- The 32-bit build of 12-07 loads user file 1 in 0.19 s (three loads). User files 2 and 3 were not loaded in the 32-bit build.

**Busy PC, user file 3, the loading changes of 11-17 to 11-20.** How spreading the two loading steps over several processor cores shortened the load.

| Build | Whole load | Merge step only |
|---|---|---|
| v2 before these changes (one processor core) | 41.1 to 48.8 s | not listed |
| Track parsing on several processor cores | 22.8 to 25.1 s | about 9 s |
| Parsing and merge both on several cores | about 17 s (worked out from the merge step, not timed) | about 3 s |

- Take from it: the changes roughly halved the load time, and more than halved it with the merge change.
- Read with care: timed on a busy PC (35 to 39 GB of the 63 GB of memory free). The first row is the same way of loading as October's 15.46 s; it is about three times slower only because the PC was busy. The quiet-PC loads of 12-07 above are the newest whole-load figures.

**The largest generated test song (1.65 billion events, 4,393 tracks), busy PC, November.** The same merge change on a far larger song.

| Build | Load time |
|---|---|
| Before the merge was spread over several cores | 36.0 s |
| After | 14.1 to 15.4 s |

v1 was not tried on this song.

Details: "Loading and memory, v1 against v2", "Loading and memory on the build of 12-07", "Loading in parallel" and the two "merge on several threads" sections in [Part 1 of the technical record](DEVICE_MEASUREMENTS.md#part-1-loading-memory-and-start-up).

## 2. Load time against song size (quiet PC, 11-20)

How the load time grows with the song: six songs of different sizes and track counts, loaded by v2. "Wait" is what the person waits for: the first pass over the song (inspection) plus the second pass (parse). Median of three runs after one warm-up; the test song one run. Shortest wait first.

| Song | Size | Events | Tracks | Wait | |
|---|---|---|---|---|---|
| User file 1 | 40 MB | 10.4 million | 22 | 0.12 s | ▏ |
| User file 5 | 370 MB | 98 million | 479 | 1.07 s | ▏ |
| User file 6 | 477 MB | 125 million | 19 | 2.51 s | ▌ |
| User file 4 | 230 MB | 60 million | 7 | 4.31 s | █ |
| User file 7 | 1,332 MB | 349 million | 8 | 13.2 s | ███ |
| 1.65-billion-event test song | 6,299 MB | 1,651 million | 4,393 | 21.8 s | █████ |

- Take from it: the wait depends on the biggest track as well as on the size. User file 4 (60 million events) is slower than user file 5 (98 million), because the first pass works track by track: user file 5's 479 small tracks take 0.43 s, user file 4's 7 tracks, one with 22 million events, take 2.9 s.
- User file 4's events are also bunched (79 % in the first tenth of the song's length), which probably adds to it (a guess, not tested). The second pass is almost even per event.
- Memory on 11-20 was steady at about 23 bytes per event (259 MB to 38 GB), before the December memory change (section 6).
- Every song measured has bursts: the densest four beats hold 20 to 74 times the average in user files 1, 5, 6 and the test song, and only 4 times in user file 7. So the burst point is not the only crowded place.
- Two sizes differ within the technical record, and both are kept here: the test song is 6,299 MB in its table and "6.6 GB" in its text; user file 4 is 230 MB in its table and 241 MB in its text (as in section 8).

Details: [the technical record](DEVICE_MEASUREMENTS.md#load-time-against-song-size-quiet-pc-11-20).

## 3. Memory used while a song is loaded

Peak memory while loading the three test songs, in each version. Lower is better. Quiet PC.

| Song | v1 (October) | v2 (October) | v2 (October) with parallel loading | v2 (12-07), three loads |
|---|---|---|---|---|
| User file 1 | 776 MB | 241 MB | 257 MB | 120 to 128 MB |
| User file 2 | 13,348 MB | 5,229 MB | not listed | 2,219 to 2,220 MB |
| User file 3 | 22,336 MB | 11,182 MB | 11,211 MB | 4,739 MB |

- Take from it: in October v2 needed about half to a third of v1's memory; the 12-07 build needs about half of October's v2, or less.
- On 12-07: quiet PC, 64-bit build. v1 was not measured again.

Two more memory figures: the largest test song, and the player with no song open.

| Other memory figures | Figure | When |
|---|---|---|
| The 1.65-billion-event test song in v2 | about 38 GB at peak, close to the limit of this 63 GB PC | November |
| The player itself with no song | about 18 MB; starts in about 0.17 s (64-bit build, quiet PC) | October |

Details: [Part 1 of the technical record](DEVICE_MEASUREMENTS.md#part-1-loading-memory-and-start-up).

## 4. Playback speed: how many events per second each version can send

The most events per second the player can send when a song asks for more than it can deliver. Higher is better.

**Each output, v1 against v2 (quiet PC, October, one generated test file).** The top speed of each version through each output.

| Output | v1 | v2 (October) |
|---|---|---|
| None | 5.82 M/s | at least 25.0 M/s (the file's own rate; the real limit is higher) |
| KDMAPI | 4.04 M/s | 24.4 M/s |
| Third-party WinMM replacement (installed separately on the test PC; not part of the player) | 4.19 M/s | 18.5 M/s |
| Direct WinMM | not available | 17.6 M/s |
| Standard Windows MIDI | 0.053 to 0.057 M/s | 0.053 to 0.057 M/s |

- Take from it: v2 sends 4 to 6 times more events per second than v1 on the fast outputs.
- Standard Windows MIDI is equally slow in both versions: Windows itself takes about 19 to 100 microseconds per message. That is why the faster connections exist.

**The newest engine figures (quiet PC, 12-07, 64-bit, three large benchmark songs).** The top speed of the 12-07 build on three other songs.

| Output | Million events per second, one figure per song |
|---|---|
| None | 70.1, 75.2, 75.7 |
| KDMAPI toward OmniMIDI, Balanced plan | 37.3, 33.5, 36.3 |
| Direct WinMM toward OmniMIDI, Balanced plan | 30.7, 27.5, 29.7 |

- These are top speeds of the measuring tool, which sends with no timing. A song played in time on Balanced needs far less (section 6).
- Read with care: different songs from the October table, so the two tables cannot be compared.

**The heaviest passages, v1 against v2 (October).** What the top speed means in real songs: how far behind each version falls in the densest passages.

| Passage | Output | v1 | v2 |
|---|---|---|---|
| User file 2 from 3:15 (94 million events in 15 s) | - | 11 to 12 s behind the music, about a fifth of the right speed | within 2 to 29 ms of the right time, full speed |
| User file 3 | KDMAPI | 12.5 s behind, 6.5 % speed | 0.28 s behind, 99.7 % speed |

**A much harder file on a busy PC (November; 40 million events all due within 20 milliseconds).** The top speed of v2 when a whole flood of events is due at once.

| Output | v2 (November) |
|---|---|
| None | 18.3 M/s |
| KDMAPI | 7.3 M/s |
| Direct WinMM | 6.4 M/s |

Read with care: not comparable with the October table (different file, busy PC, and the drivers' own work is included).

Details: [Part 2 of the technical record](DEVICE_MEASUREMENTS.md#part-2-playback-speed-and-timing).

## 5. Keeping time on a normal and a slowed PC: power plans (10-16, 11-22 and 12-07)

How close to the right time each version sends the events on the PC's normal plan and on the two slowed plans. The plans' processor speeds are in "Why the same measurement can give different numbers" above.

**Maximum lag, v1 against v2 on each plan** (user file 1, passage 2:03 to 2:06: 2.46 million events in 3 s; lower is better)

| Plan | Output | v1, 10-16 | v1, 11-22 | v2, 10-16 | v2, 11-22 | v2, 12-07 |
|---|---|---|---|---|---|---|
| Balanced | None | 52.8 ms | 72.0 ms | 2.3 ms | 1.4 ms | 1.7 and 1.9 ms |
| Balanced | KDMAPI | 130.3 ms | 169.7 ms | 2.7 ms | 2.2 ms | 1.5 and 1.3 ms |
| subthrottle | None | 285.3 ms | 267.5 ms | 3.2 ms | 2.0 ms | not measured |
| subthrottle | KDMAPI | 624.8 ms | 594.1 ms | 5.2 ms | 3.6 ms | not measured |
| Throttle | None | 1,570.6 ms | 1,631.6 ms | 6.3 ms | 4.2 ms | 6.2 ms |
| Throttle | KDMAPI | 2,184.4 ms | 1,185.5 ms (v1 only reached 28 % speed) | 31.5 ms | 25.3 ms | 5.2 ms |

- Take from it: v2 stays within a few milliseconds on every plan, where v1 is tens of milliseconds late on Balanced and over a second late on Throttle.
- Read with care: every 10-16 and 11-22 cell is a single play, not a median, so single cells are noisy.
- 12-07: v2 only (v1 and "subthrottle" were not measured). Balanced two plays each; Throttle one play each, with the PC 46 % busy when the Throttle round began. The plays started about one second before the passage and the values were read from the screen by a script, so the method is close to, not identical with, the earlier one.

**v2 on 12-07, all four passages played in the player** (maximum lag; Balanced at 11:46 AM and 12:12 PM, Throttle at 12:15 PM). The same build on the denser passages of user files 2 and 3 as well.

| Passage | Output | Balanced, first play | Balanced, second play | Throttle |
|---|---|---|---|---|
| User file 1, 2:03 to 2:06 | None | 1.7 ms | 1.9 ms | 6.2 ms |
| User file 1, 2:03 to 2:06 | KDMAPI | 1.5 ms | 1.3 ms | 5.2 ms |
| User file 2, 2:13 to 2:18 | None | 1.6 ms | 1.5 ms | 68.2 ms |
| User file 2, 2:13 to 2:18 | KDMAPI | 1.3 ms | 1.5 ms | 134.8 ms |
| User file 2, 3:15 to 3:30 | None | 1.5 ms | 1.3 ms | 1,507.1 ms (not confirmed) |
| User file 2, 3:15 to 3:30 | KDMAPI | 1.7 ms | 1.7 ms | 2,215.7 ms (not confirmed) |
| User file 3, 1:00 to 1:15 | None | 4.1 ms | 4.7 ms | 2,736.0 ms (not confirmed) |
| User file 3, 1:00 to 1:15 | KDMAPI | 6.9 ms | 5.5 ms | 3,149.0 ms (not confirmed) |

- Take from it: on Balanced every passage stays at 1.3 to 6.9 ms. No events were dropped in any play that was read.
- Read with care: the four Throttle values of 1.5 to 3.1 s are what the screen reader returned; the script marked them "not read cleanly" and they were not confirmed another way. The speed of the same four plays read 99.8 to 100.4 %.

**The engine alone (no device), million events per second delivered, 11-22.** Whether each version can still deliver every event of a demanding test file when the processor is slowed.

| Plan | v1 | v2 |
|---|---|---|
| Balanced | 5.7 to 6.1 | the full 9.5 to 10 |
| subthrottle | 2.7 to 2.9 | the full 9.5 to 10 |
| Throttle | about 1 | the full 9.5 to 10 |

- v2 delivers everything the test files ask for on every plan, with 99 % of events less than 1 ms late in nearly every case; v1 falls behind in step with the processor's speed.

**Raw speed of one send into an output that does nothing, million sends per second.** The cost of the send step alone on each plan.

| Plan | v1, 11-22 | v2, 11-22 | v1, 10-16 | v2, 10-16 |
|---|---|---|---|---|
| Balanced | 88.0 | 267.9 | 87.3 | 203.5 |
| subthrottle | 44.4 | 124.2 | not listed | not listed |
| Throttle | 15.1 | 45.0 | not listed | not listed |

**Where v2 on 11-22 differs from 10-16** (the overall picture is unchanged; lower is better in each row). The three measures that moved between the two dates, and whether the change is real.

| Measure | 10-16 | 11-22 | Which is better |
|---|---|---|---|
| Balanced: lateness of 99 % of events, test file at 9.5 million events per second | 92 microseconds | 12 microseconds | 11-22, a little (the raw send above also rose, 203.5 to 267.9 million per second) |
| Throttle: lateness of 99 % of events, the same test file | 0.76 ms | 6.9 ms in the first run; 0.17 ms (worst 0.55 ms) in a re-run on 11-22 | no slowdown: the 6.9 ms was a one-off disturbance |
| Throttle: how far behind the music v2 was at the end of a test file that asks for more than the PC can send | 1.09 s | 0.78 s | 11-22 |

Read with care: the 11-22 figures are not fully like for like with 10-16.
- On Balanced the processor counter read 122 % on 11-22 against 146 % on 10-16.
- The PC was not idle: on subthrottle the whole-PC load just before the run was 30 to 45 % (a phone was being driven over USB at the same time), and 2.8 to 19.8 % before each engine-only run; on Throttle 8.7 to 19.3 %.
- Example of single-play noise: v1 on Balanced, at the test's 95 % load step, had a lateness of 99 % of events of 184,836 microseconds (about 0.18 s) on 11-22 against 22,199 (about 0.02 s) on 10-16, because of one stall.

Details: [power plan comparison, 11-22](DEVICE_MEASUREMENTS.md#power-plan-comparison-11-22-update) and "The build of 12-07 in the player itself on user files 1 to 3" in [Part 2 of the technical record](DEVICE_MEASUREMENTS.md#part-2-playback-speed-and-timing).

## 6. History of optimizations

The changes that brought the gains above. Unless a row says otherwise, a figure measures the change alone, before against after, on the same PC in the same state.

**Biggest gains first.** The measured changes, ranked by the size of their gain.

| Gain | What changed | When | Before and after |
|---|---|---|---|
| ████████████████████ 38.7 times faster | v2's loader (a new program, not a change to v1) | October | User file 3 load: v1 598.7 s, v2 15.46 s (quiet PC) |
| ██████████ about 19 times less lateness | The player keeps the processor ready just before each event instead of sleeping until the next timer tick | 10-16 | Typical lateness with no device: 4.9 ms to 0.26 ms; pauses over 1 ms in 3 s of playback: 191 to 8 (busy PC) |
| ██ 4.3 times faster (64-bit), 5.4 times (32-bit) | Events already due are sent straight away; fewer locks (waits for other parts of the program); the clock is read once per group of up to 16 events | October | Player's own limit with no device: 17.3 M/s to 74.7 M/s (64-bit, quiet PC) |
| █ 2.8 times faster | Cheaper send to the driver on Windows XP | October | Messages per second on a real Pentium 4: 2.3 M/s to 6.4 M/s |
| █ about 2.8 times faster | The merge step of loading spread over several cores | 11-18 | Merge of user file 3: 8.8 to 9.1 s to 3.1 to 3.2 s; the 1.65-billion-event song's load: 36 s to about 15 s (busy PC) |
| █ about 2.3 times faster | Merge planning fixed for songs with thousands of tracks | 11-19 | Merge of a 20,000-track test song: 16.9 to 22.4 s to 7.8 to 8.9 s (busy PC) |
| █ 1.8 times faster | Track parsing spread over several cores | 11-17 | User file 3 load: about 44 s to about 24 s (busy PC) |
| █ memory down to 62.7 to 62.8 % of before | Each stored event takes 10 bytes instead of 16 | 12-05 | December table below |
| █ +46 to +54 % (measuring tool only) | Send shortcut for Direct WinMM | 12-07 | December table; for the real player see "The send shortcuts in the real player" |
| █ 1.5 times faster | Leaner send through Direct WinMM | October | One send in a burst on a real Pentium 4: 60.9 ns to 39.5 ns |
| ▌ 27 % less work per event (1.36 times) | A cheaper way to hand each message to the output | 11-19 | Player's cost per event with no device: 18.8 ns to 13.8 ns (median) |
| ▌ about 25 % less per message (1.3 times) | Faster connection from KDMAPI into the MIDIBottleneck Synth app | November | Cost of one call through that connection: 33.8 ns to 25 to 27 ns |
| ▌ +22 to +29 % (measuring tool only, Balanced) | Send shortcut for KDMAPI | 12-06, 12-07 | December table |
| ▌ 1.18 to 1.19 times faster (64-bit); 1.79 and 1.88 times (32-bit) | Cheaper reading of the 10-byte events while playing | 12-06 | December table |
| ▌ 18 % faster (1.18 times) | Faster event buffer (the queue in front of the synth) for the built-in Sonivox synth | early November | Events per second in a dense test: 6.1 M/s to 7.2 M/s |
| ▌ 9 to 14 % shorter load | Loading uses the processor's wide (AVX2) instructions where it has them | 12-06 | December table |
| ▌ 10 % less per message (1.11 times) | The sending thread no longer takes the lock of the connection into the MIDIBottleneck Synth app for each message | 11-22 | Cost of one call through that connection: 26.5 ns to 23.9 ns (median of 5 runs; the PC was not idle, 4 to 39 % processor load around the runs) |

- Not ranked: the December changes measured as worst lag between builds that differ in more than the change (12-10, 12-11), and the 12-12 change, which gave nothing measurable. They are in the tables below.
- About the 11-22 row (the last): a second thread that sends often switches that change off. It was expected to cut the maximum lag in one dense test song by only about 0.1 to 0.2 s, close to what can be read off, so "about the same" there would not mean it failed.

**December, by date** (quiet PC; three large benchmark songs. "Before" and "After" give one figure per song, in the same song order, so the first figure before goes with the first figure after.) Each December change with its figures before and after.

| When | What changed | Builds compared | Gain | Before | After |
|---|---|---|---|---|---|
| 12-05 | Each stored event takes 10 bytes instead of 16 | 16-byte build against the 12-07 build | peak memory down to 62.7 to 62.8 % of before | 1,946 / 5,431 / 25,707 MB peak memory | 1,222 / 3,407 / 16,124 MB |
| 12-06 | Loading uses AVX2 where the processor has it | 12-06 build against 12-07 build | 9 to 14 % shorter load | 1,554 / 5,911 / 15,622 ms whole load | 1,339 / 5,143 / 14,142 ms |
| 12-06 | Cheaper reading of the 10-byte events | 12-06 build against 12-07 build | 1.18 to 1.19 times faster (64-bit); 1.79 and 1.88 times (32-bit) | 64-bit 59.2 / 63.0 / 63.4 M/s; 32-bit, two songs, 25.3 / 26.1 M/s | 70.1 / 75.2 / 75.7 M/s; 45.2 / 49.0 M/s |
| 12-06, 12-07 | The engine calls OmniMIDI's KDMAPI send directly from its send loop (measuring tool) | the shortcut alone | +22 to +29 % on Balanced; +13 to +15 % on Throttle | Balanced 30.7 / 26.7 / 28.0 M/s; Throttle 2.87 / 2.73 / 2.70 M/s | 37.3 / 33.5 / 36.3 M/s; 3.24 / 3.13 / 3.05 M/s |
| 12-07 | The same shortcut for Direct WinMM, toward OmniMIDI (measuring tool, Balanced) | the shortcut alone | +46 to +54 % | 20.3 / 18.9 / 19.3 M/s | 30.7 / 27.5 / 29.7 M/s |
| 12-10 | The same shortcut for standard WinMM, measured through a third-party WinMM replacement (real player, Balanced, densest test passage) | older build against newer | worst lag much shorter | worst lag 1,123 ms | 175 ms |
| 12-12 | The send loop's "is playback behind" check reads a cheaper 32-bit flag (aimed at 486-class processors) | before and after | none measurable | 64-bit engine (busy PC, unlike the rest of this table): 103.7 processor cycles per event | 103.8; on the 386, 486 and Pentium test machines within the spread of the repeats |

- Read with care: rows that compare two builds cover everything merged between them, not only the change named. "Older build against newer" means the builds differ in more than this change.
- Also on 12-10: "Output-paced timeline" now paces once per group of messages and no longer switches the shortcut off. Its gain has not been measured.

**The group step of 12-10 and 12-11: the built-in synths on Windows take the player's group of messages in one step** (real player, quiet PC, densest test passage or the two densest test songs). The built-in synths' worst lag, playback speed and sending rate before and after this step.

| Synth | Plan and build | Builds compared | Measure | Before | After |
|---|---|---|---|---|---|
| Sonivox (12-10) | Balanced | older build against newer | worst lag | 1,192 ms | 142 ms |
| FM (12-11) | Balanced, test build of the change | before and after the change | worst lag | 2,755 ms | 311 ms |
| FM | Throttle, 64-bit, first song | build before the group step against a 12-11 build | playback speed, times real time | 0.20 | 1.0 |
| | | | worst lag | 17.2 s | 10.5 s |
| | | | highest sending rate, million messages per second | 2.37 | 6.76 |
| FM | Throttle, 64-bit, second song | the same | playback speed, times real time | 0.18 | 0.98 |
| | | | worst lag | 17.3 s | 8.9 s |
| | | | highest sending rate, million messages per second | 2.43 | 6.90 |
| FM | Throttle, 32-bit, one song | the same | playback speed, times real time | 0.16 | 0.29 |
| | | | worst lag | 17.7 s | 15.0 s |

- Take from it: the worst lag fell several times over on Balanced. On Throttle the FM synth now keeps real speed with the 64-bit build, but is still about 9 to 10 seconds behind.
- Read with care: only the FM row on Balanced compares the change alone; the others compare builds that differ in more than it.

**The send shortcuts in the real player, Balanced plan** (12-09, quiet PC, the same build with the shortcuts switched off and on, 5 alternating rounds, medians; 0 events dropped and 100 % speed in every play). What the shortcuts change when a song is played in time rather than sent at top speed.

| Passage | Output | Maximum lag, off | Maximum lag, on | Processor use, off to on (1.00 = one processor) |
|---|---|---|---|---|
| User file 1, 2:03 to 2:06 | KDMAPI | 2.2 ms | 1.9 ms | 0.07 to 0.07 |
| User file 1, 2:03 to 2:06 | Direct WinMM | 2.7 ms | 1.9 ms | 0.10 to 0.06 |
| User file 2, 3:15 to 3:30 | KDMAPI | 2.7 ms | 2.0 ms | 0.36 to 0.27 |
| User file 2, 3:15 to 3:30 | Direct WinMM | 4.7 ms | 2.2 ms | 0.56 to 0.28 |
| User file 3, 1:00 to 1:15 | KDMAPI | 450 ms | 20 ms | 0.42 to 0.30 |
| User file 3, 1:00 to 1:15 | Direct WinMM | 707 ms | 127 ms | 0.49 to 0.36 |

- Take from it: the "+13 to +54 %" in the tables above is the measuring tool's top speed with no timing. A song played in time on Balanced needs far less, so the shortcuts change nothing a user can see or hear there except in the densest passage (user file 3 at 1:00 to 1:15). Elsewhere they only lower processor use.

**The same on the Throttle plan** (12-09, quiet PC, the same build, 5 rounds, median of the maximum lag; 0 events dropped in every play). The shortcuts on a slowed PC, with the inline send also switched off alone.

| Passage | Output | All shortcuts off | Inline send off | All on |
|---|---|---|---|---|
| User file 1, 2:03 to 2:06 | KDMAPI | 34 ms | 9 ms | 7 ms |
| User file 1, 2:03 to 2:06 | Direct WinMM | 77 ms | 37 ms | 8 ms |
| User file 2, 3:15 to 3:30 | KDMAPI | 10.1 s | 7.3 s | 4.3 s |
| User file 2, 3:15 to 3:30 | Direct WinMM | 12.8 s | 9.9 s | 6.8 s |
| User file 3, 1:00 to 1:15 | KDMAPI | 7.9 s | 6.1 s | 4.1 s |
| User file 3, 1:00 to 1:15 | Direct WinMM | 9.9 s | 7.8 s | 5.7 s |

- "Inline send" is the step of 12-07 by which the engine calls the output's send directly from its send loop; in the middle column only that step is off.
- Take from it: on a slowed PC the shortcuts shorten the lag in every passage and on both outputs. For user file 1 the lag falls from 34 and 77 ms to 7 and 8 ms. The two densest passages still stay seconds behind: 4.1 to 6.8 s with everything on, instead of 7.9 to 12.8 s with everything off.
- The five rounds of each setting do not overlap with those of the next, except user file 1 on KDMAPI ("inline send off" 8.2 to 18.0 ms, "all on" 6.3 to 8.9 ms).
- An earlier Throttle comparison (12-08, the 12-01 build against a newer one, which differ in more than the shortcuts) also left the dense passages of user files 2 and 3 seconds behind either way: KDMAPI 4.2 to 4.3 s against 6.5 to 7.6 s.

**When the shortcuts are in use**

- They are off while the Channels window is open and while "Let other programs run while playback is behind" is on.
- Before 12-10 the inline send was off while "Output-paced timeline" was ticked; since 12-10 it stays on with outputs that take messages quickly.
- Standard WinMM had no shortcut before 12-10. Measured on 12-08 on Throttle through a third-party WinMM replacement, it was unchanged against the build before (ratio 1.00 to 1.01).
- Speed-ups inside the synths (Sonivox, FM) are in the "Synth speed-ups" section of the [speed history](OPTIMIZATION_SCAN_P11.md).

## 7. Optimizations not yet built

The ideas still open from the ranked list of 17 November 2026, best value first.

- "Measured" means measured with a test switch; "estimate" means worked out on paper. "Wait" and "Drop" are explained in "How the player opens and plays a song" above.

| Rank | Idea | Expected gain | Effort |
|---|---|---|---|
| 1 | Send larger groups between clock readings (24 to 32 events instead of 16) | 4 to 12 % more events per second on None and KDMAPI in Wait (measured; within noise in Drop) | Small |
| 2 | Use less memory per event while loading (23 bytes per event on 17 November) | Less memory (the 1.65-billion-event song needs 38 GB) and probably a faster merge; not measured | Large |
| 3 | Fold Drop's extra check into the group check | Up to about 10 % on None in Drop (estimate: about 7 ns of 55 ns per event) | Medium |
| 4 | Merge the tracks while playing instead of while loading (the way another fast MIDI player, Kimrashi's, does) | Removes most of the load time and memory (user file 3 would need about 0.4 GB instead of 11 GB; estimate); needs a redesign of seeking and a product decision | Very large |
| 5 | Hand events to SVMS (Windows MIDI Services, Microsoft's new MIDI system) with exact time stamps | Smoother sound at very dense rates; not measurable with today's tools | Medium, SVMS only |

Since this list was written, the 10-byte events of 12-05 (section 6) took a step of idea 2; the memory figures in the table are from November.

## 8. MIDIBottleneck against other black-MIDI players (quiet PC, 11-20 and 11-22)

Same PC, same songs, files already in the Windows file cache, each program opened the song in place. "User file 4" is a 241 MB song with 60 million events (7 tracks).

**Load time and memory** (lower is better; sorted by user file 1 load time). How long each program takes to open two songs, and how much memory it then holds.

| Program | User file 1: load | User file 1: memory | User file 4: load | User file 4: memory |
|---|---|---|---|---|
| MIDIBottleneck (KDMAPI) | 0.33 s | 280-292 MB loaded, 511 MB after playing | 3.8 s | 1,429 MB |
| TMIDI64 2026 | about 1 s | 303 MB | about 1 s (playing within 12 s) | 494 MB |
| PFA viz (AVX2) | about 1.0 s | 1,068-1,180 MB | about 3.0 s | 3,464 MB |
| Kiva 1.1.14 | about 1.2 s | 1,332 MB | about 3.3 s | 4,491 MB |
| vanBasco's (32-bit) | about 1.5 s | 345 MB | 20 s or less | 726 MB |
| PFA 1.1.0 | about 2.2 s | 1,672 MB | about 6.5 s | 6,548 MB |
| BPFA 2.1.0 | about 2.9 s | 647 MB | about 5.4 s | 829 MB |

Read with care: the other programs' load times are approximate. Most ignore a file named on the command line, so the time runs from pressing Open until their memory stopped growing.

**Real lag in the crowded part of user file 1** (11-22, Balanced; song time 1:48 to 2:23, 2,817,943 messages; 3 runs each, typical run with the range in brackets; smallest first). How late each player actually sent the messages, measured from outside the player.

| Player | Maximum lag | Lag of 99 % of messages | Messages never sent |
|---|---|---|---|
| MIDIBottleneck (64-bit; this run also checks the method) | 2.8 ms (2.5 to 3.0) | 1.9 ms (1.9 to 2.4) | 0 in all 3 runs |
| PFA viz (AVX2) | 11.0 ms (8.5 to 12.3) | 10.2 ms (7.9 to 11.6) | 0 (in run 2 the window was cut short) |
| BPFA 2.1.0 | 5 s or more (the method's limit) in all runs | 3.9 s (3.5 to 4.4) | about 22.9 % (22.2 to 25.9 %) of all messages, 34.5 % of the notes starting |
| Kiva 1.1.14 | not measurable | - | - |

- How it was measured: a stand-in for OmniMIDI that plays nothing and only notes the moment each message arrives. It gives 2.8 ms for MIDIBottleneck, against 2.45 ms on the player's own panel on 11-20, so the method can be trusted. The stand-in was removed after each run.
- BPFA falls seconds behind and leaves out about a quarter of the messages, although its clock kept up in the table below. Its event-skip setting (on, as found) explains part of the missing ones, not the lag.
- Kiva loads the installed OmniMIDI from the Windows system folder by its full path, so a stand-in beside it is ignored. Measuring it would mean replacing the installed OmniMIDI, a system change that was not made.

**Did each program's own clock keep up in the burst (user file 1, about 2:00; 11-20)?** An earlier, rougher check: whether each program's song clock kept pace with real time.

| Program | Kept up |
|---|---|
| MIDIBottleneck (KDMAPI) | Yes: maximum lag 2.45 ms, 0 dropped, 99.4 % speed |
| TMIDI64 2026 | Yes (clock only) |
| Kiva 1.1.14 | Yes (clock only) |
| vanBasco's (32-bit) | Yes (clock only) |
| BPFA 2.1.0 | Yes (clock only; its event-skip setting was on) — but see the real lag above |
| PFA viz (AVX2) | Not measured: its clock froze after fast skipping |
| PFA 1.1.0 | Not measurable: its clock ran slow, then froze |

- Read with care: only MIDIBottleneck shows its lateness to the millisecond. "Clock only" means only that the song's own clock kept pace with real time (two pictures about 20 seconds apart, good to about 0.1 s). A program that skips events also looks on time, so this is not "played every note"; the real-lag table above measures that.
- The burst was not played for user file 4 by any program.
- MIDITrail 64 could not be measured: it stops at start-up with its own KDMAPI error box (nothing was changed to get past it). Why (checked 11-22): its 2021 wrapper asks OmniMIDI for two functions (int_ICF and int_RCF) that OmniMIDI 14.8.5.0 no longer has, so it gives up. No file is missing: the wrapper found OmniMIDI and the functions it needs first, then OmniMIDI refused to start a stream. A newer wrapper fixes it, and our programs are not involved ([details in the technical record](DEVICE_MEASUREMENTS.md#miditrail-64-why-failed-to-initialize-kdmapi-read-only-look-11-22)).

Details: [load time and memory](DEVICE_MEASUREMENTS.md#other-players-load-time-and-memory-quiet-pc-11-20), [the burst](DEVICE_MEASUREMENTS.md#other-players-in-the-burst-quiet-pc-11-20) and [the real lag](DEVICE_MEASUREMENTS.md#other-players-real-lag-quiet-pc-11-22).

## 9. The Sony against the LG G6 (11-22)

The same songs played from the start on both phones, then the statistics read. Lower is better.

- Songs: our own test songs (ordinary music, then 20,000, 40,000 and 60,000 events per second for 3 s).
- Same app version and the same settings where the app allows: no voice-per-key limit, voice limit 1,000, When full = Drop oldest events, event buffer 4,096.
- "Lag max" is the worst lateness of a sent message; "queue max" is the most events waiting at once. Each cell is the range over 2 to 3 runs. Nothing was dropped on either phone.

**Built-in Sonivox synth.** How late each phone sent messages to the built-in synth, and how many waited at once.

| Song | Sony: lag max | Sony: queue max | G6: lag max | G6: queue max |
|---|---|---|---|---|
| Ordinary music (about 21,000 events in 30 s) | 3.5 to 6.3 ms | 9 to 24 | 6.5 to 8.7 ms | 52 to 84 |
| 20,000 per second | 2.1 to 3.8 ms | 42 to 83 | 7.3 to 13.4 ms | 146 to 271 |
| 40,000 per second | 1.9 to 7.8 ms | 83 to 313 | 10.0 to 14.8 ms | 396 to 604 |
| 60,000 per second | 2.3 to 18.4 ms | 156 to 1,125 | 8.1 to 14.4 ms | 500 to 875 |

- Take from it: the Sony's lag stays at a few milliseconds (one 18 ms outlier); the G6 sits at 6 to 15 ms and queues 3 to 8 times more.

**BASSMIDI (the MIDIBottleneck Synth companion app)**, with the number of messages it played late and their worst delay. The same songs through the companion app instead of the built-in synth.

| Song | Sony: lag max | Sony: late messages (worst delay) | G6: lag max | G6: late messages (worst delay) |
|---|---|---|---|---|
| Ordinary music | 1.0 to 2.0 ms | 2 to 8 (0.8 to 6.6 ms) | 13.9 to 14.7 ms | 52 to 154 (2.2 to 6.6 ms) |
| 20,000 per second | 3.1 to 3.3 ms | 21 to 210 (1.4 to 6.5 ms) | 25.7 to 36.4 ms | 2,594 to 3,373 (16.4 to 19.9 ms) |
| 40,000 per second | 0.7 to 1.8 ms | 69 to 573 (3.7 to 5.5 ms) | 21.1 to 25.9 ms | 18,546 to 25,680 (34.5 to 41.6 ms) |
| 60,000 per second | 1.6 to 3.8 ms | 516 to 996 (2.3 to 8.5 ms) | 25.4 to 28.0 ms | 113,673 to 121,277 (96.5 to 160.7 ms) |

- Take from it: the gap is wider here. The Sony stays at about 1 to 4 ms; the G6 reaches 21 to 36 ms and, on the densest song, over 100,000 late messages with delays up to 160 ms.
- Read with care: some settings could not be made equal and were left as found: volume (G6 6 %, Sony 2 %), the companion's sound buffer (Sony 94 ms, G6 40 ms) and sample rate (44,100 against 48,000 Hz). The G6's BASSMIDI "slowest block" figures could not be read reliably, so they are left out.

**Sonivox in the new build against the old app (version 2.1.0), on the Sony** (lower is better in both rows). Whether the new build keeps up with the published app on the same phone.

| | New build, 11-17 | New build, 11-22 | Old app (unchanged) |
|---|---|---|---|
| Slowest block (% of a block's time) | 530 to 780 % | about 110 % | 150 to 207 % |
| Lag | about 1.3 s | about 15 ms | about 0.62 s |

- Take from it: the gap has reversed. On 11-17 the new build was behind the old app; on 11-22 it is ahead (slowest block about 110 % against 150 to 207 %, lag about 15 ms against about 0.62 s).
- Conditions: user file 1 from 1:50 for about 20 s, volume 14 %, about 1,000 voices (the old app's nearest step is 1,024), When full = Drop newest events.
- Not compared: the lag with When full = "Wait" (3.4 s on 11-17), and the OpenSL ES audio output (only the AAudio output was compared).

Details: [technical record, 11-22](DEVICE_MEASUREMENTS.md#part-4a-measurements-of-11-22), and for the old-app comparison [Sonivox's gap to the old app](DEVICE_MEASUREMENTS.md#sonivoxs-gap-to-the-old-app-prompt-14-on-the-sony-11-22-about-630-to-710-am).

## 10. Phones against the PC

How many events per second the phones' MIDI outputs carried, next to the PC's fastest output. Different machines and outputs: these show the scale, not a fair contest. Higher is better.

| Where | What was sent | Events per second | |
|---|---|---|---|
| PC, KDMAPI (busy PC, November) | Generated flood | 7,340,000 | ████████████████████ |
| Phone (Sony), Android's MIDI service to a DreamBlaster X2 (a small hardware synth) | Generated dense song | 200,026 | ▏ |
| Phone, USB cable "USB2.0-MIDI" | Generated dense song | 8,368 | ▏ |
| Phone, DreamBlaster X2 direct USB, one packet at a time | Generated dense song | about 5,000 | ▏ |

The USB figures are limited by the devices, not the phone: a real MIDI cable carries about 3,000 bytes per second.

How many notes the synths can sound at once, on the phones and on the PC, is in section 11.

Details: [Part 4 (devices and phones)](DEVICE_MEASUREMENTS.md#part-4-devices-operating-systems-and-phones) of the technical record.

## What you can do with these numbers

- Compare figures only when they were measured in the same state: the same PC state, power plan and build. Each table says which, and "Why the same measurement can give different numbers" explains why it matters.
- For dense songs, the fast outputs carry far more: KDMAPI and Direct WinMM send many times more events per second than standard Windows MIDI, in both versions (section 4).
- The send shortcuts are off while the Channels window is open and while "Let other programs run while playback is behind" is on (section 6). They make a difference only in the densest passages and on a slowed PC, so those are the cases where it matters whether they are in use.
- The change to the built-in synth for dense bursts (section 12) is built in on every platform and acts on its own, only while every voice is busy and the synth is behind.
- The list below names the figures that have not been measured yet. Any of them can be asked for.

## Numbers that are missing

- Separate figures for the published releases 2.0 and 2.1: measurements were taken per change, not per release.
- v1 measured again next to the current build (v1's loading, memory and speed figures are from October, its lag figures from 11-22).
- User files 2 and 3 in the 32-bit build.
- The player's own load time, with its window, on 12-07 (the 12-07 loads are from the measuring tool).
- "subthrottle" on the 12-07 build, and confirmed Throttle lag values for the heaviest passages of user files 2 and 3.
- The gain of the 12-10 change for "Output-paced timeline" (pacing once per group of messages), and the standard WinMM send shortcut with a driver other than the third-party WinMM replacement.
- The built-in FM synth's group step in the merged player on the Balanced plan (it was measured on Throttle only).
- The group step for ALSA MIDI ports on Linux, the None output, MIDI In and the Android outputs (added 12-11, not measured).
- The player's own events-per-second limit on the phones (only the outputs were measured there).
- A quiet-PC playback speed figure for the current build on the same October test file, so that the gains since can be compared with October directly.
- v1 on the 1.65-billion-event test song.

## More detail: the synths and the Windows XP self-test

The last three sections are specialist measurements kept in full: how many notes each synth can sound at once, the change to the built-in synth for the densest bursts, and a timing check of the Windows XP package on this PC.

## 11. How many voices each synth can sound before gaps (11-20 and 11-22)

Voices sounding at once before audio blocks run late or gaps are heard. More is better. The two kinds of synth use different yardsticks, so they have separate tables.

**Sonivox** (yardstick: blocks of 5.8 ms mixed too late, with no sound buffer). How many voices the built-in synth mixes on each machine before blocks run late.

| Machine | Voices with late blocks under 1 % | Voices where mixing takes 100 % of the time | |
|---|---|---|---|
| Sony (11-22) | at least 16,000, with no late block | about 22,000 | ██████████████████████████████ |
| PC (Linux build, same PC), 11-20 | about 15,000 | about 22,000 | ████████████████████████████ |
| PC (Linux build), measured again 11-22 | about 10,000 | about 22,000, as before | |
| LG G6 | about 5,000 | about 7,500 | ██████████ |

- For the PC, use about 10,000 to 15,000 for "late blocks under 1 %" and about 22,000 for "100 %".
- Read with care: the PC was a little busier on the morning of 11-22 (4 to 14 % processor use beforehand, no heavy load): from 14,000 voices up it showed more late blocks and 6 to 10 % higher mix times than on 11-20.
- The Sony ran the same offline test as the G6 (organ sound, 22,050 Hz, 5.8 ms blocks, 10 s timed): every block on time up to 16,000 voices, all blocks late at 24,000.

**BASSMIDI** (yardstick: audible gaps behind the companion app's 61 ms sound delay). How many voices the BASSMIDI synth plays before gaps are heard.

| Machine and setting | Voices | Note | |
|---|---|---|---|
| Companion app on the G6, "keep block" off | about 7,000 | no gap; the worst block nears the delay | ██████████████ |
| Companion app on the G6, default (on) | about 2,500 | above that, notes are held back or dropped; no gap | ███████ |
| PC synth app | at least 1,000 | no gap, 16 % of render time | ██ |

- The PC figure is a floor, not a limit: the synth app's voice limit stops at 1,000, so the test could not go higher. It is judged by its share of render time instead of gaps.
- A straight-line guess puts 100 % near 6,000 voices on the PC; that is an estimate only, not measured.

**Two further voice figures**, from the synths part of the technical record:

| Synth | Voices at once (a voice is one note sounding) |
|---|---|
| Built-in Sonivox synth on the PC | 9,786 used about half of one processor core; all 65,535, the highest limit, can sound at once, but one core then needs several times longer than the music lasts |
| BASSMIDI companion (the separate synth app for Android) on the Sony | plays without sound gaps up to 3,500 (the highest clean limit is set at 3,000) |

Details: [the technical record](DEVICE_MEASUREMENTS.md#how-many-voices-each-synth-can-sound-before-gaps-11-20), for the Sony [Sonivox voices before gaps, Sony against G6](DEVICE_MEASUREMENTS.md#sonivox-voices-before-gaps-sony-against-g6-11-22), and for the two further figures [Part 3 (synths)](DEVICE_MEASUREMENTS.md#part-3-synths-built-in-sonivox-bassmidi-the-synth-apps).

## 12. Burst options (11-20 to 11-25)

How much of real time the built-in synth needs to render user file 1 from 1:58 to 2:10 (the burst), with three possible changes. Lower is better; 100 % is the limit for keeping up.

**Decided on 11-25, after a listening comparison in which all the burst recordings sounded the same: change (a) alone is built in, on every platform. (b) and (c) are not.**

The three changes, and the number each adds to the names of the listening files:

| Change | What it does | Number in the listening file names |
|---|---|---|
| (a) | A cheaper rule for which voice to cut when a new note needs one and all are busy: the oldest voice already released (the key let go), by start order; if none, the oldest voice still held | 2 |
| (b) | Released voices fade out 4 times faster | 4 |
| (c) | Picks the same voice as before (identical sound) with a search written without branching; meant to be faster, measured slower | 1 |

- The changes switch on only while all voices are busy and the synth is behind (rendering takes longer than the sound lasts, and voices are being cut). Otherwise the sound is unchanged.
- The listening files are named "flags" plus the sum of the changes switched on: flags0 = before (nothing on), flags1 = (c), flags2 = (a), flags3 = (a) + (c), flags5 = (b) + (c), flags7 = all three.
- The first clips were clipped (too loud, distorted), so limited, level-matched clips (names ending "-limited.wav") were the ones to judge.

**The burst, test build: % of real time, median of 3 runs, one core; best first by the Sony's average.** How much rendering time each combination needed on the Sony and on the PC.

| Variant | Listening file | Sony 11-22: average | Sony 11-22: worst second | PC 11-22: average | PC 11-22: worst second | PC 11-20: average | PC 11-20: worst second |
|---|---|---|---|---|---|---|---|
| (a) + (c) | flags3 | 128 % | 753 % | 289 % | 1,687 % | 273 % | 1,636 % |
| (a) + (b) + (c) | flags7 | 134 % | 894 % | 263 % | 1,535 % | 249 % | 1,458 % |
| Before (nothing on) | flags0 | 816 % | 6,277 % | 1,146 % | 8,996 % | 1,093 % | 8,466 % |
| (b) + (c) | flags5 | 1,082 % | 8,146 % | 1,064 % | 8,327 % | 1,005 % | 7,885 % |
| (c) | flags1 | 1,158 % | 8,323 % | 1,268 % | 9,735 % | 1,188 % | 9,227 % |

- Take from it: (a) is the big win (Sony worst second 6,277 % down to 753 %); (b) alone barely helps; (c) alone is slightly worse.
- The Sony gives the same order and the same size of effect as the PC. With nothing on, the Sony is faster than the PC limited to one core (816 % against 1,146 %); with (b) + (c) it is about 2 % slower.
- Read with care: the PC on 11-22 was not perfectly idle (4 to 14 % processor use beforehand); its numbers are 5 to 8 % slower than on 11-20 for every variant, probably for that reason.
- Conditions: the PC on 11-20 was quiet; on 11-22 it ran the same test build. The Sony ran the phone build, offline, with nothing playing.
- The output of "before" and of (c) was identical in every run and on both machines; the other three were stable across runs.

**Sony again on 11-23, now also (a) without (c)** (same method, median of 3 runs). This run added (a) without (c), the combination that was later built in.

| Variant | Burst average | Worst second |
|---|---|---|
| (a) + (b) | 111 % | 720 % |
| (a) alone (the one chosen) | 114 % | 670 % |
| Before (nothing on) | 783 % | 6,026 % |
| (c) alone | 1,112 % | 7,982 % |

- Leaving (c) out of (a) makes the burst about 11 % faster (114 % against 128 %) with the same sound (the audio came out bit for bit the same).
- The PC repeat of these four was still to be run when this was written.

**The whole song (131 s), % of real time.** The same comparison over the whole song instead of the burst alone.

| Variant | Sony (11-22) | PC (11-20, one run each) |
|---|---|---|
| Before (nothing on) | 82 to 93 % | 105 % |
| (a) + (b) + (c) | 25.5 to 27.9 % | 57 % |

**How much slower (c) alone was than "before"**, on each machine and date:

| Where and when | (c) slower by |
|---|---|
| PC, 11-20 | 9 % |
| PC, 11-22 | 11 % |
| Sony, 11-22 and 11-23 | 42 % |

**Why (c) is slower**

- The synth only searches for a voice to cut when every voice is busy, and then each search looks at all 65,535 voices with none free (706,654 searches up to second 131).
- The old search skips the rare cases with checks the processor predicts correctly almost every time. (c) removed those cheap checks but does the rare work for every voice (about 39 processor instructions per voice instead of about 23 on the PC) and makes each voice wait for the previous one's result.

**What was built in (11-25)**, question by question:

| Question | Answer |
|---|---|
| Where | The built-in synth on every platform that uses it: Windows (including the XP and Windows 98 builds), Linux and Android share one engine. |
| When it acts | While every voice is busy and the synth is behind. "Behind" means the hand-over plus mixing time of the last 17 blocks (about 0.1 s of sound) is longer than that sound, and a voice was cut in those blocks. |
| What it does then | Cuts the voice that started longest ago among the released ones, else the longest-held one, taken from a queue of note starts instead of comparing every voice. |
| What stays the same | In every other case, and so in every song that never fills all voices, the choice and the sound are exactly what they were. |
| How that was checked | The audio came out bit for bit the same before and after on four songs, and 583,155 synth checks pass. The burst song rendered to second 131 with the built-in code gave exactly the audio measured on the Sony for the flags2 variant. |

- The audio of a burst still depends on the machine's speed, because the rule switches on only while the machine is behind.

Details: [technical record](DEVICE_MEASUREMENTS.md#burst-options-test-build-quiet-pc-11-20) and [burst options: details](DEVICE_MEASUREMENTS.md#burst-options-details-moved-from-the-summary-12-13).

## 13. The Windows XP self-test: this PC (11-20)

The self-test is the check package made for Windows XP; this is its timed part run on this PC (Xeon, 32-bit programs under Windows 10). The table shows how long each part took on a quiet and a busy PC. Lower is better.

| Part | Quiet PC | Busy PC (1:47 PM) | Quiet PC faster by |
|---|---|---|---|
| 32-bit release build | 21.6 to 22.3 s | 47.4 s | about 2.2 times |
| Larger self-test run (14 test songs and more samples; the run used to compare builds with and without SSE2, a set of processor instructions that a Pentium 4 has) | 6.2 to 7.2 s | 21.1 s | about 3.3 times |
| Both together | about 28 s | - | - |

This is this PC's half only; the Pentium 4's half waits for the same package to be run on it.

Details: [technical record](DEVICE_MEASUREMENTS.md#windows-xp-self-test-timed-part-on-this-pc-11-20).

## Sources and method

- Most figures come from [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md); its section ["Where each section came from"](DEVICE_MEASUREMENTS.md#where-each-section-came-from) lists the source of each.
- The December figures (section 6 and the KDMAPI and Direct WinMM engine figures in section 4) come from the [speed history](OPTIMIZATION_SCAN_P11.md), entries 12-05 to 12-12, which also hold the 12-09 shortcut tables. The FM group step's sending rates and 32-bit worst lag come from internal measurement notes of 12-11.
- Internal names behind some lines: the October send change in section 6 is Milestone 7; the old-app comparison in section 9 is prompt 14; the audio checksum shared by the built-in burst rule and the Sony's flags2 render (section 12) is d25ba0af2c3827bb.
- On 12-13 detail that a shortened version of this page had moved to the technical record was brought back here; the technical record keeps its copy in "Burst options: details moved from the summary (12-13)".
- On 12-13 the page was put in a reading order: context and how the player works first, then the evidence, what can be done, and the specialist detail last. Nothing was removed and no figure changed.
