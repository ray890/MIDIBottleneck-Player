# Real-device measurements: technical record

Notes for readers: the test songs are private and are called "user file N" here (sizes are given where they matter). winmmwrp, named in several tables, is a third-party replacement for Windows' WinMM library that was installed separately on the test PC; it is not part of the player and is not distributed with it. "Internal development notes" are working notes that are not part of the public source.

Updated together with [MEASUREMENTS_SUMMARY.md](MEASUREMENTS_SUMMARY.md), the short readable version with ranked tables. When a number changes here, the summary is updated in the same change.

What this is: every speed, timing and memory measurement of the MIDIBottleneck player, v1 (the .NET version 1.0.44) against v2, on the development PC, test PCs and phones. Facts only; design decisions are in the register. Where a section is superseded by a newer measurement it says so, and the older numbers are kept in Part 6 for the history.

Reading notes: "events per second" counts MIDI messages sent; "million events per second" is often written M/s. "Quiet PC" means the development PC (Xeon W-11855M, 6 cores, 12 logical processors, 63 GB, Windows 10) with almost nothing else running; "busy PC" or "under load" means other programs (builds, other sessions) were running, which makes the numbers lower and noisier. The user's own songs are called "user file 1, 2, 3"; file 1 is 39.6 MB (10.4 million events), file 2 is 809 MB (227 million events), file 3 is 1,849 MB (485 million events).

## Contents

Dates in headings are month-day, 2026. GitHub's outline button (top right of the file view) lists every section.

- [Part 1. Loading, memory and start-up](#part-1-loading-memory-and-start-up)
- [Part 2. Playback speed and timing](#part-2-playback-speed-and-timing)
- [Part 3. Synths (built-in Sonivox, BASSMIDI, the synth apps)](#part-3-synths-built-in-sonivox-bassmidi-the-synth-apps)
- [Part 4. Devices, operating systems and phones](#part-4-devices-operating-systems-and-phones)
- [Part 4a. Measurements of 11-22](#part-4a-measurements-of-11-22)
- [Part 5. Method: how the numbers were measured](#part-5-method-how-the-numbers-were-measured)
- [Part 6. History: older numbers kept for the record](#part-6-history-older-numbers-kept-for-the-record)
- [Part 7. Internal details (tools, commands, per-run notes)](#part-7-internal-details-tools-commands-per-run-notes)

## Part 1. Loading, memory and start-up

### Loading and memory, v1 against v2 (quiet PC, 10-16)

Measurement tool, x64, `-LoadOnly` (results `device-test\results\20261016-063349` and, for v1 on file 3 with the memory check overridden, `20261016-065717`; the tool's own check had skipped v1 on file 3 because it estimated 58 GB, but the real peak was 22.3 GB, so the estimate is far too cautious).

| file | v1 load | v2 load | faster | v1 peak memory | v2 peak memory | less |
|---|---|---|---|---|---|---|
| user file 1 (40 MB) | 5.75 s | 0.30 s | 19 times | 776 MB | 241 MB | 3.2 times |
| user file 2 (809 MB) | 204.7 s | 6.94 s | 29.5 times | 13,348 MB | 5,229 MB | 2.6 times |
| user file 3 (1,849 MB) | 598.7 s | 15.46 s | 38.7 times | 22,336 MB | 11,182 MB | 2.0 times |
| 8-million-event fixture, x64 (`footprint-measure`, 7 runs) | 5,518 ms | 484 ms | 11.4 times | 761 MiB | 220 MiB | 3.5 times |
| 8-million-event fixture, x86 | 7,526 ms | 678 ms | 11.1 times | 636 MiB | 219 MiB | 2.9 times |

Cross-checks from the players themselves (the player's load includes building its window state, so it is a little longer than the tool's):

| | v1 | v2 |
|---|---|---|
| user file 2, player load (two loads each) | 191.7 s and 199.9 s | 7.6 s both times (about 25 times faster) |
| user file 3, player load | 515.4 s and 514.7 s | 22.1 s and 21.9 s (about 23 times faster) |
| user file 3, free memory after load (PC with 63.2 GB, about 47 GB free before) | 25.8 GB (about 22 GB used) | 37.4 GB (about 10 GB used) |
| user file 2, first tool load (3:35-5:20 AM series) | 174.0 s, 14,176 MB | 6.8 s, 5,229 MB |

### Loading and memory on the build of 12-07 (quiet PC, Balanced, 12-07)

Measurement tool built from the source change, `--load-only 1`, each file opened in place, three rounds one after another (results internal development notes; the run started at 10:54 AM with the whole-PC CPU at 3 %, power plan Balanced read at the start and the end). v1 was not run again. Peak memory is the tool's peak private bytes. The last column repeats v2's 10-16 row from the table above; the two days differ in build and in everything merged since, so it is a then-and-now view, not the gain of one change.

| file | build | load, rounds 1, 2, 3 | peak memory, rounds 1, 2, 3 | v2 on 10-16 |
|---|---|---|---|---|
| user file 1 (40 MB, 10.4 million events) | x64 | 0.12, 0.12, 0.11 s | 124.6, 120.0, 127.8 MB | 0.30 s, 241 MB |
| user file 2 (809 MB, 227 million events) | x64 | 1.26, 1.10, 1.09 s | 2,219.8, 2,218.7, 2,219.6 MB | 6.94 s, 5,229 MB |
| user file 3 (1,849 MB, 485 million events) | x64 | 2.79, 2.34, 2.30 s | 4,738.9, 4,739.2, 4,738.7 MB | 15.46 s, 11,182 MB |
| user file 1 | x86 | 0.19, 0.19, 0.19 s | 123.4, 123.4, 123.4 MB | not measured on 10-16 |

User files 2 and 3 were not loaded in the x86 build on 12-07. The player's own load (with its window state) was not timed on 12-07.

With both players holding user file 2 at once, 29.9 GB were free. v1's load of file 2 varied from 174 s to 205 s between runs. Start-up and the other builds (x86, XP, XP-IA32) are further down and in `XP_COST_LOG.md`. No paging trouble was seen.

### Loading: version 2.0.0 against 3.0.0 (12-25)

PC: Xeon W-11855M (6 cores, 12 threads), 63 GB, Windows 10, power plan Balanced; the processor was quiet just before the runs. Tool: `midibn-load-flow` (x64), which inspects and loads a song as the player does and plays nothing: once as built on 10-25 with the loading code of version 2.0.0, once from the final build of 3.0.0. Each song was loaded four times by each version, by turns (old first, then new first). The files are large and were read again and again, so most of them probably came from memory and not from the disk (not checked). Times are the middle of the four loads, with the range; memory is the peak of private bytes.

| Song | 2.0.0 | 3.0.0 | Faster | Memory 2.0.0 | Memory 3.0.0 |
|---|---|---|---|---|---|
| 484.6 million events (1,849 MB) | 20.9 s (20.7 to 22.1) | 3.8 s (3.5 to 4.6) | 5.5 times | 11,181 MB | 4,743 MB |
| 349.2 million events (1,332 MB) | 13.5 s (13.5 to 15.4) | 5.1 s (5.1 to 5.8) | 2.6 times | 8,022 MB | 3,406 MB |
| 159.1 million events (557 MB) | 6.6 s (6.6 to 6.6) | 1.2 s (1.1 to 1.3) | 5.5 times | 3,660 MB | 1,567 MB |
| 119.5 million events (456 MB) | 4.8 s (4.8 to 4.9) | 1.8 s (1.7 to 2.5) | 2.8 times | 2,746 MB | 1,185 MB |
| 17.0 million events (63 MB) | 0.47 s (0.47 to 0.48) | 0.16 s (0.15 to 0.16) | 3.0 times | 395 MB | 193 MB |

The player's own load is a little longer than the tool's, because the window is built as well. The sections below measured single changes on other days, some on a busy PC; their times are not to be compared with these.

### Loading in parallel (11-17)

PC: Xeon W-11855M (6 cores, 12 threads), 63 GB, Windows 10. Other programs (several development sessions, a browser, Task Manager) were running; 35 to 39 GB of memory were free during the user file 3 runs. Runs alternate between "old" and "new" so both saw the same conditions. "Old" is the program before prompt 019 (one thread, one small memory block per 2,048 events); "new" is the finished change with automatic threads. Times in seconds; memory in MB (peak private bytes). "Release" is the time to throw the loaded song away afterwards. Measured 5:33 to 6:10 AM EST, 17 November 2026, with a load-only measuring program.

| File | Way | Whole load (3 runs) | Track parsing | Merge and indexes | Release | Peak memory |
|---|---|---|---|---|---|---|
| user file 1 (10.4 million events, 22 tracks) | old | 0.75, 0.74, 0.75 s | 0.47, 0.45, 0.46 s | 0.29, 0.29, 0.28 s | 0.05 s | 241 MB |
| user file 1 | new | 0.44, 0.47, 0.52 s | 0.16, 0.18, 0.23 s | 0.28, 0.29, 0.29 s | 0.04 s | 257 MB |
| user file 3 (484.6 million events, 1,697 tracks) | old | 41.1, 48.8, 41.9 s | 22.1, 28.3, 23.5 s | 18.9, 20.5, 18.5 s | 68.1, 16.1, 16.1 s | 11,182 MB |
| user file 3 | new | 24.8, 25.1, 22.8 s | 5.8, 6.9, 5.5 s | 19.0, 18.2, 17.3 s | 6.1, 20.9, 2.7 s | 11,211 MB |

User file 1 loads about 1.6 times faster (about 0.28 s saved) and uses 16 MB more memory. User file 3 loads about 1.8 times faster (about 19 s saved) and uses 30 MB more memory (0.3 percent); releasing it is usually several times faster. The release time varies a lot from run to run on this busy PC in both ways (it is mostly the system returning 11 GB of memory pages); with the new way the program itself does almost nothing then. Files with many small tracks (synthetic test files, not committed): 65,535 tracks of 20 events: old 1.65 to 1.90 s, new 1.07 to 1.17 s; 5,000 tracks of 3,000 events: old 3.88 to 4.68 s, new 3.51 to 3.79 s; peak memory up 8 to 18 MB and 2 to 6 MB.

What the first part's "much slower merge" really was: the first part reported that user file 3 took many minutes after the parallel parse. A sampling profiler built into the measuring program showed the load itself was already faster (28 s instead of 49 s); the minutes were spent afterwards freeing the 236,000 separate 48 KB memory blocks of the loaded song (nearly all samples were inside the Windows heap's search of its free-block lists, which the parse on several threads leaves much longer). Freeing them during the merge (a first attempt) made the merge itself slow the same way, so the fix keeps the records out of those lists altogether (DD-454).

How the identical result was checked: the parity checker passed on x64 with automatic threads and again with 3 threads and a 2,048-byte read-ahead window; the same check (without the large fixture) passed in the 32-bit x86 build and in both Windows XP builds (run on Windows 10), and after the second part again on x64 and the XP build without SSE2 with the large 8-million-event fixture and the large routing model. The summary load trace (SHA-256 digests of every event, every tempo change and both indexes) of user files 1 and 3 is identical with one thread and with automatic threads. Not yet run on a real Windows XP computer. The merge and index pass (more than half of the load time of user file 3) was not changed in this part; see the next section.

### Loading: the merge on several threads (11-19)

Measured on the development PC (other builds running): the large dense test file (1.65 billion events, 4,393 tracks) wall time 36.0 to 36.5 s down to 14.1 to 15.4 s, merge 27.6 to 28.9 s down to 5.6 to 6.8 s, CPU time 68 to 71 s up to 77 to 87 s, peak private memory 38,131 MB up to 38,447 MB (+0.8 %). User file 3 (485 million events): 8.8 to 9.1 s down to 3.1 to 3.2 s, peak +86 MB (+0.8 %). User file 1 (10.4 million events, below the threshold): unchanged. (These user file 3 times are much lower than in the section above. The two sets were measured on different days, with different builds and a different PC load, and the drafts do not explain the gap, so do not compare them directly.)

Follow-up after review, synthetic files (64 tracks, 38.4 million events; 18 November about 11:30 PM, other programs keeping the PC busy): with 128 long SysEx messages the merge took 0.88 to 1.70 s before (one thread: 0.70 to 1.00 s) and 0.18 to 0.19 s after; with 1,920 of them 0.33 to 0.45 s before and 0.18 to 0.34 s after; without any, unchanged (0.139 to 0.179 s before, 0.142 to 0.164 s after, 8 runs each). Same digest of every record before and after. Memory kept after loading: the spare slice is now freed (synthetic files 894 MB down to 886 MB, the same as the one-thread merge; user file 3 11,294 MB down to 11,190 MB; peak unchanged at 11,298 MB). Freeing it takes about 0.05 s: user file 3 over 10 alternated loads each (19 November about 12:07 AM, PC 13 to 41 % busy): wall time median 3.38 s before, 3.40 s after (ranges 3.11 to 3.78 s and 3.22 to 4.05 s), merge stage median 1.72 s before, 1.77 s after.

Tried and not adopted: software prefetch of the next records and of the write slot (no measurable gain); slices of a 64th of the song (peak memory +1.2 GB); slices of a 256th (memory +157 MB but merge 8.7 s instead of 6.4 s). The first version split slices only at tick boundaries; the large dense test file has a few ticks holding about 100 million events, which made two slices of over 110 million events and +2.7 GB of memory; slice ends are therefore exact (tick, track) positions.

The measuring tool (`midibn-device-measure`) now loads with the player's own helper threads; before, it loaded on one thread only, so its load times were slower than the player's. The large dense test file with `run --load-only 1` (18 November about 10:45 PM, other builds running): 102.2 s before, 35.0 s after; peak private memory 38,126 MB to 38,444 MB. The tool's time is about 20 s longer than the loader's own timing for the same file (14.5 s); it also includes preparing the song for playback, and the XP test runs were busy at the same time. Where those 20 s go was not measured.

### Loading: the merge on several threads, second part (11-19)

Developer PC (12 logical processors, 8 merge threads), x64 Release, other helpers' builds running (processor 24 to 100 percent busy just before each load), three alternated rounds; generated songs only (34.1 million silent controller events each, made for this; not user files). "2,000 tracks, wall": 2,000 alike tracks with one tick near the start holding 500,000 events. "2,000 tracks": the same without that tick. "20,000 tracks, wall": 20,000 alike tracks with the same 500,000-event tick. "20,000 tracks, wall, offsets": as before, but each track starts with 0 to 255 events of its own, so the tracks are not exactly alike.

| Song | Merge before (s) | Merge after (s) | Merge on one thread (s) | Processor time before / after (s) | Slices cut back before / after |
|---|---|---|---|---|---|
| 2,000 tracks, wall | 4.1-7.0 | 2.6-2.8 | 9.8-10.4 | 21.7-23.1 / 11.9-12.4 | 123 / 2 of 128 |
| 2,000 tracks | 4.8-6.2 | 2.8-5.1 | 9.0-14.1 | 21.4-23.0 / 11.9-12.9 | 124 / 1 of 129 |
| 20,000 tracks, wall | 16.9-22.4 | 7.8-8.9 | 28.8-33.0 | 103-118 / 34-35 | 127 / 16 of 128 |
| 20,000 tracks, wall, offsets | 22.3-48.2 | 6.9-15.1 | 30.0-36.8 | 117-137 / 33-39 | 127 / 18 of 128 |

Peak memory the same before and after (within 20 MB of 1,165 MB and 1,900 MB). One earlier single load of the "20,000 tracks, wall" song while a build ran took 71.7 s to merge before (one thread 37.6 s), so on a busy PC the old behaviour could be slower than the one-thread merge.

Each fix alone (single loads, busy PC): planning from the real end only: "2,000 tracks, wall, offsets" merge 8.5 s down to 3.0 s (127 down to 3 slices cut back), but "20,000 tracks, wall" stayed slow (58 s, 120 slices cut back), because the alike tracks' steps alone made nearly every slice too big; the spread offsets fixed that.

No change on songs with few tracks: the two 64-track generated files of a later development step (38.4 million events, with and without long SysEx), three alternated rounds each: merge 0.26 to 0.33 s before, 0.26 to 0.29 s after, same digest.

### Other players: load time and memory (quiet PC, 11-20)

Quiet PC (a WSL idle process was running; CPU 3 to 27 % at the start), 4:16 to 4:42 PM and 6:13 to 6:27 PM. Songs opened in place, read only, in the Windows file cache (warm): a 25 KB ordinary song ("user file 8"), user file 1 (39.6 MB) and user file 4 (241 MB, about 60 million events; numbering added 11-20). MIDIBottleneck x64 was started with `--position 3880,1133 --open`; ready = its file line shows "N events", polled every 50 ms, time from process start (so it includes start-up). PFA viz, BPFA and PFA 1.1.0 ignore a file on the command line: File > Open (or Ctrl+O), path typed or pasted; time from pressing Open until the working set stayed within 2 % for 1.5 s (the 1.5 s subtracted); approximate, BPFA the least certain (it reads ahead in the background). Kiva: real mouse click on Continue; time from the click to its main window. TMIDI64: 8.3 short path on the command line. vanBasco's: command line. Peak memory = PeakWorkingSet64. Free memory never below 42.9 GB.

| Program | Song | Load time | Peak memory |
|---|---|---|---|
| MIDIBottleneck x64 (KDMAPI) | user file 8 | 0.26 s (0.18, 0.26, 0.27) | 37 MB |
| MIDIBottleneck x64 | user file 1 | 0.33 s (0.33, 0.33, 0.35) | 280 to 292 MB loaded; 511 MB after playing |
| MIDIBottleneck x64 | user file 4 | 3.80 s (3.74, 3.80, 3.90), includes its large-memory warning (about 2.6 s, Continue clicked at once) | 1,429 MB |
| PFA viz AVX2 | user file 8 | about 0.5 s (one run) | 781 MB |
| PFA viz AVX2 | user file 1 | about 1.0 s (0.95, 0.99, 1.02) | 1,068 to 1,180 MB |
| PFA viz AVX2 | user file 4 | about 3.0 s (one run) | 3,464 MB |
| BPFA 2.1.0 | user file 8 | about 2.2 s (one run) | 505 MB |
| BPFA 2.1.0 | user file 1 | about 2.9 s (4.0, 2.9, 2.0) | 647 MB; 679 MB after playing |
| BPFA 2.1.0 | user file 4 | about 5.4 s (one run) | 829 MB |
| Kiva 1.1.14 (KDMAPI) | user file 1 | about 1.2 s | 1,332 MB |
| Kiva | user file 4 | about 3.3 s | 4,491 MB |
| TMIDI64 2026 (winmmwrp) | user file 1 | about 1 s (playing within about 1 s) | 303 MB |
| TMIDI64 | user file 4 | about 1 s (playing within 12 s) | 494 MB |
| PFA 1.1.0 (winmm.dll link to OmniMIDI) | user file 1 | about 2.2 s | 1,672 MB (after playing) |
| PFA 1.1.0 | user file 4 | about 6.5 s | 6,548 MB |
| vanBasco's 32-bit | user file 1 | about 1.5 s (playing at once) | 345 MB |
| vanBasco's | user file 4 | 20 s or less (playing within the 20 s poll; not timed more finely) | 726 MB |

MIDITrail 64: not measured; its own box "KDMAPI ERROR: Failed to initialize KDMAPI! Press OK to quit." appeared at once (twice); nothing was changed (the winmm.dll next to it is a third-party WinMM-to-KDMAPI replacement). The MIDIBottleneck 0.33 s here includes process start; the load tool in the next section gives 0.12 s for the same song without it.

### Other players in the burst (quiet PC, 11-20)

User file 1, the burst at about 1:48 to 2:23 (first run) or 1:55 to 2:15 (second). Other programs: their own on-screen clock read from two pictures about 20 s apart (good to about 0.1 s; vanBasco's shows whole seconds). This shows only whether the song clock kept pace; a program that skips events looks on time, and none of these shows a lateness figure. Only MIDIBottleneck's lag is measured to the millisecond.

| Program | Result |
|---|---|
| MIDIBottleneck | 1:48.5 to 2:11.55 in about 23 s; 0 dropped, maximum rate 2,207,291 events/s, maximum lag 2.454 ms, effective speed 99.4 % |
| BPFA 2.1.0 | clock 2:03.1 to 2:23.1 in 20.09 s of wall time; up to 21,047 notes/s, polyphony 347; its "EventSkip" setting was on as found (it drops quiet notes) |
| Kiva 1.1.14 | 1:55.5 to 2:13.6 in 18.04 s; 61 FPS, up to 5,698 notes/s, polyphony up to 342 |
| TMIDI64 2026 | 2:03 to 2:21 in 18.06 s; about 140,000 events/s |
| vanBasco's | 1:58 to 2:17 in 19.0 s |
| PFA viz AVX2 | not measured: after 36 quick skip-forward commands its clock stopped at 2:00.1 for over 35 s (CPU idle). BPFA froze the same way and played normally after Stop, Play and skips 250 ms apart |
| PFA 1.1.0 | not kept up: after a seek to 1:51.2 its clock ran 13.7 s of song in 18 s, then stood still at 2:04.9 for over 15 s |

The burst was not played for user file 4 by any program. Windows: PFA viz and BPFA open on the 4K screen from their shared Config.xml, so each was moved to 3880,1133 within about 0.1 s by process ID; Config.xml unchanged (programs ended by process ID).

### Load time against song size (quiet PC, 11-20)

About 6:32 to 6:39 PM. Measured with `midibn-load-flow.exe` (the integ5-x64 build of 3:24 PM), which runs the player's own load flow (inspection pass, then parse; the large-file question answered "continue" by itself) in a fresh process with no window and prints its own timers. Median of 3 timed runs after 1 warm-up, files in the cache, opened in place. This replaces a first attempt that timed the parse only (the 3.80 s player figure above is inspection plus parse and matches the 4.3 s here). Songs: user file 1; user file 4 (241 MB); user file 5 (370 MB); user file 6 (477 MB); user file 7 (1,332 MB); the 1.65-billion-event test song (6.6 GB) (one run only). Raw rows are in the private run notes.

| Song | MB | Events | Flow (wait) | Inspection | Parse | Peak memory |
|---|---|---|---|---|---|---|
| user file 1 | 39.6 | 10,385,604 | 0.12 s | 0.00 s | 0.12 s | 259 MB |
| user file 4 | 230 | 60,330,355 | 4.31 s | 2.92 s | 1.36 s | 1,406 MB |
| user file 5 | 370 | 97,974,849 | 1.07 s | 0.43 s | 0.65 s | 2,295 MB |
| user file 6 | 477 | 124,924,454 | 2.51 s | 1.27 s | 1.27 s | 2,902 MB |
| user file 7 | 1,332 | 349,208,862 | 13.24 s | 6.96 s | 6.29 s | 8,095 MB |
| Large dense test file (6.6 GB, 4,393 tracks) | 6,299 | 1,651,133,528 | 21.81 s | 8.55 s | 13.26 s | 38,350 MB |

Free memory never under 11.6 GB (the large dense test file run).

How events are spread (a read-only scanner that counts every track event, so 20 to 2,000 more than the loader's count; time bins are song ticks in 4-beat bins, not seconds):

| Song | Tracks | Largest track share | Densest 4 beats against average | Share of events per 10 % of the song, first to last |
|---|---|---|---|---|
| user file 1 | 22 | 32 % | 29 times | 1, 2, 3, 3, 5, 25, 3, 7, 28, 24 |
| user file 4 | 7 | 37 % | not meaningful (tick range extremely long; the bins ran out) | 79, 1, 1, 1, 1, 1, 1, 1, 1, 16 |
| user file 5 | 479 | 3.4 % | 20 times | 4, 5, 6, 5, 6, 21, 6, 9, 25, 14 |
| user file 6 | 19 | 23 % | 74 times | 2, 2, 5, 5, 16, 16, 21, 26, 1, 7 |
| user file 7 | 8 | 47 % | 4 times | 6, 6, 10, 9, 11, 22, 4, 3, 8, 20 |
| Large dense test file | 4,393 | 3.8 % | 41 times | 1, 6, 17, 3, 13, 3, 7, 49, 0, 0 |

Why user file 4 is slower than user file 5: the inspection pass splits work by track, so it is limited by the largest track (user file 5: 479 tracks, largest 3.3 million events, 0.43 s; user file 4: 7 tracks, one of 22.5 million events, 2.92 s; per million largest-track events 0.13 s against 0.04 s for user file 7). Its bunched events probably add to it (a guess, not tested). Parse is close to even (about 0.02 s per million events; 0.008 for the large dense test file). Memory about 23 bytes per event.

### Start-up time, memory at rest and program size (quiet PC, 10-16)

Player start-up, visible on the test monitor (opened there with the new test option `--position`), 7 runs after one warm-up, medians (ranges for the total). v1's start-up was not measured in this session.

| build | launch to program entry | entry to window shown | entry to first idle | total, launch to first idle | working set | private memory at idle |
|---|---|---|---|---|---|---|
| x64 | 60.0 ms | 109.3 ms | 111.7 ms | 173.7 ms (162.0-191.5) | 18.0 MiB | 4.3 MiB |
| x86 | 73.3 ms | 118.8 ms | 120.8 ms | 195.6 ms (189.1-210.8) | 17.8 MiB | 4.3 MiB |
| xp (SSE2) | 68.7 ms | 119.6 ms | 122.7 ms | 194.9 ms (182.2-208.1) | 17.8 MiB | 4.3 MiB |
| xp-ia32 | 70.5 ms | 114.0 ms | 116.1 ms | 190.4 ms (172.0-206.7) | 17.7 MiB | 3.9 MiB |

Load flow as the player runs it (8-million-event fixture, inspection pass forced; 7 runs): x64 619 ms (inspection 139, parse 480), x86 867 ms, xp 1,014 ms, xp-ia32 1,034 ms; peak private memory 219-220 MiB in all four. Executable sizes (KiB, `midibn-win32` / `midibn-perf`): x64 1,669 / 728; x86 1,457 / 619; xp 1,557 / 730; xp-ia32 1,548 / 725 (these builds also contain the later features, which is why they are larger than at DD-059's measurement). The IA32 against SSE2 figures are in `XP_COST_LOG.md`.

### The cost of refreshing the window (quiet PC, 10-16)

60 Hz monitor, 5 runs of 14.5 s each, the 8-million-event fixture playing on output None, Balanced, CPU load before 8.7-17.1 %, clock 139-146 %. Medians, with ranges:

| scheme | updates in 14.5 s | mean interval | p99 interval | maximum interval | UI-thread CPU | UI time per update |
|---|---|---|---|---|---|---|
| old plain 16 ms timer | 575-594 | 25.6 ms (p50 30.5) | 40.5 ms | 41.6-46.7 ms | 187.5 ms (94-359) | 0.15 ms |
| display pacing (v2 default) | 899-900 | 16.667 ms | 17.5 ms | 17.9-23.8 ms | 718.8 ms (688-859) | 0.086 ms |
| display pacing capped at 60 | 899-900 | 16.667 ms | 17.5 ms | 18.6-24.7 ms | 843.8 ms (734-922) | 0.085 ms |
| precise 60 per second timer | 899-900 | 16.666 ms | 17.6 ms | 19.7-24.3 ms | 421.9 ms (359-516) | 0.078 ms |
| precise 144 per second timer | 2,157-2,162 | 6.947 ms | 7.7 ms | 11.6-15.4 ms | 562.5 ms (359-1,188) | 0.067 ms |

On a 60 Hz screen display pacing and the 60-per-second timer are equally smooth (p99 within 0.1 ms) and the cap changes nothing. The UI thread's cost with display pacing is about 700-850 ms in 14.5 s: about 5-6 % of one logical processor and under 0.5 % of the PC. The old plain 16 ms timer, measured here, ticked about 40 times a second in uneven steps (mean 25.6 ms, p99 about 40 ms), fewer than the 64 per second the first description assumed. Recommendation recorded for the user: no 60 Hz cap (the cost is trivial); this goes to the user as a question in the handoff. A 144 Hz monitor was not available.

### Adaptive display rate and silent fixtures (10-17)

The costs of one live update and the tier behaviour (DD-109) are listed in that entry. The silent fixtures (`tools/device/make-silent-fixture.ps1`, written under `v2/out/tool-data/fixtures-silent/`, never committed) have no Note On: light (2,000 events/s, 45 s), medium (200,000/s, 30 s) and heavy (3,000,000/s, 10 s, 30 M events); `-Rate R -Seconds S` makes one custom file.

### Analysis freeze and touch checks (11-04)

Tempo change with Analysis open (two fixtures; tempo 150, 50, 400 and 100 %): before the fix the analysis never finished and closing took 5,005 ms; after, it finishes within 8 s, and the whole test program went from 28 s to 2.7 s. Real injected touch on Internal Display: an Analysis drag of 150 / 300 px moved the view exactly 150 / 300 px of song (450 clamped at the start); a Channels drag of 70 px gave +8 (before: 115 or stuck, depending on the run). Not measured: the two real touch drivers (ELAN I2C digitizer, CVTouch infrared overlay).


## Part 2. Playback speed and timing

### v1 against v2 on generated files: throughput and lateness (quiet PC, 10-16)

Controller messages 20-31, as in the earlier sections. "Delivered" = million events per second actually sent from first to last send. v2's null-output "over capacity" result of 25.0 equals the file's own rate (25 million events per second), so it is a lower bound for v2's engine, not its ceiling.

**Throughput (fixtures far over capacity), million events per second:**

| path | v1 | v2 |
|---|---|---|
| null (engine only) | 5.82 | 25.0 (the file's own rate; not saturated) |
| KDMAPI | 4.04 | 24.4 |
| winmmwrp copy | 4.19 | 18.5 |
| direct WinMM | not available | 17.6 |
| standard WinMM (clustered file at 1 million per second) | 0.053 | 0.057 |

Raw send ceilings (no engine, the output call alone, million calls per second): KDMAPI v1 10.7 against v2 44.9; winmmwrp v1 13.1 against v2 37.1; direct WinMM (v2) 36.9; null output v1 88.7 against v2 219.9; standard WinMM v1 0.056 against v2 0.057.

**Lateness at 1 million events per second (clustered, 3 s), 99th percentile / maximum in microseconds:**

| path | v1 | v2 |
|---|---|---|
| null | 13,050 / 15,338 | 791 / 1,903 |
| KDMAPI | 1,980 / 3,987 | 788 / 1,167 |
| winmmwrp copy | 1,941 / 2,135 | 790 / 1,056 |
| direct WinMM | not available | 793 / 1,835 |
| standard WinMM | 8,617,180 / 8,696,881 | 8,058,403 / 8,147,515 |

**At 9.5 million per second (uniform):** v1 delivers 5.80 (null), 4.09 (KDMAPI) and 4.21 (winmmwrp) and falls 1.9-3.9 s behind (p99); v2 delivers the full 9.50 on all four paths with p99 54 (null), 257 (KDMAPI), 241 (winmmwrp) and 205 (direct) microseconds and a maximum of 0.5-1.2 ms.

**At a share of each path's own measured capacity (clustered, 3 s), p99 lateness in microseconds, v1 -> v2** (capacity from the over-capacity play: null 5.82, KDMAPI 4.04, winmmwrp 4.19 million per second, the lower of the two programs):

| load | null | KDMAPI | winmmwrp copy |
|---|---|---|---|
| 50 % | 14,239 -> 776 | 2,097 -> 797 | 2,081 -> 788 |
| 80 % | 15,847 -> 784 | 3,941 -> 2,534 (one maximum of 15.6 ms) | 2,868 -> 803 |
| 95 % | 23,871 -> 804 | 11,503 -> 811 | 85,486 -> 826 |
| 115 % | 500,032 -> 776 (v2 delivered 6.70) | 319,444 -> 830 (v2 delivered 4.64 against v1 4.20) | 401,542 -> 826 (v2 4.81 against v1 4.24) |

v2's direct WinMM path (capacity 17.6 million per second), v2 only: p99 at 50 % (8.8 million per second) 1,117 microseconds; at 80 % (14.1) 40,794; at 95 % (16.8) 187,836; at 115 % (20.3) 579,155. In these single plays its sustained limit therefore lies between about 10 and 14 million events per second; nothing was investigated further.

**Direct WinMM against standard WinMM, OmniMIDI** (the Windows 10 system path delivers 0.05 million per second whatever the fixture): direct delivers the full 1.000 million per second on the clustered 1-million file (p99 793 microseconds, maximum 1.8 ms) and 9.501 on the uniform 9.5-million file (p99 205 microseconds, maximum 1.2 ms). A second OmniMIDI run (`20261016-041111`, taken while VirtualMIDISynth was busy; essentially the same): standard WinMM 0.051 whatever the fixture (p99 7.1 s on clustered-1M, 9.2 s on uniform-9.5M); direct clustered-1M 1.000 (p99 864 microseconds, maximum 1.1 ms), uniform-9.5M 9.501 (p99 316 microseconds, maximum 0.7 ms), and at 50/80/95/115 % of the null ceiling (2.0/3.2/3.8/4.6 million per second) p99 0.86-0.89 ms, maximum 1.5-2.2 ms.

**VirtualMIDISynth #1 (results `20261016-042045`; VirtualMIDISynth busy; limited by the synth, compatibility only):** direct access delivered 1.000 on clustered-1M but only 4.05 on uniform-9.5M (p99 4.0 s) and 3.996 at 115 %. No conclusion is drawn.

The earlier "section 1" and "section 3" tables (under load, v1 against v2-spinwait and v2-precise) are **superseded** for v1 against the current v2 by the numbers above; they remain as the record of the intermediate builds and of the cause of the quantized sound.

### v1 against v2 in the players themselves: Maximum lag and effective speed on user files (quiet PC, 10-16)

User file 1, passage 2:03-2:06 (2.46 million events in 3 s), already loaded, 3:21-4:00 AM. Format: Maximum lag, effective speed over the passage.

| path | start | v1 | v2 |
|---|---|---|---|
| None (engine only) | at passage | 56.9 ms, 100.0 % | 1.8 ms, 100.3 % |
| None | 10 s earlier | 51.3 ms, 106.0 % | 1.6 ms, 100.0 % |
| KDMAPI | at passage | 156.3 ms, 100.0 % | 2.1 ms, 100.0 % |
| KDMAPI | 10 s earlier | 336.9 ms, 100.0 % | 2.1 ms, 100.5 % |
| winmmwrp copy | at passage | 169.8 ms, 99.9 % | 2.9 ms, 99.8 % |
| winmmwrp copy | 10 s earlier | 126.9 ms, 100.0 % | 3.3 ms, 100.2 % |
| direct WinMM (v2 only) | at passage | not available | 2.3 ms, 100.0 % |
| direct WinMM | 10 s earlier | not available | 2.3 ms, 100.2 % |
| standard WinMM | at passage | 3,005.6 ms, 17.4 % | 2,727.5 ms, 18.2 % |
| standard WinMM | 10 s earlier | 3,077.0 ms, 17 % | 2,859.6 ms, 18.2 % |

User file 2 (a 16-million-event passage 2:13-2:18, then a 94-million-event passage 3:15-3:30; each cell "at passage, then 10 s earlier"):

| path | passage 2:13-2:18 | passage 3:15-3:30 |
|---|---|---|
| None | v1 1,669 ms (99.9 %), then 1,162 ms; v2 3.2 ms, then 2.1 ms | v1 11,041 ms (23.5 %), then 11,003 ms (27 %); v2 2.3 ms (100.4 %), then 2.3 ms |
| KDMAPI | v1 2,260 ms, then 2,224 ms; v2 2.0 ms, then 3.4 ms | v1 12,160 ms (17.8 %), then 11,837 ms (17.9 %); v2 25.3 ms (100.2 %), then 28.5 ms |
| winmmwrp copy | v1 1,979 ms, then 2,139 ms; v2 3.3 ms, then 3.1 ms | v1 11,821 ms (17.4 %), then 11,278 ms (19.6 %); v2 28.7 ms (99.6 %), then 22.2 ms (100 %) |
| direct WinMM (v2 only) | 2.3 ms, then 3.2 ms | 18.3 ms (100 %), then 29.7 ms (100 %) |
| standard WinMM | v1 6,653 ms (3.5 %), then 12,209 ms; v2 6,608 ms (4.5 %), then 12,153 ms | v1 15,229 ms, then 26,510 ms (2.5 %); v2 15,320 ms, then 26,480 ms (3.4 %) |

User file 3 (v1 alone, then v2 alone; passage 1:00-1:15, started 10 s earlier; only KDMAPI and winmmwrp were played, so that v1's 8.5-minute loads were not repeated for every path):

| path | v1 | v2 |
|---|---|---|
| KDMAPI | 12,477.8 ms, 6.5 % | 283.0 ms, 99.7 % |
| winmmwrp copy | 12,314.9 ms, 6.6 % | 417.6 ms, 99.4 % |

What the tables say:
- **Standard WinMM is the same in v1 and v2** (17-18 % speed on file 1, 2-5 % on file 2): Windows' own `midiOutShortMsg` path, about 19 microseconds per message, is the limit. That is the reason for KDMAPI, winmmwrp and v2's direct access.
- On every other path v2's lag is 1.6-3.4 ms on the lighter passages (v1: 50 ms to 2.3 s) and v2 stays at full speed on the heaviest passages, where v1 fell 11-12 s behind (file 2) or 12.5 s behind (file 3). v1's engine alone (the None path) could not keep up with the 94-million-event passage (23-27 % speed); v2's engine did, with 2.3 ms.
- Where v1 shows an effective speed above 100 % (106 % on file 1, None, 10 s earlier; 136-188 % in the power-plan runs), that is v1 catching up after falling behind.

### v1 against v2 in the measuring tool on user files (quiet PC, 10-16)

Tool runs, v1 then v2. Maximum lag in ms (the engine's own statistic) for "at passage / 10 s earlier"; then the lateness of the sampled sends at the passage start (99th percentile / maximum, ms) and the rate actually delivered during the passage.

| passage and path | Maximum lag at / earlier (v1 -> v2) | lateness p99 / max, at passage (v1 -> v2) | delivered rate (v1 -> v2) |
|---|---|---|---|
| file 1, 2:03-2:06, KDMAPI | 175.3 / 148.2 -> 3.5 / 3.2 | 147.9 / 150.5 -> 2.06 / 2.65 | 0.80 -> 0.80 million per second (the passage's own rate) |
| file 1, winmmwrp copy | 149.7 / 143.7 -> 3.9 / 2.6 | 113.9 / 116.7 -> 3.00 / 3.46 | same |
| file 1, direct WinMM (v2) | 3.7 / 3.3 | 3.06 / 3.53 | same |
| file 1, standard WinMM | 11,124 / 11,124 -> 11,108 / 11,106 | 11,011 / 11,123 -> 10,995 / 11,118 | 0.051 -> 0.054 |
| file 2, 2:13-2:18, KDMAPI | 2,087.6 / 1,912.4 -> 3.5 / 3.3 | 1,848 / 1,863 -> 1.60 / 2.57 | 3.30 -> 3.30 |
| file 2, 2:13-2:18, winmmwrp copy | 1,845.6 / 1,838.6 -> 2.9 / 2.5 | 1,882 / 1,897 -> 1.81 / 2.94 | same |
| file 2, 2:13-2:18, direct WinMM (v2) | 4.5 / 2.9 | 2.13 / 3.22 | same |
| file 2, 2:13-2:18, standard WinMM | 14,429 / 19,018 -> 14,417 / 18,845 | 14,280 / 14,426 -> 14,290 / 14,416 | 0.054 -> 0.056 |
| file 2, 3:15-3:30 (93.8 million events), KDMAPI | 18,874.7 / 18,537 -> 3.9 / 9.7 | 18,459 / 18,662 -> 2.16 / 4.01 | 3.71 -> 6.26 (the passage's own rate) |
| file 2, 3:15-3:30, winmmwrp copy | 17,534 / 18,676.7 -> 15.5 / 13.0 | 17,131 / 17,312 -> 5.15 / 7.50 | 3.92 -> 6.26 |
| file 2, 3:15-3:30, direct WinMM (v2) | 14.9 / 17.4 | 6.13 / 9.03 | 6.26 |
| file 2, 3:15-3:30, standard WinMM | 23,052 / 34,175 -> 23,047 / 34,129 | 22,790 / 23,053 -> 22,787 / 23,050 | 0.053 -> 0.054 |

The tool's Maximum lag figures differ from the players' by a few percent because the plays are separate; the tool's loads are in the loading table above.

### The build of 12-07 in the player itself on user files 1 to 3 (quiet PC, 12-07)

v2 only (x64 player built from the source change; v1 was not played again), outputs None and KDMAPI, each passage played once per round. The player was driven and its statistics read from the screen by the script `watch-passages.ps1` (see "Measuring tool options for user-file passages" below). Each play started about one second before the passage (verified start positions 2:02.078, 2:12.925, 3:14.505 and 0:59.487), which is neither the "at passage" nor the "10 s earlier" start of 10-16. Three rounds: Balanced at 11:46 AM (whole-PC CPU 29 % at the start; results internal development notes), Balanced at 12:12 PM (22 %; `ref-1207-players2`), Throttle at 12:15 PM (46 % at the start, 11 % at the end; `ref-1207-players-throttle`). The plan was read at the start and end of each round. Dropped events: 0 in every row that was read.

| file, passage | path | Balanced 11:46 AM: Maximum lag | Balanced 12:12 PM: Maximum lag, effective speed, events sent | Throttle 12:15 PM: Maximum lag, effective speed, events sent |
|---|---|---|---|---|
| file 1, 2:03-2:06 | None | 1.7 ms | 1.9 ms, 99.5 %, 2,456,413 | 6.2 ms, 99.6 %, 2,461,226 |
| file 1, 2:03-2:06 | KDMAPI | 1.5 ms | 1.3 ms, 99.8 %, 2,453,156 | 5.2 ms, 100.0 %, 2,453,205 |
| file 2, 2:13-2:18 | None | 1.6 ms | 1.5 ms, 100.0 %, 17,151,947 | 68.2 ms, 100.2 %, 17,141,318 |
| file 2, 2:13-2:18 | KDMAPI | 1.3 ms | 1.5 ms, 99.9 %, 16,972,816 | 134.8 ms, 99.9 %, 16,832,149 |
| file 2, 3:15-3:30 | None | 1.5 ms | 1.3 ms, 99.8 %, 93,917,267 | 1,507.1 ms (read by the screen reader, not confirmed), 100.0 %, 93,916,941 |
| file 2, 3:15-3:30 | KDMAPI | 1.7 ms | 1.7 ms, 100.0 %, 93,918,343 | 2,215.7 ms (read by the screen reader, not confirmed), 99.8 %, 93,917,713 |
| file 3, 1:00-1:15 | None | 4.1 ms | 4.7 ms, 100.3 %, 112,642,592 | 2,736.0 ms (read by the screen reader, not confirmed), 100.4 %, 112,339,168 |
| file 3, 1:00-1:15 | KDMAPI | 6.9 ms | 5.5 ms, 100.4 %, 111,319,136 | 3,149.0 ms (read by the screen reader, not confirmed), 99.8 %, 110,414,656 |

How to read it:
- The 11:46 AM round is given for Maximum lag only: in that round two effective-speed cells were misread and the events and dropped cells of the last row (file 3, KDMAPI) were blank, so its other columns are left out. The 12:12 PM round has every cell.
- The four Throttle values above 1,000 ms carry the script's note "statistics cell(s) not read cleanly: MaxLag" in the results file. They are what the screen reader returned and were not confirmed another way, so treat them as unconfirmed. The effective speed of the same four plays read 99.8 to 100.4 %.
- On Balanced the Maximum lag is 1.3 to 1.9 ms on files 1 and 2 and 4.1 to 6.9 ms on file 3. On 10-16 v2 showed 1.6 to 3.4 ms on the lighter passages, 18 to 30 ms on file 2's 94-million-event passage with a device path and 283.0 ms on file 3 with KDMAPI (tables above; different start points, so not like for like).
- The Throttle round began with the whole-PC CPU at 46 %, so it was less quiet than the Balanced rounds.

### The build of 12-07 in the measuring tool on user files 1 to 3 (quiet PC, Balanced, 12-07)

Tool built from the source change, v2 only, two rounds, 10:58 to 11:16 AM (results internal development notes; before each set the whole-PC CPU was 2.1 to 7.4 % and the processor performance counter 78 to 128 %; plan Balanced). Each passage was played four times per start: in each round once with the counting instrumentation and once with the sampling one. Maximum lag in ms in the order round 1 count, round 1 sample, round 2 count, round 2 sample; lateness of the sampled sends (99th percentile / maximum, ms) for round 1, then round 2; the rate delivered during the passage. Every play completed uncapped with 0 dropped events and 99.9 to 100.1 % effective speed over the passage. File 3 was played from 10 s earlier only (as on 10-16), so its lateness and rate are those of the earlier start.

| passage and path | Maximum lag, at passage | Maximum lag, 10 s earlier | lateness p99 / max, at passage | delivered rate |
|---|---|---|---|---|
| file 1, 2:03-2:06, None, x64 | 2.3, 1.3, 2.3, 2.5 | 1.4, 2.5, 2.5, 48.0 | 1.20 / 1.36, then 1.83 / 2.55 | 0.80 million per second (the passage's own rate) |
| file 1, KDMAPI, x64 | 2.3, 2.0, 2.7, 3.6 | 2.0, 1.8, 2.2, 4.3 | 1.69 / 2.05, then 3.21 / 3.61 | same |
| file 1, None, x86 | 1.7, 1.7, 2.5, 3.6 | 2.5, 1.9, 2.7, 3.5 | 1.45 / 1.69, then 2.33 / 3.60 | same |
| file 1, KDMAPI, x86 | 2.7, 50.2, 2.7, 2.5 | 2.1, 2.2, 2.0, 2.3 | 3.27 / 50.13, then 2.04 / 2.52 | same |
| file 2, 2:13-2:18, None, x64 | 1.3, 1.2, 1.9, 2.3 | 1.4, 39.8, 33.2, 48.7 | 0.93 / 1.26, then 0.95 / 2.30 | 3.30 |
| file 2, 2:13-2:18, KDMAPI, x64 | 1.8, 1.8, 2.3, 1.8 | 2.5, 2.2, 4.0, 1.9 | 1.25 / 1.83, then 1.25 / 1.80 | 3.30 |
| file 2, 3:15-3:30 (93.8 million events), None, x64 | 2.0, 1.9, 1.9, 1.3 | 2.6, 31.8, 1.5, 31.0 | 0.78 / 1.92, then 0.76 / 1.29 | 6.26 (the passage's own rate) |
| file 2, 3:15-3:30, KDMAPI, x64 | 43.2, 1.7, 16.5, 1.6 | 3.2, 2.7, 4.0, 2.9 | 0.84 / 1.73, then 0.84 / 1.65 | 6.26 |
| file 3, 1:00-1:15, None, x64 | not played | 24.8, 8.8, 9.3, 5.2 | 5.17 / 8.86, then 3.51 / 5.26 (earlier start) | 4.57 over the 25 s played |
| file 3, 1:00-1:15, KDMAPI, x64 | not played | 223.6, 224.7, 154.8, 235.3 | 217.3 / 224.7, then 225.9 / 235.3 (earlier start) | 4.57 over the 25 s played |

Most cells are 1 to 4 ms. The single larger values (16 to 50 ms) are one-off stalls in single plays; in the "10 s earlier" starts of the None path the 31 to 49 ms values equal the lag the tool recorded at the passage mark, so they happened in the lead-in, not in the passage. File 3 on KDMAPI reached 155 to 235 ms in all four plays (10-16 in the player: 283.0 ms). Winmmwrp, direct WinMM and standard WinMM were not played on 12-07, and user files 2 and 3 not in the x86 build.

### Engine benchmark of the build of 12-07 against the 12-06 build and the 16-byte-record build (quiet PC, 12-07)

These runs use the benchmark's own large songs, called song A, B, C and D here. Each figure is the median of 3 runs (results internal development notes, 9:45 to 10:19 AM, whole-PC CPU 11 % at the end, and `2-x86\results.md`, 9:35 to 9:44 AM, 10 %; these result files do not name the power plan). Builds: build 12-05 is the build with 16-byte stored events (12-05), build 12-06 the 12-06 build with 10-byte stored events, build 12-07 the 12-07 build. The engine's output checksum was the same in every build.

Engine with no device, million events per second (higher is better):

| song, build | 16-byte the source change | 12-06 the source change | 12-07 the source change | 12-07 against 12-06 | 12-07 against 16-byte |
|---|---|---|---|---|---|
| song A, x64 | 70.9 | 59.2 | 70.1 | 1.18 times | 0.988 |
| song B, x64 | 76.2 | 63.0 | 75.2 | 1.19 times | 0.987 |
| song C, x64 | 76.5 | 63.4 | 75.7 | 1.19 times | 0.990 |
| song A, x86 | not run | 25.3 | 45.2 | 1.79 times | not run |
| song D, x86 | not run | 26.1 | 49.0 | 1.88 times | not run |

Whole load (ms) and peak private memory (MB):

| song, build | load: 16-byte build | load: 12-06 build | load: 12-07 build | peak memory: 16-byte build | peak memory: 12-06 build | peak memory: 12-07 build |
|---|---|---|---|---|---|---|
| song A, x64 | 1,541 | 1,554 | 1,339 | 1,946 | 1,222 | 1,222 |
| song B, x64 | 5,924 | 5,911 | 5,143 | 5,431 | 3,404 | 3,407 |
| song C, x64 | 15,513 | 15,622 | 14,142 | 25,707 | 16,123 | 16,124 |
| song A, x86 | not run | 3,312 | 3,274 | not run | 1,223 | 1,223 |
| song D, x86 | not run | 1,382 | 1,351 | not run | 968 | 968 |

The 10-byte form keeps peak memory at 62.7 to 62.8 % of the 16-byte build. Between the 12-06 and 12-07 builds the x64 load fell to 86 to 91 %; the x86 load is unchanged within 1 to 2 % (the vector paths below are 64-bit only).

Vector (AVX2) against scalar note-run paths in loading, same day (`b1-1207\1-avx2\results.md`, 9:31 to 9:35 AM, whole-PC CPU 4 % at the end, medians of 4, songs A, B and D): the scalar path took longer in all 18 groups, by 1.4 to 28.5 %. Whole load on automatic threads: song A 1,367 against 1,565 ms, song B 5,173 against 6,199 ms, song D 812 against 859 ms (scalar 5.8 to 19.8 % longer); on one thread 9.5 to 11.0 % longer.

Player CPU per output around the densest 10 s of songs A and B (x64 player of 12-07; `b1-1207\5d-dense-r2\results.md`, 12:01 to 12:12 PM, whole-PC CPU 41 % at the end, so not a quiet run; 2 runs per cell, median with the two values in brackets). "Steady CPU" is the processor time used between a 15 s and a 25 s play per played second, in percent of one core; the result file's heading says that None is the engine alone and that the output rows show what the output adds to it.

| output | song A: steady CPU | song B: steady CPU |
|---|---|---|
| None | 16.1 % (15.7, 16.4) | 6.8 % (5.0, 8.6) |
| Built-in Sonivox | invalid, left out | 67.4 % (64.5, 70.3) |
| Built-in FM | 45.4 % (38.5, 52.3) | 72.8 % (65.5, 80.1) |
| OmniMIDI through KDMAPI | 38.0 % (34.9, 41.1) | 57.2 % (56.2, 58.2) |

The Sonivox cell of song A is invalid (its two runs read -11.7 and 11.3 %) and is not used. The interface thread used 3.1 to 5.6 % of a core in the rows used. An earlier attempt at this test on the same day is not used because the player was not playing.

### Audible check clips (10-16)

Six clips of 12 s, v1 then v2, on the system WinMM, KDMAPI and winmmwrp, all played. Real playback took 11.96 s in every clip: v1 11,964 / 11,963 / 11,963 ms, v2 11,959 / 11,959 / 11,958 ms.

### The user's impressions, next to the numbers (10-16)

The user's impressions from trying the v2 preview, and the figures measured in this session:

| impression | measured | comparison |
|---|---|---|
| Loading about 16 times faster | 19 times (file 1), 29.5 times (file 2), 38.7 times (file 3) in the tool; about 25 and 23 times in the players (files 2 and 3); 11 times on the 8-million-event fixture | The impression sits inside the measured range (11 to 39 times) and is on the cautious side for the big files. The factor grows with file size. |
| About 5 times less memory | 2.0 to 3.2 times less peak memory on the test files (3.2, 2.6 and 2.0 times); 3.5 times on the 8-million-event fixture; the players' free-memory difference on file 3 was about 2.2 times (22 GB against 10 GB used) | Measured is smaller than the impression: v2 uses about one half to one third of v1's memory here, not one fifth. No measured case reached 5 times. |
| About 4 to 5 times faster playback | The engine's events per second: 4.3 times (x64) and 5.4 times (x86) against the previous v2 engine, and at least 4.3 times against v1's engine on the null output (25.0, the file's own rate, against 5.8); the heaviest passage of file 2 ran at 17-27 % speed in v1 and 100 % in v2 (3.7 to 5.7 times); file 3's passage at 6.5 % against 99.7 % (15 times) | The impression matches the engine and the heavy passages. On light passages both play at 100 % speed, so the difference there is the lag (tens to hundreds of ms in v1, 2-3 ms in v2). |
| Direct WinMM driver access was surprisingly effective; not as fast as winmmwrp or KDMAPI, but somewhat close | The system WinMM path delivers 0.05 million events per second; direct access delivers 17.6 million per second through the whole engine, against winmmwrp 18.5 and KDMAPI 24.4; raw send call 36.9 million per second against 37.1 (winmmwrp) and 44.9 (KDMAPI); heavy passage of file 2, maximum lag 14.9 ms (direct), 15.5 ms (winmmwrp) and 3.9 ms (KDMAPI); the check program measured 41.6 million messages per second direct against 0.053 standard | The ordering is exactly as perceived. Direct access is about 330 times faster than the system path (through the whole engine), within about 5 % of winmmwrp, and about 28 % (whole engine) or 18 % (raw call) below KDMAPI. "Somewhat close" is accurate, and for winmmwrp it is closer than that. |

### Engine throughput after the Milestone 7 speed-up (quiet PC, 10-16)

`v2\tools\throughput-measure.ps1`, outputs that make no sound, 15 interleaved plays per program, Balanced, CPU load before the runs 8.6-13.4 %, results `throughput\results\20261016-052416-quiet-x64`, `...-052958-quiet-x86` and `...-053629-late-recheck`. Baseline = the engine before DD-065 to DD-067. Million events per second, medians:

| fixture (null output unless stated) | x64 baseline | x64 current | x64 factor | x86 baseline | x86 current | x86 factor |
|---|---|---|---|---|---|---|
| 12 million events due at once (Queue) | 17.28 (57.9 ns each) | 74.70 (13.4 ns) | 4.32 | 9.63 | 52.10 | 5.41 |
| same, Drop mode | 15.37 | 65.78 | 4.28 | 7.98 | 48.66 | 6.10 |
| same, counting output | 17.32 | 73.87 | 4.26 (identical message hash) | 9.44 | 47.74 | 5.06 |
| 3.2 million events, recording output | 16.75 | 63.53 | 3.79 | 9.07 | 42.27 | 4.66 |

Lateness (p99 / maximum, microseconds, baseline -> current): at 1 million per second on x64 782 / 1,308 -> 795 / 1,220 (equal); at 9.5 million per second on x64 1,285 / 2,012 -> 787 / 1,218. On x86 the baseline could not keep up with 9.5 million per second (delivered 9.02, p99 80.9 ms) while the current build delivered 9.50 with p99 777 microseconds. A re-check of the x64 9.5-million fixture (it started at 22 % PC load, so its own file labels it "under load") gave 1,186 -> 789 microseconds. The "Measured at the time of the change" paragraph above (under load) is **superseded** by these quiet figures.

Engine timing properties (`engine-properties.ps1 -Repeats 3`): 528 of 528 runs finished with no process failure, and every printed property passed in all four groups; the report then stopped on a property with no entry (fixed in the tool). A re-check with `-CheckOnly` (7:08 AM) passed everything except K01 "not exercised" (it needs at least 5 samples per side); it is to be repeated with `-Repeats 5`, on the "subtrottle" plan.

### Output comparison on a dense flood (11-17)

Question: how many events per second can the engine take with each output when the file offers far more than any of them can take? Build: x64 Release. Fixture: 39.6 million controller messages all due within the first 20 milliseconds of song time (offered about 1,980 million per second), made with `midibn-device-measure gen <file> clustered 2000000000 0.02`. Three runs per cell, outputs alternating. OmniMIDI settings, read only: event buffer size 4,096, KDMAPI on, stock WinMM off. The PC was 79 to 100 percent busy with other builds throughout, so every number is lower than on a quiet machine; compare the rows with each other.

| Output | Wait (million per second, median, range) | Drop | Per event | Raw call alone, no engine |
|---|---|---|---|---|
| None | 18.30 (17.91-18.99) | 16.26 (16.24-16.47) | 55 ns | 12 ns (72.7-84.2 million per second) |
| KDMAPI | 7.34 (7.32-7.53) | 7.00 (6.95-7.24) | 136 ns | 85 ns (11.4-12.8) |
| Direct WinMM | 6.38 (6.36-6.63) | 6.04 (5.54-6.34) | 157 ns | 100 ns (9.2-11.1) |
| Plain WinMM | 0.007 to 0.013 | not run | about 100,000 ns | not run |

Nothing was dropped in any run (Drop only drops when the engine falls too far behind in song time; here it is simply about 7 ns per event slower than Wait). With 100 million events and output None: Wait 21.4 million per second, Drop 17.0.

Reading: the engine's own work is about 43 nanoseconds per event for every output. KDMAPI adds about 80 and Direct WinMM about 100 for the driver call, and the driver's own thread uses a second processor core. Plain WinMM is about 2,500 times slower than Direct WinMM because the Windows system path takes about 100 microseconds per message.

Send group size: the engine reads the clock once per group of 1 to 16 events (target 2 microseconds per group). When this was written the size had not been swept; by arithmetic (a clock read costs 75 to 150 ns) size 1 would be 2.4 to 3.7 times slower on None, size 8 about 9 to 19 ns per event more, size 32 would save at most 2 to 5 ns of the 55. The later sweep (section "Quiet-PC speed measurements", DD-460) measured it: size 1 is about 1.9 times slower than 16 on None, size 32 about 6 percent faster.

Speed opportunities (estimates, none measured as a change): (1) group size 32 instead of 16 (or a 4-microsecond budget): up to 4 to 8 percent on None, 1 to 3 on KDMAPI; effort small (a constant and an array); fine on Windows XP and without SSE2 (plain integer code); slightly larger worst-case lag error. (2) Drop's extra per-event work (about 7 ns, 10 percent on None) could be folded into the group check; effort medium; XP-safe. (3) Driver call cost (80 to 100 ns): none of our code to gain; KDMAPI and modMessage take one message per call, so batching is not available.

### Quiet-PC speed measurements (11-17)

All figures are from x64 Release builds on the Xeon W-11855M PC (6 cores, 12 logical, 63 GB), measured with `midibn-device-measure`; the PC load of every figure was recorded with the full tables.

- **Send group size (test-only option).** The engine sends up to 16 messages between clock readings (adaptive, 1 to 16). A test-only override (`EngineCore::set_test_send_group_max`, measuring-tool option `--group-max N`, 1 to 64, default 16; no user setting) was swept on a 40-million-event flood. Million events per second, medians of 3 (PC 15 to 59 percent busy): None, Wait: 24.6 (size 1), 40.3 (4), 42.9 (8), 46.3 (16), 52.1 (24), 49.1 (32), 50.6 (64); KDMAPI, Wait: 11.1, 13.8, 13.9, 14.3, 15.1, 14.9, 15.4. The Drop modes are within noise of Wait above size 8. 16 is within about 10 percent of the best; sizes 1 to 4 are much slower. No change made.
- **Dense even rate through SVMS (Windows MIDI Services).** 80,000 events per second for 40 s (note on/off pairs): our player (KDMAPI, no time stamps) and Kimrashi (SVMS native interface, exact time stamp per event, handed over about 4 ms early) both fill 99 percent of SVMS's 10 ms audio callbacks with exactly 800 events. Our send lateness: p50 15 us, p99 18 us, p99.9 1.4 ms, worst 22 ms. Both players show a few stalls from other programs.
- **OmniMIDI, Wait and Drop.** At EvBufferSize 4096 (the setting in use on the test PC): flood 13.6 to 15.8 million events per second in both modes, nothing dropped; dense 80,000 per second: nothing dropped. (Rounds with buffer sizes 512 and 262144 are unconfirmed: the value was written with the wrong registry type.)
- **The large dense test file.** Loaded in 36.0 s (parse about 7 s, merge and indexes 28 s; before DD-476), peak 38.0 GB working set, nothing swapped; plays to None and KDMAPI without drops (first 60 s: 0.73 million events per second; 200 to 230 s: 1.81 million per second). The merge is 79 percent of the load.

Ranked list of speed opportunities (as of 17 November 2026):

| Rank | Idea | Measured benefit | Effort | XP / no-SSE2 compatible |
|---|---|---|---|---|
| 1 | Shorten or parallelise the merge (time stamps, indexes) | the large dense test file: 28 s of the 36 s load (79 percent); user file 3 earlier 9.5 of 17.6 s; parallel parsing is already in (parse about 7 s). Done on 18 November: DD-476 | Medium (order and chase indexes must stay identical) | Yes |
| 2 | Smaller memory per event during load (23 bytes per event; the large dense test file peaks at 38 GB, only 4.3 GB left on a 63 GB PC) | memory, and probably merge time (memory traffic) | Large | Yes |
| 3 | Raise the send group maximum from 16 to about 24-32 | +4 to +12 percent on None and KDMAPI Wait, within noise for Drop; slightly larger worst-case lag error | Small (constant plus array size already 64) | Yes |
| 4 | Kimrashi-style lazy merge at play time | removes the merge and most memory (0.4 GB packed for user file 3); a redesign of seeking, indexes and Wait/Drop; needs a product decision | Very large | Yes |
| 5 | Time-stamped hand-over to SVMS (its native interface) | removes sender stalls from the sound at dense rates; not measurable at the 10 ms block level | Medium, SVMS-only | Not applicable to XP (SVMS is not an XP product) |

### The cheap send form, output None (11-19)

Windows x64 Release, `midibn-perf --engine-real --null-output --repeat=3` on a generated file of 20,000,000 events (1 million events per second for 20 seconds; the clock sped up 1000-fold so the engine sets the pace). Before = the build before the change, after = the change; runs alternated, 6 rounds of 3 plays per side.

| | Fastest | Median | Slowest |
|---|---|---|---|
| Before | 17.2 ns per event | 18.8 ns per event | 21.0 ns per event |
| After | 13.1 ns per event | 13.8 ns per event | 15.1 ns per event |

About 5 ns per event less (about 27 percent); the output hash (a checksum of every message sent, in order) is identical before and after. `midibn-device-measure run --output null` on a 40-million-event, 1-second file: both play it completely in real time (40.0 million events per second, "completed"); the largest engine lag varied between 0.3 and 2.9 ms on both sides with no difference beyond noise (the engine is not the limit at that rate).

### Burst options (test build, quiet PC, 11-20)

User file 1, seconds 118 to 130 of the song (the burst), render time as a percentage of real time, 3 runs each, pinned to one core, in WSL with the test build `burstmeas-exp`. Variants are flag sets of three possible changes (a), (b), (c); nothing is adopted. About 6 PM.

| Variant (flags) | Average, median (range) | Worst second, median (range) | Whole song (one run) average / worst |
|---|---|---|---|
| Today (0) | 1,093 (1,088 to 1,111) | 8,466 (8,438 to 8,467) | 105 / 8,473 |
| (c) (1) | 1,188 (1,186 to 1,191) | 9,227 (9,191 to 9,252) | not run |
| (a)+(c) (3) | 273 (273 to 277) | 1,636 (1,624 to 1,684) | not run |
| (b)+(c) (5) | 1,005 (1,001 to 1,012) | 7,885 (7,836 to 7,916) | not run |
| (a)+(b)+(c) (7) | 249 (245 to 249) | 1,458 (1,451 to 1,473) | 57 / 1,432 |

Checksums: flags 0 and 1 gave identical output in every run; flags 3, 5 and 7 each were stable across 3 runs. The defaults against the standard build were identical for the generated dense model and one ordinary song (first 60 s).

### Burst options: details moved from the summary (12-13)

These lines stood in MEASUREMENTS_SUMMARY.md, section "Burst options", until 12-13. They support single figures there and are kept here as they were written.

- Conditions of the summary's comparison table: PC 11-20 quiet. PC 11-22 same test build, 4 to 14 % CPU before the run, so not perfectly idle. Sony: phone build, offline, nothing playing.
- The output of "before" and (c) was identical in every run and on both machines; the other three were stable across runs.
- Listening files: flags0 = before (nothing on), flags1 = (c), flags2 = (a), flags3 = (a) + (c), flags5 = (b) + (c), flags7 = all three. The first clips were clipped (too loud, distorted), so limited, level-matched clips (names ending "-limited.wav") were the ones to judge.
- Change (a) in full: the oldest voice already released (the key let go), by start order; if none, the oldest voice still held.
- Sony 11-23: leaving (c) out of (a) gives the same sound (same output checksum).
- Why (c) is slower: the synth only searches for a voice to cut when every voice is busy, and then each search looks at all 65,535 voices with none free (706,654 searches up to second 131). The old search skips the rare cases with checks the processor predicts correctly almost every time. (c) removed those cheap checks but does the rare work for every voice (about 39 processor instructions per voice instead of about 23 on the PC) and makes each voice wait for the previous one's result.
- What was built in (11-25):
  - Where: the built-in synth on every platform that uses it (Windows including the XP and Windows 98 builds, Linux, Android: they share one engine).
  - When it acts: while every voice is busy and the synth is behind. "Behind" means the hand-over plus mixing time of the last 17 blocks (about 0.1 s of sound) is longer than that sound, and a voice was cut in those blocks.
  - What it does then: cuts the voice that started longest ago among the released ones, else the longest-held one, taken from a queue of note starts instead of comparing every voice.
  - In every other case, and so in every song that never fills all voices, the choice and the sound are exactly what they were. Checked: identical audio checksums before and after on four songs, and 583,155 synth checks pass.
  - The same song rendered to second 131 with the merged code gave the audio checksum d25ba0af2c3827bb, the one measured on the Sony for flags 2.

### Direct WinMM: cost of one send (10-17)

`midibn-direct-check --fake-driver` sends through the real `WinMmDirectOutput::send_short` into an in-process no-op driver. Why the prompt 009 package sent slower on the XP PC: 182 ns per direct send (prompt 008 package) against 410 to 442 ns (prompt 009 package) is the two locked processor operations DD-094 added around every send, not the driver or the measurement. After DD-110 the same send costs one locked operation, and none inside a burst. ns per send on this PC, XP IA32 build: prompt 008 code 19-20, prompt 009 code 57-63, now 31-33 one at a time and 20-21 in a batch of 256; x64 17 / 50 / 25 / 16. The check tool's real-device speed figure now sends in batches of 256 (as the engine sends a burst), so it is comparable with the prompt 008 figure. The first XP run of the new package should show about 185 ns (batched) and about 300 ns (single, no-op driver).

**After the lean send (DD-131; prompt 012, this PC, no device).** `midibn-direct-check --fake-driver --seconds 0.4`, median of 5 interleaved runs (each itself the median of 3-7 rounds), before = `send_short` as the engine called it, after = `try_send_short` as the engine now calls it (a send builds a status object only when it fails):

| build | one send at a time | burst of 256 (what the engine does) |
|---|---|---|
| x64 | 11.7 -> 9.4 ns (-2.3) | 7.8 -> 5.7 ns (-2.1, -27 %) |
| XP IA32 | 14.2 -> 11.3 ns (-2.9) | 9.2 -> 6.1 ns (-3.1, -34 %) |

The bare call of the no-op driver costs 1.9 ns (x64) and 2.4 ns (IA32); the wrapper cost per burst send fell from 5.9 to 3.8 ns (x64) and from 6.8 to 3.7 ns (IA32). The old `send_short` entry itself is now about 1 ns (single) to 2 ns (burst) slower because it goes through `try_send_short`; the engine no longer uses it for bursts (only panic and tools). The figures differ from the table above because they were taken on a different day and load (this PC is not quiet). On the real Pentium 4 the saving should be larger (the scan estimated 20-30 ns); `v2-xp-direct-check-ia32.exe --fake-driver` prints the new `lean_ns` and `lean_batch_ns` next to the old figures. Baseline from the real XP run of the prompt 011 package (before the change): one send at a time 117.7 ns, bursts 79.3 ns, wrapper 94.2 / 55.8 ns, bare call 23.5 ns.

### Why KDMAPI was slower than WinMM in v1, and why v2 does not have that cost (10-14)

Both end in the same OmniMIDI function: the winmmwrp DLL's `midiOutShortMsg` is `KDMAPI_midiOutShortMsg`, which calls
`SendDirectData`. So the difference is on the application side.

- v1 WinMM: `Send` calls a `Func<IntPtr,uint,uint>` that is bound to a `DllImport` method (a plain, blittable P/Invoke).
- v1 KDMAPI: `Send` calls through the `IKdmApiNative` interface to `DynamicKdmApiNative.SendShort`, which invokes a delegate
  created with `Marshal.GetDelegateForFunctionPointer`. That delegate goes through the generic function-pointer marshalling
  stub, which is slower than a DllImport call: measured bare call 16 to 19 million per second for v1's delegate against 27 to 34
  for a `DllImport` of the same function (about 1.8 times the time per call), and 9.6 to 10.2 against 11.0 to 12.2 million per
  second through the full output object (about 15 % slower). In the engine the send call is 75 to 95 ns for v1 on both paths, so the user-visible gap is small.
- v2: `KdmApiMidiOutput::send_short` makes one virtual call and then a plain function-pointer call; there is no marshalling stub.
  v2 KDMAPI is not slower than v2 WinMM (output object 33 to 42 against 28 to 32 million per second; WinMM carries an extra `std::function` indirection).
  v2's send call inside the engine is 28 to 36 ns on both paths. So v2 does not have the v1 KDMAPI penalty.

### Power-plan comparison (10-16)

The three plans, set with `powercfg /setactive` and read back; the Windows "processor performance" counter was read 15 s after each switch: Balanced 146 % (about 4.67 GHz), subtrottle 73-74 % (about 2.35 GHz), Throttle 25 % (about 0.80 GHz). The plan was set back to Balanced after each comparison (4:04:35 AM and 6:56:58 AM, both verified). Nothing else was changed.

**Part A: user file 1 passage 2:03-2:06 (2.46 million events in 3 s), already loaded, started at the passage; the players' Maximum lag** (4:00-4:04 AM; no drops; every play reached full speed over the passage; v1's 136-188 % speed on KDMAPI is catch-up after falling behind):

| plan | None: v1 | None: v2 | KDMAPI: v1 | KDMAPI: v2 |
|---|---|---|---|---|
| Balanced | 52.8 ms | 2.3 ms | 130.3 ms | 2.7 ms |
| subtrottle | 285.3 ms | 3.2 ms | 624.8 ms | 5.2 ms |
| Throttle | 1,570.6 ms | 6.3 ms | 2,184.4 ms | 31.5 ms |

**Part B: generated fixtures, engine only (null output), v1 and v2 side by side** (6:38-6:57 AM, results `20261016-063850` Balanced, `20261016-064341` subtrottle, `20261016-064913` Throttle; one play per fixture; CPU load before the runs 9.6 / 10.4 / 13.0 % median). The relative loads are shares of the lower of the two programs' own measured null ceiling on that plan: 5.58, 2.88 and 1.04 million per second. "Delivered" in million events per second; lateness in microseconds (p99 / maximum).

| fixture | measure | Balanced v1 | Balanced v2 | subtrottle v1 | subtrottle v2 | Throttle v1 | Throttle v2 |
|---|---|---|---|---|---|---|---|
| over capacity | delivered | 5.58 | 25.0 (file's rate) | 2.88 | 25.0 (file's rate) | 1.05 | 11.9 |
| over capacity | p99 / max | 3,452,009 / 3,484,678 | 948 / 2,564 | 7,595,691 / 7,679,461 | 3,731 / 6,026 | 22,706,165 / 22,937,774 | 1,090,227 / 1,101,161 |
| uniform 9.5 M/s | delivered | 5.62 | 9.50 | 2.92 | 9.50 | 1.02 | 9.51 |
| uniform 9.5 M/s | p99 / max | 2,054,520 / 2,073,202 | 92 / 559 | 5,436,201 / 5,491,386 | 76 / 1,243 | 7,280,727 / 7,352,064 | 762 / 1,121 |
| clustered 10 M/s | delivered | 5.49 | 10.00 | 2.90 | 10.00 | 1.05 | 10.00 |
| clustered 10 M/s | p99 / max | 2,448,217 / 2,468,908 | 774 / 2,067 | 5,580,476 / 5,650,913 | 838 / 1,426 | 7,076,769 / 7,148,235 | 3,355 / 4,303 |
| 50 % of ceiling | p99 / max | 15,059 / 16,859 | 782 / 1,723 | 13,692 / 16,705 | 751 / 1,766 | 1,076 / 7,188 | 1,107 / 3,413 |
| 80 % of ceiling | p99 / max | 15,955 / 17,111 | 782 / 1,182 | 14,060 / 17,056 | 775 / 1,264 | 3,820 / 8,669 | 888 / 1,367 |
| 95 % of ceiling | p99 / max | 22,199 / 24,093 | 773 / 1,831 | 6,208 / 7,193 | 911 / 1,482 | 6,427 / 8,642 | 849 / 1,246 |
| 115 % of ceiling | delivered | 5.53 | 6.42 | 2.97 | 3.31 | 1.05 | 1.20 |
| 115 % of ceiling | p99 / max | 481,875 / 486,791 | 768 / 1,141 | 348,744 / 350,180 | 779 / 1,223 | 447,383 / 451,495 | 816 / 1,434 |
| raw send call, null output | million per second | 87.3 | 203.5 | 45.0 | 123.9 | 15.5 | 42.1 |

How to read it: with the processor slowed, v1 delivers at most 2.9 (subtrottle) and 1.0 (Throttle) million events per second, so every dense fixture runs seconds behind. v2 still delivers the full 9.5-10 million per second of the denser fixtures on both slow plans, and its 99th percentile stays under 1 ms on the 9.5-million-per-second file and on the relative loads (except 1.1 ms at 50 % on Throttle, and 3.4 ms for the 10-million-per-second clustered file at 25 % clock). The 25-million-per-second file, which no run can keep up with, ends 3.7 ms behind on subtrottle and 1.09 s behind on Throttle for v2 (v1: 7.6 s and 22.7 s). At the lightest load on Throttle (50 %) v1 and v2 are about equal (v2 had 36 stalls over 1 ms against v1's 3, and its play showed 59 % CPU used by other processes, so that cell is noisy). The loads are relative to the slower program's own ceiling, so v2 was not stressed at them; the three "delivered" rows are the cleaner comparison.


## Part 3. Synths (built-in Sonivox, BASSMIDI, the synth apps)

### Event buffer send speed, before and after the prompt 017 speed change (11-07)

`midibn-synths-tests --sendrate <synth> 1.5` (messages per second a program can hand to the buffer), median of 3 runs, base (the tip before the change) against the build with the change; full table of 28 rows: internal development notes; interleaved base/new runs in `ab-*` beside it. Only interleaved figures are comparable: single runs on this machine vary by up to 2x with load.

- **Sonivox, producer side:** most rows faster, about 2 to 3.5 times where the buffer is full or taken once per audio block (Wait with a 4096 buffer: control messages 0.7M to 3.9M per second, notes 0.4M to 2.0M; default note on 4.7M to 22.7M). Slower in the first non-interleaved run: "default, controller changes" 14.1M to 11.2M (-21 %) and "size 1,000,000 Wait, note on" 2.8M to 2.6M (-8 %).
- **BASSMIDI:** BASS itself is the consumer (about 3M accepted messages per second); the Drop-newest "calls per second" rows vary by a factor of two between runs of the same build, because the producer count includes dropped messages. Interleaved: accepted rate 3.0 to 3.7M base against 2.3 to 3.1M new, Wait 3.0 to 3.8M against 2.3 to 3.2M (no clear gain or loss, BASS-bound); Drop oldest 5.4M to 6.2M. The first-pass -25 % to -75 % rows were machine load.
- **Engine level** (flood file, 40M events, Sonivox, Drop, own thread, interleaved, 2 repeats): 6.1 to 7.2 million events per second (+18 %); BASSMIDI engine rows equal within noise. The earlier non-interleaved engine rows (12.8 against 7.4) are not comparable.
- **Android Sonivox, Sony, black-MIDI test (DD-396, DD-399):** with the 1 MiB queue the longest buffer was 4,470-7,513 % and the worst lateness 516-869 ms; with the 64 KiB queue again 366-504 % and 82-96 ms (P14: 182-269 %). A stored old "Automatic" output now plays through AAudio: about 5 ms blocks instead of about 10 ms, late blocks 4.4 % against 1.7 %; OpenSL ES gives longest block 204-223 % against 199-525 %. Notes: internal development notes.
- **BASS unload deadlock (DD-398):** 15 of 30 parallel test runs hung on the base, 6 of 30 with the new buffer, 0 of 30 after the fix (internal development notes).

### Synth app pump benchmark (11-09)

Windows synth app, pump benchmark, 3 s per row, the program sending as fast as it can, a counting delivery (not the real Sonivox or BASSMIDI synth); benchmark copies of the old and new pump. Messages per second delivered; Wait lost 0 in every row.

| Row | Drop before | Drop after | Wait before | Wait after |
|---|---|---|---|---|
| Sonivox-like | 1.07 M/s (cap of 2,048 a round) | 0.62 M/s | 1.09 M/s | 0.65 M/s |
| BASSMIDI-like (no cap) | 3.77 M/s | 38.6 M/s | 5.05 M/s | 24.4 M/s |
| nocap | 18.5 M/s | 40.7 M/s | 20.6 M/s | 24.4 M/s |
| slow synth (20,000/s) | 54,010/s, 36,545 skipped as old | 20,937/s, 0 skipped | 46,017/s, 39,201 skipped as old | 20,988/s, 0 skipped, 0 lost |

The Sonivox-like "after" rows are not comparable with "before": the cap was replaced by a pace of one message per microsecond that the bench clock reads slowly. In the slow-synth row the old pump skipped messages as "too old" even in Wait; the new one skips none.

Sonivox queue (DD-415, prompt 018): sending-side speed measured after the overdue-only counting: Drop oldest 9.7 to 14.9, Drop 17 to 27 and Wait 1.3 to 1.9 million messages per second, the same as before the change. Phone measurements for the Sonivox queue (DD-413 to DD-415) and the companion's Wait slowdown (DD-420) are still to be run.

### Synth app: KDMAPI bridge throughput on the development PC (11-04)

Windows x64, development PC. Messages per second the synth app takes through the KDMAPI bridge when a program sends as fast as it can. Evidence: internal development notes and `...\overload-modes\WHAT_THE_THREE_MODES_DO.md`.

**Bridge into our synth app (null sink / Sonivox / BASSMIDI).** Null sink: 25 M/s before and 17 to 30 M/s after (the difference is noise). Sonivox: about 0.5 to 0.6 M/s both. BASSMIDI: 0.59 M/s (older build) and 3.0 to 3.3 M/s (current build). The bridge and ring are not the limit; the synth's per-round budget (Sonivox 2,048, BASSMIDI 8,192 messages per millisecond round) is.

**Cost per stage (ns per event, x64, before / after).** Stamp 12.9 / 12.8; producer 7.9 / 3.3; bridge call 33.8 / 25 to 27; pump 7.7 / 8.8; pump through the app's ModeDelivery 25 / 27. x86 after: stamp 21, producer 4.1, bridge call 41.5, pump 13. Ring to null sink, one program, Wait policy, nothing lost: 27.9 M/s before, 31.6 M/s after; through the bridge DLL 19.8 before, 29.7 after.

**Open finding.** Sonivox mode loses messages inside the synth intermittently under an unlimited flood (0 to 130,000 of 1.8 million), also on the unchanged base commit. It is counted honestly; the cause is not found.

### KDMAPI through the MIDIBottleneck Synth bridge (11-01)

No real driver; the engine is `midibn-device-measure` with the Wait policy; conservation (every message played, lost-and-counted or refused-and-counted) held in every run. Full table: internal development notes.

| Run | Result |
|---|---|
| Dense generated song, 402,016 messages in 20 s, before the event-buffer merge | 0 lost; 46 late (worst 5.9 ms) x64; 442 late (worst 11.3 ms) x86 into the x64 synth |
| 1 million controller messages/s for 5 s into Sonivox, before the merge | engine 0.88 (x64) / 0.82 (x86) million/s; 1,008 / 59,426 lost in the bridge and counted |
| Same flood into the counting sink | real time, 0 lost |
| Final x64 run after the event-buffer merge, dense song | 0 lost, 0 late |
| Final x64 run, 1 million/s flood | engine 0.61 million/s; 69,407 lost in the bridge (counted); 0 inside the synth |
| A bridge call while nothing reads | 80 to 110 ns (x64), 150 ns (x86) |

### Event buffer in the built-in synth, Windows (11-01)

Details: internal development notes. "Speed" is playing speed against real time.

| Setting | Result |
|---|---|
| Drop, any size | speed 1.000, refusals counted |
| Wait, size 4096, own thread | speed 1.000 at 50,000 and at 40,000 messages per second |
| Wait, audio thread, size 2 / 16 / 64 | 100 / 1,500 / 6,300 messages per second (speed 0.002 / 0.03 / 0.13): "size - 1" per 10 ms sound period, OmniMIDI's rule |
| Wait, own thread, size 2 and up | speed 1.000 |
| Wait, own thread, "Imitate OmniMIDI's timing", size 2 / 16 / 64 | 335 / 6,600 / 20,000 messages per second |
| Throughput | Wait: 580,000 to 630,000 per second delivered, nothing lost; Drop accepts about 3 million per second but only 570,000 to 590,000 reach the synth's queue, the rest is lost and counted |
| Stop during the strongest slowdown | the sender is out within 1.5 to 8.6 ms |

### Event buffer in the Android built-in synth and in the BASSMIDI synth app (11-01)

Full tables and method: internal development notes. Numbering as OmniMIDI's (size N holds N-1). "Speed" is how far the song advanced per second of real time. Volume stayed muted, no phone setting was changed. Raw logs: internal development notes.

**Test music.** The first test (a dense phone MIDI file, the first minute and a half) never slowed the built-in synth: audio thread, Wait, size 2 gave speed 100.3 % (4,459 player waits in 24 s, 77 ms longest), own thread 99.6 %, nothing dropped. So a generated song was used (`gen-dense.js`: 40 s, 8 notes and 8 note-offs on almost every tick of a very fast clock): about 123,000 MIDI messages a second, about 7,800 writes a second, about 172,000 writes in 22 s. Every run started the player fresh and played 22 s; the numbers come from the debug build's log line (DD-337).

**Built-in Sonivox, Wait, size 2** (the combination that matters):

| Thread | Speed | Dropped | Player waits | Total wait |
|---|---|---|---|---|
| own thread | 100 % | 0 | 402 | 0.06 s |
| audio thread | **31.5 %** | 0 | 3,988 | 21.3 s |
| audio thread, Imitate OmniMIDI's timing | **31.3 %** | 0 | 3,985 | 21.0 s |
| own thread, Imitate OmniMIDI's timing | 100 % | 0 | 16,094 | 17.4 s |

**Built-in Sonivox, Drop and the other sizes** (speed 100 % in every row; "dropped" counts writes):

| Size | Thread | Dropped, Drop | Dropped, Wait | Player waits (Wait) |
|---|---|---|---|---|
| 1 | own | 423 | 409 (size 1 never waits) | 0 |
| 1 | audio | 174,203 (nearly all) | 174,293 | 0 |
| 2 | own | 436 | 0 | 402 |
| 2 | audio | 174,164 (nearly all) | 0 (speed 31.5 %, above) | 3,988 |
| 16 | own | 42 | 0 | 1 |
| 16 | audio | 118,451 (two thirds) | 0 | 3,982 (13.5 s) |
| 64 | own | 0 | 0 | 0 |
| 64 | audio | 582 | 0 | 12 (0.08 s) |
| 4096 | either | 0 | 0 | 0 |

Plain reading: slowdown needs the audio thread together with Wait and the smallest usable size; from size 64 on nothing is lost and nothing slows; Drop never slows the music but with the audio thread and a small size it throws nearly everything away (the buffer is emptied only about 170 times a second); the starting size 4,096 held the whole dense song without loss on every setting (fullest it got: 568 waiting). Windows (DD-331) slows far more at size 2 on the audio thread (speed 0.002), but with a different synth and music.

**BASSMIDI synth app, Wait: what Android's MIDI connection hides.** Between the player and the synth app Android keeps a buffer of its own; without the player's gate (DD-335) it swallowed 30,060 messages at size 2 and 14,674 at size 16 before the app's Wait was felt. 22 s per run, the two soundfonts already set in the app, nothing lost in any Wait run (dropped, refused and lost note-offs all 0):

| App setting | Send gate | Limit | Most messages in flight | Speed | Player held by the gate |
|---|---|---|---|---|---|
| Wait, size 2 | on (margin 64) | 66 | 132 | 4.7 % (5.1 % in a first try) | 2,051 times, 22.7 s |
| Wait, size 2 | off | none | 30,060 (29,955 in a repeat) | 35.0 % (33.4 %) | none |
| Wait, size 16 | on (margin 64) | 80 | 160 | 100 % (98.6 % in a 12 s repeat) | 323 times, 1.0 s |
| Wait, size 16 | off | none | 14,674 | 100 % | none |
| Drop, size 2 (the gate only counts) | on | 0 | not meaningful | 100 % | none; 2,754,359 of 2,866,408 written (96 %) dropped by the app |

"Off" rows: the player was built once with the margin set to 1,000,000,000 (the gate still counts, never holds); that change is not committed. Without the gate the app took about 45,000 messages a second at size 2 (with the gate about 6,000) and about 130,000 at size 16 either way. At size 16 the gate costs no speed and cuts the hidden backlog from about 0.1 s of this music to about 1 ms; at size 2 the margin 64 is too tight for black MIDI (the player may send only the limit per 10 ms status). Not measured: margin 512 (recommended to try once; keep 64 meanwhile).

### The MIDIBottleneck Synth in BASSMIDI mode and its XP builds (11-01)

Windows 10, no real driver, generated songs, real sound on the default device; the player engine of each build -> the bridge copied as `OmniMIDI.dll` into a test folder -> the synth program on the hidden desktop. Soundfont read in place. Raw files internal development notes; script `v2\synths\win-synth\tools\e2e-synthxp.ps1`; note internal development notes.

| Synth program / mode | Dense song, 20 s, 410 k messages: lost / late (worst) / sound drop-outs | Controller flood, 1 million/s for 5 s: lost in programs / lost in synth / late |
|---|---|---|
| 64-bit, Sonivox | 0 / 0 / 0 | 0 / 187 / 0 (engine slowed to 0.51 million/s by the Wait policy) |
| 64-bit, BASSMIDI | 0 / 0 / 0 | 0 / 0 / 0, engine in real time |
| 32-bit, BASSMIDI | 0 / 96 (1.6 ms) / 0 | 0 / 0 / 0, engine in real time |
| XP SSE (run on Windows 10), BASSMIDI | 0 / 0 / 0 | 31,981 / 0 / 431,831 (worst 71 ms), 4 timing restarts (waveOut; worst buffer 430 %) |
| XP without SSE (run on Windows 10), Sonivox | 0 / 0 / 0 | 32,462 / 6,883 / 11,857 (engine at 0.23 million/s) |

Plain reading: a dense song plays with nothing lost in every build and both modes; BASSMIDI keeps up with the flood in 64 and 32 bit; the XP builds do not always, and what they cannot play is counted and shown. In the dense BASSMIDI runs the output clipped (the song plays about 10,000 notes a second); the window shows the clipped count. BASSMIDI's "applied" is higher than "played" by the note-offs the program releases when a connection ends. Sonivox mode loses a few hundred messages inside the synth in the flood after the event-buffer merge (the first version had none). Tests: `midibn-mbsynth-tests` 118 checks in all four builds; `midibn-mbsynth-bass-tests` 28,926 checks in all four (a note stamped 50 ms ahead begins 75.4 ms later in every build).

### Higher voice maximum (11-19)

PC (Windows x64 Release, one core, `midibn-synths-tests --memory`), Sonivox:

| | maximum 16,384 | maximum 65,535 |
|---|---|---|
| Memory set aside when the synth starts | 11.05 MiB | 15.15 MiB (+4.1 MiB) |
| Start time of the synth | 1.4 to 1.9 ms | 2.4 to 2.5 ms (about +0.6 ms) |
| Time to render 64 voices (the default) | 0.02 to 0.03 ms per 5.80 ms block | 0.02 ms per 5.80 ms block |
| Working set at the end of the test | 16.3 to 16.8 MiB | 21.2 MiB |

With 9,786 voices sounding at once (limit 65,535), one block of 5.80 ms needed 2.83 ms (49 % of real time on one core); no extra memory was needed while playing (0.04 MiB).

Correction (12-23): 9,786 was as far as that test got, not the most the synth can play. The test struck the same keys again and again, of which Sonivox keeps 2 voices each (today the setting "Voices per key", 2 unless changed), and used some keys for which the sound has no notes. Repeated with that limit off and only keys that sound, all 65,535 voices sounded at once, again with no extra memory (0.01 MiB). One core cannot play that many in real time: the fastest block needed 26 ms for 5.80 ms of sound (a rough figure, the PC was busy with other work).

BASSMIDI companion voice limits (Sony; the companion's self-test plays 20,000 notes per second with a 1,000 ms hold for 12 seconds into its own MIDI device, policy 4, "play in another thread" off; the saved limit of 1,000 is put back afterwards; block length 2.90 ms):

| Voice limit | Sound gaps | Slowest block | Notes held back to keep blocks on time |
|---|---|---|---|
| 256 | 0 | 4.6 ms | 14 |
| 500 | 0 | 5.2 ms | 79 |
| 1,000 | 0 | 5.6 ms | 665 |
| 2,000 (3 runs) | 0, 0, 0 | 4.7 to 6.8 ms | about 2,000 to 2,200 |
| 3,000 (3 runs) | 0, 0, 0 | 3.8 to 6.5 ms | about 2,650 to 2,830 |
| 3,500 | 0 | 10.2 ms | 2,866 |
| 4,096 (3 runs) | 4, 3, 4 | 19 to 21 ms | about 1,900 to 2,300 |
| 8,192 | 52 | 19 ms | 79 |
| 16,384 | 112 | 74 ms | 364 |

Sound gaps are the audible result: none up to 3,500, always some from 4,096; the orange mark is the highest clean limit, 3,000. BASSMIDI 2.4.16 probe: the library accepts up to 13,765,870 voices but sets memory aside at once: +29.5 MiB at 100,000, +298 MiB at 1,000,000, +4,104 MiB at its own maximum, which is why the box stops at 100,000.

### BASSMIDI companion: packet intake (11-19)

The Sony phone, user file 1 from about 1:49 for 18 s, player built with -O2, companion debug build, companion "When full" = Drop oldest events, buffer 4096 (the settings in use on the test PC), profiler running as in a later development step. Before (companion of a later development step): lag maximum 702 to 769 ms, highest rate 1.67 to 1.77 million messages per second, most waiting in the player 1.20 to 1.27 million, the player's sending thread blocked in the write to the companion 124 to 162 ms of every 250 ms during the burst (838 ms over the run). After (3 runs plus one with an off-CPU profile): lag maximum 16 to 41 ms, highest rate 2.18 million messages per second (the burst's own rate), most waiting 106,000 to 277,000, blocked in the write 0 to 20 ms per 250 ms in the burst (219 ms over the run, spread thinly). Companion per run: accepted 1.13 to 1.16 million (before 1.30 to 1.33), dropped 1.85 to 1.87 million (before 1.39 to 1.40), late messages 61,000 to 77,000 with worst 3.8 to 16.8 ms (before about 600,000, worst 16.2 ms), slow blocks 272 to 315 (before 410). As an earlier development step expected: the player no longer waits, and the companion's synth (already at 1000 voices) throws away more of the burst instead.

PC host check (event buffer with its event thread, packets of 333 three-byte messages): one message at a time 1.6 to 1.9 million messages per second before; 2.5 after the batch hand-over alone; 10 to 13 million per second with whole packets (Wait and Drop oldest events).

### Sonivox Wait with "Keep each audio block on time" and a large queue (11-19)

PC (WSL, Ubuntu 22.04), measuring program `sv_measure`, generated MIDI only, three runs each, before and after on the same machine within the same half hour. Mixing made to take 4.9 ms of each 5.8 ms block, 800,000 messages a second sent for 6 seconds. Messages handed over per block: 8 before, about 2,100 to 2,200 after; the 6 seconds of song took 12.2 to 13.1 s to play after, while before only 0.07 to 0.10 s of it had been heard after 20 s. Counting the waiting messages a second time in a block (size 100,000, median): 1.3 ms before, 0.016 ms after. Largest "Queue, waiting now (overdue)" in Wait with the setting on: 2,001 to 2,049 at size 2,000, 8,193 at size 8,192, 100,001 and 400,001 at the large sizes (before up to 12 times the size: about 24,000 at the small sizes, 190,000 and 760,000 at 100,000 and 400,000). How far the song position ran ahead of the sound, before and after: size 2,000 0.03 to 0.07 s and 0.02 s; size 8,192 0.03 to 0.04 s and 0.03 s; size 100,000 0.24 s and 0.13 s; size 400,000 0.96 s and 0.51 s. 6 seconds of song took 6.3 to 6.5 s at size 2,000 after, against 6.1 s before.

### Android built-in synth in Wait: a batch cut short by Stop (11-19)

Native synth test `test_wait_release_mid_batch_loses_nothing` (Linux build of the Android synth): 42 messages (20 notes in one batch, each with its release, then the restarted run's first note and its release), the wait let go in the middle of the batch. Before the fix 5 of the 42 reached the synth, 37 were refused at the let-go and lost, and a note was left sounding. After the fix all 42 reached the synth, once each, in order, with no note left sounding; 1 message was refused at the let-go (kept and sent later).

### Keep each audio block on time with every When full choice (11-19)

Sony, debug build, built-in synth Sonivox, Rate None. Method: each song played once per cell (box off, then on) at 64 and 16,384 voices, with each When full choice (Drop newest events, Wait, Drop oldest events, Drop newest notes, Drop oldest notes). Song time = file length divided by the measured speed of the player's own timeline in the log. Held-back blocks, Not played and gaps are the change during the run (the counters run on across songs).

- Our "ordinary" song (about 30 notes per second, 60 s): all 20 cells: song time 59.98 s, identical off and on (within 0.01 %); held-back blocks 0; sound gaps 0; Not played 0; waits 0; late buffers 0.
- Our "busy" song (about 256 notes per second, 60 s; peak 64 voices at the limit 64, 259 at 16,384): all 20 cells: song time 59.99 s, identical (within 0.01 %); Not played 0, gaps 0, waits 0. Held-back blocks 0 everywhere except one block in the cell Drop oldest notes, 16,384, on. Late buffers 0, except 1 or 2 in three "on" cells.
- "user file 2" (1:05, 2,911 notes): all 20 cells: song time 65.08 s, identical; held-back 0; gaps 0; Not played 0; one late buffer in one cell (Drop oldest notes, 16,384, on).
- Wait never slowed any of these songs (wait time 0 in every cell).
- "user file 1" (39.6 MB: 10.4 million events, 5.2 million notes, 3:37), 16,384 voices, Drop oldest events only. Off: song time 217.40 s of 217.40; held-back 823; late buffers 273; Not played 43,997; gaps 0; notes dropped by the voice rule 0; peak voices 11,711. On: song time 217.39 s; held-back 928; late 186; Not played 46,378; gaps 0; notes dropped 0; peak 11,835.
- The raw files of the busy and user-file-2 tables were lost (the measuring folder was deleted by something else during the run); those two tables are from the printed results. The ordinary table was run again afterwards.

Answers: the Drop rule at 16,384 voices (user file 1) did not act (the voice-rule counter stayed 0, the peak stayed below the limit); the 44 to 46 thousand notes not played came from the queue, and the box made no real difference (about 5 % more not played, fewer late buffers). Default on: song time within 0.01 % and about zero held-back blocks on ordinary songs. Not measured: a second and third user file; the Wait cells on user file 1.

### Windows synth app, BASSMIDI mode: Keep each audio block on time (11-19)

PC, bass test soundfont, 1,000 voices, 10 ms blocks, hand-over slowed to 20 microseconds per message, 2,000 messages per block offered in Wait. Worst block with the box off 45.0 ms, on 11.6 to 11.9 ms; 258 to 266 of about 560 blocks held messages back; Wait lost nothing (100,000 of 100,000 applied, order kept). Drop choices with the box on: about 26,000 to 27,000 of 100,000 applied. Window of the synth app in BASSMIDI mode: 1,166 by 803 pixels (fits the 1,080-pixel-high screen).

Stuck notes (DD-522), BASSMIDI flood test, "Drop newest notes", 1,000 note-ons per block, 50 blocks: before the fix 432 keys stuck (9,219 note-ons and 18,914 note-offs reached BASSMIDI); after, 0 (11,212 note-ons and 17,609 note-offs). Built-in synth, 945 note-ons per block, event buffer 4,096: before 50 voices left sounding with the box on and 37 with it off; after 0.

### BASSMIDI companion: Keep each audio block on time (11-19 to 11-20)

Sony, installed build, box off against on. Stress: 10,000 messages per second for 12 s, voice limit 1,000, batch size 32; every run 0 dropped, 0 refused, 0 sound gaps.

| When full choice | Blocks that held messages back, off / on | Late messages, off / on | Worst lateness (ms), off / on |
|---|---|---|---|
| 0 Wait | 1,595 / 8 | 26 / 199 | 0.78 / 5.88 |
| 1 Drop newest events | 1,204 / 10 | 207 / 6,144 | 1.35 / 13.0 |
| 2 Drop newest notes | 848 / 14 | 48 / 200 | 0.90 / 3.97 |
| 3 Drop, report busy | 852 / 11 | 59 / 133 | 0.87 / 5.21 |
| 4 Drop oldest events | 879 / 14 | 66 / 110 | 1.90 / 3.63 |
| 5 Drop oldest notes | 936 / 11 | 122 / 1,507 | 2.14 / 5.16 |

Ordinary songs through the player (Drop oldest events): a 30 notes per second song (60 messages per second) and a 256 notes per second song (512 per second) ran at 60.0 and 512.0 messages per second with the box off and on, whole song accepted, 0 dropped, 0 gaps, 0 blocks held back. User file 1, 58.6 s: 530,661 messages accepted off, 538,050 on (0.2 to 1.1 percent ahead at 10 to 55 s), 0 dropped, 0 gaps, 0 held back; late messages added 50 off, 304 on, worst lateness 10.6 / 13.5 ms. Batch size 8, 32 and 64 (box on, Wait): held back 14 / 11 / 13, late 177 / 94 / 197, no gaps; 32 kept. The Sony never reached an overload where the box changes the outcome, so only side effects show. Result: on by default in the companion. Details: internal development notes.

The Linux synth app's box (DD-523) is off by default until a WSL measurement; none has been made.

### How many voices each synth can sound before gaps (11-20)

5:14 to 5:32 PM, plus the Windows BASSMIDI part at 6:30 PM. Quiet PC; G6 (Android 9, arm64, governor "interactive").

Method. Sonivox on the PC (the Linux build of the same synth, run in WSL) and on the G6 (arm64, offline, no audio device, compiled with the NDK clang and run from a temporary folder, since removed): a generated steady test, no user file. N sustained notes (organ, program 16, 15 channels, keys 36 to 96), 40 blocks of settling, then 10 s of blocks timed one by one. 22,050 Hz, 128-frame blocks (5.805 ms), built-in sounds, normal filter and reverb on, voice limit 65,535, same-key limit off. A block is late when mixing took longer than 5.805 ms. BASSMIDI companion on the G6 (Android 6+ build): its own self-test (broadcast to SelfTestReceiver) plays notes held 1,000 ms for 10 s into its own MIDI device; voice limit 100,000 for the run (the user's 256 restored), policy 4; soundfont complegacy-test.sf2 (our small test font); block 2.67 ms; sound delay 61 ms; "Keep each audio block on time" run on (default) and off. BASSMIDI on the PC: the synth app in BASSMIDI mode, real output Headphones (Realtek), 48,000 Hz, buffer 40 ms, interpolation off, reverb and chorus on, limiter off; soundfont SGM-V2.01.sf2 (247 MB); organ on 16 channels, N notes held 10 s, sent through the bridge DLL; own ini with --no-save (the saved limit untouched). The app's voice limit tops out at 1,000, so the test could not go higher.

Sonivox, PC (1,722 blocks per run):

| Voices | Late blocks | Mean mix time (% of block) | Worst block |
|---|---|---|---|
| 4,000 | 0 | 21 % | 5.4 ms |
| 5,000 (3 runs) | 0, 0, 1 | 22 to 24 % | 3.5 to 6.7 ms |
| 6,000 (3 runs) | 1, 0, 0 | 26 to 27 % | 3.4 to 6.5 ms |
| 7,000 (3 runs) | 0, 0, 6 | 30 to 32 % | 4.0 to 12.6 ms |
| 8,000 (3 runs) | 7, 0, 0 | 37 to 42 % | 4.1 to 12.7 ms |
| 10,000 | 1 | 44 % | 6.0 ms |
| 14,000 (2 runs) | 2, 10 | 61 % | 8.4 to 8.9 ms |
| 15,000 | 14 | 66 % | 8.7 ms |
| 16,000 (3 runs) | 88, 51, 31 | 73 to 81 % | 9.1 to 14.6 ms |
| 18,000 | 80 | 80 % | 9.1 ms |
| 20,000 | 137 | 91 % | 12.3 ms |
| 24,000 | 1,542 | 108 % | 18.5 ms |
| 32,000 | 1,722 (all) | 145 % | 20.3 ms |

Edge: about 15,000 voices keep late blocks under 1 %; the average reaches 100 % at about 22,000.

Sonivox, G6:

| Voices | Late blocks | Mean (% of block) | Worst block |
|---|---|---|---|
| 2,000 | 0 | 36 % | 5.4 ms |
| 2,500 (3 runs) | 1, 1, 0 | 38 to 46 % | 4.2 to 6.3 ms |
| 3,000 | 2 | 49 % | 7.0 ms |
| 4,000 | 1 | 55 % | 6.0 ms |
| 5,000 (2 runs) | 6, 13 | 72 % | 7.9 to 8.5 ms |
| 6,000 | 88 | 75 % | 7.9 ms |
| 7,000 | 400 | 96 % | 11.4 ms |
| 8,000 | 442 | 105 % | 9.8 ms |
| 9,000 | 1,722 (all) | 129 % | 13.9 ms |

Edge: about 5,000 voices under 1 % late; 100 % at about 7,500 (the phone's clock speed varies, so the middle rows are noisy).

BASSMIDI companion on the G6, keep-block ON (rate = notes started per second):

| Notes/s | Peak voices | Notes dropped | Sound gaps |
|---|---|---|---|
| 2,000 | 1,005 | 0 | 0 |
| 4,000 (3 runs) | 1,934 to 1,939 | 0 | 0 |
| 5,000 | 2,443 | 0 | 0 |
| 6,000 | 2,958 | 1,601 | 0 |
| 7,000 | 3,238 | 3,946 | 0 |
| 8,000 to 32,000 | 3,300 to 3,730 | 5,360 to 50,647 | 0 |

OFF (the phone's real speed):

| Notes/s | Peak voices | Slowest block | Sound gaps |
|---|---|---|---|
| 4,000 | 1,980 | 7.9 ms | 0 |
| 6,000 | 2,855 | 10.8 ms | 0 |
| 8,000 | 3,943 | 21.7 ms | 0 |
| 12,000 | 6,072 | 32.1 ms | 0 |
| 14,000 (2 runs) | 7,174 to 7,303 | 25 and 67 ms | 0, 0 |
| 16,000 | 27,447 | 9.2 s (stall) | 2 |
| 24,000 | 30,004 | 9.4 s (stall) | 1 |

Blocks over 2.67 ms are common from 1,000 voices (the 61 ms delay hides them); the edge is where a block exceeds the delay.

BASSMIDI on the PC (synth app, limit 1,000 = its maximum):

| Notes held | Voices sounding | Render time (mean / worst) | Slowest block | Sound gaps | Late messages |
|---|---|---|---|---|---|
| 250 | 500 | 10 % / 10.6 % | 2.4 ms | 0 | 0 |
| 500 | 1,000 (at the limit) | 16 % / 17.5 % | 8.0 ms (80 % of a block) | 0 | 0 |
| 2,000 | 1,000 (notes beyond stolen) | 9 to 15 % / 17 % | 8.9 ms | 0 | 24 (from the note burst) |

The soundfont layers each note, so 500 notes made about 1,000 voices. Render time grows about 1.5 % per 100 voices; a straight-line guess puts 100 % near 6,000 voices (an estimate, not measured). No gap in any run (the output clipped, as expected). The Sonivox rows count late 5.8 ms blocks without a sound buffer; the companion rows count audible gaps behind a 61 ms delay, so the yardsticks differ.

### Android built-in synth: sound output and sound buffer on the real audio (10-25)

Measured on the Android phone (Sony XQ-DQ72, Android 15) for prompt 013 (DD-181, follows DD-167), with the native test program `midibn-synth-tests --stress-live`: real audio output, 20 % volume, the built-in sounds, generated notes held 100 ms, 15 channels, 8 seconds per rate after a 1 second warm-up. Two complete runs (the two agreed within a few points); the mean is shown. Each cell: **late buffers / render calls** (a render call is late when it took longer than the audio it made), **average / worst milliseconds per render call**, and **audio on time** = the share of the 8 seconds of audio that Android really received (the rest is a stall, heard as silence; this is the figure that matches what is heard). The voice limit is the Synth settings voice limit. The first column of settings is what the player did before DD-181 (OpenSL ES, Normal buffer, 3 x 256 frames, about 35 ms). Larger = 512 frames per buffer (about 70 ms), Largest = 1024 frames (about 139 ms); on AAudio Android caps the queue at about 60 ms.

| voice limit | events/s | OpenSL ES Normal (before) | OpenSL ES Larger | OpenSL ES Largest | AAudio Normal | AAudio Larger | AAudio Largest |
|---|---|---|---|---|---|---|---|
| 64 | 100,000 | 37/690 late, 3.9/17 ms, **100%** | 0/346 late, 7.0/20 ms, **100%** | 0/172 late, 13.9/28 ms, **100%** | 1/690 late, 3.8/14 ms, **100%** | 0/346 late, 7.9/19 ms, **100%** | 0/172 late, 12.8/25 ms, **100%** |
| 64 | 300,000 | 97/682 late, 6.3/35 ms, **99%** | 65/334 late, 12.2/42 ms, **97%** | 3/165 late, 22.9/56 ms, **95%** | 87/686 late, 7.0/26 ms, **99%** | 68/346 late, 12.9/45 ms, **100%** | 1/173 late, 23.6/50 ms, **100%** |
| 256 | 100,000 | 82/684 late, 6.3/36 ms, **99%** | 58/331 late, 13.8/47 ms, **96%** | 8/161 late, 28.2/54 ms, **93%** | 69/680 late, 7.5/30 ms, **99%** | 68/345 late, 14.5/44 ms, **100%** | 6/173 late, 26.9/50 ms, **100%** |
| 256 | 300,000 | 175/612 late, 10.3/76 ms, **89%** | 81/263 late, 22.9/116 ms, **76%** | 54/108 late, 56.8/125 ms, **63%** | 215/569 late, 10.9/41 ms, **83%** | 83/320 late, 20.0/125 ms, **93%** | 43/138 late, 44.0/130 ms, **80%** |
| 1024 | 40,000 | 134/654 late, 9.7/54 ms, **95%** | 71/281 late, 22.2/82 ms, **81%** | 66/119 late, 52.1/102 ms, **69%** | 110/617 late, 9.7/31 ms, **89%** | 63/331 late, 19.3/85 ms, **96%** | 45/159 late, 38.8/103 ms, **92%** |
| 1024 | 100,000 | 129/596 late, 9.8/97 ms, **86%** | 70/271 late, 20.9/141 ms, **79%** | 41/117 late, 50.0/173 ms, **68%** | 123/643 late, 9.1/82 ms, **93%** | 88/310 late, 19.5/144 ms, **90%** | 35/132 late, 46.1/161 ms, **76%** |
| 1024 | 200,000 | 178/629 late, 9.8/129 ms, **91%** | 80/254 late, 23.5/195 ms, **74%** | 57/128 late, 45.5/209 ms, **74%** | 194/576 late, 10.7/40 ms, **84%** | 99/323 late, 19.2/200 ms, **94%** | 45/145 late, 42.5/205 ms, **84%** |
| 4096 | 40,000 | 109/658 late, 8.5/77 ms, **95%** | 64/262 late, 22.6/163 ms, **76%** | 58/128 late, 45.8/174 ms, **74%** | 129/620 late, 9.7/30 ms, **90%** | 84/331 late, 18.9/165 ms, **96%** | 42/141 late, 44.6/194 ms, **82%** |
| 4096 | 60,000 | 150/652 late, 9.8/52 ms, **95%** | 86/265 late, 24.6/218 ms, **77%** | 78/105 late, 62.8/291 ms, **61%** | 201/564 late, 11.1/45 ms, **82%** | 80/329 late, 19.8/199 ms, **95%** | 43/142 late, 46.6/281 ms, **82%** |
| 4096 | 100,000 | 189/534 late, 14.2/75 ms, **77%** | 127/219 late, 34.4/166 ms, **64%** | 30/30 late, 258.0/418 ms, **17%** | 266/305 late, 24.0/77 ms, **44%** | 78/273 late, 27.7/195 ms, **79%** | 52/120 late, 62.2/291 ms, **69%** |

- **A larger buffer is not a general cure.** In the lighter cases it removes the late buffers (limit 64 at 100,000 events/s: 37 late of 690 before, 0 with Larger; limit 64 at 300,000: 97 to 3 with OpenSL ES Largest) and the audio on time stays about 100 %. With OpenSL ES and many sounding voices it makes things worse: the time per frame of audio grows with the buffer (limit 4096 at 100,000: 56 microseconds per frame at Normal, 253 at Largest) and the audio on time falls (limit 1024 at 40,000: 95 % Normal, 81 % Larger, 69 % Largest).
- **AAudio with the Normal buffer is not better than OpenSL ES:** less audio on time in 6 of the 10 cases, the same in 3 (the light ones), more in one (limit 1024 at 100,000: 93 % against 86 %). Examples: limit 4096 at 100,000: 44 % against 77 %; limit 4096 at 60,000: 82 % against 95 %. Android counted 100 to 190 under-runs in the worst AAudio cases.
- **AAudio with the Larger buffer was the best setting for the busiest files:** limit 4096 at 100,000: 79 % against 77 % (OpenSL ES Normal); limit 1024 at 200,000: 94 % against 91 %; limit 256 at 300,000: 93 % against 89 %; limit 4096 at 60,000: 95 %, equal; at about 60 ms of delay instead of 35 ms. At the lightest loads all six settings are equal in audio on time.
- **Even the best setting cannot keep up at the highest loads** (limit 4096 at 100,000 events/s: about 80 % on time). The cost is the synth's own work on the phone's processor (DD-167, limits 2 and 3); neither the buffer nor the output API changes that.
- **Delay:** Normal about 35 ms, Larger about 70 ms (60 ms on AAudio), Largest about 139 ms (60 ms on AAudio, with a 1024-frame callback; the queue is then only 1.3 callbacks, which is why AAudio Largest does worse than Larger).
- **Audio session id (for equalizer apps):** obtained on the phone with AAudio (a new number at each start); OpenSL ES gives none (0). Whether an equalizer app reacts was not checked.
- Logs: internal development notes (`matrix1.log` and `matrix2.log` raw, `table-both.txt`, `table.md`).

### Android built-in synth: note timing against the Sound buffer (10-30)

Offline test `tests/synth_timing_test.cpp` (real Sonivox, a simulated clock and a 3-buffer queue; 200 notes per row; delay = the time the note is heard minus the time its MIDI arrived, including the 2-buffer queue of the speaker, which is the same in both modes; Sonivox's own 0.2 ms attack removed). "Steady" = steady callbacks; "late 25 %" = each callback up to a quarter buffer late. Old = the whole buffer's messages applied at the buffer start; new = each message placed at its exact spot (DD-239). Times in ms.

| buffer | callbacks | mean delay old / new | jitter (std) old / new | spread (max-min) old / new |
|---|---|---|---|---|
| 11.6 ms (Normal) | steady | 28.6 / 34.9 | 3.37 / 1.67 | 11.5 / 5.8 |
| 11.6 ms | late 25 % | 27.4 / 34.8 | 3.41 / 1.68 | 13.2 / 6.1 |
| 23.2 ms (Larger) | steady | 58.2 / 69.7 | 7.00 / 1.71 | 23.0 / 5.9 |
| 23.2 ms | late 25 % | 54.7 / 69.5 | 7.14 / 1.71 | 27.3 / 5.9 |
| 46.4 ms (Largest) | steady | 116.3 / 139.2 | 12.88 / 1.65 | 46.0 / 5.9 |
| 46.4 ms | late 25 % | 110.3 / 138.8 | 13.50 / 1.61 | 54.6 / 6.1 |

- A stalled callback (150 ms late): the notes before and after it keep the same spread (5.8 to 5.9 ms); the messages that arrived during the stall are the only late ones (1 counted, worst 109 ms at Normal, 34 ms at Largest).
- Both sinks use the same render call with the same buffer sizes (AAudio's queue is capped at about 60 ms, which changes the constant delay, not the spread).
- Limiter (DD-240): a loud chord at 200 % volume clipped 13,800 samples without the limiter and 624 with it (169 limited blocks); the peak stayed above a quarter of full scale.
- Limit of the model: the phone's real callback timing is only simulated; the phone check (`archive/MILESTONE_8_PLAN.md`) confirms it. Raw table: internal development notes.

### Android built-in synth: voice bookkeeping and overload relief (10-30)

Offline stress run of the real Sonivox, no phone: WSL Ubuntu on the development PC, x86-64, `-O2`, single thread, `midibn-synth-tests --stress <limit> 100 10 - <rate>` (generated note-on/note-off pairs on 15 channels, each held 100 ms, 10 s of audio, 516 buffers of 11.61 ms). Load = render time per buffer / 11.61 ms; above 100 % the synth cannot play this in real time on that machine. Two interleaved rounds per row, old (the `base` build) and new back to back, because this PC's speed moves from minute to minute. The audio hash of every row is identical before and after. Full lines: internal development notes. The phone's numbers will differ (arm64, a callback thread 5 to 10 times slower than a busy thread); the ratio is the claim.

**Profile before the change** (limit 4096, 60,000 events/s, `gprof`): `VMUpdateAllNotesAge` 29 %, `VMStopNote` 18 %, `VMCheckPolyphonyLimiting` 18 %, mixing (`WT_Interpolate` + `WT_VoiceGain`) 29 %, the rest 6 %. At limit 1024 `VMStealVoice` alone was 58 %.

**Voice bookkeeping (DD-259), before and after:**

| voice limit | events/s | before: avg ms per buffer (load), late buffers | after: avg ms (load), late buffers | ratio |
|---|---|---|---|---|
| 4096 | 20,000 | 4.45 and 4.78 (38 %, 41 %), 3 and 1 | 2.88 and 3.60 (25 %, 31 %), 0 and 0 | 1.4 times |
| 4096 | 60,000 | 12.17 and 10.84 (105 %, 93 %), 241 and 104 | 4.62 and 4.76 (40 %, 41 %), 1 and 0 | 2.4 times |
| 4096 | 100,000 | 20.19 and 20.37 (174 %, 175 %), 516 and 516 | 6.47 and 6.56 (56 %, 57 %), 0 and 8 | 3.1 times |
| 1024 | 100,000 | 6.27 and 6.60 (54 %, 57 %), 0 and 7 | 5.25 and 4.33 (45 %, 37 %), 4 and 0 | 1.4 times |
| 1024 | 200,000 | 11.84 and 11.17 (102 %, 96 %), 175 and 126 | 7.33 and 7.08 (63 %, 61 %), 4 and 2 | 1.6 times |
| 256 | 100,000 | 1.57 and 1.58 (14 %, 14 %), 0 and 0 | 0.98 and 1.00 (8 %, 9 %), 0 and 0 | 1.6 times |

Of the new time, parse (the MIDI bookkeeping) is 7 to 28 % at limit 4096 (it was 35 to 76 %); mixing is the larger part now. An earlier single run of the old code gave 51 ms at limit 4096 and 100,000 events/s and 14 ms at limit 1024 and 100,000 events/s: the PC's own variation, which is why only the interleaved pairs are used. Hashes of the six longer runs (`4871ab3d`, `55016b9f`, `14af0811`, `b472fca3`, `381684eb`, `0affd541`) match before and after.

**Overload relief (DD-260), limit 4096, wall clock** ("off" is the default of the offline tests; the sound differs by design, so no hash comparison):

| events/s | relief | avg ms per buffer (load) | late buffers of 861 | voices shed | buffers with the relief active |
|---|---|---|---|---|---|
| 150,000 | off | 16.72 (144 %) | 719 | - | - |
| 150,000 | on | 7.75 (67 %) | 4 | 31,402 | 87 |
| 250,000 | off | 30.31 (261 %) | 861 | - | - |
| 250,000 | on | 8.77 (76 %) | 13 | 308,254 | 883 |

Not overloaded: two synths, 60 buffers, identical samples, 0 shed. Whether the cut-short fade-outs are audible on a real file is a listening question for the phone (`archive/MILESTONE_8_PLAN.md`).

### Android built-in synth: AAudio against OpenSL ES under a very dense file (11-01)

Sony XQ-DQ72, a dense phone MIDI file (about 5.1 million notes), same settings, one run per output; note internal development notes.

| Figure | AAudio | OpenSL ES |
|---|---|---|
| Render time, share of an 11.6 ms buffer | 22 % | 32 % |
| Worst buffer | 48 to 52 % | 125 to 157 % |
| Late buffers | 0 or 1 | 12 and 16 |

Decision (amended 2026-11-17: the default is now OpenSL ES, DD-465): AAudio stays the default. Found on the way: "Reset statistics" on the Live tab does not clear the synth's own counters (late buffers, shed, stolen notes, longest buffer); they restart only with the app (a question for the user).

### Android Sonivox: AAudio with effects (11-17)

30 test notes through MIDI In, Normal sound buffer. "Delay to the speaker" is AAudio's own figure.

| Request | Track Android gave | Queue | Delay to the speaker | Times the sound ran dry |
|---|---|---|---|---|
| AAudio, Lowest delay (no effects) | fast, 48,000 Hz, main output | 1,671 frames (35 ms) | 66 ms | 0 |
| AAudio, Low delay with effects, before the fix | fast, 48,000 Hz (effects skipped) | 1,671 frames (35 ms) | 64 ms | 0 |
| AAudio, Low delay with effects, after the fix | normal, 22,050 Hz, main output, own session | 1,780 frames (81 ms) | 173 ms | 1 (at start) |
| OpenSL ES, Low delay with effects | normal, 22,050 Hz, main output, own session | 1,780 frames (81 ms) | not reported by OpenSL ES | not counted |

The help says: "Low delay with effects: equalizer apps and other effects work; notes sound later (on some phones about a tenth of a second later)."

(Since 12-14 these choices are named "Low delay w/ effects" and "Lowest delay, no FX"; the table keeps the names used when it was measured.)

### Sound gaps counted with OpenSL ES (11-19)

Simulation: 27 hours of steady sound in nine look rhythms and mixer steps (10, 20 and 40 ms, steps up to 3 ms late, clocks 300 ppm apart): no false gap. Single one-step gaps found: about 83 to 92 % on 20 and 40 ms mixers, almost none on a 10 ms mixer; gaps of two or three steps: all found, about 1 in 1,000 counted twice.

G6 (Android 9, android6 build, debug): at rest and under a light song (about 6.6 ms render of 11.6 ms) the box shows 0 with OpenSL ES. A heavy test song (3,505 voices at most, tempo 400 %, voice limit 16384, Sound buffer Normal 35 ms) made the render peak 551 % of a block: OpenSL ES counted 10 gaps. The same song with 16 busy loops on the other cores: OpenSL ES 26, AAudio 240 (AAudio then ran a 61 ms buffer; its figure is the system's own under-run count). The runs differ in load, so the two numbers are not like for like; OpenSL ES counts at most one gap per 0.2 s window. With the synth not running the box shows "--".


## Part 4. Devices, operating systems and phones

### Direct WinMM on this PC (Windows 10 22H2, Xeon W-11855M; 10-16, quiet, Balanced plan)
`midibn-direct-check` (the Windows 11 check package's program) on the real drivers, silent messages only, one program at a time:
- **OmniMIDI:** standard WinMM 0.053 million messages per second (about 19 µs each), direct access 41.6 million (24 ns each), 5 of 5 rounds, no errors.
- **VirtualMIDISynth #1:** standard 0.050 million, direct 5.4 million, 5 of 5 rounds. Its speed is **limited by the synth** (VirtualMIDISynth 2.x has an internal bottleneck); it is kept for compatibility and correctness only, and no conclusion is drawn from its speed.
- The single-instance guard was confirmed: a second copy started while the first ran waited for it and then ran on its own.

### Direct WinMM on a first tester's Windows 11 PC (the Windows 11 check package; recorded 10-17)
`midibn-direct-check` run once by a tester on a Windows 11 PC, silent messages only.
- **The PC:** Windows build 22631.6199 (Windows 11 23H2; the registry's product name says "Windows 10 Pro", which is normal for Windows 11), AMD Ryzen 9 9950X3D, 32 logical processors.
- **Windows MIDI Services (MidiSrv):** not installed, so this PC still uses the classic WinMM path. OmniMIDI is registered as `midi3` in the system folder.
- **Both start-up paths worked** (the program starting the driver itself, and the driver already started by Windows).
- **OmniMIDI through direct access:** 5 of 5 rounds passed; SysEx completions 3 of 3; nothing outstanding after close; no errors.
- **First open:** 4.9 s (OmniMIDI starting its synthesizer).
- **Speed:** standard WinMM 0.041 million messages per second (24,460 ns each); direct access 58.7 million (17 ns each), about 1,437 times faster.
- **Not claimed:** nothing beyond this one PC is claimed about Windows 11. The machine with Windows MIDI Services installed has not been tested.

### Direct WinMM on a second tester's Windows 11 PC, with Windows MIDI Services installed (run 10-18, recorded 10-24)
`midibn-direct-check` (64-bit program) run once by a second tester, silent messages only. The machine is not named here.
- **The PC:** Windows build 26200.9457, display version 25H2 (Windows 11 25H2; the registry's product name says "Windows 10 Home", which is normal for Windows 11), AMD Ryzen 5 5600GT with Radeon Graphics, 12 logical processors, 9.8 % busy before the check.
- **Windows MIDI Services:** the service `MidiSrv` is **installed and running**; `C:\Windows\system32` holds 10 `Midi2.*.dll` files (the transports and transforms) plus `midimap.dll` and `MidiSrv.exe`.
- **Drivers32 list:** `midi` = `wdmaud.drv` (Windows' own driver, refused); `midi1` = **`wdmaud2.drv`**, listed as a user-mode driver, found and loaded, **0 devices**; `midi2` = `OmniMIDI.dll` in the system folder itself, 1 device; `midimapper` = `OmniMIDI\OmniMapper.dll` (the MIDI Mapper, refused). Both start-up paths (the program starting the drivers itself, and the drivers already started by Windows) give the same list.
- **WinMM devices:** device 0 "Microsoft GS Wavetable Synth" (no driver this program may open directly serves it: standard path); device 1 "OmniMIDI": direct access possible through `OmniMIDI.dll`, the driver's own device 0, borrowed from winmm.
- **OmniMIDI through direct access:** 5 of 5 rounds passed; SysEx completions 3 of 3; nothing outstanding after close; no errors; no busy waits. First open 1,525.59 ms.
- **Speed:** standard WinMM 0.030 million messages per second (33,633 ns each; 29,733 per second in the RESULT line); direct access 20.649 million (48 ns each), **694.5 times** as fast.
- **What it shows:** Direct mode still works on a Windows 11 PC that has Windows MIDI Services running. `wdmaud2.drv`, the new service's driver, appears as a user-mode driver with no devices; it is not a target for direct access (see Step 3 of prompt 012: classify it as Windows' own driver and refuse it).
- **Not claimed:** nothing beyond these two Windows 11 PCs.

### Direct WinMM stress: the watchdog findings (10-16, before the fix)

The stress run opens the driver, floods it, then stops, closes or panics during the flood, 200 cycles per mode; a 30 s watchdog ends the process if no cycle finishes.

| run | driver | stop | close | panic |
|---|---|---|---|---|
| 4:11-4:26 AM (VirtualMIDISynth busy) | VirtualMIDISynth #1 (limited by the synth) | 200 of 200, open about 1.4 ms | 200 of 200 | 200 of 200 |
| 4:11-4:26 AM (VirtualMIDISynth busy) | OmniMIDI | **hung: watchdog fired, exit 3** | 200 of 200 (open mean 136-150 ms, maximum about 310 ms) | 200 of 200 |
| 6:02-6:29 AM (quiet) | OmniMIDI | **watchdog fired 6:23:49, exit 3** | **watchdog fired 6:24:51, exit 3** | **watchdog fired 6:25:40, exit 3** |

The watchdog worked every time (no process was left behind). With the code as it was (before the fix) the hang on OmniMIDI is therefore frequent, not rare: one of three modes in the first run, all three in the second. The fix (DD-094) must be confirmed on the real driver after the merge; the real-driver reproduction stays with the main session. The single-instance guard and the forced exit of the Windows 11 check package were confirmed on the real drivers at 4:05 AM (see the earlier section; the package is ready to send).

### Keeping the device open across Stop (10-17)

`run-device-measurements.ps1 -StressOnly -StressKeepOpen`: 200 open, flood, Stop (or panic) cycles on ONE output object that stays open, as the player now does in Direct mode. (Prompt 009, closing and reopening every cycle: OmniMIDI's close hung after 2 to 198 cycles.)

| Driver | Mode | opens answered by the open device | times the driver stopped answering | Stop / panic, longest | final close |
|---|---|---|---|---|---|
| OmniMIDI | Stop | 199 | 0 | 2.6 ms | 4.3 ms |
| OmniMIDI | panic | 199 | 0 | 11.1 ms | 1.8 ms |
| VirtualMIDISynth | Stop | 199 | 0 | 12.0 ms | 12.1 ms |
| VirtualMIDISynth | panic | 199 | 0 | 32.5 ms | 20.5 ms |

The player's Short scenario (Play, Stop, Play, Stop) in Direct mode passed on OmniMIDI and on VirtualMIDISynth.

### Threads in the player's process (10-17)

| Source | Threads created in the player's process |
|---|---|
| OmniMIDI (standard WinMM, KDMAPI and direct alike) | its OmniMIDI.dll worker (Normal at open, raised to Time Critical while playing); two BASS.dll threads at Time Critical; one BASS.dll thread Above Normal; a BASSWASAPI thread at priority 13; two BASSMIDI threads Normal |
| VirtualMIDISynth | one thread at Lowest (its synthesizer runs in its own service process) |
| v2's own | the playback worker ("MIDI bottleneck scheduler") and the display pacer, both Above Normal; none Time Critical |

Conclusion: the Time Critical threads seen on the Windows XP test PC are OmniMIDI's (its audio library). Direct mode adds no thread; its extra load is only the higher send rate. OmniMIDI's author has abandoned the project, so there is no one to report a close hang to; v2 works around it (DD-094).

### Large memory addresses, x86 build (10-17)

The probe fills the low 2 GB, then sends controllers 121 and 123 and a GM System On SysEx from a buffer at 0x8FFF0000 (silent). All PASS: OmniMIDI standard WinMM, VirtualMIDISynth standard WinMM, OmniMIDI direct, VirtualMIDISynth direct, OmniMIDI KDMAPI; 46 to 245 program allocations above 2 GB while the output was in use, 0 below. The x86 player with a generated silent 104,000,000-event file (memory warning "3.10 GiB", Continue): the Short scenario passed on OmniMIDI standard WinMM, KDMAPI and Direct (21 checks each).

### One or two logical processors on Windows 10 (10-17)

x64 build, process restricted to logical processor 1 (mask 1) or 1+2 (mask 3, the two hyper-threads of one core), `midibn-few-cpu-measure`: real engine and clock, output None with a 300 ns busy cost per message, a silent fixture of 15 million controller events in 5 s (so the worker is always behind), a stand-in Time Critical "audio" thread busy 0 % or 30 % of every 10 ms, a stand-in Normal "window" thread wanting to run 60 times a second. 3 interleaved rounds, medians. Lag = how much later than 5 s the song ended.

| processors / audio | option | lag (s) | M events/s | window wake delay p50 / p99 / max (ms) |
|---|---|---|---|---|
| 1 / 0 % | off | 3.5 | 1.76 | 0.2 / 12 / 5,497 |
| 1 / 0 % | Normal threads | 4.9 | 1.52 | 38 / 99 / 168 |
| 1 / 0 % | yield 2 ms | 4.0 | 1.66 | 1.9 / 41 / 108 |
| 1 / 0 % | nap 20 ms | 4.6 | 1.56 | 12 / 51 / 611 |
| 1 / 30 % | off | 7.0 | 1.25 | 0.5 / 4.8 / 4,871 |
| 1 / 30 % | Normal threads | 8.4 | 1.12 | 61 / 141 / 219 |
| 1 / 30 % | yield 2 ms | 7.7 | 1.18 | 2.5 / 11 / 110 |
| 1 / 30 % | nap 20 ms | 8.9 | 1.08 | 13 / 40 / 762 |
| 2 / 0 % | off | 1.7 | 2.23 | 0.4 / 15 / 62 |
| 2 / 0 % | Normal threads | 1.9 | 2.19 | 0.4 / 20 / 32 |
| 2 / 0 % | yield 2 ms | 1.8 | 2.19 | 0.3 / 11 / 32 |
| 2 / 30 % | off | 1.9 | 2.18 | 0.6 / 44 / 125 |
| 2 / 30 % | Normal threads | 2.4 | 2.02 | 0.6 / 36 / 65 |
| 2 / 30 % | yield 2 ms | 2.4 | 2.04 | 0.6 / 17 / 66 |

Findings: (1) On ONE processor with the worker behind, the Above Normal worker starves Normal threads for about 5 seconds at a time (the "sluggish Windows" symptom): the stand-in window thread's longest delay was 4.9-5.5 s. A Time Critical thread on the same processor halves throughput simply by taking 30 % of it. (2) `yield 2 ms` cuts the longest delay to about 110 ms for 10-15 % more lag while behind; Normal priority also fixes it but costs 20-40 %; nap is worse than yield. (3) On TWO logical processors nothing starved (longest delay 62-125 ms without any option) and every option only costs throughput; recommendation: restrict any option to exactly one usable processor. (4) Not measured then: a real Hyper-Threaded Pentium 4 (measured on 2026-10-29, see "Few-processor measurement on the real Pentium 4" below: nothing starved with 2 logical processors) and OmniMIDI's real thread. (5) The dense-song fast path bypasses the ordinary send function, so the yield hook is in both.

**Package form, this PC (prompt 012; DD-132).** `midibn-few-cpu-measure --auto` (XP IA32 name `v2-xp-few-cpu-ia32.exe`): its own silent test file (controller messages only, 250,000 a second for 3 s), output None with a counter costing 5 microseconds per message so playback always falls behind (no device, no driver, no sound), the option "Let other programs run while playback is behind" (yield every 2 ms) off against on, with 2 logical processors (the two lowest usable ones) and with 1, in 2 interleaved rounds, medians; 12 logical processors restricted by affinity; 34-35 s in total on x64 and on XP IA32.

| processors / option | behind at end | messages/s | competing thread delay typical / 99 % / longest (ms) |
|---|---|---|---|
| 2 / off | 0.9 s | 190,000 | 0.0 / 11 / 59 |
| 2 / on | 1.0 s | 187,000 | 0.1 / 3 / 18 |
| 1 / off | 1.1 s | 183,000 | 0.7 / 2,867 / 2,867 |
| 1 / on | 1.0 s | 184,000 | 1.9 / 7 / 29 |

(x64; IA32 gives the same picture: 1 processor off, longest 3,596 ms; on, 24 ms.) On one logical processor the option removes the multi-second starvation of ordinary threads at no measurable cost in playback; on two it changes little. This is the same finding as the table above, now in a form the real Pentium 4 can run; the real-PC figure decides, and this PC is not a Pentium 4.

### MIDI In on Windows against a loopback port (10-30)

x64 Release build, player output None, the virtual "loopMIDI Port" as input. 200 note on/off pairs at 50 pairs/s: +400 received, +400 played, 0 dropped. A flood of 20,000 messages (about 13,000/s) without limits: +20,000 played, 0 dropped. The same flood with Queue length limit 10, "Events per second" 1,000 and "Drop newest events": +20,000 received = +14,718 played + 5,282 dropped (other runs 16,517/3,483 and 10,005/9,995: the split depends on timing, the sum was exact every time). SysEx of 20 and 300 bytes in one piece: +1 / +1 / 0. 100 clock and 100 active-sensing messages are ignored and counted apart. Pictures and logs: internal development notes.

### Direct WinMM on Windows XP (10-16 to 10-30)
The user's real PC: Windows XP SP3, Pentium 4 3.80 GHz with Hyper-Threading (2 logical processors, 1 core), 32-bit check program, silent controller messages only, real OmniMIDI. Five self-test packages were run on it; every quick and full run passed (OVERALL PASS). Every full run from the third on also had the same test totals: traces 55, flows 110, models 9; explained differences 403 in traces and 761 in engine files; baseline 174 and engine runs 3,956 identical to v1. Numbers come from the result files (copies of the fifth run in internal development notes; details in `XP_COST_LOG.md`).

| Run (package; recorded) | Quick / full run, total time | Standard WinMM (million messages/s) | Direct access (million/s, ns per send) | Direct is faster by |
|---|---|---|---|---|
| 1st (prompt 008; 10-16) | check only: 10 s / 8 s | 0.59 | 5.5 (182 ns) | 9.3 times |
| 2nd (prompt 009; 10-17) | 117 s / 905 s | 0.58 | 2.26-2.45 (410-442 ns) | 3.9-4.2 times |
| 3rd (prompt 010; 10-18) | 145 s / 933 s | 0.600 | 6.437 (155 ns) | 10.7 times |
| 4th (prompt 011; run 10-18, recorded 10-24) | 144 s / 941 s | 0.594 (1,683 ns) | 6.468 (155 ns) | 10.9 times |
| 5th (prompt 012; run 10-29, recorded 10-30) | 192 s / 984 s | 0.598 (1,673 ns) | 6.284 (159 ns) | 10.5 times |

- The speed figures are the full run's check; the quick runs' checks were 0.562 against 6.614 million (11.8 times) in the 4th and 0.474 against 6.503 million (13.7 times) in the 5th. All had 3 of 3 rounds and no errors; first open took 1.1 to 3.5 s (OmniMIDI starting its synthesizer).
- The 2nd run was slower because DD-094's call gate put two locked processor operations around every send (over 100 ns each on a Pentium 4); DD-110 (one per send, none inside a burst) fixed it, confirmed by the 3rd run.
- 1st run only: the Microsoft GS Wavetable Synth has no driver that may be opened directly, so it fell back to standard WinMM with the message shown; Windows' own `wdmaud.drv` and the MIDI Mapper were refused as designed; SysEx completions 3 of 3, nothing outstanding after close.
- **KDMAPI:** not found in the 3rd run (OmniMIDI lives in `C:\WINDOWS\system32\OmniMIDI\`, which the search did not look in); found from the 4th run on in the registered driver folder (Drivers32, search position 2), x86, architecture check OK (DD-119 confirmed). Its thread report sent 32 silent messages with 0 failed.

Cost of one send with a no-op test driver (no sound), full runs, ns:

| Package | bare call | one send (of which the output wrapper) | 256-message burst (wrapper) | lean send in a burst (what the engine does) | lean send alone |
|---|---|---|---|---|---|
| prompt 010 | 23.3 | 117.7 (94.4) | 79.7 (56.4) | not yet built | not yet built |
| prompt 011 | 23.5 | 117.7 (94.2) | 79.3 (55.8) | not yet built | not yet built |
| prompt 012 (DD-131) | 23.4 | 95.4 (72.0) | 60.9 (37.5) | **39.5** | 77.4 |

The quick runs' checks agreed (prompt 011: within 0.3 ns; prompt 012: the lean burst again 39.5 ns, the other rows noisier, up to 108 ns).

**Threads (DD-113), the same in every run:** Windows' own `wdmaud.drv` has a Time Critical thread before anything opens. With OmniMIDI open there are 11 threads in the process through standard WinMM, 11 to 12 through KDMAPI and 15 through direct access (the extra ones are ordinary ADVAPI32 and ntdll threads); Time Critical: DirectSound x2, BASS x1, OmniMIDI x2; BASS also one at Highest. After close 3 threads remain (7 with direct access), one of them an ordinary OmniMIDI thread.

#### Few-processor measurement on the real Pentium 4 (DD-132; 10-29)

`v2-xp-few-cpu-ia32.exe` (silent: output None): 250,000 controller messages per second for 3 s, each costing 5.0 microseconds, so playback always falls behind; the option "Let other programs run while playback is behind" (yield every 2 ms) off against on, with 2 logical processors and with 1 (process affinity); a competing Normal-priority thread wanting to run 60 times a second stands in for the window. Medians of 2 interleaved rounds, full run (`few-processor-result.txt`):

| processors / option | behind at end | messages/s | competing thread delay typical / 99 % / longest (ms) |
|---|---|---|---|
| 2 / off | 1.0 s | 186,058 | 0.1 / 1 / 2 |
| 2 / on | 1.1 s | 183,688 | 0.1 / 1 / 1 |
| 1 / off | 1.0 s | 185,690 | 0.4 / 4,025 / 4,025 |
| 1 / on | 1.1 s | 174,419 | 1.7 / 4 / 5 |

- **With 2 logical processors nothing starved:** across the single rounds of the quick and full runs the longest wait was 2 to 91 ms with the option off and 1 to 17 ms with it on.
- **With 1 logical processor the starvation is real, and the option removes it:** off, the longest wait was 4.0 to 4.3 s (the window would freeze for four seconds); on, 5 to 63 ms. The cost: the song ended 0.0 to 0.4 s further behind and about 6 % fewer messages per second.
- Conclusion at the time: the option on by default only with exactly 1 usable logical processor. **Superseded 10-30** by a listening test with real OmniMIDI: it is now on by default on the Hyper-Threaded Pentium 4 as well (DD-238; playback at Normal priority while it is on, DD-237). The tool itself ran its worker at Above Normal in all few-processor runs.

### Windows XP in virtual machines and on emulated old Pentiums (10-31)

The user ran the same quick self-test package (the one from prompt 012, with the few-processor measurement) on Windows XP SP3 (`Windows 5.1 build 2600 Service Pack 3`, the 32-bit XP build) in four virtual machines on this PC. These describe the virtual machines and the emulated processors, not real hardware; the real Pentium 4 results are above. Every number was read from the result files under internal development notes.

| Machine | Processor as seen by XP | Processors / memory | Overall | Release (no-SSE2) variant | SSE2 test variant | Total |
|---|---|---|---|---|---|---|
| VirtualBox | Intel Xeon W-11855M 3.20 GHz (SSE2, SSE4.2, CMOV) | 1 logical / 2,047 MB | PASS | PASS, 42 s | PASS, 10 s | 176 s |
| VMware | Intel Xeon W-11855M 3.20 GHz (same flags) | 8 logical / 3,071 MB | PASS | PASS, 69 s | PASS, 17 s | 150 s |
| PCem, Mobile Pentium MMX 300 | no name; family 5; MMX and CMPXCHG8B yes, CMOV, SSE, SSE2 no | 1 / 255 MB | FAIL (2 engine runs) | FAIL, 756 s | skipped (no SSE2; not a failure) | 818 s |
| PCem, Pentium 75 | no name; family 5; CMPXCHG8B yes; no MMX, CMOV, SSE, SSE2 | 1 / 255 MB | FAIL (the same 2 engine runs) | FAIL, 3,415 s | skipped (no SSE2) | 3,553 s |

- **VirtualBox and VMware: everything passed.** 233 PASS lines and 0 FAIL in the release variant; traces and flows, the 9 model families, 165 recorded traces matching their digests (0 not), engine scenarios 396 runs all identical to v1 (77 files explained by listed rules) and 0 failed runs, decimal 6,000 vectors and 22,378 operations. The SSE2 variant (a smaller sample: 115 engine runs, 42 traces) passed too.
- **The two emulated Pentiums: the XP build runs on a processor without CMOV and SSE, and all traces, flows, models, decimal checks and the 165 baseline digests pass.** Only the engine-scenario part has failures: 2 runs of 396 (394 identical to v1), both on `many-events-segments.mid`, scenarios `gate-output-rate-limit-pause-seek-resume` and `ordered-output-paced-gate-output-rate-limit`, each ending "LockStepScheduler: worker neither parked nor exited (hang)"; their output and schedule files (4) then differ from v1 and from the v2 baseline. Cause: the test's fixed wait, too short for these slow machines (DD-266); the full run below passes. Time spent: MMX 300 traces and flows 114.5 s, models 384.8 s, engine scenarios 234.1 s, decimal 6.1 s; Pentium 75 475.2 s, 1,612.1 s, 1,199.8 s, 40.3 s.
- **Clock and timer (capability report).** Performance counter: VirtualBox 3,579,545 Hz, VMware 3,187,200,000 Hz, both PCem machines 1,193,182 Hz; no backward steps in 200,000 reads on any. `Sleep(1)` median by default / after `timeBeginPeriod(1)`: VirtualBox 9.96 ms / 0.43 ms, VMware 15.6 ms / 1.98 ms, MMX 300 10.0 ms / 1.00 ms, Pentium 75 9.99 ms / 1.00 ms. No high-resolution waitable timer on XP.
- **Direct WinMM, VMware with OmniMIDI (the stand-out figure):** standard WinMM 1.032 million messages per second (969 ns each), **direct access 28.777 million (35 ns each), 27.9 times faster**, 3 of 3 rounds, SysEx 3/3, nothing outstanding after close, no errors; first open 1.31 s. Cost with the no-op driver: bare call 3.1 ns, one send 18.5 ns (wrapper 15.4), 256-message burst 11.4 ns (wrapper 8.3), lean burst (what the engine does) 7.2 ns.
- **Direct WinMM, VirtualBox:** with OmniMIDI standard 1.137 million (880 ns), direct 1.962 million (510 ns), 1.7 times faster, no errors, first open 1.05 s. With VirtualMIDISynth 1.13 standard WinMM gave 0.823 million with **512 errors** ("The port is transmitting data to the device. Wait until the data has been transmitted"), direct 0.640 million with 0 errors (the driver answered "busy" 19 times; waiting took 32.2 ms), first open 5.84 s, 3 of 3 rounds. No-op driver: bare 56.7 ns, one send 73.8 ns, burst 64.3 ns, lean burst 63.7 ns.
- **Direct WinMM on the emulated Pentiums:** nothing to open directly (no OmniMIDI; only Microsoft GS Wavetable Synth, Creative FM Synthesizer and Creative MPU-401, served by Windows' own driver); KDMAPI check: not found, as expected. The no-op driver cost shows the emulated speed: MMX 300 bare 276 ns, one send 806 ns, burst 701 ns, lean burst 554 ns; Pentium 75 bare 2,869 ns, one send 7,570 ns, burst 6,563 ns, lean burst 4,731 ns (the real Pentium 4 measures about 40 ns for the lean burst).
- **KDMAPI search:** OmniMIDI found in the registered driver folder (Drivers32), `C:\WINDOWS\system32\OmniMIDI\OmniMIDI.dll`, x86, architecture OK, in both VirtualBox and VMware.
- **Threads (DD-113):** as on the Pentium 4: with OmniMIDI open 11 to 15 threads in the process (Time Critical: `wdmaud.drv`, DirectSound x2, BASS, OmniMIDI x2; BASS also one at Highest); after close OmniMIDI leaves some ordinary threads behind. On the emulated machines (standard WinMM, Creative devices) the process has 2 threads: the tool's own plus `wdmaud.drv`'s Time Critical one.

#### Few-processor measurement on one processor (DD-132; 10-31; same workload as above)

| Machine / option | behind at end | messages/s | competing thread delay typical / 99 % / longest (ms) |
|---|---|---|---|
| VirtualBox, 1 processor, off | 16.7 s | 37,759 | -0.5 / 3,809 / 3,856 |
| VirtualBox, 1 processor, on | 16.8 s | 37,039 | 1.9 / 19 / 51 |
| VMware, 1 usable processor, off | 1.3 s | 172,255 | 0.3 / 4,278 / 4,278 |
| VMware, 1 usable processor, on | 1.3 s | 168,312 | 1.9 / 7 / 11 |
| VMware, 2 usable processors, off | 1.4 s | 167,261 | 0.1 / 1 / 2 |
| VMware, 2 usable processors, on | 1.3 s | 173,170 | 0.1 / 1 / 3 |
| PCem MMX 300, 1 processor, off | 6.0 s | 83,343 | -0.5 / 3,801 / 3,801 |
| PCem MMX 300, 1 processor, on | 6.1 s | 81,797 | 0.6 / 4 / 12 |
| PCem Pentium 75, 1 processor, off | 23.6 s | 28,154 | -0.4 / 3,801 / 3,810 |
| PCem Pentium 75, 1 processor, on | no result (the run failed; 2 more runs skipped for time) | | |

- **The freeze is real on every one-processor machine and the option removes it:** with the option off the competing thread waited 3.8 to 4.3 s (the window would freeze); with it on 11 to 51 ms (MMX 300: 12 ms). The song ended no further behind with it on (differences of 0.0 to 0.1 s) and the message rate changed by about 2 percent. With 2 usable processors (VMware) nothing starved, as on the Pentium 4.
- **Pentium 75, option on:** no figure. That run failed and the remaining runs were skipped for time (the tool starts no new run after about 80 s); nothing is concluded for that cell.
- Playback priority in these runs: Above Normal in the measurement tool (`worker=Above Normal` in the raw rows), as for the Pentium 4 above.

### Windows XP full runs on a Mobile Pentium MMX 300 and a Pentium 4 (11-02)

Sources, read in place and never copied: internal development notes (`selftest-result-full.txt`, `selftest-result.txt`, `few-processor-result.txt`, `capability-report.txt` and the other result files). Both: **OVERALL PASS**.

| Machine | Processors / memory | Release (no-SSE2) variant | SSE2 variant | Total |
|---|---|---|---|---|
| Mobile Pentium MMX 300 (MMX, CMPXCHG8B; no CMOV, SSE, SSE2; processor level 5; no name in the capability report; counter 1,193,182 Hz) | 1 logical / 255 MB | PASS, 4,153 s | skipped (no SSE2; not a failure), 0 s | 4,214 s |
| Pentium 4 3.80 GHz, Hyper-Threading, Windows XP SP3 | 2 logical, 1 physical core / 3,070 MB | PASS, 480 s | PASS, 474 s | 1,057 s |

- Both full runs: traces and flows, 9 model families, decimal arithmetic (6,000 vectors, 22,378 operations) and **3,956 engine runs, all identical, 0 failed runs, 0 setup failures**. Engine scenarios took 2,638.4 s on the MMX 300 and 329.0 / 346.4 s on the Pentium 4. The MMX 300 failed 2 of these runs in the quick run of 2026-10-31 (section above) because of the test's fixed wait (DD-266); with that fix it passes. The machine is a real Mobile Pentium MMX 300 (its 1,193,182 Hz counter and missing processor name are normal for that processor under Windows XP, as on the earlier PCem machine).
- **Few-processor option (DD-132), medians of 2 rounds:**

| Machine / option | behind at end | messages/s | competing thread delay typical / 99 % / longest (ms) |
|---|---|---|---|
| MMX 300, 1 processor, off | 6.1 s | 81,931 | -0.5 / 3,796 / 3,796 |
| MMX 300, 1 processor, on | 6.3 s | 80,559 | 0.6 / 10 / 33 |
| Pentium 4, 1 logical processor, off | 1.1 s | 182,039 | 0.3 / 4,099 / 4,099 |
| Pentium 4, 1 logical processor, on | 1.2 s | 179,856 | 2.2 / 16 / 22 |
| Pentium 4, 2 logical processors, off | 1.1 s | 183,374 | 0.1 / 6 / 48 |
| Pentium 4, 2 logical processors, on | 1.1 s | 182,127 | 0.1 / 4 / 13 |

  With the option on, the longest wait falls from 3.8 / 4.1 s to 33 / 22 ms on one processor and from 48 to 13 ms on two logical processors, for 1.7 %, 1.2 % and 0.7 % fewer messages per second. The worker ran at Above Normal in the tool (as in the sections above).

### Windows 98 trial 2 and event buffer evidence (11-02 to 11-03)

Windows 98 on PCem, Pentium 200 (user report, 2026-11-02/03): the trial program starts; the Open dialog does not work. Event buffer, x64: with Wait and "no limit" and a synth that never drains, Stop returns in under 100 ms; engine harness 3,956 runs identical to the v2 baseline. Steady intake: size 64 at 0.5, 1.83 and 18 ms and size 256 at 1.83 ms land within 5 % of (size - 1) / step. Even versus Bursts numbers: internal development notes.


### Windows XP self-test timed part on this PC (11-20)

6:10 PM, quiet PC (Xeon W-11855M, 12 logical processors, Windows 10 Pro 19045), 32-bit programs under WOW64. Package copy of the xp-selftest package, run from a scratch folder. Arguments as in RUN-SELFTEST.cmd steps 1 and 3 (the capability report left out: not part of the timed self-test and may touch MIDI drivers). All 6 runs RESULT: PASS. The Pentium 4 half of this comparison has not been run yet; it waits for the user.

IA32 release build, `--model-prefix 3 --engine-sample 10` (seconds):

| Run | Traces and flows | Models | Engine scenarios | Decimal | Elapsed |
|---|---|---|---|---|---|
| 1 | 11.9 | 6.0 | 3.7 | 0.1 | 21.8 |
| 2 | 11.7 | 6.1 | 3.6 | 0.1 | 21.6 |
| 3 | 12.0 | 6.3 | 3.7 | 0.2 | 22.3 |

SSE2 test comparison, `--trace-fixtures` (14 files) `--model-prefix 12 --engine-sample 34,5`:

| Run | Traces and flows | Models | Engine scenarios | Decimal | Elapsed |
|---|---|---|---|---|---|
| 1 | 2.4 | 2.3 | 1.4 | 0.1 | 6.2 |
| 2 | 2.4 | 2.3 | 1.4 | 0.1 | 6.2 |
| 3 | 2.4 | 2.9 | 1.7 | 0.2 | 7.2 |

Both together: about 28 s per round (wall 28.2, 28.0, 29.7 s). Earlier busy-PC runs (1:47 PM): IA32 47.4 s, SSE2 21.1 s, so the quiet PC is about 2.2 times (IA32) and 3.3 times (SSE2) faster.

### Linux waiter accuracy and thread priority (10-18)

Measured in WSL2 (Ubuntu 22.04, kernel 6.18) on the development PC with `midibn-linux-capability` and `midibn-linux-platform-tests`. This is a virtual machine on Windows, not real Linux hardware: real figures are still to be taken by a tester (see the Linux self-test package; the report file `capability-report.txt` has the same numbers).

- **Waiter accuracy** (same split as Windows: a sleep on the wake event until 200 microseconds before the target, then a spin; timer slack of the thread set to 1 ns). The coarse wait returns about **100 to 140 microseconds before** the target, so the spin has the remainder. After the spin the dispatch is a median **0.1 to 0.2 microseconds late**. Single outliers of **50 to 2,000 microseconds** happen now and then; they are scheduler noise of the virtual machine (the bounds in the tests are loose for that reason). The result was the same as an unprivileged user and as root.
- **Clock:** `CLOCK_MONOTONIC`, resolution 1 ns, one read about 30 ns.
- **Thread priority (finding).** "Above normal" is requested as nice -3 (`setpriority` on the calling thread); no real-time class is used. As **root** the request is **granted** (thread nice -3). As an **unprivileged user** (soft limit `RLIMIT_NICE` 0) it is **refused** with `EACCES`; the thread silently stays at nice 0 and playback still works. A user who wants the raise can allow it (`ulimit -e` or `/etc/security/limits.conf`, for example `@audio - nice -5`); that is a matter for the installation notes, not for code. **Superseded (DD-175, user decision):** Linux now plays at normal priority and no raise is tried; the capability report prints the thread's nice value.
- **Memory:** peak working set is `VmHWM`; "peak private" is `VmPeak`, an upper bound (about 145 MB for a small process, mostly thread stacks and libraries).
- **Not measurable here:** the cost per message of the three ALSA send patterns (the development PC has no `/dev/snd/seq`). Command for a tester: `midibn-alsa-send-check 14:0 --seconds 3` (silent controller messages only); see BUILDING.md.

### Linux self-test package on a tester's real Linux PC (three runs, 10-22 to 10-29)

A tester ran the old Linux self-test package (built 10-18 on Ubuntu 22.04.5 LTS) three times on one PC: Debian GNU/Linux 13 (trixie), kernel 6.12.113+deb13-amd64, x86_64, glibc 2.41, AMD Ryzen 5 5500 (6 cores, 12 logical processors, all usable), about 32.7 million kB of memory, ALSA library 1.2.14, `/dev/snd/seq` readable and writable. Result files read as data only (third run's copy in internal development notes).

| Run | Started | Total | OVERALL | Clock read | 2,000 / 500 microsecond wait, median late (longest) | Peak resident (capability report) |
|---|---|---|---|---|---|---|
| 1st | 10-22 4:40 PM | 76 s | FAIL (10 of 11 checks pass) | 21.9 ns | 0.1 (0.1) / 0.0 (25.2) microseconds | 3,158,016 bytes |
| 2nd (Qsynth installed) | 10-22 9:06 PM | 74 s | FAIL, identical line for line | as 1st | 0.1 (0.1) / 0.1 (0.1) | 3,309,568 bytes |
| 3rd | 10-29 5:12 PM | 125 s (cause of the slower run not known) | FAIL, identical | 23.7 ns | 0.1 (604.4) / 0.1 (57.8); after the spin 0.0 (546.4) / 0.1 (241.2) | 3,362,816 bytes |

- **Counts:** 13 lines in each result: 10 PASS, 1 FAIL and 2 "done" (capability report and port list, information only), so 10 of the 11 real checks passed, not "12 of 13". The passes: core (54 checks), display, channels (129,741), main window (113), analysis (9,137), routing (7,373 checks; 736 sessions, 6,813 dialog states compared with v1), engine (387), Linux platform (149), v2 baseline and engine runs (traces 55, flows 110, models 9, engine runs 3,956 identical), engine harness (23 fixtures, 3,956 runs, 761 explained by rules, 0 failed).
- **The one failure, in all three runs:** `unit-tests-alsa-output`, "FAIL loopback: the four events arrive in order with the right types" (158 checks, 1 failure). The old test prints nothing about what arrived, so the cause was never confirmed; the newer test (DD-133) prints every event and judges only the player's own, and it passes on the second tester's PC below. This test cannot run in WSL.
- **Timing, other figures:** `CLOCK_MONOTONIC` resolution 1 ns; the coarse wait returns 124 to 144 microseconds before the target, then the spin; timer slack of the main thread 50,000 ns (threads the player starts set 1 ns); an event wait of 20 ms took 20.06 to 20.07 ms; a 5 s wait cut by a signal returned after 30.0 ms. The long outliers in the 3rd run are one-off scheduler noise. Peak virtual memory about 148.4 million bytes; the platform tests report about 22.7 to 22.8 MB peak resident.
- **Thread priority:** `RLIMIT_NICE` 0, unprivileged user: the request for nice -3 was refused and the thread stayed at nice 0, as predicted in WSL (now moot: Linux plays at normal priority, DD-175).
- **ALSA ports:** only `14:0 Midi Through` in every run; Qsynth offered no ALSA port, so no real synthesizer was reached and the ALSA send cost, the GTK player's look and its sound remain unmeasured on this PC. The package README now says how to make Qsynth or FluidSynth offer a port.

### Linux self-test on a second tester's PC (11-02)

A second Linux friend (they/them) ran the newer Linux self-test package (built 2026-11-01 04:54 from the source change on Ubuntu 22.04.5 LTS) on **Debian GNU/Linux 12 (bookworm), kernel 6.1.0-54-amd64, x86_64**, started 2026-11-02 12:58:56 PM. Only `selftest-result-full.txt` was sent (read in place: internal development notes), so there is no capability report, port list or timing from this PC. **OVERALL PASS, all 11 checks in 158 s**: core 479 checks, display, channels, main window 273 checks, analysis 13,372 checks, routing 7,373 checks, engine 614 checks, Linux platform 148 checks, ALSA output 165 checks (all with 0 failures; the ALSA output test passes here, where the first tester's old package failed its loopback test), the v2 baseline and engine runs (traces 55, flows 110, models 9; 75 s) and the engine harness (56 s). The capability report and port list lines are marked "done" (information only).

### Overload with a USB-to-MIDI cable (10-25)

Measured on the Android phone (prompt 013, Step 3.2; DD-177, corrected by DD-179) with a generated file of 2.55 million events, played through the CH345 "USB2.0-MIDI" cable by the direct USB route as it was then (many messages in each USB transfer).

- **Player statistics:** output 8,368 events/s, peak 14,942 events/s, 0 dropped, lag 14.4 s at 16.8 s of playing, effective speed 13.5 %.
- **Write trace:** 7,123 USB-MIDI packets/s accepted by the cable (28.5 KB/s), write median 0.86 ms, p99 2.6 ms, busy 78 %.
- **Correction (DD-179):** the first reading of these numbers, that the cable's chip accepts 5 to 7 times what its socket can send, was wrong. The cause was the player's own batching of many messages into each USB transfer. A DIN MIDI line carries 31,250 bit/s, about 1,000 to 1,500 messages per second; the excess was lost or delayed behind the transfer, invisible to the player (its "0 dropped" was true for the player only).
- **Not measured:** the Android MIDI service route with this cable (it hangs the service, DD-161).
- **Dreamblaster X2, direct USB, one packet per transfer (new default; generated file, 2.55 million events in 20 s, Rate None):** output about 5,000 events/s, lag 15.4 s at 16.9 s of playing, effective speed 8.9 %, 0 dropped, transfer median 132 us.
- **Dreamblaster X2, direct USB, batched (old behaviour):** about 200,000 events/s accepted, lag 5 ms, 0 dropped, but notes were really lost (heard); about 233 bytes per transfer, 3,500 transfers/s.
- **Correction (user's later finding, recorded 2026-11-19):** losing notes with batched USB sends turned out to be specific to the CH345 "USB2.0-MIDI" cable. Neither the Dreamblaster X2 nor the M-VAVE FM-1 loses notes this way. So the "notes were really lost (heard)" in the line above should not be read as a property of the X2. Honest pacing stays the default either way, because it shows the device's real speed.
- **Dreamblaster X2, Android MIDI service (AMidi):** 200,026 events/s, lag 0, effective speed 100.4 %; the service accepts everything, so the player cannot see the device's speed.
- **Windows, CH345 "USB2.0-MIDI":** 3,000 midiOutShortMsg calls take 3.0 s (each call waits; the MIDI cable's speed). Other players and Android apps pace to the device with nothing lost.
- **Expected on the phone with one packet per transfer (to check):** "USB2.0-MIDI" about 1,000 events/s (like Windows); X2 about 5,000 events/s.
- **Decision (2026-10-25):** honest pacing is the default; the old batching is an option (DD-179).


### Android USB sending: three ways and the smooth output figure (10-30)

The phone and the USB devices are the main session's. Nothing below has been measured on a phone; it is the plan and what is expected.

**Expected with smaller writes (DD-222):** with "USB2.0-MIDI" (cable speed, about 3,000 bytes/s) the Timeline MIDI output figure should move about every 20 ms (about 20 messages) instead of about every 330 ms (one blocked write of up to 1000 bytes). Check the sound is unchanged and the Honest statistics (rate about 1,000/s, lag) look as before.

**Measurement plan for Honest / Adaptive / Large batches (DD-223).** Tool: `v2\tools\android\usb-send-measure.ps1` (self-check without a phone: `-SelfCheck`).
1. Phone with the debug build of the player installed, the device plugged in and the USB permission granted ("use by default").
2. Cable "USB2.0-MIDI" (CH345, cable speed): `powershell -File v2\tools\android\usb-send-measure.ps1 -DeviceName "USB2.0-MIDI" -EventsPerSecond 3000 -Seconds 15`
3. DreamBlaster X2: `... -DeviceName "DreamBlaster" -EventsPerSecond 6000` (the X2 honest rate was about 5,000 per second; use a rate above it so that the device must push back). Check the exact output entry text in the player's Output list and pass `-OutputItem` if it differs.
4. Sets measured by default: honest, adaptive, large 1/0/1, 4/0/1, 8/0/1, 8/2/1, 8/0/4, 1/0/4. Each takes the time of the dense file at the device's speed (up to `-MaxSeconds`).
5. Reading `results.csv`: the honest row is the device's own speed. Adaptive should be between honest and 1.5 x honest, with `captured_vs_sent_percent` 100. Large-batches rows: `hidden_s_if_din` (implied cable time minus accept time) shows how much the cable chip swallowed; for the cable the difference is lost or still inside the chip.
6. To see what the device really forwards, connect the device's MIDI OUT to a PC MIDI IN and pass `-CapturePort "<part of the input name>"`: `captured_vs_sent_percent` is then the loss and `capture_drain_seconds` the time the device still sent after the player was done. This opens a real MIDI driver on the PC (no other MIDI program may run; never an MS-1 to MS-4 port). Without a loopback the script gives the first two views only.
7. Decide `UsbAdaptivePacer.TRUST` (1.5): if a real device loses messages in the adaptive row, set it to 1.0 (adaptive then equals honest with burst credit).
8. After a run, check that the preferences are back as before (`adb shell run-as org.midibottleneck.player cat shared_prefs/midibn_player.xml`) and that the Live tab values were read (not empty) in `*-screen.txt`; the script now restores the preferences itself (DD-215).

**Virtual-clock results of the sender model (host test, not a device):** a device with 2,000/s honest and a high cost per transfer: Adaptive settles at 2 per transfer and about 3,000/s (1.5 x), nothing lost; a cable-speed device (1,000/s) stays at one message per transfer; a device with no cost per transfer shows no gain and stays small; a device that becomes 8 times slower goes back to one per transfer; a "chip" kind above cable speed (4,000/s) loses about half of the messages in the model whatever the pace (the unavoidable case).

Logs: internal development notes (`usb-host.txt`, `build.txt`), internal development notes.

### Android MIDI In latency (11-01)

Sony XQ-DQ72, Android 15, built-in synth, MIDI In through Android's MIDI service (a virtual probe device, no keyboard). The latency is measured from the note's arrival in the player's native code to the moment AAudio reports that its buffer leaves the speaker; it does not include the keyboard, the USB cable or Android's MIDI service (the service's own part was measured separately at 0.5 to 1.8 ms). Stages and totals: internal development notes.

| Change | Before | After |
|---|---|---|
| Wait for the audio block (live notes skip the fixed delay, DD-288) | 9 ms on average | 3.5 ms |
| AAudio at 48,000 Hz with our converter (DD-290), delay from the audio buffer to the speaker, "Normal" | about 85 ms | about 52.5 ms |
| MIDI In in total, "Normal" buffer (32 ms queue) | about 91 ms | about 56 ms |
| MIDI In in total with a 16 ms queue (measurement only) | - | 40 ms |
| MIDI In in total with an 8 ms queue (measurement only) | - | 32 ms |

There were no dropouts with a few notes; with a song and many voices a small queue is more likely to drop out. The smaller queues are not offered yet: the native side has no queue-length setter (a question for the user; the "Low latency while playing live" switch, DD-312, uses Normal, AAudio and a fixed delay of 0).

### Android statistics refresh, USB Adaptive and the BASSMIDI companion (11-04)

Phone: Sony XQ-DQ72 unless stated. Reading the numbers: "tier" is the player's refresh step (0 = every screen frame; higher = slower); "update cost" is the time to redraw all statistics once.

**Statistics refresh.** Before any change: about 4 changes a second on the BASSMIDI tab, because the companion sent its status every 250 ms (now 50 ms, DD-351). One update cost about 6 ms on average (maximum 20 ms), so the pacer stood at tier 3 (7 redraws a second per statistic). Second measurement (2:04 AM): Live tab mean 4.86 ms, Sonivox tab 8.85 ms; largest parts: synth-tab views 4.18, statistic cells 1.67, synth-tab model 1.59, before-draw work 1.07 to 1.73, native snapshot 0.8 to 1.3 ms. Third (2:15 AM, after the synth-tab cuts, built-in Sonivox, the dense file at 1:50): Live tab tier 0, 60 redraws a second per statistic, mean 3.75 ms (maximum 11.5); Sonivox tab tier 0, 60 a second, mean 3.51 ms (maximum 8.9); late frames 0. BASSMIDI output (companion on Port 2 / Port 1): before the companion-model memo tier 2 (15 a second), mean 4.62 ms, maximum 16.75 ms; after it (2:43 AM) still tier 2 (15 a second), mean 4.08 ms, maximum 19.0 ms (largest parts: synth-tab views 0.84 / 12.99, before-draw work 1.11 / 7.45, transport and header 1.06 / 3.03). The BASSMIDI tab does not reach 60 a second yet. Command: `adb logcat -c`, play 12 s on the Live tab and 12 s on the synth tab (Stop after each), `adb logcat -d -s MIDIBN-pace`.

**USB Adaptive (DreamBlaster X2, phone).** Before: Adaptive 37,600 to 41,200 events a second, Large 196,000 to 252,000, because Adaptive stopped near 10 messages per transfer. Host results with a virtual clock after the change: a linear device reaches 64 (the device limit) and 128 (the maximum); a device that saturates at 16 settles at 16; a cable-speed device stays at 1. Real-time model device (0.5 ms per transfer, at most 8): Adaptive 15,900 a second against Honest 1,990 (earlier version 3,000; a first draft with a flat 1.5 ceiling gave only 2,000 to 2,800, which is why the ceiling changed). Phone re-measure needed: X2 Adaptive should now approach the Large figures (about 63 per transfer).

**BASSMIDI companion, dense file (run 2, before DD-361/DD-362).** `deferred_blocks` 260, `late` 744,116, `lostoffs` 213,630 (a mix of note-offs really lost and note-offs whose note-on was never accepted). After the fix of DD-364 (log internal development notes, 2:29 AM): `live_applied` was 0 during file playback on Port 2 and the send gate's backlog came back to 0 after a burst. Run 3 (after DD-361/DD-362) is still to be taken; expected values are in DD-361. Sound buffer 20 ms, Port 2: `gaps` 0 with `slow_blocks` 5 to 14 (log `latency-r3-port2-20ms.txt`), which is why the gap counter was changed (DD-349; phone confirmation still to do). Latency Port 1 / Port 2 / Sonivox: steps in internal development notes.

**Built-in synth, smaller live queue (prompt 015 figures, kept here for DD-360).** AAudio queue 32 ms (Normal) 56 ms in total; 16 ms: 40 ms; 8 ms: 32 ms; a few notes, no song. Crackle with the smaller queue is not measured yet.

### Bluetooth sending thread (11-20)

Galaxy G6 (VS9884522ea44, arm64, release build of the native route tests, an output that does nothing, idle phone). Time added per write by handing it to the sending thread:

| What is written | Sent directly (median) | Through the thread (median) | Through the thread (99th percentile) |
|---|---|---|---|
| One 3-byte message | 1.35 µs | 185 to 197 µs | not recorded |
| One 96-byte burst (32 messages) | 1.15 µs | 186 to 198 µs | 1.2 to 1.3 ms |

That is about 0.19 ms more per write. An earlier run, before the program tracked the sounding keys, gave +94 to +174 µs, so the key tracking adds nothing measurable (the benchmark varies between runs). A Bluetooth link needs several milliseconds per write, so the added time is lost in that; it is why the thread is used for Bluetooth outputs only. A stuck write returned to the caller after 2,000 to 2,001 ms; Stop freed the waiting sender in 5 ms.

## Part 4a. Measurements of 11-22

The night and morning of 11-22 (about 4:00 AM to 1:00 PM). Songs are named "user file N" here; "user file 1" is the 40 MB song (10.4 million events). The phone test work and the PC runs shared the PC, so each section states its conditions. All raw files are under the run's private folders and are not committed.

### Sony against the LG G6 (11-22)

Phones: Sony Xperia (player 2.5.0, main build; the name later became 3.0.0) and LG G6 (player.android6 2.5.0), started 4:30 AM, finished 5:55 AM. Both set the same way where the app allows: no voice-per-key limit, voice limit 1,000, When full = Drop oldest events, event buffer 4,096. Songs: our own generated test songs, each played from the start for 30 s (ordinary music, about 21,000 events) or 5 s (the clustered ones at 20,000, 40,000 and 60,000 events per second for 3 s), then the statistics read. Nothing was dropped on either phone. Settings that could not be made equal: volume (G6 6 %, Sony 2 %); the G6's Sonivox queue and buffer set by hand (not fully verified); the BASSMIDI companion's sound buffer (Sony 94 ms, extra delay 5 ms, 44,100 Hz; G6 40 ms, 8 ms, 48,000 Hz, a different build, left as found). Each cell is "lag max (ms) / queue max (events)"; Sonivox has 2 to 3 runs per cell, BASSMIDI 2. Runs that did not start playing were redone; the G6's third 40,000-per-second Sonivox run did not play and is left out.

Sonivox:

| Song | Sony (each run) | G6 (each run) |
|---|---|---|
| Ordinary music | 6.3 / 9; 5.3 / 24; 3.5 / 9 | 8.7 / 84; 8.7 / 84; 6.5 / 52 |
| 20,000 per second | 3.8 / 83; 2.9 / 63; 2.1 / 42 | 13.4 / 271; 7.3 / 146; 11.4 / 229 |
| 40,000 per second | 7.8 / 313; 1.9 / 83 | 10.0 / 396; 14.8 / 604 |
| 60,000 per second | 2.3 / 156; 18.4 / 1,125 | 14.4 / 875; 8.1 / 500; 10.2 / 625 |

BASSMIDI, then the synth's late messages (count, worst delay):

| Song | Sony (each run) | G6 (each run) |
|---|---|---|
| Ordinary music | 2.0 / 14 (8, 6.6 ms); 1.0 / 10 (2, 0.8 ms) | 14.7 / 40 (154, 6.6 ms); 13.9 / 66 (52, 2.2 ms) |
| 20,000 per second | 3.3 / 73 (21, 1.4 ms); 3.1 / 73 (210, 6.5 ms) | 36.4 / 729 (3,373, 16.4 ms); 25.7 / 521 (2,594, 19.9 ms) |
| 40,000 per second | 1.8 / 84 (573, 5.5 ms); 0.7 / 42 (69, 3.7 ms) | 25.9 / 1,041 (18,546, 34.5 ms); 21.1 / 854 (25,680, 41.6 ms) |
| 60,000 per second | 1.6 / 94 (996, 8.5 ms); 3.8 / 250 (516, 2.3 ms) | 25.4 / 1,531 (121,277, 160.7 ms); 28.0 / 1,687 (113,673, 96.5 ms) |

The Sony's BASSMIDI slowest block was 48 to 66 % of a block's time, no slow blocks, no sound gaps; the G6 showed slow blocks (17 to 459 counted in the runs that could be read). The G6's BASSMIDI-tab figures could not be read reliably, so only lag, queue and late messages are compared. Live "late messages" in Sonivox: 0 on the Sony in every run, 0 on the G6 where read.

### Sonivox voices before gaps, Sony against G6 (11-22)

Offline, no audio device, nothing of ours playing; 22,050 Hz, 5.805 ms blocks, 10 s timed (1,722 blocks), organ, program 16. Late blocks of 1,722; mean mix time as % of a block; worst block in ms.

| Voices | G6: late blocks | G6: mean | G6: worst | Sony: late blocks | Sony: mean | Sony: worst |
|---|---|---|---|---|---|---|
| 2,000 | 0 | 36 % | 5.4 ms | 0 | 9.1 % | 0.62 ms |
| 2,500 (3 runs) | 1, 1, 0 | 38 to 46 % | 4.2 to 6.3 ms | 0, 0, 0 | 11.3 to 11.5 % | 0.71 to 0.75 ms |
| 3,000 | 2 | 49 % | 7.0 ms | 0 | 13.6 % | 0.88 ms |
| 4,000 | 1 | 55 % | 6.0 ms | 0 | 18.2 % | 1.16 ms |
| 5,000 | 6, 13 | 72 % | 7.9 to 8.5 ms | 0, 0, 0 | 22.7 to 22.8 % | 1.46 to 1.57 ms |
| 6,000 | 88 | 75 % | 7.9 ms | 0 | 27.4 % | 1.75 ms |
| 7,000 | 400 | 96 % | 11.4 ms | 0 | 32.3 % | 2.03 ms |
| 8,000 | 442 | 105 % | 9.8 ms | 0 | 36.8 % | 2.32 ms |
| 9,000 | 1,722 (all) | 129 % | 13.9 ms | 0 | 41.1 % | 2.61 ms |
| 16,000 (Sony only) | - | - | - | 0 | 73.3 % | 4.60 ms |
| 24,000 (Sony only) | - | - | - | 1,722 (all) | 109.8 % | 6.96 ms |

The Sony keeps every block on time up to at least 16,000 voices (about three times the G6's 5,000) and reaches 100 % of a block at about 22,000 voices, against about 7,500 on the G6.

### Burst options on the Sony (11-22)

User file 1 (read in place from the Sony's SD card, never copied), seconds up to 131, 3 runs per variant; render in % of real time over seconds 118 to 130, offline (nothing of ours playing). Flags are the sum of the switched-on changes, (c) = 1, (a) = 2, (b) = 4. The PC figures are from the PC pinned to one core (11-20).

| Variant (flags) | Sony: average, median (range) | PC average | Sony: worst second, median (range) | PC worst second |
|---|---|---|---|---|
| Today (0) | 816 (756 to 847) | 1,093 | 6,277 (5,933 to 6,625) | 8,466 |
| (c) (1) | 1,158 (1,120 to 1,238) | 1,188 | 8,323 (8,073 to 8,764) | 9,227 |
| (a) + (c) (3) | 128 (127 to 128) | 273 | 753 (746 to 753) | 1,636 |
| (b) + (c) (5) | 1,082 (1,082 to 1,123) | 1,005 | 8,146 (8,134 to 8,630) | 7,885 |
| (a) + (b) + (c) (7) | 134 (123 to 134) | 249 | 894 (823 to 896) | 1,458 |

Whole song (131 s): flags 0 average 82 to 93 % on the Sony (PC single run 105 %), flags 7 25.5 to 27.9 % (PC 57 %). Checksums of flags 0 and 1 are identical in all 6 runs and equal the PC's (8a51d6ae8319a43b), and a build without the switch gives the same; flags 3, 5 and 7 are each stable across their 3 runs (d25ba0af2c3827bb, 73f4fe7a1d147b7f, ac086e1c4cc4939b on the Sony and on the PC repeat). The ordering matches the PC; the Sony is faster than the pinned PC core except for flags 5 (about 8 % slower).

### Sony again on 11-23

The Sony measured again, this time also with (a) without (c), the combination that was later built in (same method as above, median of 3 runs).

| Variant (flags) | Sony: burst average | Sony: worst second |
|---|---|---|
| (a) + (b) (6) | 111 % | 720 % |
| (a) (2) | 114 % | 670 % |
| Before (0) | 783 % | 6,026 % |
| (c) (1) | 1,112 % | 7,982 % |

### Burst options and Sonivox voices again on the PC (11-22, Balanced plan)

Conditions: 4:32 to 5:05 AM, quiet check 4 to 14 % CPU (average about 9 %); only the WSL virtual machine, other development sessions and a light phone tool (adb) alive; nothing built during the timing. Not a completely idle PC, so a small confound. Burst: the experiment build of the synth speed tool, pinned to one core, 3 runs, seconds 118 to 130.

| Variant (flags) | 11-22 average, median (range) | 11-20 average | 11-22 worst second, median (range) | 11-20 worst second |
|---|---|---|---|---|
| Today (0) | 1,146 (1,141 to 1,160) | 1,093 | 8,996 (8,795 to 9,020) | 8,466 |
| (c) (1) | 1,268 (1,256 to 1,326) | 1,188 | 9,735 (9,682 to 10,471) | 9,227 |
| (a) + (c) (3) | 289 (283 to 294) | 273 | 1,687 (1,655 to 1,698) | 1,636 |
| (b) + (c) (5) | 1,064 (1,058 to 1,064) | 1,005 | 8,327 (8,322 to 8,359) | 7,885 |
| (a) + (b) + (c) (7) | 263 (257 to 266) | 249 | 1,535 (1,462 to 1,563) | 1,458 |

Every variant is about 5 to 8 % slower than on 11-20; the ranking and the size of each effect ((a) about 4 times, (b) about 7 %, (c) none or slightly worse) are unchanged. Whole-song runs were not repeated.

Sonivox voices (Linux build in WSL, code of the day, late blocks of 1,722, 10 s timed); 11-20 beside:

| Voices | Late blocks 11-22 | Mean mix time 11-22 | Worst block | 11-20 late blocks / mean |
|---|---|---|---|---|
| 4,000 | 0 | 20 % | 4.8 ms | 0 / 21 % |
| 5,000 (3 runs) | 1, 12, 4 | 25 to 27 % | 8.2 to 12.3 ms | 0, 0, 1 / 22 to 24 % |
| 6,000 (3 runs) | 3, 2, 6 | 31 to 32 % | 10.5 to 10.7 ms | 1, 0, 0 / 26 to 27 % |
| 7,000 (3 runs) | 0, 1, 0 | 35 to 37 % | 5.0 to 8.9 ms | 0, 0, 6 / 30 to 32 % |
| 8,000 (3 runs) | 0, 2, 0 | 39 to 40 % | 4.7 to 6.9 ms | 7, 0, 0 / 37 to 42 % |
| 10,000 | 2 | 47 % | 8.0 ms | 1 / 44 % |
| 14,000 (2 runs) | 62, 56 | 71 to 72 % | 13.7 ms | 2, 10 / 61 % |
| 15,000 | 60 | 72 % | 10.5 ms | 14 / 66 % |
| 16,000 (3 runs) | 119, 133, 95 | 78 to 79 % | 10.1 to 16.5 ms | 88, 51, 31 / 73 to 81 % |
| 18,000 | 281 | 90 % | 15.6 ms | 80 / 80 % |
| 20,000 | 309 | 96 % | 9.9 ms | 137 / 91 % |
| 24,000 | 1,722 (all) | 116 % | 17.0 ms | 1,542 / 108 % |
| 32,000 | 1,722 (all) | 156 % | 17.9 ms | 1,722 / 145 % |

Up to about 10,000 voices the two days agree (a few single late blocks, noise). From 14,000 up this morning shows more late blocks (about 60 against 2 to 14) and 6 to 10 % higher mix times: the PC was a little slower or busier than on 11-20 and the quiet check did not catch a heavy load. Edge today: late blocks under 1 % to about 10,000 voices (11-20 said about 15,000); 100 % mean mix time at about 22,000 (as on 11-20).

### Sonivox's gap to the old app (prompt 14), on the Sony (11-22, about 6:30 to 7:10 AM)

Method as on 11-17: user file 1 opened from Recent, in place, seek to about 1:50, play about 20 s, then the statistics. New build: AAudio, Low delay with effects, Normal (35 ms), voices 1,000, reverb off, volume 14 % (the slider steps 8, 14 and 27 %, so 13 % cannot be set, as in prompt 14), Rate model None, Queue limit 2,000 ticked. Prompt 14 (app 2.1.0): volume 14 %, voice limit 1,024 (its nearest step to 1,000), Drop newest events (it has no Drop oldest, so it was run 3 times, alternating with the new build's Drop newest runs).

| Run | Slowest block | Slow or late blocks | Lag max | Queue drops |
|---|---|---|---|---|
| New build, Drop oldest, 11-17 (3 runs) | 554 / 532 / 541 % | 178 / 171 / 171 | 1.31 / 1.30 / 1.31 s | 313k / 369k / 370k |
| New build, Drop oldest, 11-22 (3 runs) | 109 / 113 / 126 % | 7 / 14 / 15 of about 2,400 | 11.2 / 13.2 / 16.8 ms | none; synth queue full, 113k / 109k / 101k notes not played |
| New build, Drop newest, 11-17 | 652 / 781 / 590 % | 169 / 153 / 144 | 1.21 / 1.24 / 1.23 s | 1.10M / 1.45M / 1.55M |
| New build, Drop newest, 11-22 | 111 / 110 / 112 % | 7 / 6 / 11 of about 2,400 | 15.1 / 16.4 / 11.0 ms | none; synth queue full, 141k / 98k / 71k notes not played |
| Prompt 14, 11-17 | 204 / 169 / 193 % | 35 / 21 / 25 | 0.61 / 0.62 / 0.61 s | 3,253 / 4,087 / 4,001 |
| Prompt 14, 11-22 | 175 / 207 / 150 % | 27 / 29 / 28 of about 2,080 | 0.630 / 0.618 / 0.620 s | 3,921 / 2,863 / 3,985 |

The gap has reversed. On 11-17 the new build's Sonivox was 3 to 4 times slower per block and lagged about 1.3 s against 0.6 s; today it is faster per block (about 110 % against 150 to 207 %) and lags about 15 ms against 620 ms, at equal volume and voice count. Runs without the queue limit ticked looked the same (124 % slowest block, 15 slow blocks, 12.8 ms). Prompt 14's figures are unchanged, as expected for the same app; the new build improved by a factor of about 5 in slowest block and about 100 in lag. Voices after Stop 0 and sound gaps 0 in every new-build run. Not done: the "Wait" lag (3.4 s on 11-17); OpenSL ES not compared.

### Sony state during and after the run (11-22)

The Sony's state was recorded before use (11 values: launcher in front; user file 1 loaded at 1:35.2; Sonivox with OpenSL ES, Normal 35 ms; the Sonivox tab; Compact off; auto-rotate off with rotation 0; companion 3,331 voices, Keep block on, 44,100 Hz; player volume 2 %; voice limit 65,535). A first attempt at 5:00 AM found Android's Settings in front and stopped without tapping, as designed. At 6:30 AM auto-rotate was found on (something turned it on after the earlier check) and was set back to 0. Final check at 7:12 and 7:15 AM: every value matches; the only difference is that the song is paused 0.94 s earlier (1:34.27 instead of 1:35.21, the seek bar's step cannot hit the exact point). Nothing was installed; test songs and measuring tools were removed from both phones.

### Power-plan comparison (11-22 update)

Same method as 10-16 (the 10-16 section above stays unchanged). Plan switched by the main session and read back at the start and end of each set (subthrottle 6:38:01 AM, Throttle 6:45:21 AM; Balanced was the starting plan; the plan was never changed by the measuring script). Part A: user file 1 in place, passage 2:03 to 2:06, v1 (release package 1.0.44, x64) and v2 (player built from the day's code), outputs None and KDMAPI, started at the passage, Maximum lag as the player shows it. Part B: the measuring tool on generated fixtures (over capacity, uniform 9.5 million per second, clustered 10 million per second, relative loads of 50, 80, 95 and 115 % of each run's own ceiling) and the raw send call, one play per fixture. Differences from 10-16: one screen only (Internal Display); Part A used the None and KDMAPI paths in the same set as Part B, back to back; the tool now sets its relative ceilings per plan.

Processor performance counter 15 s after each switch: Balanced 122 % (10-16: 146 %), subthrottle 74.2 % (73 to 74 %), Throttle 24.7 % (25 %).

Confounds, stated plainly:
- **Balanced counter 122 %, not 146 %:** the clock was lower than on 10-16 (the counter during the Part A play; the tool's own readings before the Part B runs: median 103 %, range 75 to 133 %). The Balanced numbers are not like for like with 10-16.
- **subthrottle:** the whole-PC CPU load just before the set was 36, 45 and 30 % because a phone test was being driven over adb; before each Part B run median 7.6 % (2.8 to 19.8 %).
- **Throttle:** CPU load before each Part B run median 16.2 % (8.7 to 19.3 %); on Balanced median 4.5 %.
- **Single plays:** every cell is one play, so single cells are noisy (v1 Balanced at 95 %: p99 184,836 microseconds against 22,199 on 10-16, one stall episode).
- On Throttle, v1 on KDMAPI reached only 28.3 % speed and sent 1.22 million of the passage's 2.45 million events within the play time (no drops); every other play reached full speed. Its 1,185.5 ms is therefore not comparable with the 10-16 value (2,184.4 ms at full speed).

Part A, Maximum lag, "10-16 / 11-22":

| Plan | None: v1 | None: v2 | KDMAPI: v1 | KDMAPI: v2 |
|---|---|---|---|---|
| Balanced | 52.8 / 72.0 ms | 2.3 / 1.4 ms | 130.3 / 169.7 ms | 2.7 / 2.2 ms |
| subthrottle | 285.3 / 267.5 ms | 3.2 / 2.0 ms | 624.8 / 594.1 ms | 5.2 / 3.6 ms |
| Throttle | 1,570.6 / 1,631.6 ms | 6.3 / 4.2 ms | 2,184.4 / 1,185.5 ms | 31.5 / 25.3 ms |

Part A again on 12-07, v2 only (player built from the source change; v1 and subthrottle were not measured that day). Same file and passage, but the play started about one second before the passage (2:02.078) and the Maximum lag was read from the screen by a script, so the row is close to, not identical with, the method above. Balanced has two plays (11:46 AM and 12:12 PM), Throttle one (12:15 PM, whole-PC CPU 46 % at its start). Details and the other two user files: "The build of 12-07 in the player itself on user files 1 to 3" in Part 1.

| Plan, 12-07 | None: v2 | KDMAPI: v2 |
|---|---|---|
| Balanced | 1.7 and 1.9 ms | 1.5 and 1.3 ms |
| Throttle | 6.2 ms | 5.2 ms |

Part B, engine only (null output), "10-16 / 11-22"; delivered in million events per second; lateness p99 in microseconds (the relative loads are shares of each run's own ceiling, so their absolute rates differ between the days):

| Fixture | Measure | Balanced v1 | Balanced v2 | subthrottle v1 | subthrottle v2 | Throttle v1 | Throttle v2 |
|---|---|---|---|---|---|---|---|
| over capacity | delivered | 5.58 / 5.97 | 25.0 / 25.0 | 2.88 / 2.67 | 25.0 / 25.0 | 1.05 / 1.01 | 11.9 / 13.98 |
| over capacity | p99 | 3,452,009 / 3,158,127 | 948 / 746 | 7,595,691 / 8,285,740 | 3,731 / 1,253 | 22,706,165 / 23,606,343 | 1,090,227 / 781,611 |
| uniform 9.5 M/s | delivered | 5.62 / 5.71 | 9.50 / 9.50 | 2.92 / 2.88 | 9.50 / 9.50 | 1.02 / 0.93 | 9.51 / 9.51 |
| uniform 9.5 M/s | p99 | 2,054,520 / 1,975,725 | 92 / 11.8 | 5,436,201 / 5,127,398 | 76 / 29.5 | 7,280,727 / 7,729,442 | 762 / 6,911 |
| clustered 10 M/s | delivered | 5.49 / 6.05 | 10.00 / 10.00 | 2.90 / 2.90 | 10.00 / 10.00 | 1.05 / 0.96 | 10.00 / 10.01 |
| clustered 10 M/s | p99 | 2,448,217 / 1,941,240 | 774 / 774 | 5,580,476 / 5,178,224 | 838 / 700 | 7,076,769 / 7,598,349 | 3,355 / 3,116 |
| 50 % | p99 | 15,059 / 14,770 | 782 / 801 | 13,692 / 14,666 | 751 / 762 | 1,076 / 953 | 1,107 / 848 |
| 80 % | p99 | 15,955 / 15,605 | 782 / 803 | 14,060 / 14,663 | 775 / 777 | 3,820 / 4,310 | 888 / 842 |
| 95 % | p99 | 22,199 / 184,836 | 773 / 800 | 6,208 / 20,267 | 911 / 763 | 6,427 / 5,878 | 849 / 839 |
| 115 % | delivered | 5.53 / 5.89 | 6.42 / see the run's summary | 2.97 / 2.92 | 3.31 / 3.07 | 1.05 / 0.98 | 1.20 / 1.16 |
| 115 % | p99 | 481,875 / 484,624 | 768 / not recorded | 348,744 / 157,615 | 779 / 764 | 447,383 / 555,996 | 816 / 835 |
| raw send call | million per second | 87.3 / 88.0 | 203.5 / 267.9 | 45.0 / 44.4 | 123.9 / 124.2 | 15.5 / 15.1 | 42.1 / 45.0 |

Reading: the picture is the same as on 10-16. v2 holds the full rate and a lateness for 99 % of events under 1 ms on the lighter loads on every plan; v1 falls behind in proportion to the clock. Differences: v2 is a little faster on Balanced (raw send 268 against 204 million per second, 9.5-million file p99 12 against 92 microseconds); on Throttle the 9.5-million file's p99 was 6.9 ms against 0.76 ms in the first run, but a re-run on Throttle at 10:13-10:20 AM (CPU 5-8 % busy before each play) gave 0.17 ms (maximum 0.55 ms), so the 6.9 ms was a one-off disturbance, not a slowdown; the over-capacity file ends 0.78 s behind (1.09 s on 10-16), and the Part A KDMAPI lag is 25 ms (31.5 ms). Raw rows: each plan's results folder under the run's private measurement folder.

### Other players' real lag (quiet PC, 11-22)

Quiet PC, Balanced plan, 5:47 to about 6:40 AM; one screen only, windows placed at 40,40 on Internal Display.

**Method.** A stand-in OmniMIDI.dll (x64, the KDMAPI functions by name, no sound) is placed beside the player's program only for the run. Each call it receives is stamped with the processor's high-resolution counter into a memory-mapped log (it survives ending the player by its process ID). An analysis program reads the song in place (read-only) and the log. Lag = arrival time minus (arrival of the song's first note-on plus the message's due time); the song start in the log is the first copy of the first note-on followed by the song's opening messages, so a player's start-up tune is ignored. Matching: each logged message takes the earliest unsent copy of the same message that was due between 5 s before and 1 s after the wall-clock song time; copies more than 5 s overdue and never sent count as missing; note-on with velocity 0 counts as note-off. An earlier version, which followed the furthest matched point, ran away on BPFA; the wall-clock version gives identical figures for MIDIBottleneck and PFA viz.

**Limits.** Lags over 5 s count as missing, so BPFA's maximum is "5 s or more"; a skipped copy can be paired with the next copy of the same note, so BPFA's lag is an upper estimate. PFA viz's negative lags (to minus 8.7 ms) come from its first note itself being a frame late. MIDIBottleneck was started from a copy of the test folder's x64 program in the scratch folder with its own settings (KDMAPI, no provider choice), Play clicked by name (the command-line play switch did not start it). PFA viz and BPFA were started from the Downloads folder, Ctrl+O, path pasted, Enter (both play at once), about 165 s. Peak memory: MIDIBottleneck 315 MB, PFA viz 934 MB, BPFA 437 MB; free memory never below 48 GB. No OmniMIDI.dll was in a player's folder before; the stand-in was removed after each run (checked).

User file 1, song time 1:48 to 2:23 (burst: 2,817,943 messages), 3 runs each; values median (range):

| Player | Lag max | Lag 99 % | Median lag | Messages missing | Runs |
|---|---|---|---|---|---|
| MIDIBottleneck x64 (method check) | 2.8 ms (2.5 to 3.0) | 1.9 ms (1.9 to 2.4) | 0.48 ms (0.22 to 0.53) | 0 of 2,817,943 in all runs | 3 |
| PFA viz AVX2 | 11.0 ms (8.5 to 12.3) | 10.2 ms (7.9 to 11.6) | 1.25 ms (-0.65 to 3.1) | 0 (run 2 stopped at song time 142.7 s, so its burst window was cut short) | 3 |
| BPFA 2.1.0 | 5 s or more in all runs | 3.9 s (3.5 to 4.4) | 0.09 ms (0.08 to 0.17; most on time, the late ones very late) | median 645,908 (22.9 %; range 22.2 to 25.9 %); note-ons 34.5 % (34.0 to 36.9 %) | 3 |
| Kiva portable 1.1.14 | not measurable | - | - | - | 0 |

MIDIBottleneck's 2.8 ms agrees with its own panel (2.45 ms on 11-20), so the method works. PFA viz sends in screen-frame steps, which explains its roughly 10 ms. BPFA's on-screen clock hid its lag on 11-20. Its settings file has EventSkip on, EventSkipVelocity 10, CollapseStackedNotes on and KDMAPI on, as found (nothing changed): skipping quiet notes and merging stacked notes could explain part of the missing notes but not the lag; whether the skipped notes are exactly the quiet ones was not checked. Runs 2 and 3 also logged 31,238 and 55,985 messages that matched nothing due in the window (183 and 81 not in the song at all).

**Kiva is not measurable with the stand-in.** Kiva (KDMAPI mode, Continue box clicked by name) loaded the installed OmniMIDI from the Windows system folder by its full path and ignored the stand-in in its own folder; no log was written. Measuring it would mean replacing the installed OmniMIDI, a system change that was not made (hard rule). It was ended by process ID and the stand-in removed.

### MIDITrail 64: why "Failed to initialize KDMAPI!" (read-only look, 11-22)

Not a missing file. The wrapper in MIDITrail's folder (a 2021 WinMM-to-KDMAPI wrapper) found OmniMIDI, loaded it, found all five functions it needs and passed the version check; the box appears on the next step, when it asks OmniMIDI to start a KDMAPI stream and OmniMIDI answers no. So the likely cause is on the OmniMIDI side at that moment, not in MIDITrail, and our own bridge is not involved. Candidates, not told apart because no program may be started: (1) another program already held the one KDMAPI stream (the usual cause of this exact box; less likely because the box appeared twice and nothing nearby held OmniMIDI, but a leftover hidden player would do it); (2) OmniMIDI could not start its audio engine (its settings show engine 3, ASIO output "FL Studio ASIO", so it fails if that ASIO device is unusable); (3) a start-up timing quirk of the 2014 MIDITrail build with the 2021 wrapper. What would help: with nothing else running (and OmniMIDI's configurator and mixer closed), start MIDITrail once; if the box returns, read OmniMIDI's debug window for the reason. Not checked: which process held OmniMIDI then, whether engine 3 is the ASIO engine, MIDITrail's own settings, OmniMIDI's debug log. Nothing was changed, copied or committed. Installed OmniMIDI: version 14.8.5.0, 64-bit and 32-bit, all five functions exported.

**Settled later on 11-22 (supersedes the candidates above).** With no other program using OmniMIDI, MIDITrail still showed the box, and our own player's KDMAPI output worked through the same OmniMIDI during the power-plan runs, so neither (1) nor (2) is the cause. The wrapper also asks OmniMIDI for two more functions, `int_ICF` and `int_RCF`, which OmniMIDI 14.8.5.0 no longer has (checked: the names are in the wrapper and in neither OmniMIDI file). That missing pair makes the wrapper give up and show the box. Only a newer wrapper (or an older OmniMIDI) fixes it; nothing on our side is involved.

### Last bridge-lag saving: no lock for the sending thread (11-22)

 What changed: the first thread of a program that sends a short message becomes the owner and sends without taking the bridge's lock; any other thread takes the lock as before and waits a few microseconds until the owner is out of its call (the processor's pending stores are forced visible with the system's flush call). A second thread that sends more than 256 short messages in one second switches the owner path off for good, so that program behaves as before. Message order, the one-second give-up, Drop/Wait/Busy behaviour and every counter are unchanged; x86 and x64 only, and only where the system call exists (XP builds load and simply never get an owner). Merged 11-22.

Cost per message (the bridge's own benchmark, the app's own reader, fastest mode; 5 runs, median with lowest to highest; CPU load before and after each run 4 to 39 %, so not an idle PC):

| Variant | Reader fastest | Reader steady 1 M/s | Reader stopped (all dropped) | Reader every 100 us |
|---|---|---|---|---|
| Before | 26.5 ns (25.9 to 27.4) | 42.7 (39.7 to 44.7) | 22.6 (21.7 to 24.2) | 31.2 (25.8 to 31.8) |
| After | 23.9 ns (23.2 to 25.2) | 40.5 (36.1 to 47.7) | 21.3 (20.9 to 24.9) | 24.7 (24.4 to 26.7) |
| After, owner path switched off | 27.3 ns (26.2 to 28.2) | 45.0 (44.1 to 49.3) | 23.1 (23.0 to 23.6) | 35.6 (28.9 to 40.9) |

About 2.6 ns or 10 % less per message; the same build with the path off measures 27.3 ns, so the saving is the lock and nothing else. The steady-rate column includes the tool's own clock reads and only shows that a steady stream is far from the limit; a locked exchange plus release measured 5.4 to 6.2 ns in the same runs. Expected effect on the retest of one dense test song: with the earlier estimate of 50 to 80 million messages in the dense part, about 0.1 to 0.2 s less maximum lag (KDMAPI about 1.3 to 1.4 s instead of 1.5 s, Direct WinMM about 1.8 to 1.9 s instead of 2.0 s), close to the accuracy of reading by eye; the gap to OmniMIDI (0.3 s) stays. What is left: about 24 ns against OmniMIDI's 11 to 13 ns (a design-note figure, not re-timed): the sender's bookkeeping, the tick-counter read for the sender's time stamp, and handing each 16-byte entry to another program's memory; sending messages in groups would be the next real step and needs a new bridge entry point. The sender's time stamp was kept on purpose: "Timing: even" keeps the program's spacing between messages, several programs are merged in stamp order, and the one-second stale rule uses it; a reader-side stamp would lose spacing within each round. Check: a new two-thread stress test (x64 and 32-bit) sent flat out from the owner while a second thread sent 200 per second, then with the reader stopped now and then, then the second thread flat out; the ring's attempt counter matched the messages sent exactly in every phase (x64 82.5 M, 46.1 M, 28.5 M; 32-bit 69.8 M, 39.9 M, 25.0 M) and nothing was given up. Not covered specifically: the note-off helper's path (it takes the same lock call as every other non-owner call).

### Failed-under-load tests rerun on a quiet PC (11-22, 5:16 to 5:33 AM)

Code of the day, Release, built at low priority, nothing built during the runs. PC CPU 4.7 % average (0.2 to 14.1 %) before and 6.3 % after (small confound: other sessions, a phone tool, Discord and the WSL machine alive). Each test run 5 times.

| Test | Pass of 5 | Notes |
|---|---|---|
| Event buffer tests (1,039 checks, including the events-per-second speed checks), XP, x86 and x64 builds | 5, 5, 5 | About 13 s each; under load on 11-20 and 11-21, 1 to 4 speed rows failed per x64 run, so those were load failures |
| BASS tests with real BASS (5,287 checks), x64 and x86 | 4 and 4 | The one failure each is not the keep-block check: the wait-mode count check (10,000 to 40,000 messages taken in a fixed time) took 9,224, just under 10,000; so it is timing-sensitive too (new) |
| Keep each audio block on time, worst block against the 18.2 ms limit ("on" rows) | 10 of 10 | Maxima x64 13.6, 11.8, 12.6, 11.5, 16.1 ms; x86 11.6, 13.2, 11.5, 12.1, 12.8 ms (under load: 19.0 and 18.9 ms). Margin 2.1 to 6.7 ms |
| x64 self-test | 0 of 10 | Not flaky and not load: the same 8 of 375 checks fail every time (the repaint checks after resizing the window); the unattended PC's display probably does not paint. Needs a rerun with the user present; earlier runs with the user there passed |
| Android USB send-modes timing test on the PC (71 checks); direct (107) and classic (66) USB tests | 5, 5, 5 | About 22 s for the timing test |

Result: the event buffer speed checks and the USB timing test pass on a quiet PC. The keep-block check passes by 2 to 7 ms.

## Part 5. Method: how the numbers were measured

### What was measured and how

Both programs play the same generated MIDI files through their own real playback engine into the same real
output, and record when each send really happens:

- v1: `v2/harness/v1-reference/device/DeviceMeasure.cs`, compiled against the unchanged v1.0.44 sources
  (real `Stopwatch`, `SpinWait`, `HighResolutionWaiter`, `WindowsMidiOutput`, `KdmApiMidiOutput`).
- v2: `v2/tools/device_measure_main.cpp` (target `midibn-device-measure`), v2's engine and its Win32 WinMM and KDMAPI outputs.
- Statistics for both come from the same code, `v2/tools/device_analysis.cpp`, reading the same sample-file format.
- Runner: `v2/tools/device/run-device-measurements.ps1` (at the time of prompt 007: mute, run, restore; see "Mute handling"; it no longer mutes).

Output paths (all end in the installed OmniMIDI 14.8.5, engine WASAPI shared mode on the default playback device):

| name | what it is |
|---|---|
| `winmm-system` | OmniMIDI through the system WinMM (`midiOut*` on the "OmniMIDI" device) |
| `kdmapi` | OmniMIDI through KDMAPI (`OmniMIDI.dll` loaded from System32, `SendDirectData`) |
| `winmm-wrp` | OmniMIDI through WinMM with the third-party winmmwrp `winmm.dll` placed next to private copies of the test executables (x64 DLL, so x64 only) |
| `null` | no device; the engine runs against an output that does nothing (engine-only ceiling) |

Both engines are set up as v1's `MainForm` sets its engine (queue mode, "simulate slowdown" off, no limits,
channel monitoring off), so the immediate-dispatch path is the one measured.

#### Fixtures (generated on demand under `v2/out/tool-data/device-test/fixtures/`, never committed)

Single track of controller messages 20 to 31 (undefined by the MIDI standard: a synthesizer does almost no work
for them, so the measurement is about delivery, not about sound generation).

- `uniform`: 1 microsecond ticks, events spread evenly (about 9.5 per microsecond at 9.5 million per second).
- `clustered`: 960 ticks per quarter at 120 BPM (a tick is 520.8 microseconds) with all events of a tick at the same
  instant, the way a real dense file is laid out.
- `overcap`: clustered, sized to be about three times what the path can deliver (25 million events per second for
  1 second on the fast paths), to find the maximum sustained throughput.
- `clustered-rel50`, `clustered-rel80`: clustered, 50 % and 80 % of the path's own measured capacity.
- A fixture is cut to at most eight seconds of playback at the path's capacity (`winmm-system` plays only about
  40 thousand events per second, so a 28-million-event file would take twelve minutes per play).

#### Lateness and the other numbers

Every 128th send (and the last) is timestamped before and after the output call; the event's intended time is read
from the song afterwards. Lateness = (time of the send, counted from the engine's own time zero) minus (the
event's intended time). The engine's time zero is found from two snapshots taken a few milliseconds into the run
(timer reading minus the transport position the snapshot reports). That adds one brief snapshot per run.
The counter that ticks the timestamps runs at 10 MHz, so a single call duration is a multiple of 100 ns; only the mean over
many samples is meaningful below that, and the tables give the mean.

"Stall" = the send schedule slips by more than the stated amount between two consecutive samples (lateness jumps up).
"Spacing mode" = the most common distance between stall starts.

### Programs compared

| name | what it is |
|---|---|
| v1 | the unchanged v1.0.44 engine and outputs, .NET Framework 4.8 |
| v2-spinwait | v2 as it was before the final-approach change (the source change engine: the ported .NET `SpinWait` that sleeps one timer period) |
| v2-precise | v2 after the source change (keeps the processor in the last stretch before an event; no `Sleep(1)`) |

### Machine and conditions of the first (under load) measurements (10-14)

Windows 10 22H2, 12 logical processors (6 cores), OmniMIDI 14.8.5 (engine WASAPI shared mode, default playback device).
Other agents were compiling and browsers were open all the time: the rest of the PC used 30 % to 65 % of all
processors during the runs (recorded per run as `cpu_other_processes_pct` in `runs.csv`; medians per table line were
between 29 % and 91 %). Absolute numbers are therefore lower and noisier than on a quiet PC; the comparison between the
three programs is fair only in that they ran back to back under similar load (fixture by fixture, v1 then the two v2
builds). Each figure is the median of 3 plays (the 3 plays of one file run in one process, after a short warm-up
play). The scripted run is `run-device-measurements.ps1`; raw results are kept under `v2/out/tool-data/device-test/results/` (not committed).
x64 only; x86 was not measured (the winmmwrp DLL is x64, so that path cannot be tested in x86 anyway).

### Conditions of the quiet session (10-16)

These are the first measurements of v1 against v2 on a quiet PC. They **supersede the "under load" figures** of the earlier sections wherever the same quantity was measured again (the older tables stay because they compare v2-spinwait and v2-precise, which were intermediate builds, and because they carry the cause analysis; each is marked where it is superseded). Nothing in this section is a design decision.

#### Conditions

- **PC:** Windows 10 22H2 (19045), Xeon W-11855M (6 cores, 12 logical processors, base 3.20 GHz), 63.2 GB RAM, OmniMIDI 14.8.5 (engine WASAPI shared), CoolSoft VirtualMIDISynth #1 (a 2.x version).
- **Power plan:** Balanced for everything below unless a row says otherwise; the Windows counter "processor performance" read 143-147 % (about 4.6 GHz) before every run. The power-plan comparison names the other two plans.
- **Quiet PC:** whole-PC CPU load before the measurement runs was mostly 8-13 % (median about 9-10 %; 14.6 % on average at the 3:07 AM entry check). About 4-6 percentage points of that is Windows' own "System" process, which showed 50-70 % of one logical processor in every sample before and after, so it is treated as the PC's baseline. Nothing else was running during the measurements. The tool-run summaries list no run that started above the 20 % quiet limit (the nearest, a Throttle run, started at 19.9 %).
- **VirtualMIDISynth busy:** from about 4:11 AM to about 4:26 AM VirtualMIDISynth's own process kept one logical processor busy (about 8 % of the PC); it had been started at 4:05:25 AM by the Windows 11 check and kept rendering. Rows taken in that window are labelled "VirtualMIDISynth busy". Every VirtualMIDISynth speed or lag figure is also labelled **limited by the synth** (its 2.x version has an internal bottleneck) and **no conclusion is drawn from it**; it is kept for compatibility and correctness only.
- **The user's own files** are named "user file 1, 2, 3": file 1 is 39.6 MB (10.4 million events, 217 s), file 2 is 809 MB (227 million events, 245 s), file 3 is 1,849 MB. Their real names and paths are not recorded here. The files were read only and were unchanged at the end.
- **Programs and tools:** the x64 players (v1.0.44 and the v2 preview, on the test monitor, 60 Hz), read through their own "Maximum lag" and "effective speed" statistics; and the measurement tools (v1: `DeviceMeasure.cs` on the unchanged v1 sources; v2: `midibn-device-measure`), which time every 128th send. The tools play a passage the way the players do (Play-from-position, state chase on). Output paths: OmniMIDI through KDMAPI, through the system WinMM, through the third-party winmmwrp copy (a private test copy, never shipped), and (v2 only) through direct WinMM driver access. Rate model None (Queue, no limit); no event was dropped anywhere.
- **Player figures are single plays** (one number per cell). Tool figures on the test files are single plays per window, and the generated-fixture tool runs are one play per fixture and program (the earlier sections used the median of three). Treat differences of a few percent as noise.
- "Maximum lag" is the largest lateness of any event sent since playback started (the players' statistic); "at passage" means playback started at the heavy passage, "10 s earlier" means it started 10 s before and arrived at it.

### Instrumentation overhead (10-14)

Throughput of the same over-capacity file with: no wrapper around the output (none), a wrapper that only counts (count),
the wrapper timing every 128th send (sample, used for all tables above), and timing every send (tsall):

| | none | count | sample | tsall |
|---|---|---|---|---|
| null, v1 | 5.25 | 4.89 | 4.82 | 4.02 |
| null, v2-precise | 5.61 | 5.24 | 5.47 | 4.52 |
| null, v2-spinwait | 5.49 | 5.30 | 5.36 | 4.71 |
| kdmapi, v1 | 3.38 | 3.32 | 3.46 | 2.90 |
| kdmapi, v2-precise | 4.43 | 4.17 | 3.84 | 3.71 |
| kdmapi, v2-spinwait | 4.10 | 4.23 | 3.87 | 3.91 |

The wrapper (one extra call and counter per event) costs about 2 to 7 %; sampling every 128th send adds nothing measurable beyond that
(differences are inside the run-to-run noise of 3 to 8 % on this loaded PC); timing every send costs 15 to 23 %. So the
sampled figures are slightly below what the engine does unwrapped (throughput in the tables is about 2 to 8 % low) and the timing shape is unaffected. The timer ticks every 100 ns,
so individual send durations are multiples of 100 ns; the send-call means are averages over thousands of samples with the timer-read cost (14 to 21 ns) subtracted.


## Part 6. History: older numbers kept for the record

### Maximum sustained throughput under load (October 2026, intermediate builds)

*Superseded for v1 against the current v2 by the quiet figures at the end of this file (generated fixtures); kept as the record of the intermediate builds v2-spinwait and v2-precise, measured under load.*

Millions of events per second actually delivered (first to last send), median of 3, fixture sized to be far over capacity
(`overcap`) and the two 9.5-million-per-second files (clustered / uniform), so the three columns show the spread under load.

| path | v1 | v2-spinwait | v2-precise |
|---|---|---|---|
| null (engine only, no device) | 4.8 / 4.9 / 4.8 | 5.4 / 5.4 / 5.3 | 5.5 / 5.7 / 5.3 |
| kdmapi | 3.5 / 3.4 / 3.2 | 3.9 / 4.3 / 4.4 | 3.8 / 4.3 / 4.5 |
| winmm-wrp | 3.3 / 3.8 / 3.9 | 4.6 / 4.6 / 4.6 | 4.6 / 4.6 / 4.4 |
| winmm-system | about 0.04 | about 0.04 | about 0.04 |

(order in each cell: overcap / clustered 9.5M / uniform 9.5M). Findings:

- The engine, not the device, is the limit on this PC. With no device at all the engine delivers only about 5 million
  events per second (180 to 200 ns per event). At the nominal 9.5 million per second every program is always behind
  (lateness grows to 1 to 5 seconds), so "9.5 million per second" is over capacity for all of them here.
- v2 delivers about 12 % to 40 % more than v1 on the same path (v2 about 4.3 to 4.6 against v1 3.3 to 3.9 through KDMAPI and winmmwrp).
  v2-spinwait and v2-precise are the same speed (the final-approach change is irrelevant once playback is saturated).
- Your reference ("v1 reaches about 11 million with WinMM and winmmwrp"): the 11 million appears when only v1's output call is
  timed in a tight loop (v1 `WindowsMidiOutput.Send`: 11.0 to 12.2 million per second through winmmwrp; 9.6 to 10.2 through KDMAPI).
  The whole v1 engine in front of it delivered 3.3 to 3.9 million per second on this PC under the load above. The engine
  does per event: three lock acquisitions and four timer reads (`Stopwatch.GetTimestamp`, about 20 ns each here) plus
  bookkeeping, about 200 ns for a do-nothing output. A quiet PC with a faster timer read would be faster; that was not
  tested here, so the gap between 11 and 3.5 is explained by the engine's per-event cost, with machine load as a possible but unmeasured factor.
- System WinMM into OmniMIDI is slow for every program: about 37 000 to 44 000 events per second (25 microseconds per call,
  the call goes through `wdmaud.drv` and the kernel driver; `winmm.dll`, `wdmaud.drv`, `ksuser.dll` and `VirtualMIDISynth.dll`
  were loaded in the process). The same in v1 and v2 (v1 `midiOutShortMsg` loop 0.046 to 0.051, v2 0.039 to 0.044 million per second).

Raw send ceilings, no engine (million calls per second, 3 repeats):

| call | v1 | v2 |
|---|---|---|
| output object, null | 78 to 82 | 188 to 198 |
| output object, KDMAPI | 9.6 to 10.2 | 33 to 42 |
| output object, WinMM + winmmwrp | 11.0 to 12.2 | 28 to 32 |
| bare provider call, KDMAPI | 16 to 19 (v1 delegate), 27 to 34 (DllImport) | 77 to 92 (function pointer) |
| bare `midiOutShortMsg`, winmmwrp | 29 to 32 (DllImport), 30 to 37 (through v1's `Func`) | 65 to 89 |

### Timing fidelity and the "quantized" sound (10-14, under load; the cause analysis stays valid)

*The lateness tables are superseded for v1 against the current v2 by the quiet figures at the end of this file; the cause analysis below stays valid.*

Clustered file at 1 million events per second for 3 seconds (well below every program's capacity, so it should be on time).
Lateness in microseconds (median of the 3 plays), stalls = jumps of more than 1 ms in 3 seconds.

| path | program | p50 | p99 | max | stalls over 1 ms | most common distance between stalls |
|---|---|---|---|---|---|---|
| null | v1 | 4 937 | 13 175 | 16 594 | 191 | 15.75 ms (also 1.25) |
| null | v2-spinwait | 5 137 | 12 918 | 14 927 | 193 | 0.75 to 15.75 ms |
| null | v2-precise | 261 | 926 | 1 976 | 8 | 1.25 ms |
| kdmapi | v1 | 582 | 5 975 | 15 425 | 564 | 1.75 ms |
| kdmapi | v2-spinwait | 583 | 2 044 | 9 395 | 655 | 1.75 ms |
| kdmapi | v2-precise | 259 | 1 023 | 10 804 | 8 | 1.25 ms |
| winmm-wrp | v1 | 566 | 2 734 | 11 702 | 576 | 1.75 ms |
| winmm-wrp | v2-spinwait | 584 | 2 005 | 3 207 | 661 | 1.75 ms |
| winmm-wrp | v2-precise | 256 | 944 | 5 212 | 15 | 1.25 ms |

Lateness of the same file when loaded to a share of what the path can deliver (clustered, 3 s; p50 / p99 in microseconds;
share of the lower of the programs' measured capacity: kdmapi 3.46, winmm-wrp 3.29, null 4.82 million per second):

| path, load | v1 | v2-spinwait | v2-precise |
|---|---|---|---|
| kdmapi 50 % | 775 / 2 157 | 667 / 2 076 | 255 / 1 138 |
| kdmapi 80 % | 1 573 / 10 702 | 706 / 6 932 | 273 / 1 608 |
| kdmapi 95 % | 1 643 / 8 137 | 964 / 2 926 | 280 / 3 013 |
| kdmapi 115 % | 313 195 / 801 088 | 1 732 / 9 653 | 6 664 / 56 296 (note) |
| winmm-wrp 50 % | 700 / 2 098 | 686 / 3 346 | 250 / 1 066 |
| winmm-wrp 80 % | 910 / 4 613 | 861 / 3 511 | 298 / 2 359 |
| winmm-wrp 95 % | 14 571 / 63 915 | 935 / 3 550 | 294 / 3 962 |
| winmm-wrp 115 % | 166 377 / 527 773 | 1 453 / 10 481 | 350 / 3 486 |
| null 50 % | 4 570 / 14 393 | 4 257 / 15 100 | 288 / 3 364 |
| null 80 % | 5 282 / 16 285 | 4 862 / 15 859 | 239 / 4 151 |
| null 95 % | 9 753 / 25 106 | 5 297 / 16 127 | 291 / 5 652 |

Note: the kdmapi 115 % file (3.98 million per second) is at v2's own capacity; v2-precise fell behind in that run
(PC load 66 %) and recovered slowly. At the edge of capacity the result is decided by momentary capacity, not by the wait mechanism.

Findings:

- Cause CONFIRMED. When a cluster of events has been sent and the next cluster is a few hundred microseconds away, the engine's
  wait ends with the `SpinWait` loop, which after about 30 spins calls `Sleep(1)`. That sleep lasts one timer period.
  Evidence: (1) with no device (nothing in the process asks for a fast timer) lateness rises to 12 to 17 ms in a sawtooth with
  bursts about every 15.6 ms (timeline files `*.timeline.csv`: sends happen in 3 to 4 ms bursts, then 12 ms of silence; p50 4.9 ms, p99 13 ms);
  (2) with OmniMIDI in the process the same pattern shrinks to 1 to 2 ms (stall distance 1.75 ms), which fits OmniMIDI asking
  for a 1 ms timer (inferred; the in-process sleep length was not measured separately);
  (3) v2-spinwait, which reproduces the .NET loop on purpose, shows the same numbers as v1; (4) v2-precise, which has no `Sleep(1)`,
  has median lateness 250 to 300 microseconds (the time to send a 520-event cluster at about 70 ns each is the floor) and 8 to 15 stalls
  instead of 190 to 660. At 1 million per second the quantization is removed on the paths with a device; without a device the 15 ms pattern is removed (p50 4.9 ms to 0.26 ms).
- The oddly quantized sound that was reported is therefore this mechanism: events due within a window are held and sent together, in groups every 1 to 2 ms
  (with OmniMIDI loaded) or about every 15 ms (when the process has no fast timer).
- Catch-up bursts near saturation (suspect b): ruled out as a periodic source. At the over-capacity and 9.5 million files no
  waits happen (1 to 5 stalls over 1 ms in the whole run); lateness simply grows steadily to seconds, with no ~1 ms or ~15.6 ms periodicity.
  What near-saturation does produce is large irregular delay: v1 at 95 % on winmm-wrp had p50 14.6 ms and p99 64 ms, v2 stayed under 1 ms p50.
- v2-precise costs no noticeable processor time (this process used 0.1 to 0.3 % of all processors at 1 million per second, v1 0.6 to 1.4 %).
- First-send offset: v1's start call takes about 340 microseconds and the engine's time zero is 100 to 125 microseconds after it; v2: about 75 and 12 microseconds.

### Where the time went at high density, before the Milestone 7 speed-up (10-14)

Time per event, engine saturated (milliseconds per million events = nanoseconds per event):

| | v1 | v2 |
|---|---|---|
| whole engine with a do-nothing output | about 196 ns (5.1 Meps) | about 182 ns (5.5 Meps) |
| inside the output call, KDMAPI | 75 to 95 ns (27 to 29 % of the run) | 28 to 36 ns (12 to 14 %) |
| inside the output call, winmm-wrp | 63 to 95 ns (25 to 27 %) | 28 to 44 ns (13 to 16 %) |
| the rest (scheduling, statistics, locks, timer reads) | 180 to 200 ns | 150 to 180 ns |

The rest cannot be split by sampling without changing the engine; from the code, per event the engine takes the engine lock three times
(`current_transport_ticks` twice, the in-service statistics update once) and reads the timer four times, with calibrated costs of
17 to 20 ns per lock and about 20 ns per timer read for v1 (.NET) and 14 to 19 ns and 13 to 15 ns for v2. That accounts for about
130 ns of v1's 196 ns and about 105 ns of v2's 182 ns (estimate: counts from the source times measured unit costs, not a direct split).
The statistics are published once per batch of up to 2048 events or 8 ms; that part is small. The send call itself is about a quarter (v1) or about an eighth (v2) of the time.

### Engine throughput at the time of the Milestone 7 change (10-15, under load)

The engine cost per event reported in section 4 (about 180 ns, 100-110 ns after DD-011) was reduced to about 15 ns per event on x64 with an output that does nothing (register entries DD-065 to DD-067): events that are already due are sent straight from their stored form, the event in service is published without a lock, and the clock is read once per group of up to 16 events. Tables 1 to 3 above describe the engine before this change; the outputs' own send cost (28 to 36 ns) is unchanged.

Repeatable, silent measurement of the engine path (no MIDI device is opened; outputs `null`, `count`, `recording` only): `v2\tools\throughput-measure.ps1`. It runs `midibn-device-measure.exe` on the real clock with the real worker thread, optionally interleaved with an older build (`-Baseline <older midibn-device-measure.exe>`: A, B, A, B, ...), records the power plan, whole-PC CPU load and processor clock for every set, and labels the result "under load (interleaved)" unless the PC was under 20 % busy.

*(The command lines for this are in Part 7, "Command lines".)*

The real-device runs (`v2\tools\device\run-device-measurements.ps1`) use the same executable and therefore the same engine path. (Superseded by the quiet figures in "Engine throughput, quiet" at the end of this file; kept as the original under-load record.) Measured at the time of the change (x64, whole-PC CPU 30 to 90 %, balanced power plan, interleaved, medians): 12 million events due at once, null output, 13.99 -> 67.28 million events per second (4.8 times); Drop mode 11.12 -> 53.62; counting output 12.18 -> 47.95 with identical message hash; recording output 12.49 -> 43.74. With a send of about 30 ns this gives about 22 million events per second end to end on this PC.


## Part 7. Internal details (tools, commands, per-run notes)

### Driver and tool problems seen during the first measurements (10-14)

- System WinMM: after a 3-million-event flood the process hung in the driver's reset or close and never returned (killed after 6 minutes; the run data had been written first).
  Every program now ends with a 20-second watchdog around reset and close. The watchdog fired 7 times in an earlier, interrupted full run
  (v1 kdmapi once, v1 winmm-wrp 4 times, v2 winmm-wrp 2 times) and twice in the final run (v2-spinwait kdmapi, after the over-capacity file and after the 80 % file).
  Both v1 and v2 hit it; no OmniMIDI dialog was seen. Playing itself never failed or dropped events (`dropped_events` 0, no playback errors).
- The native-window monitor flagged a Windows Error Reporting window (`WerFault.exe`) twice while a test finished normally; it belonged to another process on the PC
  (not the test, which had exited with code 0). The monitor itself uses noticeable processor time at its default poll rate (25 % of a core at 250 ms), so the runner polls every 2 s.
- The winmmwrp DLL is identical in size and SHA-256 to the installed `OmniMIDI.dll` (it is OmniMIDI's own library acting as `winmm.dll`). It lived only in
  `v2/out/tool-data/device-test/x64-winmmwrp/<program>/` and was deleted at the end of every run.

### Mute handling (historical; the runner no longer mutes)

(Historical, prompt 007. The runner no longer mutes anything: `run-device-measurements.ps1` now plays the data as it is, at its
volume, and changes no audio setting; it only records the endpoints' current state read-only. See `v2/tools/device/AUDIBLE-TESTS.md`.)

All active playback endpoints (Headphones, which is the default for all three roles, and Speakers) were muted through
Windows Core Audio before any device output; the mute flag was read back; the originals (both not muted, volume
levels 1 % and 57 %, never changed) were restored after every run and read back. OmniMIDI's configuration was
inspected first: engine 3 (WASAPI, shared), `WASAPIOutput` holds a placeholder id, so it plays on the default device
(ASIO would have meant no output at all). The fixtures use controller messages that make no sound anyway. Two runs were stopped early by hand;
both were restored with the standalone command `audio-mute.ps1 -Action Restore` and verified. Lesson: the runner's
`finally` block did not run when its console pipe was closed early, so the restore must be checked after any early stop.

### Measuring tool options for user-file passages

Both `midibn-device-measure run` and the v1 driver (`v1-device.exe run`) can play a part of a file, as the players do on
Play-from-position: `--start <s> [--seconds <d>] [--mark <s>]` or `--passages 118-126:123,190-210` (start-end[:mark] in source
seconds; the mark is where the heavy part itself begins). The engine is started at that source time (`Start(song, output, mode,
startMicroseconds)`), so the state chase of controllers, programs and banks runs exactly as in the players (`--chase 0` turns it off;
the players default to on). Reported per run: the events of the window and of the passage, events sent, throughput, lateness
percentiles and stalls (from the sampled sends, with intended times counted from the start position), the engine's own Maximum lag
(the players' statistic: the largest lateness of any event sent since playback started) and the lag at the mark, effective speed
(the players' 250 ms measure, sampled every 16 ms like their statistics timer), a wall-clock cap (`--cap-extras`, the run is then marked
`capped=yes`), whether the chase restored the volume, expression, pedal, program and bank the file had set before the start, and the
notes the file has sounding at the start (`held_at_*`). `--outputs a,b,c --path-tags ... --label-template ...` plays the passages on
several outputs in one process so a big file is loaded once; `--load-only 1` reports load time and peak memory only; `--instr
count,sample` plays each passage once per instrumentation. The user-facing recipe is in `v2\tools\device\AUDIBLE-TESTS.md` (section 3b).

Since 12-07 the player rows are taken by the script `v2\tools\device\watch-passages.ps1`: it drives the real player through the passages, answers the player's Large MIDI memory warning when that is already open at the start, and reads the statistics values from the screen. It checks what each value it read looks like and reads it again when the shape is wrong; a value that still does not look right is kept with the note "statistics cell(s) not read cleanly" in the results file, and such values are marked as unconfirmed wherever this record quotes them. The script also writes the power plan and the whole-PC CPU at the start and end of each round to its progress log.

### Real-output end-to-end player tests (Milestone 6 closing condition) (10-16)

4:06-4:10 AM, windows visible on the test monitor, Balanced, real drivers, one program at a time (results `e2e\20261016-040612...` to `...040933`): x64 on OmniMIDI through standard WinMM 98 checks passed; x64 through KDMAPI 98; x86 on OmniMIDI 98; x64 on OmniMIDI with direct WinMM 99 (status line "Direct WinMM driver access: OmniMIDI.dll (tested driver)"); x64 on VirtualMIDISynth #1 with direct WinMM 99 ("...VirtualMIDISynth.dll (tested driver)"). All pass.

### Rerunning the first measurements

*(The command lines for this are in Part 7, "Command lines".)*
`v2-<name>` programs are executables kept at `v2\out\tool-data\device-test\v2-<name>\midibn-device-measure.exe` (copy a new build there). `-Aggregate <results folder>`
rebuilds the tables from the raw files; `-OverheadOnly`, `-Quick`, `-Paths`, `-Fixtures` narrow a run. The v2 tool needs `-Build` once (or build target `midibn-device-measure`).


### Command lines

Moved here from the sections they belong to.

From "Engine throughput at the time of the Milestone 7 change (under load)":

```
.\v2\tools\throughput-measure.ps1 -Arch x64 -Baseline <older>\midibn-device-measure.exe -Rounds 5
.\v2\tools\throughput-measure.ps1 -Arch x64 -Sets late-9.5M,late-1M -Rounds 8 -Baseline <older>\midibn-device-measure.exe
```

From "Rerunning the first measurements":

```
.\v2\tools\device\run-device-measurements.ps1 -Programs v1,v2-precise -Label rerun
```

### Where each section came from

Register entries (DD numbers, in internal development notes and the register), runs and helper lanes for the sections whose text does not already name them.

- Loading in parallel: an earlier development step, DD-453.
- Loading: the merge on several threads: an earlier development step, DD-476.
- Loading: the merge on several threads, second part: an earlier development step, DD-493.
- Start-up time, memory at rest and program size: `footprint-measure.ps1`.
- The cost of refreshing the window: `refresh-pacing-measure.ps1`.
- Analysis freeze and touch checks: prompt 016, DD-370, DD-371.
- v1 against v2 on generated files: throughput and lateness: results `20261016-060155`.
- v1 against v2 in the measuring tool on user files: results `device-test\results\20261016-044734`.
- Output comparison on a dense flood: an earlier development step, DD-478.
- Quiet-PC speed measurements: an earlier development step, DD-460.
- The cheap send form, output None: an earlier development step, DD-547.
- Event buffer send speed, before and after the prompt 017 speed change: prompt 017, DD-397.
- Synth app pump benchmark: DD-428.
- Synth app: KDMAPI bridge throughput on the development PC: prompt 016, DD-377.
- KDMAPI through the MIDIBottleneck Synth bridge: prompt 015, DD-330.
- Event buffer in the built-in synth, Windows: prompt 015, DD-306, DD-331.
- Event buffer in the Android built-in synth and in the BASSMIDI synth app: prompt 015, DD-332 to DD-337.
- The MIDIBottleneck Synth in BASSMIDI mode and its XP builds: prompt 015, DD-338, DD-340.
- Higher voice maximum: an earlier development step, DD-548, DD-549, DD-550.
- BASSMIDI companion: packet intake: an earlier development step, DD-480.
- Sonivox Wait with "Keep each audio block on time" and a large queue: an earlier development step, DD-487, DD-488.
- Android built-in synth in Wait: a batch cut short by Stop: an earlier development step, DD-515.
- Keep each audio block on time with every When full choice: an earlier development step, DD-518.
- Windows synth app, BASSMIDI mode: Keep each audio block on time: an earlier development step, DD-521.
- BASSMIDI companion: Keep each audio block on time: an earlier development step, DD-524.
- Android built-in synth: note timing against the Sound buffer: prompt 014.
- Android built-in synth: voice bookkeeping and overload relief: prompt 014.
- Android built-in synth: AAudio against OpenSL ES under a very dense file: prompt 015, DD-304.
- Android Sonivox: AAudio with effects: an earlier development step, DD-443.
- Sound gaps counted with OpenSL ES: an earlier development step, DD-530.
- Keeping the device open across Stop: DD-111.
- Threads in the player's process: `midibn-thread-report`, DD-113.
- Large memory addresses, x86 build: `midibn-large-address-probe`, DD-114.
- One or two logical processors on Windows 10: DD-112.
- MIDI In on Windows against a loopback port: prompt 014, DD-236.
- Direct WinMM on Windows XP: DD-085.
- Windows XP in virtual machines and on emulated old Pentiums: prompt 015.
- Windows XP full runs on a Mobile Pentium MMX 300 and a Pentium 4: prompt 016.
- Windows 98 trial 2 and event buffer evidence: prompt 016, DD-384, DD-379, DD-380.
- Linux waiter accuracy and thread priority: DD-122, DD-123.
- Linux self-test on a second tester's PC: prompt 016.
- Android USB sending: three ways and the smooth output figure: prompt 014.
- Android MIDI In latency: prompt 015.
- Android statistics refresh, USB Adaptive and the BASSMIDI companion: prompt 016, DD-357.
- Bluetooth sending thread: an earlier development step, DD-556, DD-557, DD-558.
- Conditions of the quiet session: prompt 009.
