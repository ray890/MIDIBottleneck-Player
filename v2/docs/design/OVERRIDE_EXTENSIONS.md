# Channel override extensions (design proposal of 30 October 2026)

**What became of it.** This is a record of the proposal as it was written; "today" below means that day. Two of the four extensions have been built since: presets (section 1; DD-400 for Windows and Linux, DD-402 and DD-424 for Android) and the song's own value beside a forced one (section 2; "Show song values", DD-401 and DD-402). They differ from the proposal in details, and the register entries say how they work. Selecting several channels at once, which the "Decided" paragraph in section 6 also names, has been built too. Static transformations (section 3) and broader override systems (section 4), including the rules and note changes named there, are not built.

Design record for DD-249 to DD-252 (register). Proposal only: the user decides what is built. Written 2026-10-30 (EDT). No code was changed. Pictures are mock-ups drawn in HTML and rendered with headless Edge; the unchanged parts of the Channels window are an approximation of the real window, only the new parts are the design. Pictures are in internal development notes (the generator is `src\gen.js` there). Cost is in work size S/M/L ($1.50 / $3 / $6 at official prices) and weekly points (1 point is about $11 of work).

## What exists today (so the extensions have a starting point)

The Channels window shows 16 channels. For each channel you can mute it (Ch cell) and force these values: Bank MSB, Bank LSB, Program, Volume, Expression, Pan, Sustain, Pitch bend, Aftertouch. A forced value is shown blue bold, is sent at the next start of playback, and the song's own messages that would undo it are removed before they reach the output (counted in "Override filtered"). Forced values and mutes are never remembered and last only for the session (the project's working rules section 2). The Analysis window can show a "what the forced values would do" projection of its own.

The ROADMAP lists four deferred extensions: presets, requested-versus-forced display, static transformations, and broader override systems. They are ordered here from cheapest to most expensive, and they build on each other.

## 1. Presets (recommended first; the user will OK building it)

**What the user gets.** A "Preset" row above the grid with a drop-down, **Apply**, **Save current as...** and **Manage...**. A preset is a named set of forced values and mutes. Pick one, press Apply, and the Channels window looks exactly as if you had typed every value by hand. Two built-in entries need no saving: "Release all forces (back to the song)" and "Mute all channels except 1".

- Mock-up Windows: `1-presets-windows.png` (list open), `1b-presets-save-windows.png` (the two small dialogs).
- Mock-up Android (extension part only, the page around it is being redesigned elsewhere): `1-presets-android.png` (a bottom sheet from a "Preset" chip).

**How it behaves.**
- A preset holds, per channel, the mute state and only the values that were forced when it was saved. Channels or values that were not forced are not in it, so applying it never invents values.
- Apply has one switch, "Release every other forced value first". Default on (the Channels window then shows exactly the preset). Off means "add on top".
- Applying goes through the same path as typing a value. Nothing new reaches the engine: forced values still arrive at the next start of playback, still show as "pending" until then, still appear in the statistics as before. Honest results are unchanged.
- Presets are saved only when the user presses Save, in a small text file next to the settings (`presets.ini` in `%APPDATA%\MIDIBottleneck Player\`, or beside the program in portable mode; on Android in the app's private storage). Plain text, one section per preset, a version line, unknown lines ignored, a damaged file is reported once in plain words and the rest still loads (same rule as the settings file).
- Import and Export of a preset file (Windows: file dialog; Android: the system "share" and "save to" sheets) let the user move presets between the PC and the phone. The same file works on both because the model is the shared portable layer.
- A preset never touches the MIDI file and never names the song.

**Rule to update (not a question; it follows from the user's wish).** the project's working rules section 2 lists what is remembered. Saved presets become a new remembered kind ("what the user explicitly saves"). The forced values themselves and mutes stay unremembered; they come back only when the user applies a preset. UI_DIFFERENCES UD-003 and the settings text in the User Guide need one sentence each.

**Limits proposed.** 100 presets, names up to 40 characters, one name once (saving over an existing name asks first).

**Cost.**

| Piece | Size | Weekly points |
|---|---|---|
| Portable core: preset model, text file reader and writer, apply logic, tests (round trip, damaged file, unknown lines) | S | 0.15 |
| Windows: row above the grid, two dialogs, Help text, window fit at 50 % to 200 % scale | S to M | 0.2 |
| Linux (GTK) twin of the Windows row and dialogs | S | 0.15 |
| Android sheet, share and save-to, host tests | S to M | 0.2 |
| Total | M plus 3 x S, about $7 | about 0.65 |

Windows first (core plus Windows UI) is one M, about $3.50, 0.3 points.
**Recommendation: build now, in that order (Windows, Linux, Android). It is the cheapest, risk-free for the engine, and every later extension saves into the same preset file.**

## 2. Requested versus forced display

**Why.** Today a forced value is shown only as one blue number. The user cannot see (a) what the song itself would say, (b) whether the forced value has reached the output yet (it waits for the next start of playback), (c) whether the value was changed on the way (clamped into the allowed range), or (d) whether the output refused it. These are exactly the honesty cases the player is about.

**What the user gets.** A check box "Show song values" above the grid. Off: nothing changes (the default, so the compact grid stays). On: each forced cell grows to two lines. The top line is the value that is sent; the small second line says what the song says now and one status symbol:
- applied to the output
- waiting for the next start of playback (what today's `pending` flag means)
- limited (the value asked for was outside the allowed range, the nearest allowed value is sent; the cell remembers what was asked)
- refused (the output reported an error; the tooltip gives the plain sentence first and "Details:" below)

Unforced cells show only the second line when the box is on, so one look compares the whole song against what is sent.

- Mock-up Windows: `2-requested-forced-windows.png`
- Mock-up Android (extension part): `2-requested-forced-android.png` (a per-channel card, one line per value with a coloured status tag, tap for the reason)

**Engine and model work.** The song's latest value per channel already exists (the source read-out the Channels window uses for "restore one latest source value"). New: a per-value state (applied / waiting / limited / refused) and the "asked" value kept next to the forced one. "Refused" needs the output's send result passed up for forced messages only. No change to what is sent.

**Cost.** M for the model and Windows two-line rows, S each for Linux and Android: about $4.50, 0.4 points. Parity checks stay unchanged because the option is off by default and adds a display only.
**Recommendation: build after presets.** It makes later extensions (transformations) understandable, because their cells need the same "song value, sent value" display.

## 3. Static transformations

**Meaning.** Instead of replacing a value with a constant, change the song's own value by a fixed rule per channel and attribute: scale it (Volume 80 %), shift it (Expression minus 10, Program plus 1), and keep the result inside a range. "Static" means the rule never changes while playing (no curves, no fades, no random). The song keeps shaping the music; the rule only moves it.

**What the user gets.** Right-click a cell: Release, Force a value, **Scale or shift the song's value**. A small bar above the grid edits the selected cell (mode, percentage or shift, and the allowed range). A transformed cell reads "song value, arrow, value sent" with a small tag (x 80 %, minus 10). The "Override filtered" column becomes "Forced or rewritten" and counts rewritten messages separately from filtered ones in the tooltip. On Android a bottom sheet with a three-way choice (Song's own / Force a value / Scale or shift), a slider, and a live preview line.

- Mock-up Windows: `3-transformations-windows.png`
- Mock-up Android (extension part): `3-transformations-android.png`

**Product limits to decide (queued in section 6).** The player never changes note data. Offered attributes are only those the Channels window already knows: Volume, Expression, Pan, Program, Bank, pitch bend, aftertouch, sustain (sustain only on/off style: a range makes no sense). No velocity scaling and no transposition: that would change the notes, and "never change velocities" is a standing rule (the project's working rules section 2, 2026-10-15). If the user later wants velocity or key shift, it is a separate, explicit, clearly labelled decision.

**Why it is expensive.** Today the engine only removes conflicting messages. A rewrite is a new step with its own rules: it must happen before the queue and rate model (so statistics stay honest), count what it rewrites, behave correctly on seek and pause (chase must send the transformed state), appear in the Analysis projection, keep v1 parity when switched off (the baselines must stay green and prove "off means identical"), and exist in the per-window Analysis snapshot with its own cache identity. Rounding is fixed and written down (scale rounds down, then shift, then limit).

**Cost.** L for engine, model and Analysis; M for Windows and Linux together; S to M for Android: about $10.50, 0.95 points. Needs a parity and mutation pass at the end.
**Recommendation: build third, after requested-versus-forced.** Start with Volume and Expression only (scale, shift, range) as the first step (about $6, 0.55 points); the rest of the attributes follow once that is proven.

## 4. Broader override systems

**What this could be.** The ROADMAP uses the phrase loosely. The sensible pieces, from cheap to expensive:

| Idea | What it does | Needs | Size |
|---|---|---|---|
| Override sets with rules | A set is an ordered list of rules (which channels, which attribute, force or scale or limit). Several sets can be saved; a rule can say "only where the song uses Program 49 to 52". | Presets and transformations first; a rule evaluator | L to XL |
| Remember a set per song | "Apply this set automatically when this song opens." | A stable file identity (a hash of the file) which Opportunities.md lists as not yet designed; privacy: a list of songs on disk | M |
| Range limits | Keep the song's value but never above or below a number (already a part of transformations) | nothing new | included in section 3 |
| Live control | Move a forced value from a knob or fader of a connected MIDI controller ("Learn") | a MIDI input, a mapping screen, ownership rules (never send to another app's ports) | L |
| Switch sets by program change | A message from the controller picks the set | live control first | M |

- Mock-up Windows: `4-broader-windows.png` (a sets and rules window)
- Mock-up Android (extension part): `4-broader-android.png` (sets with switches, rules listed)

**Cost.** Sets and rules with Windows, Linux and Android screens: about $15, 1.4 points. Live control adds about $6, 0.55 points. A per-song memory adds about $3.50, 0.3 points once file identity exists.
**Recommendation: do not start. Decide again after presets and transformations have been in use for a while.** Most of the value is already in presets plus scale and shift; rules add a lot of screens and test cases (every rule combination must be shown honestly) for a small group of users. Keep the picture as the target shape if it is ever wanted.

## 5. Order and totals

| Step | Size | Weekly points | Depends on |
|---|---|---|---|
| 1 Presets, Windows first | M | 0.3 | nothing |
| 1 Presets, Linux and Android | S + S to M | 0.35 | step 1 core |
| 2 Requested versus forced | M to L | 0.4 | nothing (helps step 3) |
| 3 Static transformations (Volume and Expression first) | L | 0.55 | step 2 display |
| 3 Static transformations, the other attributes | M | 0.4 | the first part of step 3 |
| 4 Override sets and rules | XL | 1.4 | steps 1 and 3 |
| 4 Live control | L | 0.55 | step 4 |

Presets plus requested-versus-forced is about 1.05 points (about $11.50); everything except step 4 is about 2.0 points.

## 6. Questions queued for the user (with a recommendation)

1. Notes: may transformations ever change note data (velocity, key shift)? Recommendation: no. Keep them to controllers, program, bend and aftertouch, as the "never change velocities" rule says.
2. Show song values: off by default or on? Recommendation: off by default; the setting is remembered like the other window options.
3. Android placement: the preset chip and sheets are drawn for the Channels page that another helper is redesigning for touch this run; the preset chip is to be re-placed once that page is final. Recommendation: put the chip in the page's top row, next to its other controls.

**Decided (prompt 015, DD-326):** questions 1 to 3 are answered. (1) Note changes (velocity, key shift) are allowed when they are opt-in and clearly labelled; "off" means identical to the song (the baselines stay green) and the setting is never remembered; the wording change in the rules is proposed separately (DD-328). (2) Song values are shown by default (the answer differs from the recommendation above). (3) The Android preset chip is in the page's top row. The four extensions are built in the user's order: select several channels (DD-327), presets, song values, rules and note changes. Mock-ups: internal development notes and its `README.md`.

Not questions (already decided): the user will OK building presets; presets use the same settings-file location rules; v2 never downgrades v1 (all v1 override behaviour stays).

## 7. Notes

- Register ids: DD-249 presets (new remembered kind), DD-250 requested-versus-forced display, DD-251 transformations (note data excluded), DD-252 broader systems (deferred).
- ROADMAP.md line 31 and Opportunities.md "Channel-override extensions" stay as they are until the user chooses; this document is the design they point to.
- The mock-ups use only plain wording; nothing here names a user file.
