# A web version (plan and cost only, 30 October 2026)

*A record of the plan as it was written. Trial pages have been made since, and in December 2026 a small web player was built in `v2/web/player`: it plays a picked song through the built-in Sonivox synth, with Play, Pause, a position slider and volume, but no Rate model, Analysis or Channels yet. None of them is part of a release.*

Design record for DD-253 and DD-254 (register). Written 2026-10-30 (EDT). No code was written, nothing was installed, nothing was measured: statements about browsers are from the published behaviour of Web MIDI as known today and must be re-checked against current browser versions before any build; every timing statement is an expectation for a first test to confirm. Cost is in work size S/M/L ($1.50 / $3 / $6 at official prices) and weekly points (1 point is about $11 of work). The project's working rules ask for the web version to be planned and costed first; this is that plan. No picture is needed for this document.

## 1. In one paragraph

A web version is a page that opens in Chrome, Edge or Opera (and Firefox with a permission), loads a MIDI file from the user's computer or phone, and plays it to a MIDI device the browser can see, with the same bottleneck models, statistics, Analysis, Channels and Track routing as the other players. It cannot match the native players' timing and cannot reach the Windows drivers; it cannot run on iPhones or in Safari at all (those have no Web MIDI). It would take roughly 2.7 weekly points for a full player (range 2.5 to 4), about 0.3 points for a first test, and about 1 point for a cheaper "Analysis only" page that works in every browser including Safari. Its real advantage is reaching people on macOS, ChromeOS and Linux without a Mac, a developer account, or an install.

## 2. What works in a browser

**Web MIDI** is the browser feature that lets a page send MIDI to the computer's MIDI devices.
- Browsers: Chrome, Edge and Opera on desktop, and Chrome on Android (including USB MIDI devices on a phone through an OTG cable). Firefox supports it from version 108 behind a permission for the site. Safari on Mac and every browser on iPhone and iPad (all use Apple's engine) do not support it. Re-check before building.
- The page must be served over HTTPS (or run from "localhost"). The browser asks the user for permission per site; recent Chrome versions ask even without SysEx.
- **SysEx** (long messages that reprogram devices) needs a second, scarier-worded permission ("control and reprogram your MIDI devices"). Proposal: ask first without SysEx; ask for SysEx only when the file contains SysEx or the user ticks a box. This matches the player's SysEx handling, where SysEx is already optional.
- **Device lists**: the page gets a list of outputs and is told when a device is plugged or unplugged, so the Output drop-down works as in the other players. Names are the operating system's names; on Windows Chrome lists the built-in "Microsoft GS Wavetable Synth" and any virtual port, so a PC with no hardware can still hear music. The browser does not say which driver is behind a name.
- **Output timing**: `send(bytes, timestamp)` lets the page say "send this at this time" on the browser's own clock; the browser queues it and hands it to the system. This is the one tool for good timing: the page sends each message a short moment ahead with its exact time, instead of sending it "now". Timing is therefore as good as the browser's scheduling plus the operating system's, typically a millisecond or so on a quiet machine (expectation, not measured). It is not a driver-level guarantee.
- **Several messages in one call** are accepted by current Chrome; the player can use that to cut call overhead for dense passages. To verify.

## 3. What does not work, and what is different

| Native player has | In the browser |
|---|---|
| KDMAPI, Direct WinMM, WinMM system and wrapper routes, OmniMIDI | Not reachable. A page cannot load a driver. Only what the browser lists under Web MIDI. Statements like "Direct WinMM" do not exist here. |
| Exact lag and effective-speed statistics (the time a message actually leaves for the device) | The browser gives no completion report. The page can only count and time "handed to the browser". The Web statistics must be labelled that way (honest results rule): sent means handed over, and "lag" is the lead the player gave itself. |
| Hard real-time scheduler thread (priority, high-resolution timer, spin at the end) | A worker thread without priority control; no spin-wait guarantee on a busy machine; the browser may delay the page. Mitigated by sending ahead with timestamps (the lead is a visible setting, default about 20 to 50 ms, and it is shown in the statistics because it adds latency). |
| Whole-file memory, any size the machine has | A tab has a memory ceiling (the 32-bit WebAssembly address space is 4 GB at most; practically 1 to 2 GB, less on phones). The large-file warning stays; a file that cannot fit says so in plain words. The file is copied once into the engine's memory, so a file needs about double its size while loading. |
| File dialog, folder browsing, recent files | A file chooser and drag and drop only; no folder tree. Chrome and Edge can remember a file for the next visit (File System Access), which allows a recent list that asks permission again on each visit. Firefox and Safari cannot. |
| Foreground service, screen off | Background playback on phones is not dependable: a hidden tab is throttled (timers run about once a second, later once a minute), and a locked phone may suspend the page. The "Screen Wake Lock" feature can keep the screen on, which is not the same as playing with the screen off. The Android app stays the answer for that. |
| Settings file | Browser storage (remembered output name, options, presets, recent list), per browser, clearable by the user. Same remembered-settings rules as the project's working rules section 2. |
| Sonivox built-in synthesizer on Android, Windows has none | None by default: sound comes from a device the browser lists. An in-browser synthesizer is an optional later piece (section 5, step W5). |

**Hidden tabs.** A browser tab that is not in front is slowed down on purpose. Because every message is sent a little ahead with a timestamp, short slowdowns do no harm, but pause, seek and live Channels edits would feel late (they act only after the lead time). A longer lead time (a few seconds) would let a hidden tab keep playing but would make live control sluggish: one setting, "Lead time", with a clear explanation, chosen by the user. Whether Chrome treats a tab that sends MIDI as exempt from throttling (it exempts tabs that play audio) must be tested; a silent-audio trick is a known but fragile workaround and is not proposed.

## 4. Design

**Core.** Compile the existing portable C++ core to WebAssembly with Emscripten, rather than rewriting. The core is already split from the operating system through small interfaces (clock, waiter, thread, file, MIDI output, memory information), and a lock-step "virtual" platform exists that runs the engine without real time. A new `platform/web` supplies:
- Clock: the browser's high-resolution clock.
- Thread and waiter: WebAssembly threads (Web Workers). This needs a browser feature called cross-origin isolation, which is switched on by two HTTP headers. GitHub Pages cannot set headers; a small well-known script (a service worker that adds the headers, MIT licence) is the usual workaround, or a host that allows headers. Either is a third-party piece and needs the user's approval.
- MIDI output: the engine's contract is "synchronous send from the worker thread". Web MIDI cannot be used from a worker today, so the adapter writes into a lock-free ring (the same pattern as the Android built-in synthesizer's ring), and a small piece of page code on the main thread drains it into `send(bytes, timestamp)`. The main thread is also the page's drawing thread, so heavy drawing could delay sending; that is another reason for the lead time, and the Analysis graph drawing should stay light.
- File: bytes handed over from the chosen file.

**Why not a rewrite in JavaScript or TypeScript.** The core is checked byte for byte against v1's own output (the harness baselines) and by mutation checks; a rewrite would throw that away and cost about three times as much (about $60 or more, 5 points or more) with new bugs in exactly the parts the player is trusted for. Compiled code keeps all of it; the same harness can be compiled and run under Node to prove the WebAssembly build gives the identical results (parity at no extra design cost).

**User interface.** Plain HTML, CSS and JavaScript, no framework (nothing third-party to approve, small download). One responsive layout: wide screens look like the Windows window (groups side by side); narrow screens reuse the Android layout (four tabs and a Pages sheet). Channels and Track routing are HTML tables over the shared portable grid and routing models (the same words, tooltips, keyboard keys); the Analysis graph is a canvas drawn from the portable geometry, the fourth drawing back end after Win32, GTK and Android.

**Hosting.** A static folder on GitHub Pages (HTTPS, free, no server of ours). Everything runs in the browser: no file leaves the computer, no accounts, no analytics, stated on the page. The GPL source link and the licence text are on the page (same notice rules as the other players). Publishing it is a publication step: only the main session, only after the user's explicit OK.

**Offline (PWA).** A web app manifest plus a service worker that stores the page and the compiled core, so the page opens offline and can be "installed" from Chrome and Edge on desktop and Android. The same service worker can add the cross-origin-isolation headers mentioned above. Expected size of the compiled core: a few megabytes (to be measured); cached once per version.

## 5. Phases and cost

| Step | What | Size | Weekly points |
|---|---|---|---|
| W0 | **First test**: install Emscripten (own folder), compile the core's parser and engine, play one file to a Web MIDI output through the ring, measure send timing and overhead in Chrome and Edge, check threads and the headers workaround. The real-port runs are done by the main session. | M | 0.3 |
| W1 | Engine on the web platform, loader (chosen file to engine, large-file handling), transport, statistics (honestly labelled), devices, lead time, remembered settings | L | 0.55 |
| W2 | The main page: source, model, live, output; responsive layout; Help text in web wording; Rate model and Queue controls | L to XL | 0.8 |
| W3 | Analysis (canvas), Channels, Track routing pages | L | 0.7 |
| W4 | PWA and offline, hosting layout, the harness under Node (parity), tests with a headless browser and a fake output, documents, test sheet | M | 0.3 |
| W5 | Optional: built-in synthesizer (Sonivox compiled to WebAssembly plus an audio worklet), so that a phone or a computer with no MIDI device still makes sound | L | 0.55 |
| | **W0 to W4: full player** | about $29 | **about 2.7** (range 2.5 to 4 with browser surprises) |
| | W0 to W5 | about $35 | about 3.2 |
| | Overrides, presets, picker: not included; add the extension costs of the other drafts if wanted on the web too | | |

**Cheaper variant: Analysis only (no playback).** The page loads a file and shows Analysis, the Rate model simulation, Channels (read-only) and statistics projections, but plays nothing, so it needs no Web MIDI, no threads and no lead time, and works in Safari, on iPhones and everywhere else. Steps W0 (smaller, about 0.15), a reduced W2 and the W3 Analysis page, plus W4: about $12 and 1.1 weekly points. It can later grow into the full player (W1 on top).

## 6. Risks

1. Timing is only as good as the browser: the web player must never claim more than "handed to the browser" (stated above).
2. Cross-origin isolation on GitHub Pages depends on a workaround; if it fails on some browser, threads fail and the page must say so plainly (or fall back to the Analysis-only features).
3. Web MIDI support can change (Safari adding it would widen the reach; a browser removing a permission route would narrow it). Re-check at W0.
4. Large black-MIDI files can exceed tab memory on phones: the page must refuse before loading, not crash.
5. A web version is one more thing to test and keep in step with every engine change (the Node parity run in W4 keeps this cheap, about S per engine change).

## 7. Recommendation and queued questions

The decision is the user's. If asked: do nothing before the Android picker and fixes are done; then spend W0 (0.3 points) to get real numbers on timing and size; decide on the full player or the Analysis-only page from those numbers. If the real goal is macOS users, the web version is the only route that needs no Mac and no developer account; if the goal is the best possible timing, native players stay the product and the web page is a convenience.

Questions for the user:
1. Which goal: reach macOS and ChromeOS users, try the player without installing, or both? Recommendation: both, as a convenience, with timing described honestly.
2. Approve the tools for W0: Emscripten (MIT / University of Illinois licence), which downloads its own Python and Node into its own folder (about 2 to 3 GB on drive D:, deletable afterwards); and, later, the small header-adding service-worker script (MIT) if GitHub Pages is the host. Recommendation: approve Emscripten for W0 only; decide on the script after W0 shows whether threads work.
3. Scope after W0: full player, Analysis only, or stop? Recommendation: decide after W0.

## 8. Notes

- Register ids: DD-253 (web version plan; no build decided), DD-254 (tool approval request for W0).
- The first-test commands (a Windows PowerShell kit for the Emscripten install, the Node run of the harness, and the Chrome and Edge real-port sends) have not been written; they belong to the W0 prompt.
- Nothing here touches code, settings or the rules; the project's working rules section 2 gets a line only if the user approves any step (a third-party tool).

## 9. W0 results (prompt 015, 2026-11-01)

The user approved Emscripten for W0 only and chose both goals (prompt 015). W0 ran on this PC; the private note with all tables and the real-port steps is internal development notes. Code: `v2/web/w0/` (test pages and scripts; no change to the core or `v2/CMakeLists.txt`). Tool: Emscripten 6.0.13 in internal development notes (2.03 GB, used per process only, deletable).
- **The core runs in the browser unchanged.** Parser and engine as WebAssembly with threads (376 KB, 145 KB compressed) on a worker in Chrome 148 and Edge 156; a dense 30 s test song: 15,136 messages through the ring, 0 lost; a 19 MB file with 5 million events loads in 0.5 s (159 MB).
- **Timing needs a small lead.** In a browser on Windows the engine wakes up to 16 ms late (the system timer step). Each message is stamped with its song time plus a lead and the browser sends it at that stamp: 20 ms and more, nothing late in either browser; 10 ms, 35-40 % late. Proposed default 30 ms, shown on the page and adjustable. Hand-over from engine to page (`Atomics.waitAsync`): median 0.06 ms, 99 % under 1 ms.
- **Background tabs:** 3 of 12 hidden-tab runs stalled the page for 0.3-1.0 s; the page must warn rather than promise background play.
- **Cross-origin isolation:** without the two headers the page says so in plain words within 1-3 s. A 20-line service worker of our own makes threads work on the first visit after one reload (localhost; a real https host still to confirm), so the third-party script looks unnecessary.
- **Sonivox (W5) is feasible:** it compiles unchanged to WebAssembly (502 KB, no threads needed), renders 8 s of music in about 20 ms, and loads a DLS bank the user picks with the browser's file chooser (Windows' gm.dls tested, read in place in the tab, never uploaded, hosted or shipped; macOS's gs_instruments.dls uses the same format but was not testable here).
- **Not done in W0:** a real MIDI port (the main session runs it: one driver at a time, never MS-1 ... MS-4, which the page filters out), Firefox, Safari, the Node parity run (W4).
- **Queued for the user:** default lead 30 ms or 50 ms (recommended 30, adjustable); no "precise timing" busy-wait mode (recommended); the scope after W0 (the numbers support the full player; the Analysis-only page is the cheap first step); first real-port target the Microsoft GS Wavetable Synth (recommended).
