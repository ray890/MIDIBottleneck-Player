# The player's speed history

*This history runs to 13 December 2026. Later changes are not listed here, and "not yet measured", "not built" and "what is still open" below are as of that day. What the player does today is in [ARCHITECTURE.md](ARCHITECTURE.md) and [DIFFERENCES_FROM_V1.md](DIFFERENCES_FROM_V1.md).*

This page lists the changes made to speed up MIDIBottleneck since a review of the player's speed on 18 October 2026, what each change gained, and what is still open from that review. It is the companion of [Measurements at a glance](MEASUREMENTS_SUMMARY.md), which compares v2 with v1 and with other players; the two pages use the same names and the same figures.

## The short answer

- **Since the review of 18 October the player itself has become faster in four places.** Opening a song: tracks are read and put into time order on several processor cores, and closing a large song no longer takes minutes. Sending: a message that is sent successfully costs less work. Drawing: the window redraws less often when drawing costs too much. Keeping time on one-processor PCs: the option "Let other programs run" now gives away much less time.
- **The largest gain is in opening songs.** The largest test song (user file 3) took 41.1 to 48.8 s to load before the November loading changes and 22.8 to 25.1 s after, on a busy PC.
- **The send shortcuts of 6 and 7 December raise the top sending speed by 13 to 54 %, but a listener on a normal PC rarely notices.** A song played in time needs far fewer messages per second than the top speed. On the Balanced plan (the PC's normal power setting), with KDMAPI or Direct WinMM (two of the ways the player sends to a synth, explained below), they change nothing that can be seen or heard in ordinary and dense songs; only in the densest passage measured did the worst lag fall, from 450 ms to 20 ms on KDMAPI (0.45 s to 0.02 s) and from 707 ms to 127 ms on Direct WinMM (0.71 s to 0.13 s). On a deliberately slowed PC (the Throttle power plan) they shorten the lag everywhere: in user file 1 from 34 to 7 ms on KDMAPI and from 77 to 8 ms on Direct WinMM. The two densest passages still stay 4 to 7 seconds behind there (4.1 to 6.8 s, against 7.9 to 12.8 s without the shortcuts). Everywhere, they lower the player's processor use.
- **The synths the player uses got their own speed-ups.** The built-in Sonivox and FM synths now take a group of messages in one step, which cut the worst lag in the densest test passage from 1,192 to 142 ms (Sonivox) and from 2,755 to 311 ms (FM). A burst after a pause no longer overfills the connection into the separate MIDIBottleneck Synth app: no messages were lost in 18 runs after that change, although a later comparison run the same day lost some in 2 of 18 runs.
- **Of the review's seven ideas, the main one was built and gave the gain it promised.** Two more were covered by it or partly done another way, two were dropped, and one was not wanted. Only one idea not yet built, keeping the statistics text ready instead of formatting it again on every update, still promises a gain.

## What this page covers, and the words it uses

The page covers the player itself: opening songs, the engine (the part that plays a song), the sending path, drawing the window, and timing. Since 7 December it also lists the speed-ups of the synths, in their own section, "Synth speed-ups". Speed work inside the FM engine itself (third-party code that the player includes, kept in the folder v2/third_party/fm-engine) is not listed here, and updates of that engine taken over from its own project are not repeated here.

- **Dates** are month-day, 2026, and give the day the change was merged or committed (12-07 is 7 December).
- **Measured** figures were read from a run; an **estimate** was worked out on paper and has not been measured. Each figure is copied from the source named with it, not recomputed.
- **The songs** are private test songs, named as in [Measurements at a glance](MEASUREMENTS_SUMMARY.md#what-was-measured-and-the-words-this-page-uses): user file 1 (40 MB, 10.4 million events), user file 2 (809 MB, 227 million events) and user file 3 (1,849 MB, 485 million events). **Test song A** and **test song B** are two further dense test songs. **The three benchmark songs** are three large songs used for the December engine benchmarks.
- **Events** are MIDI messages (notes, controllers and so on). **M/s** means million messages per second. **s** is a second, **ms** a thousandth of a second, a **microsecond** a millionth, and **ns** (nanosecond) a billionth.
- **Lag** is how late the player sends a message compared with the song's own time; the **worst lag** (or maximum lag) is the worst case in the passage played.
- **Quiet PC** is the development PC with nothing else running; **busy PC** means other programs were running, which makes figures slower and less steady. Only figures measured in the same state compare well.
- **Power plans:** Balanced is the PC's normal setting. Throttle slows the processor to about a quarter of its speed on purpose, to show what happens on a slow PC.
- **The measuring tool** is the project's test program that runs the player's engine without its window. It can send a song as fast as possible with no timing, to find the top speed. **The real player** is the player with its window, playing a song in time.
- **The no-op driver** is a stand-in driver inside the measuring tool that accepts every message and does nothing with it. It opens no device, so it shows only the player's own cost per message.
- **Outputs:** None means no device at all. KDMAPI is OmniMIDI's fast connection for players ("kdmapi-fast" is the measuring tool's name for its fastest KDMAPI setting). Direct WinMM skips Windows' MIDI library and talks to the driver directly. Standard WinMM is Windows' own MIDI library. The "third-party WinMM replacement" is a separately installed program that stands in for that library on the test PC; it is not part of the player.
- **Synths:** Sonivox and FM are the player's built-in synths. The **MIDIBottleneck Synth app** is a separate synth program; **the bridge** is the connection through which a player hands it messages. BASSMIDI is one of its sound engines.
- **Builds:** 64-bit (x64) and 32-bit (x86) are the ordinary Windows builds. The **XP build without SSE2** is the 32-bit build for Windows XP made to run on processors that lack the SSE2 instructions.
- **Effort** in the review is in relative units of development work: one focused engine change with its tests is 0.3 to 0.6.

## How the player spends its time

**Opening a song** takes two steps. The player first reads each track of the MIDI file (parsing). Then it puts the events of all tracks together into one list in time order (the merge). The finished list stays in memory while the song is loaded; closing the song releases it.

**Playing a song** is the engine's job. It finds the events that are due and sends them through the chosen output, usually several at once in a quick run (a burst). Each send has two parts: the output's own call into the driver (the bare call), and the player's code around it (the wrapper), which checks the output's state and reports whether the send worked. Until 24 October that report was a small status record holding two pieces of text, and it was built for every send, even when nothing went wrong.

**When the player falls behind** (a passage holds more events than the player and its output can send in time), it either sends every event late (Wait) or skips some to stay on time (Drop). On PCs with few processors the option "Let other programs run while playback is behind" lets other programs work while playback catches up.

**Drawing the window** costs time on the same PC: most of each update goes to the statistics block.

**The synths** take messages into a waiting list (the event buffer) and turn them into sound in short blocks of audio. A synth keeps up while it mixes each block in less time than the block lasts. When every voice is busy, the synth has to choose a voice to cut.

## Why a gain in one figure may not show when you play a song

- **Top speed is not what a song needs.** The measuring tool sends as fast as it can, with no timing. A song played in time asks for far fewer messages per second, so a higher top speed usually lowers only the player's processor use. The difference shows where a song asks for more than the player could send before: in the densest passages, and on a slow or throttled PC.
- **Two builds can differ in more than one change.** Some rows compare an older build with a newer one; they then measure everything that changed between the two, not only the change named. Each row says which kind of comparison it is.
- **A busy PC gives slower and less steady figures** than a quiet one, and a single play can be thrown off by one stall, while a median of several plays is steadier. Each row says how its figure was taken.

More on these points is in "Why the same measurement can give different numbers" in [Measurements at a glance](MEASUREMENTS_SUMMARY.md#why-the-same-measurement-can-give-different-numbers).

## Before the review: the October gains

The review of 18 October started from a player that was already much faster than v1. These gains came before it; their full figures are in section 6 of [Measurements at a glance](MEASUREMENTS_SUMMARY.md#6-history-of-optimizations).

| What changed | When | Before and after | Gain |
|---|---|---|---|
| v2's loader (a new program, not a change to v1) | October | User file 3 load: v1 598.7 s, v2 15.46 s (quiet PC) | 38.7 times faster |
| The player keeps the processor ready just before each event instead of sleeping until the next timer tick | 10-16 | Typical lateness with no device: 4.9 ms to 0.26 ms; pauses over 1 ms in 3 s of playback: 191 to 8 (busy PC) | about 19 times less lateness |
| Events already due are sent straight away; fewer locks; the clock is read once per group of up to 16 events | October | Player's own limit with no device: 17.3 M/s to 74.7 M/s (64-bit, quiet PC) | 4.3 times faster (64-bit), 5.4 times (32-bit) |
| Cheaper send to the driver on Windows XP | October | Messages per second on a real Pentium 4: 2.3 M/s to 6.4 M/s | 2.8 times faster |

## The review of 18 October: seven ideas and what became of them

The review measured where the time of one send goes, on this PC with the no-op driver, and listed seven ideas to make sending or loading cheaper. Its measurements are under "Deeper detail" at the end of this page. The table gives each idea, what the review expected and advised, and what happened since.

| # | Idea | Expected gain (review) | Effort and risk (review) | Review's advice | What happened |
|---|---|---|---|---|---|
| 1 | A successful send builds no status record; the record is built only when a send fails. Same messages, same error text, same order. | Measured on this PC: about 6 ns (64-bit) to about 10 ns (XP build) of the 15 to 17 ns that the wrapper costs in a burst. Estimate for a Pentium 4: 20 to 30 ns of 56 ns, about 35 to 50 % of the wrapper and about 25 % of a whole direct send. | Effort 0.4 to 0.6 (the new entry, four outputs, the engine's call, the existing tests, a new measurement). Low risk: only the success path changes. The engine comparison must stay identical. | Do it: the only idea with a clear gain on the XP target. | **Done** 10-24, and extended to the other outputs 11-19. The gain is in the history below (10-24 and 11-19). |
| 2 | Make the status record itself cheap when nothing failed (its two texts behind one pointer, created only when needed). Every caller stays unchanged. | Most of idea 1's gain (estimate). | Effort 0.3 to 0.5, but it touches every place that reads the record's texts (wide and mechanical). Medium risk. | Later; idea 1 is narrower. | **Open, not wanted for now.** Idea 1 took the gain. Not built. |
| 3 | Fold the check "are long messages waiting?" into a flag the sender already reads. | Under 1 ns (estimate). | Effort 0.1, low risk. | No. | **Dropped.** |
| 4 | Remove checks from the engine's per-event work in a burst. | None found: all are plain reads and writes. | - | No. | **Dropped:** nothing to remove. |
| 5 | Drawing: the statistics block is 55 % of the about 1.7 ms of each window update. Unchanged cells are already skipped; the idea is to keep each cell's formatted text and compare before redrawing, which saves the formatting, not only the painting. | Part of the about 0.9 ms the statistics take, when the values do not change (estimate); nothing when the values change every update. | Effort 0.3 to 0.5, low risk (display only). | Later, and only if a slow-PC measurement shows drawing is a limit; the step-down of the refresh rate already protects playback. | **Open,** not built. The adaptive refresh rule of 11-17 cuts drawing cost in a different way. |
| 6 | Linux (ALSA) send path: each send fills one event and buffers it, with one hand-over per burst. The cost is in the ALSA library and the Linux kernel, not in the player; the status record of idea 1 is the player's only own overhead. | About 5 ns (estimate), small next to the library. | Covered by idea 1; low risk. | Covered by idea 1; nothing separate. | **Done by idea 1:** the lean send form on ALSA (11-19). |
| 7 | The loader's per-event parsing and the queue and model step functions. | Unknown: not examined, because no cheap measurement was taken. | - | No finding; the review was not exhaustive here. | **Partly done, differently.** The loader was sped up by parallel parsing and merging (11-17, 11-18, 11-20), not by changing the per-event code. Per-event parsing and the queue and model step costs are still unexamined. |

## Speed history of the player

The evidence for the gains above: one row per change, in date order. "Before and after" figures compare the change alone unless the row says the builds differ in more. The synths follow in "Synth speed-ups".

| Date | What changed | What it gained | Source |
|---|---|---|---|
| 10-24 | Review idea 1: a successful send builds no status record. | Measured, no-op driver on this PC, median of 5 interleaved runs, one send at a time and in a burst of 256: 64-bit 11.7 to 9.4 ns and 7.8 to 5.7 ns (27 % less in a burst); XP build without SSE2 14.2 to 11.3 ns and 9.2 to 6.1 ns (34 % less in a burst). On a real Pentium 4, with the same no-op driver: a send in a burst 60.9 ns to 39.5 ns, one send alone 95.4 ns to 77.4 ns, which is inside the review's estimate of 20 to 30 ns saved. The engine comparison (3,956 engine runs) gave unchanged checksums. | internal measurement notes; [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Cost of one send with a no-op test driver" |
| 10-28, 10-30 | Playback runs at Above Normal priority on PCs with more than one core. On one-core PCs the few-processor option (Normal priority, playback gives way while it is behind) is on by default. A timing policy rather than a speed gain. | No figure recorded. | project decisions of 10-28 and 10-30; the remembered setting dates from 10-25 |
| 11-17 | Loading: tracks are parsed in parallel (up to 8 threads) with identical results, and events are handed from the tracks to the song in large blocks. The blocks also removed a very slow release of a loaded song. | Measured, busy PC: user file 3 load 41.1, 48.8 and 41.9 s to 24.8, 25.1 and 22.8 s (parsing 22 to 28 s to 5.5 to 6.9 s); user file 1 0.74 to 0.75 s to 0.44 to 0.52 s. Releasing user file 3 took 27.9 s (one thread) and 90 s or more (parallel) before the block change. | internal measurement notes; [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 1 |
| 11-17 | Drawing: an adaptive refresh rule. With 3 or more processors, only drawing that keeps the window's thread over half busy for 2 s steps the update rate down, and it goes one step back up after 10 s. PCs with 1 or 2 processors keep the older rule. Lowers the drawing cost under load. | No figure recorded. | source change of 11-17 |
| 11-18 | Loading: the merge (putting all tracks into time order) is spread over several cores, at first only for songs of 32 million events or more. | Measured, busy PC (other builds running): user file 3 merge 8.8 to 9.1 s to 3.1 to 3.2 s, peak memory 86 MB more (0.8 %). A large dense test file (1.65 billion events, 4,393 tracks): whole load 36.0 to 36.5 s to 14.1 to 15.4 s, merge 27.6 to 28.9 s to 5.6 to 6.8 s, processor time 68 to 71 s up to 77 to 87 s, peak private memory 38,131 MB to 38,447 MB (0.8 % more). User file 1 (below the threshold) unchanged. | [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), parallel merge section; [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 6 |
| 11-19 | Loading: the merge plan fixed for songs with thousands of tracks. | Measured, busy PC: merge of a 20,000-track test song 16.9 to 22.4 s to 7.8 to 8.9 s. | [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 6 |
| 11-19 | Sending, second round of idea 1: the cheap send form was missing from the None, standard WinMM and ALSA outputs, both built-in synth outputs, and MIDI In's shared view. It was added, with the same results. | Measured: output None, 18.8 to 13.8 ns per event (median), same output checksum. | internal measurement notes |
| 11-20 | Loading: the parallel merge runs for every song with 2 or more tracks (the threshold of 32 million events was dropped). Parallel inspection of repairs to damaged files was added the same day. | Measured, merge time of generated songs, 64-bit: 1.2 times faster at 1 million events, 2.7 to 4.0 times at 4 million, 4.1 to 4.8 times at 16 million; slower below about 0.25 million events, by at most about 0.03 s. Estimates: the whole load of user file 3 about 17 s on the busy PC after this change; inspecting a large dense test file about 50 s, expected to fall to roughly 8 to 12 s (not measured in the notes read). | internal measurement notes; project decision of 11-20 (parallel merge threshold); [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 1 |
| 12-04 | Timing: "Let other programs run" becomes the 16 ms form: Above Normal priority, and a 1 ms pause for every 16 ms that playback is behind. The built-in synths and KDMAPI keep the older form. | Measured on the 386 and 486 test machines with a MIDI Out card: the old form lost 54 to 58 % of the message rate (16 to 20 s of lag); the 16 ms form lost about 1 % on the 386 and none on the 486. Not yet measured on the desktop build or a Pentium 4. | internal measurement notes; project decision of 12-04 |
| 12-04 | Measuring options (not a speed-up): the desktop player's report adds the built-in Sonivox synth's dropout, late and slow figures and the engine's behind figures; a check that compares what reaches a MIDI Out device; the thread report also starts at the first Play. They exist so later speed work can be measured. | Not applicable. | source change of 12-04 |
| 12-05 | Stored events shrink from 16 bytes to 14 and then 10 (their times are computed from the song's ticks and tempo map). A memory change with a speed cost, so it is listed here. | Measured, quiet PC 12-07, 64-bit, the three benchmark songs, medians of 3: peak private memory 1,946 to 1,222 MB, 5,431 to 3,407 MB and 25,707 to 16,124 MB (62.7 to 62.8 % of the 16-byte build). Speed, measured 12-07 on Balanced, 7 rounds, medians per song: the 16-byte form is faster by 6.8 to 7.7 % into a counting output, 2.5 to 5.2 % toward OmniMIDI (kdmapi-fast), 2.1 to 9.7 % on the ordinary KDMAPI output and -0.2 to 6.4 % on Direct WinMM. A project decision of 12-06 says the record size would become a setting if it made KDMAPI toward OmniMIDI more than 10 % slower; the figures stay under that limit. | internal measurement notes; [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Engine benchmark of the build of 12-07" |
| 12-06 | Loading uses the processor's wide AVX2 instructions for runs of notes on 64-bit PCs that have them, chosen when the player starts. | Measured, quiet PC 12-07, medians of 4: the path without AVX2 took 1.4 to 28.5 % longer in all 18 groups; whole load on automatic threads 1,367 against 1,565 ms, 5,173 against 6,199 ms and 812 against 859 ms. Whole load, 12-06 build to 12-07 build, 64-bit, medians of 3: 1,554 to 1,339 ms, 5,911 to 5,143 ms and 15,622 to 14,142 ms (9 to 14 % shorter); 32-bit, which has no such path, 3,312 to 3,274 ms and 1,382 to 1,351 ms. | internal measurement notes |
| 12-06 | The engine reads the 10-byte events more cheaply: intended times are read once per group instead of once per send, the search for due events moves in doubling steps, reads of stored events are forced inline (no function call), and the time and group-size arithmetic is cheaper. | Measured, quiet PC 12-07, engine with no device, medians of 3, 12-06 build to 12-07 build (covers everything merged between the two): 64-bit 59.2 to 70.1, 63.0 to 75.2 and 63.4 to 75.7 M/s (1.18 to 1.19 times; 98.7 to 99.0 % of the 16-byte build's 70.9, 76.2 and 76.5); 32-bit 25.3 to 45.2 and 26.1 to 49.0 M/s (1.79 and 1.88 times). Output checksums equal. | internal measurement notes |
| 12-06, 12-07 | Send shortcut for KDMAPI toward OmniMIDI: the engine's burst calls OmniMIDI's send directly (12-06) and then from inside its own send loop, the "inline send" (12-07). | Measuring tool: +22 to +29 % on Balanced, +13 to +15 % on Throttle. Real player: see "The send shortcuts in detail" below. | internal measurement notes |
| 12-07 | Send shortcut for Direct WinMM: the engine's burst calls the Windows MIDI driver's message function directly from its send loop. Busy and error answers are still handled by the output as before. | Measuring tool: +46 to +54 % on Balanced. Real player: see "The send shortcuts in detail" below. | internal measurement notes |
| 12-10 | Standard WinMM gets the same shortcut as Direct WinMM. "Output-paced timeline": with an output that takes messages quickly, a group of messages sent together is paced once, when the group closes, instead of once per message, and the inline send stays on. | Measured, standard WinMM through a third-party WinMM replacement, quiet PC, Balanced, real player, densest test passage, an older build against a newer one (they differ in more than this change): worst lag 1,123 to 175 ms. "Output-paced timeline": not measured; no figure is claimed. | internal measurement notes (12-10) |
| 12-12 | The send loop's check "is playback behind?" reads a 32-bit flag instead of a 64-bit value. On the Windows 95/98 test build for 486-class processors every 64-bit read is a call into a library. | No measurable gain. On the 386, 486 and Pentium test machines the figures before and after stay within the spread of the repeats (24 runs of 11,016 messages). 64-bit build, engine processor cycles per event unchanged: median 103.7 against 103.8 (busy PC). | internal measurement notes (12-12) |

Looked at and not done:
- Drawing on its own lower-priority thread (research only, 12-04): possible on one-processor PCs, but on Windows 95/98 all text and bars would first have to be drawn by the player's own code into memory, which is large work. Not started.
- The engine's "evenly later" catch-up in Wait mode (12-03): a test switch for smoothness, not a speed gain.

### The send shortcuts in detail (6, 7 and 10 December)

**What they are.** Normally the engine hands each message to the output, and the output calls the driver. With a shortcut, the engine's send loop calls the output's send function directly (KDMAPI from 12-06, Direct WinMM from 12-07, standard WinMM from 12-10). The step of 12-07 that makes this call from inside the send loop itself is called the inline send.

**When they are in use.** They are off while the Channels window is open and while "Let other programs run while playback is behind" is on. Until the change of 12-10 the inline send was also off while "Output-paced timeline" was ticked, so a user with that setting saw no gain; since 12-10 it stays on with outputs that take messages quickly. Standard WinMM had no shortcut until 12-10: measured 12-08 on Throttle through a third-party WinMM replacement, its top speed was unchanged by the Direct WinMM change (ratio 1.00 to 1.01).

**Top speed in the measuring tool** (quiet PC, 64-bit, the three benchmark songs, one figure per song in the same order before and after; sending as fast as possible, no timing):

| Shortcut | Plan | Rounds | Before | After | Gain |
|---|---|---|---|---|---|
| KDMAPI inline send alone (12-07), toward OmniMIDI (kdmapi-fast) | Balanced | medians of 5 | 30.7 / 26.7 / 28.0 M/s | 37.3 / 33.5 / 36.3 M/s | +22 to +29 % |
| KDMAPI inline send alone (12-07) | Throttle | medians of 5 | 2.87 / 2.73 / 2.70 M/s | 3.24 / 3.13 / 3.05 M/s | +13 to +15 % |
| Direct WinMM shortcut (12-07), toward OmniMIDI | Balanced | medians of 7 | 20.3 / 18.9 / 19.3 M/s | 30.7 / 27.5 / 29.7 M/s | +46 to +54 % |

Read with care: in the same rounds as the Direct WinMM change, KDMAPI toward OmniMIDI (kdmapi-fast) stayed the same (38.1 to 39.4, 35.5 to 34.8 and 34.8 to 36.7 M/s), and a counting output used as a control read about 2 % lower after (46.5 to 45.5 M/s, medians of 25 rounds on one song), inside the spread of those 25 rounds. Output checksums were equal.

**In the real player on the Balanced plan** (12-09, quiet PC, the same build with the shortcuts switched off and on, 5 alternating rounds, medians; every message of the song took the shortcut, counted; 0 events dropped and 100 % speed in every play):

| Passage | Output | Worst lag, off | Worst lag, on | Player's processor use, off to on (1.00 = one processor) |
|---|---|---|---|---|
| User file 1, 2:03 to 2:06 | KDMAPI | 2.2 ms | 1.9 ms | 0.07 to 0.07 |
| User file 1, 2:03 to 2:06 | Direct WinMM | 2.7 ms | 1.9 ms | 0.10 to 0.06 |
| User file 2, 3:15 to 3:30 | KDMAPI | 2.7 ms | 2.0 ms | 0.36 to 0.27 |
| User file 2, 3:15 to 3:30 | Direct WinMM | 4.7 ms | 2.2 ms | 0.56 to 0.28 |
| User file 3, 1:00 to 1:15 | KDMAPI | 450 ms | 20 ms | 0.42 to 0.30 |
| User file 3, 1:00 to 1:15 | Direct WinMM | 707 ms | 127 ms | 0.49 to 0.36 |

- In short: in user files 1 and 2 nothing changes that can be seen or heard (worst lag about 2 to 3 ms either way on KDMAPI, 2 to 5 ms on Direct WinMM); only the processor use falls. The single densest passage, user file 3 at 1:00 to 1:15, is the one place the lag changes.
- On KDMAPI in that passage, the step of 12-06 alone (without the inline send) gave 198 ms: 450 ms with both steps off, 198 ms with the 12-06 step only, 20 ms with both.

**In the real player on the Throttle plan** (12-09, quiet PC, the same build, 5 rounds, median of the worst lag; 0 events dropped in every play). The middle column has only the inline send off.

| Passage | Output | All shortcuts off | Inline send off | All on |
|---|---|---|---|---|
| User file 1, 2:03 to 2:06 | KDMAPI | 34 ms | 9 ms | 7 ms |
| User file 1, 2:03 to 2:06 | Direct WinMM | 77 ms | 37 ms | 8 ms |
| User file 2, 3:15 to 3:30 | KDMAPI | 10.1 s | 7.3 s | 4.3 s |
| User file 2, 3:15 to 3:30 | Direct WinMM | 12.8 s | 9.9 s | 6.8 s |
| User file 3, 1:00 to 1:15 | KDMAPI | 7.9 s | 6.1 s | 4.1 s |
| User file 3, 1:00 to 1:15 | Direct WinMM | 9.9 s | 7.8 s | 5.7 s |

- In short: on a slowed PC the shortcuts shorten the lag in every passage and on both outputs, but the two densest passages stay seconds behind.
- The five rounds of one setting do not overlap with those of the next, except user file 1 on KDMAPI, between "inline send off" (8.2 to 18.0 ms) and "all on" (6.3 to 8.9 ms).
- An earlier Throttle comparison (12-08) of the 12-01 build against the new one, which differ in more than the shortcuts, also left the dense passages of user files 2 and 3 seconds behind either way: on KDMAPI 4.2 to 4.3 s against 6.5 to 7.6 s, on Direct WinMM 5.9 to 6.5 s against 8.5 to 10.8 s.

## Synth speed-ups

Speed-ups of the synths the player ships with or connects to: the built-in Sonivox synth, the built-in FM synth, and the connection into the MIDIBottleneck Synth app. Rows are in date order, in the same form as the player's table. Until 12-07 synth items were kept out of this page; since then they are listed here. Speed work inside the FM engine itself is not listed (see "What this page covers").

| Date | What changed | What it gained | Source |
|---|---|---|---|
| 11-04 | The bridge from KDMAPI into the MIDIBottleneck Synth app costs less per message. | Measured, development PC, 64-bit, ns per message, before to after: the bridge call 33.8 to 25 to 27 (about 25 % less); the sending side's own part 7.9 to 3.3. Messages through the bridge library 19.8 to 29.7 M/s; into the synth's waiting list with nothing behind it 27.9 to 31.6 M/s. | [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Synth app: KDMAPI bridge throughput on the development PC (11-04)" |
| 11-07 | The event buffer in front of the built-in synths takes messages faster. | Measured, messages per second a program can hand to the Sonivox buffer, median of 3 runs: about 2 to 3.5 times as many where the buffer is full or emptied once per audio block (Wait with a 4,096-message buffer: control messages 0.7 to 3.9 million, notes 0.4 to 2.0 million; default settings, note starts 4.7 to 22.7 million). Two cases were slower in the first run (-21 % and -8 %). BASSMIDI: no clear gain or loss (BASS itself is the limit there). Measured as events per second in a dense test: 6.1 M/s to 7.2 M/s (18 % faster). | measured on the build of 11-07 against the build before the change; [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Event buffer send speed, before and after the prompt 017 speed change (11-07)"; [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 6 |
| 11-22 | The bridge: a program's sending thread no longer takes the bridge's lock for each message. A second thread that sends often switches this off. | Measured: 26.5 to 23.9 ns per message (median of 5 runs), about 10 % less. The PC was not idle (4 to 39 % processor load around the runs). | [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Last bridge-lag saving: no lock for the sending thread (11-22)" |
| 11-25 | Built-in Sonivox synth: while every voice is busy and the synth is behind, the voice to cut is taken from a list of note starts by a cheaper rule (the rule chosen is called "flags 2"). Songs that never fill all voices sound identical. | Measured on a Sony phone, 11-23, the burst of user file 1 (1:58 to 2:10), median of 3 runs, time to render as a percentage of real time: average 783 to 114 %, worst second 6,026 to 670 %. | [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 12 (burst options); [DEVICE_MEASUREMENTS.md](DEVICE_MEASUREMENTS.md), "Burst options" |
| 12-06 | Built-in Sonivox synth: the search for a voice to cut checks 8 voices at once (AVX2, chosen when the player starts) or 4 (SSE2). The same voice is chosen and the audio is identical to the bit. | Measured, quiet PC, Throttle, 12-07, rendering to a file, the synth thread's processor use as a percentage of one core, before to after: test song A 231 to 157 %, test song B 378 to 279 % (26 to 32 % less). The player on Sonivox with test song A: 292 to 227 % of a core; the same run's player figures for test song B were judged suspect and are left out. At the merge, densest 10 s, 64-bit: test song A 64.6 to 42.0 %, test song B 109 to 77 %; audio checksums equal. | internal measurement notes (not in DEVICE_MEASUREMENTS.md) |
| 12-07 | Built-in FM synth: the sine step reads one table instead of two on PCs (the same value bit for bit). Phones keep the small table, because an LG G6 phone measured 11 to 14 % slower with the big one. | Measured, quiet PC, Throttle, 12-07, 200 blocks: at 4,096 voices 6,718 to 5,148 ms, at 64 voices 117 to 84 ms (23 to 28 % faster). Output checksum unchanged. | source change of 12-07 (not in DEVICE_MEASUREMENTS.md) |
| 12-10 | Built-in Sonivox synth on Windows: the player hands a run of short messages over in one call instead of one call per message. Other outputs unchanged. | Measured, real player, quiet PC, Balanced, densest test passage, an older build against a newer one (they differ in more than this change): worst lag 1,192 to 142 ms. On a test file that overflows the buffer, "Drop oldest events" skips more messages and plays none late. | internal measurement notes (12-10) |
| 12-11 | Built-in FM synth on Windows: the player's group of messages is taken in one step (one reading of the due time and one lock for the group instead of one per message). "Wait so nothing is missed" and live MIDI input keep their old paths. Once 64 MB of messages wait and the oldest are already too late, a Drop choice skips late messages as they arrive. | See the table below. | merge notes and internal measurement notes of 12-11; [Measurements at a glance](MEASUREMENTS_SUMMARY.md), section 6 |
| 12-11 | The same group hand-over for ALSA MIDI ports on Linux (runs of up to 64 events), the None output, a song played while MIDI In is on, and the Android outputs (Android MIDI outputs and both built-in synths). The built-in synths of the Linux player still take one message per call. | Not measured. | merge notes of 12-11 |
| 12-13 | The bridge into the MIDIBottleneck Synth app: the synth app's 1 ms rest while idle now waits on the bridge's wake signal (when every connected bridge sets it), so a burst after a pause no longer fills the waiting list. | Measured, quiet PC (the check that the PC was quiet read 2.5 %), 11:09 AM: messages lost in the sending programs 0 in all 18 synth runs; the run of 10:46 AM, before the change, lost 137 to 20,648 in 4 of its runs. Most messages waiting at once 16,678 to 49,387; top speed within run-to-run noise. | merge notes and internal measurement notes of 12-13 |
| 12-13 | The bridge: its one-message path publishes messages lazily, across time stamps at most 4 microseconds apart. Sending a group of messages is unchanged. | Measured, quiet PC (quiet check 1.9 %), into a sink that discards everything, one message per call: 9.6 to 11.8 M/s (10:14 AM) to 11.3 to 14.9 M/s (10:46 AM); groups unchanged. Into Sonivox and BASSMIDI the one-message figures stayed mixed, within noise. | merge notes and internal measurement notes of 12-13 |
| 12-13 | The bridge: the order of dropping follows each "When full" choice; the one-message path no longer reads the tick counter for each message and finds its thread number without a call into Windows; Wait sleeps on the app's "room free" signal. A further change the same day keeps a struck-again key from sticking under "Drop oldest notes" and checks the waiting lists every 256 messages; no speed figure was taken for it. | Measured, quiet PC, 12:30 PM: sending groups at or near OmniMIDI's KDMAPI. Quiet PC, 1:28 PM, one message per call: Sonivox 20.9, 22.3 and 16.7 M/s, BASSMIDI 21.5, 17.6 and 16.9 M/s (three figures each, as recorded). Wait unchanged, because the synth's rendering is the limit there. | merge notes and internal measurement notes of 12-13 |
| 12-13 | A measuring script that compares the MIDIBottleneck Synth app with OmniMIDI (not a speed-up; no change to the player). Latest quiet run: 2:13 PM, with the build that has the further change of the row above. | See the table below. | internal measurement notes (12-13) |

**The FM group step of 12-11 in figures** (real player, quiet PC; the Throttle rows compare a build from before the group step with a 12-11 build, which differ in more than this change):

| Plan and build | Measure | Before | After |
|---|---|---|---|
| Balanced, test build of the change, densest passage | worst lag | 2,755 ms | 311 ms |
| Throttle, 64-bit, first of the two densest test songs | playback speed, times real time | 0.20 | 1.0 |
| | worst lag | 17.2 s | 10.5 s |
| | highest sending rate | 2.37 M/s | 6.76 M/s |
| Throttle, 64-bit, second song | playback speed, times real time | 0.18 | 0.98 |
| | worst lag | 17.3 s | 8.9 s |
| | highest sending rate | 2.43 M/s | 6.90 M/s |
| Throttle, 32-bit, one song | playback speed, times real time | 0.16 | 0.29 |
| | worst lag | 17.7 s | 15.0 s |
| Measuring tool, 64-bit, Throttle | cost per message | 492 ns, one message at a time | 92 ns, with the group step |
| A 10 s test flood | messages waiting after 3 s | 430 to 786 MB | held at 63 MB |

- In short: on Balanced the worst lag fell several times over. On Throttle the FM synth now plays at real speed with the 64-bit build, but stays about 9 to 10 seconds behind.

**The MIDIBottleneck Synth app against OmniMIDI, 13 December** (quiet PC, 10 s windows, M/s, three figures per cell as recorded; the 2:13 PM run unless named):

| How messages are sent | Into Sonivox | Into BASSMIDI | Into a sink that discards everything | OmniMIDI's KDMAPI (12:30 PM run, fast mode) |
|---|---|---|---|---|
| One message per call | 24.5 / 17.9 / 21.8 | 17.9 / 20.9 / 19.3 | 20.2 / 20.0 / 20.0 | not measured |
| Groups of messages | 25.5 / 25.6 / 26.1 | 30.1 / 26.7 / 27.5 | not measured | 19.2 / 31.1 / 26.1 |

- Messages lost in the sending programs: 23,194 and 3,807, in 2 of 18 runs.
- Cost while idle with a silent program connected: 0.26 % of one core over 60 s (0.36 % with nothing connected, 12:52 PM).

## What is still open

- **From the review:** idea 5 (keep each statistics cell's formatted text) is the only idea not built that still promises a gain, and only on PCs where drawing turns out to be a limit. Idea 2 is not wanted for now. The loader's per-event parsing and the queue and model step costs (idea 7) have never been examined.
- **Not yet measured:** the 16 ms form of "Let other programs run" on the desktop build and on a Pentium 4; the gain of "Output-paced timeline" (12-10); the group hand-over of 12-11 on Linux and Android.
- **Not started:** drawing on its own lower-priority thread (see "Looked at and not done").
- **Ideas ranked on 17 November** (larger send groups, less memory per event while loading, and others) are listed with their expected gains in section 7 of [Measurements at a glance](MEASUREMENTS_SUMMARY.md#7-optimizations-not-yet-built).

## Measuring it yourself

- The cost of one send can be measured with the no-op driver, which opens no device: the measuring tool's direct-check program with its fake-driver option, in the 64-bit build and in the XP build without SSE2. On a real Pentium 4 the XP build is the figure that matters, because it loads no driver. The program names are in "Sources and method".
- The AVX2 loading path can be switched off for a comparison by setting the environment variable `MIDIBN_SCALAR=1` before starting the player or the measuring tool.

## Deeper detail: the review's measurements of 18 October

These are the review's own figures, kept as it wrote them. Measured on this PC, without a device, with the no-op driver inside the measuring tool.

**Cost of one send**

| Build | Bare call | One send | Wrapper | Send in a burst of 256 | Wrapper in a burst |
|---|---|---|---|---|---|
| 64-bit (x64) | 5.0 ns | 28.5 ns | 23.4 ns | 19.6 ns | 14.6 ns |
| XP build without SSE2 | 6.3 ns | 35.9 ns | 29.6 ns | 23.1 ns | 16.8 ns |

**What the status record costs.** A throwaway prototype (not kept) ran the same body as the real send (a virtual call, the batch flag, the gate read, the empty-list test, the indirect driver call and the "not ready" test) in a burst loop, once returning the full status record and once returning a plain number:

| Build | Returns the status record | Returns a plain number | Difference |
|---|---|---|---|
| 64-bit | 12.6 to 12.9 ns | 6.5 to 6.6 ns | about 6.3 ns |
| XP build without SSE2 | 16.5 to 17.1 ns | 6.1 to 7.1 ns | about 10 ns |

So the status record was roughly 40 to 60 % of the wrapper in a burst on a modern processor.

**Where the rest of the time of one send went** (Direct WinMM, in a burst, the engine's path). No locked processor instruction is left per send in a burst. What was left, largest first:

1. **The status record returned with every send.** It holds two pieces of text (a message and an inner message). Every send set both up (length, capacity and end marker for each), the caller tested whether the send worked, and both were cleaned up again. About 20 to 30 instructions, with several partial-width writes, which stall the processor on a Pentium 4. The largest item, and the only one that could be removed without changing behaviour (measured above). This became idea 1.
2. **Two indirect calls:** the call through the output's general interface and the call into the driver. Both are well predicted in a burst, and both are needed.
3. **Small tests per send:** the batch mode, the gate (a plain read on x86 processors), whether long messages are waiting, whether the driver said "not ready", and the track-data time. About 10 predictable instructions.
4. **The measuring tool's own loop** (packing the message, a remainder step) is also in the bare-call figure, so it does not inflate the wrapper figure.
5. **The engine's own work per event:** a few reads of its settings (output-paced timeline, behind check, rate gate, paused sending, settings generation) and one relaxed write. All are plain reads and writes on x86; there is no clock read and no counter per send. Nothing to remove.
6. **Sending one message at a time:** the extra about 38 ns on the Pentium 4 (117.7 against 79.7 ns) is the single exchange instruction that marks the start of a send. It cannot go without giving up the guarantee that the output is not closed while a send is still running. The engine already sends every burst as a batch.

**The Pentium 4 estimate.** The wrapper in a burst was 56 ns on the Pentium 4 (about 215 processor cycles at 3.8 GHz). Items 2 and 3 are about 30 to 40 instructions (about 60 to 80 cycles). Item 1 was the likely rest, about 20 to 30 ns (an estimate, not measured on the Pentium 4). The review called a real Pentium 4 check with the no-op driver cheap once the change existed; it was made later (row 10-24 above).

**Notes of the review**
- The no-op driver opens no device: its branch of the measuring tool returns before any call to Windows' MIDI functions.
- Before and after figures for idea 1 come from the 64-bit and the XP builds of the measuring tool with the no-op driver; on the real Pentium 4 the XP build is the figure that matters, because it loads no driver.
- No runs with a real driver were made or needed for the review.

## How to add a row

When a player speed-up is merged or measured, add one row to "Speed history of the player" in date order: the date (month-day of the commit or merge), one plain sentence on what changed, the gain, marked as measured or as an estimate, with the figures copied from the source and the conditions (quiet or busy PC, power plan, measuring tool or real player, the change alone or two builds), and the source (a document in this repository, or "internal measurement notes"). If the item was one of the review's ideas, also update its row in the review table. A synth speed-up (Sonivox, the built-in FM synth, the connection into the MIDIBottleneck Synth app) gets a row of the same form in "Synth speed-ups" instead; speed work inside the FM engine itself is not listed on this page. Update [Measurements at a glance](MEASUREMENTS_SUMMARY.md) in the same change, so the two pages keep the same figures. Never write a number that has no source. Codes and code names go in "Sources and method".

## Sources and method

- **Where the figures come from.** "Internal measurement notes" are working notes that are not part of the public source. "Project decision" means the project's decision record. The test songs are private.
- **History of this page.** The review was written on 2026-10-18 under the name "optimisation scan" (this file's name keeps it). From 12-04 it was kept up to date as the player's speed history (request), with the synth section added on 12-07. The last figures were added on 2026-12-13. On 2026-12-14 the page was rewritten for reading (job): reordered into short answer, terms, how it works, evidence and detail; the review's two tables merged into one; long rows split into tables; code names, decision numbers and run names moved here. No figure was removed (checked by script against the previous version). Figures added in the rewrite, each from the source named in its row: the October gains (MEASUREMENTS_SUMMARY section 6); the real Pentium 4 figures of idea 1 (DEVICE_MEASUREMENTS, "Cost of one send with a no-op test driver", package "prompt 012", row DD-131: burst 60.9 ns, lean burst 39.5 ns, one send 95.4 ns, lean one send 77.4 ns); the 11-18 and 11-19 merge rows (DEVICE_MEASUREMENTS parallel-merge paragraph; MEASUREMENTS_SUMMARY section 6); the 6.1 to 7.2 M/s event-buffer figure, the FM sending rates and the FM 32-bit worst lag (MEASUREMENTS_SUMMARY section 6); the per-passage Balanced figures of 12-09 (MEASUREMENTS_SUMMARY section 6, the same measurement as the old row's summary). The 12-12 "busy PC" follows the text of the merge that brought the change in ("loaded PC").
- **Project decision numbers.** Idea 1 is DD-131. "No locked instruction per send in a burst" is DD-110. The exchange instruction at the start of a send and the closing guarantee are DD-094. The step-down of the refresh rate and the 55 % statistics share are DD-109.
- **Run and job names.** The 12-04 trial on the 386 and 486 is Trial 20. The 12-13 bridge rows: the wake on the bridge's signal is READERSPD; the batched one-message publishing is BRIDGELOSS; the drop order and cheaper one-message path are DROPMODES and DROPMODES3, the further change of that day DROPMODES4; the comparison script is MBTHRU; "quiet check" is the project's quiet-PC check (its reading is given as recorded).
- **Measuring options of 12-04 (desktop player):** `--report` (Sonivox dropout, late and slow figures; engine behind figures), `--midiout-match`, `--thread-report` (also starts at the first Play).
- **Measuring tool programs:** `midibn-direct-check.exe --fake-driver` (64-bit) and `v2-xp-direct-check-ia32.exe --fake-driver` (XP build). Entry points for idea 7, not yet used: `tools/perf_main.cpp --micro/--stages` and `throughput-measure.ps1`. The 12-12 change added `midibn-perf --output=winmm-fake`.
- **Builds measured by the review:** x64, and XP IA32 (toolset v141_xp, `/arch:IA32`).
- **Code names for developers, by review idea:**
  - Idea 1: the status record is `OutputStatus` (two `std::string`: message, inner; short-string set-up and destructor tests per send). The lean entry is `MidiOutput::try_send_short(packed, failure)` (proposed as `virtual bool try_send_short(uint32_t packed, OutputStatus& failure)` on `MidiOutput`, default calling `send_short`), overridden by `WinMmDirectOutput`, `NullOutput`, KDMAPI and ALSA, called by the engine burst. Places: `core/include/midibn/midi_output.h`; `platform/win32/winmm_direct_output.cpp:send_short`; `core/src/engine/engine_worker.cpp:send_burst_event` (about line 1547). Engine comparison: the engine harness digests.
  - Idea 2: `core/include/midibn/midi_output.h:OutputStatus`; callers of `.message` and `.inner`.
  - Idea 3: `longBuffers_.empty()` in `winmm_direct_output.cpp:send_short`.
  - Idea 4: `engine_worker.cpp:send_burst_event`, the burst loop.
  - Idea 5: the win32 statistics painter.
  - Idea 6: `platform/linux/alsa_midi_output.cpp:send_short` (one `snd_seq_event_t` per send; `end_send_batch` drains once per burst).
  - Idea 7: the loader and the queue and model step functions.
  - "Where the rest of the time went": item 1 `OutputStatus` by value; item 2 the virtual call through `MidiOutput` and the indirect `mod_` call (stdcall); item 3 `batchHow_`, the `gate_` acquire load, `longBuffers_.empty()`, `result == kNotReady`, `trackDataTime_`; item 4 packing and `% 12`; item 5 `send_burst_event`: `output_paced_timeline_` load, `yield_if_behind` (one relaxed load), `active_output_rate_gate_` load, `dispatch_suspended_` and settings-generation loads, a relaxed store of `burst_event_` (a seq_cst `load` is a plain mov on x86; there is no seq_cst `store` per event); item 6 the single `xchg` of `enter_send`.
  - The no-op driver: the `--fake-driver` branch in `tools/direct_check_main.cpp` (about line 522) returns before any `midiOut` call.
  - The 12-12 flag: the 32-bit flag replaces a 64-bit atomic read, which is a library call in the Windows 9x i486 build.
