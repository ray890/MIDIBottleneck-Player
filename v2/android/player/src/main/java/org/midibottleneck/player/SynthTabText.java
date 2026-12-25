package org.midibottleneck.player;

import java.util.Locale;

import org.midibottleneck.core.route.SynthMidiRoute;
import org.midibottleneck.words.UiWords;

import static org.midibottleneck.player.SynthTabModel.Cell;
import static org.midibottleneck.player.SynthTabModel.CHOICE;
import static org.midibottleneck.player.SynthTabModel.Group;
import static org.midibottleneck.player.SynthTabModel.NONE;
import static org.midibottleneck.player.SynthTabModel.NUMBER;
import static org.midibottleneck.player.SynthTabModel.STAT;

/**
 * Builds the {@link SynthTabModel} of the synth tab, for the built-in Sonivox ({@link #sonivox}) and for the BASSMIDI
 * companion ({@link #bass}). Pure Java, host-tested. Every figure is one the synth (or the companion's status message) really
 * reported; a synth that is not running shows "--". Nothing is invented and nothing is dropped.
 *
 * P16 layout, one for both synths: VOICES, SOUND, QUEUE, LOAD, EVENT BUFFER, NOT PLAYED, then the details. LOAD now holds the
 * rendering time (live: the latest buffers, not an average; the averages are in the details). The details hold what rarely
 * changes or matters less (sample rate, byte counts, the version, the measured delays ...), so the main view stays calm; a
 * detail that shows a problem is counted on the Show details button. (decision 11): the details are in parts that follow
 * the page's groups in the page's order, then MIDI In and About the synth ({@link SynthTabModel.Part}); developer figures moved
 * there from the page. the page's boxes never come and go with the figures (Slowest block, Overload relief, Voices
 * shed and Errors were on the page only while they showed a problem, so they flashed in and out during play and the page jumped);
 * a box is hidden only by a setting (the companion's hard queue limit in Wait), which holds for the whole song. A setting that used to be shown read-only with its
 * real control hidden in Advanced (sound output, fixed delay, the event buffer's size and mode) is an editable box here.
 * There is no box that would only say "not reported": a figure the companion does not send has no box (BASSMIDI's most voices
 * at once is the largest "sounding" value seen; its limit and sounding share one box). Every box has a short description
 * ({@link Cell#help}): a one-line plain summary, then small blocks.
 */
final class SynthTabText {
    private SynthTabText() { }

    /** puts the groups in the order of {@code titles} (groups not named keep their order, after the named ones). */
    static void orderGroups(java.util.List<Group> groups, String... titles) {
        final java.util.List<Group> sorted = new java.util.ArrayList<Group>();
        for (String t : titles) for (Group g : groups) if (g.title.equals(t) && !sorted.contains(g)) sorted.add(g);
        for (Group g : groups) if (!sorted.contains(g)) sorted.add(g);
        groups.clear();
        groups.addAll(sorted);
    }

    static final String[] TITLES = { UiWords.GROUP_VOICES, UiWords.GROUP_SOUND, UiWords.GROUP_QUEUE, UiWords.GROUP_LOAD, UiWords.GROUP_EVENT_BUFFER, UiWords.GROUP_PERFORMANCE, UiWords.GROUP_NOT_PLAYED };   // (review F3): from the shared word table
    static final String EVENT_BUFFER_TITLE = UiWords.GROUP_EVENT_BUFFER;
    /** The range of the editable queue size, in messages (the synth clamps what it cannot take). */
    static final long QUEUE_MIN = SynthMidiRoute.QUEUE_MIN, QUEUE_MAX = SynthMidiRoute.QUEUE_MAX;
    /** The event buffer's choices (shorter wording since P16; the descriptions say the rest). */
    static final String[] EVBUF_FULL_NAMES = UiWords.WHEN_FULL_CHOICES;
    /** The stored "when full" number of each choice, in the order shown (0 newest events, 2 oldest events, 3 newest notes, 4 oldest notes, 1 wait). */
    static final int[] FULL_ORDER = { SynthMidiRoute.FULL_DROP_NEWEST, SynthMidiRoute.FULL_DROP_OLDEST, SynthMidiRoute.FULL_KEEP_NOTE_OFFS, SynthMidiRoute.FULL_DROP_OLDEST_NOTES, SynthMidiRoute.FULL_WAIT };
    /** W4: the Wait limit list (0.5 s ... 10 s, then Custom...), the same as the companion's; "no limit" is the tick box beside it. The first five = SynthMidiRoute.WAIT_LIMITS_MS. */
    static final String[] EVBUF_LIMIT_NAMES = UiWords.WAIT_LIMIT_CHOICES;
    static final int WAIT_CUSTOM_INDEX = 5;
    /** the Lateness limit of the Drop choices (PROVISIONAL name): the listed times, its id, and "Custom..." after them. */
    static final int[] LATE_LIMITS_MS = { 50, 100, 200, 500, 1000 };
    static final int LATE_CUSTOM_INDEX = 5, LATE_MIN_MS = 10, LATE_MAX_MS = 10000, LATE_TICK_MS = 200;
    static final String LATE_LIMIT_ID = "evbuf.latelimit";
    /** the Lateness limit in force (Prefs synth.lateDropMs, 0 = off), set by the view before the model is built. */
    static int lateDropMs = 0;
    /** A lateness limit as the box writes it: "75 ms", "1 s", "2.5 s". */
    static String lateText(int ms) { return ms < 1000 ? ms + " ms" : waitText(ms); }
    /** (project decision of 11-20, "Voices per key"): the id of the choice row, and its list: 1, 2, 4, 8, 16, No limit (default, stored 0), Custom... (index 6). */
    static final String SAME_KEY_ID = "voices.samekey";
    static final int[] SAME_KEY_VALUES = { 1, 2, 4, 8, 16 };
    static final int SAME_KEY_NONE_INDEX = 5, SAME_KEY_CUSTOM_INDEX = 6;

    /** The list index of a stored limit: 0 = No limit, a listed number, else Custom... */
    static int sameKeyIndex(int limit) {
        if (limit == 0) return SAME_KEY_NONE_INDEX;
        for (int i = 0; i < SAME_KEY_VALUES.length; i++) if (SAME_KEY_VALUES[i] == limit) return i;
        return SAME_KEY_CUSTOM_INDEX;
    }

    /** The row's summary: the value without "(default)" (that mark is only in the open list), a custom number with " (custom)". */
    static Cell sameKeyCell(int limit) {
        final int idx = sameKeyIndex(limit);
        final String[] names = UiWords.VOICES_PER_KEY_CHOICES;
        final Cell c = choice(SAME_KEY_ID, UiWords.VOICES_PER_KEY, names, idx, UiWords.VOICES_PER_KEY_DEFAULT, "No limit (default)").help(Help.SAME_KEY);
        c.value = idx == SAME_KEY_CUSTOM_INDEX ? limit + " (custom)" : names[idx];
        return c;
    }

    static final String[] EVBUF_INTAKE_NAMES = UiWords.TAKE_EVENTS_CHOICES;
    static final String[] EVBUF_TIMING_NAMES = { "Even", "Bursts" };
    /** the id of the "Stop and jump" box (the view stores it with {@link SynthHooks#setStopCut}). */
    static final String STOP_FADE_ID = "stopfade";
    /** the id of the "Faster release fade" tick box (the view stores it with {@link SynthHooks#setFastRelease}). */
    static final String FAST_RELEASE_ID = "perf.fastrelease";
    /** the id of the "Catch up evenly when behind" tick box beside Fixed delay (the view stores it with {@link SynthHooks#setEvenCatchUp}). */
    static final String EVEN_CATCHUP_ID = "sound.evencatchup";
    /** the ids of the "Mono (faster)" and "16,000 Hz (faster, duller)" tick boxes after it (stored by {@link SynthHooks#setSpeed}). */
    static final String MONO_ID = "sound.mono", RATE16K_ID = "sound.rate16k";
    /** the id of the "Keep each audio block on time" tick box (the view stores it with {@link SynthHooks#setKeepBlockOnTime}). */
    static final String KEEP_BLOCK_ID = "evbuf.keepblock";
    /** "Automatic voice limit" (project decision of 12-10): the tick box's id
     *  (stored by {@link SynthHooks#setAutoVoices}), its label and the words beside Sounding while the limit is lowered (the lead's
     *  proposed wording, not yet answered by the user: kept here so they are easy to change). */
    static final String AUTO_VOICES_ID = "voices.auto";
    static final String AUTO_VOICES = "Automatic voice limit";
    static final String LIMIT_NOW = "limit now";

    static Cell autoVoicesCell(boolean on) {
        final Cell c = choice(AUTO_VOICES_ID, AUTO_VOICES, new String[] { "Off", "On" }, on ? 1 : 0, -1, "Off").help(Help.AUTO_VOICES);
        c.tick = true;
        c.checkOnly = true;
        c.ticked = on;
        return c;
    }

    /** "Automatic" beside Sound buffer (words as on Windows and Linux): stored by {@link SynthHooks#setAutoBuffer}; its state is not
     *  in the synth's settings array, so the view puts it into {@link #autoBuffer} before it asks for the model (as lateDropMs). */
    static final String AUTO_BUFFER_ID = "sound.autobuffer";
    static boolean autoBuffer;

    static Cell autoBufferCell(boolean on) {
        final Cell c = choice(AUTO_BUFFER_ID, "Automatic", new String[] { "Off", "On" }, on ? 1 : 0, -1, "Off").help(Help.AUTO_BUFFER);
        c.tick = true;
        c.checkOnly = true;
        c.ticked = on;
        c.spoken = "Automatic sound buffer";
        return c;
    }

    /** Sounding: the voices sounding now, and while the automatic voice limit has lowered the limit, "(limit now N)" beside it. */
    static String soundingText(long[] st) {
        final long v = st[SynthMidiRoute.STAT_VOICES];
        if (st.length <= SynthMidiRoute.STAT_AUTO_VOICES_ON || st[SynthMidiRoute.STAT_AUTO_VOICES_ON] == 0) return num(v);
        final long now = st[SynthMidiRoute.STAT_VOICE_LIMIT], user = st[SynthMidiRoute.STAT_USER_VOICE_LIMIT];
        return withLimitNow(v, now < user ? now : 0);
    }

    /** The voices sounding, with "(limit now N)" while the limit is lowered ({@code now} 0 = it is not); the same for Sonivox and the Synth app. */
    private static String withLimitNow(long voices, long now) {
        return now > 0 ? num(voices) + " (" + LIMIT_NOW + " " + num(now) + ")" : num(voices);
    }

    /** the Compact view switch on the Advanced page (the label is a working name, project decision of 11-20) and its explanation. */
    static final String COMPACT_VIEW = "Compact view";
    static final String COMPACT_VIEW_HINT = "Settings first, then the statistics as a table: a name on the left, the number on the right. Voice limit and Voices per key move into SOUND, and the Show details lines sit inside their groups.";

    private static String num(long v) { return FastFormat.num(v); }

    /**
     * "Why the sound gapped": the sound gaps by reason as one line, for example "2 slow blocks, output ran out once", with the newest
     * reason added when more than one kind occurred; "none" when there was no gap. {@code last}: 0 none yet, 1 slow block,
     * 2 too little prepared, 3 output ran dry.
     */
    static String gapReasonText(long slow, long little, long dry, int last) {
        if (slow + little + dry <= 0) return "none";
        final StringBuilder b = new StringBuilder();
        int kinds = 0;
        if (slow > 0) { b.append(num(slow)).append(slow == 1 ? " slow block" : " slow blocks"); kinds++; }
        if (little > 0) { if (kinds++ > 0) b.append(", "); b.append("too little prepared ").append(times(little)); }
        if (dry > 0) { if (kinds++ > 0) b.append(", "); b.append("output ran out ").append(times(dry)); }
        if (kinds > 1 && last >= 1 && last <= 3) b.append(" (latest: ").append(last == 1 ? "slow block" : last == 2 ? "too little prepared" : "output ran out").append(')');
        return b.toString();
    }   // the same text without String.format)
    private static String times(long n) { return n == 1 ? "once" : num(n) + " times"; }   // was "2 output ran out"

    private static String pct(double part, double whole) { return FastFormat.fixed(whole > 0 ? 100.0 * part / whole : 0.0, 1) + " %"; }

    private static String ms(long us) { return FastFormat.fixed(us / 1000.0, 1) + " ms"; }

    private static String bytes(long v) { return num(v) + (v == 1 ? " byte" : " bytes"); }

    private static Cell stat(String id, String caption, String value) { return new Cell(id, caption, STAT).value(value); }

    private static Cell stat(String id, String caption, String value, boolean problem) { return new Cell(id, caption, STAT).value(value).problem(problem); }

    /** The sound buffer choices with their delay in brackets: "Normal (35ms)" (short unit as in the user's "~12ms", 12:22 AM 12-14). */
    static String[] bufferChoices() {
        String[] out = new String[SynthMidiRoute.BUFFER_NAMES.length];
        for (int i = 0; i < out.length; i++) out[i] = SynthMidiRoute.BUFFER_NAMES[i] + " (" + bufferDelayMs(SynthMidiRoute.BUFFER_SCALES[i]) + "ms)";
        return out;
    }

    /** "Mono (faster)" or "16,000 Hz (faster, duller)" (provisional names), ticked = plays now (untouched: automatic). */
    static Cell speedCell(String id, String caption, String help, boolean on) {
        final Cell c = choice(id, caption, new String[] { "Off", "On" }, on ? 1 : 0, -1, "Off").help(help);
        c.tick = true;
        c.checkOnly = true;
        c.ticked = on;
        return c;
    }

    /** the "Catch up evenly when behind" tick box (provisional name), shown beside Fixed delay; off by default. */
    static Cell evenCatchUpCell(boolean on) {
        final Cell c = choice(EVEN_CATCHUP_ID, UiWords.EVEN_CATCH_UP, new String[] { "Off", "On" }, on ? 1 : 0, -1, "Off").help(Help.EVEN_CATCHUP);
        c.tick = true;
        c.checkOnly = true;
        c.ticked = on;
        return c;
    }

    /** W4: the fixed delay choices for the sound buffer in use ({@code scale} 1, 2 or 4): None, "1 block, ~12ms", "2 blocks, ~23ms" ... */
    static String[] fixedDelayChoices(int scale) {
        String[] out = new String[SynthMidiRoute.DELAY_BUFFERS_MAX + 1];
        out[0] = UiWords.NONE_CHOICE;
        for (int n = 1; n < out.length; n++) {
            int ms = Math.round(n * 256f * scale * 1000f / 22050f);
            out[n] = String.format(Locale.US, n == 1 ? UiWords.FIXED_DELAY_ONE_BLOCK : UiWords.FIXED_DELAY_BLOCKS, n == 1 ? new Object[] { ms } : new Object[] { n, ms });
        }
        return out;
    }

    /** W4: a wait limit in milliseconds as the list writes it: "500 ms", "3.5 s", "2 s". */
    static String waitText(int ms) {
        if (ms < 1000) return ms + " ms";
        return (ms % 1000 == 0 ? String.valueOf(ms / 1000) : FastFormat.fixed(ms / 1000.0, ms % 100 == 0 ? 1 : 3)) + " s";
    }

    /** The audio queued ahead of the speaker for a sound buffer choice: 3 buffers of 256 frames at 22,050 Hz for Normal (about 35 ms). */
    static int bufferDelayMs(int scale) { return Math.round(3f * 256f * scale * 1000f / 22050f); }

    private static Cell number(String id, String caption, long value, long min, long max, long reset, String longest) {
        Cell c = new Cell(id, caption, NUMBER);
        c.number = value; c.min = min; c.max = max; c.value = String.valueOf(value); c.longest = longest; c.resetNumber = reset;
        c.extreme = org.midibottleneck.words.ExtremeValues.phoneBox(id, value);   // the value's text is orange when it is extreme
        return c;
    }

    /** one kind of queue drop: all of them, then how many were note-ons and how many releases (note-offs, pedal up, all notes off). */
    private static Cell queueDropCell(String id, String caption, long[] st, int first) {
        if (st == null) return stat(id, caption, NONE);
        long all = st[first];
        return stat(id, caption, all == 0 ? "0" : num(all) + " (note-ons " + num(st[first + 1]) + ", note-offs " + num(st[first + 2]) + ")", all > 0);
    }

    /** W4: the choices with " (default)" added to the default one ({@code reset}; none when it is -1 or out of range). */
    static String[] withDefault(String[] choices, int reset) {
        if (reset < 0 || reset >= choices.length) return choices;
        String[] out = choices.clone();
        out[reset] = out[reset] + UiWords.DEFAULT_MARK;
        return out;
    }

    /** Which entry a choice box's list marks: the setting itself, never guessed from the shown text, which can say more ("Small (35ms; 139ms in use)", "Stopped by Android"). */
    static int chosen(Cell c) { return c.choice; }

    /** Whether a picked entry is shown at once: "Custom..." first asks for a number, and stayed in the box when that was cancelled while the synth was stopped. */
    static boolean shownAtOnce(String entry) { return !UiWords.CUSTOM.equals(entry); }

    /** What a screen reader says for a choice box: a description on the box replaces the texts inside, so the value belongs to it. */
    static String spoken(String caption, String value, boolean checkOnly, boolean hasHelp) {
        if (checkOnly) return caption + (hasHelp ? ": tap to turn on or off, touch and hold for help" : ": tap to turn on or off");
        return caption + ": " + (value.isEmpty() ? "" : value + ", ") + "tap to choose";
    }

    /** (project decision of 11-20, "Default marking"): a choice's text without the " (default)" mark (the closed box shows this; the open list keeps the mark). */
    static String plain(String s) {
        return s != null && s.endsWith(UiWords.DEFAULT_MARK) ? s.substring(0, s.length() - UiWords.DEFAULT_MARK.length()) : s;
    }

    private static Cell choice(String id, String caption, String[] choices, int index, int reset, String longest) {
        longest = plain(longest);
        choices = withDefault(choices, reset);
        Cell c = new Cell(id, caption, CHOICE);
        c.choices = choices; c.choice = Math.max(0, Math.min(index, choices.length - 1)); c.value = plain(choices[c.choice]);
        c.longest = longest; c.resetChoice = reset;
        return c;
    }

    // ------------------------------------------------------------------------------------------------ event buffer

    /**
     * The event buffer's group. {@code v}: the figures, laid out as the STAT_EVBUF_ block of {@link SynthMidiRoute} starting at
     * {@code at}; null = no synth running. {@code eb}: the settings ({@link SynthMidiRoute#eventBuffer()}: size, wait, same
     * thread, OmniMIDI timing) for the three editable boxes. Refusals are counted, never hidden.
     */
    static Group eventBufferGroup(long[] v, int at, int[] eb, SynthTabModel into) {
        final boolean on = v != null && v.length >= at + 14;
        final long size = on ? v[at] : 0, fill = on ? v[at + 1] : 0, peak = on ? v[at + 2] : 0;
        final long dropped = on ? v[at + 7] : 0;
        final long waitUs = on ? v[at + 5] : 0, waitMaxUs = on ? v[at + 6] : 0, waits = on ? v[at + 4] : 0;
        final boolean has = on && v.length >= at + 22;
        final long oldest = has ? v[at + 19] : 0, kept = has ? v[at + 20] : 0;
        final int[] e = eb != null && eb.length >= 9 ? eb
                : new int[] { eb != null && eb.length > 0 ? eb[0] : SynthMidiRoute.EVBUF_DEFAULT, 0, 0, 0, eb != null && eb.length > 1 && eb[1] != 0 ? SynthMidiRoute.FULL_WAIT : SynthMidiRoute.FULL_DROP_NEWEST,
                    2000, SynthMidiRoute.INTAKE_IMMEDIATELY, SynthMidiRoute.STEP_DEFAULT_US, SynthMidiRoute.TIMING_EVEN };
        // W4: a listed value shows its entry; any other value (50 ms to 10 s) is "Custom..." and shows as "3.5 s (custom)"; 0 = no limit (the tick box is off)
        int limitIndex = WAIT_CUSTOM_INDEX;
        for (int i = 0; i < SynthMidiRoute.WAIT_LIMITS_MS.length; i++) if (SynthMidiRoute.WAIT_LIMITS_MS[i] == e[5]) limitIndex = i;
        // the limit applies only to Wait (event buffer and the sound-output-lost hold). (project decision of 12-13:
        // "can that setting be in place of the "Wait limit" setting whenever a drop mode is enabled (instead of showing but greying the
        // wait limit setting)"): with Wait the Wait limit shows; with a Drop choice the Lateness limit shows in its place, never greyed.
        final Cell limitCell;
        if (e[4] == SynthMidiRoute.FULL_WAIT) {
            final Cell waitLimit = choice("evbuf.waitlimit", UiWords.WAIT_LIMIT, EVBUF_LIMIT_NAMES, e[5] == 0 ? UiWords.WAIT_LIMIT_DEFAULT : limitIndex, UiWords.WAIT_LIMIT_DEFAULT, "10 s (default)").help(Help.EVBUF_WAITLIMIT);
            waitLimit.tick = true;
            waitLimit.ticked = e[5] != 0;
            if (e[5] == 0) waitLimit.value = UiWords.NO_LIMIT;
            else if (limitIndex == WAIT_CUSTOM_INDEX) waitLimit.value = waitText(e[5]) + " (custom)";
            limitCell = waitLimit;
        } else {
            final int late = lateDropMs;
            int lateIndex = LATE_CUSTOM_INDEX;
            for (int i = 0; i < LATE_LIMITS_MS.length; i++) if (LATE_LIMITS_MS[i] == late) lateIndex = i;
            final Cell lateLimit = choice(LATE_LIMIT_ID, UiWords.LATENESS_LIMIT, UiWords.LATENESS_LIMIT_CHOICES, late == 0 ? 2 : lateIndex, -1, "9999 ms (custom)").help(Help.EVBUF_LATELIMIT);
            lateLimit.tick = true;
            lateLimit.ticked = late != 0;
            if (late == 0) lateLimit.value = UiWords.NO_LIMIT;   // unticked (the default): no lateness limit
            else if (lateIndex == LATE_CUSTOM_INDEX) lateLimit.value = lateText(late) + " (custom)";
            limitCell = lateLimit;
        }
        // (project decision of 11-18): "Keep each audio block on time", a tick box.:
        // used with every "When full" choice, so it is never greyed; a tap ticks it and shows its help button
        final boolean keep = e.length > 9 && e[9] != 0;
        final Cell keepBlock = choice(KEEP_BLOCK_ID, UiWords.KEEP_BLOCK_ON_TIME, new String[] { "Off", "On" }, keep ? 1 : 0, -1, "Off").help(Help.KEEP_BLOCK);
        keepBlock.tick = true;
        keepBlock.checkOnly = true;
        keepBlock.ticked = keep;
        final Group g = new Group(EVENT_BUFFER_TITLE)
                .row(number("evbuf.size", "Size", e[0], SynthMidiRoute.EVBUF_MIN, SynthMidiRoute.EVBUF_MAX, SynthMidiRoute.EVBUF_DEFAULT, String.valueOf(SynthMidiRoute.EVBUF_MAX))
                                .help(Help.EVBUF_SIZE_BOX),
                        stat("evbuf.memory", "Memory", memoryText(e[0], ramBytes), ramBytes > 0 && e[0] * 16L + 131072L > ramBytes / 8).help(Help.EVBUF_MEMORY))
                .row(choice("evbuf.full", UiWords.WHEN_FULL, EVBUF_FULL_NAMES, indexOfOr(FULL_ORDER, e[4], SynthMidiRoute.FULL_DROP_OLDEST), 1, "Wait so nothing is missed").help(Help.EVBUF_FULL_S),
                        limitCell)
                .row(keepBlock)
                // (project decision of 12-14): with the short caption the step fits beside Take events
                // (whose "Steadily" it sets) and Timing; had given it its own row because the long caption wrapped to four lines
                .row(choice("evbuf.intake", UiWords.TAKE_EVENTS, EVBUF_INTAKE_NAMES, Math.max(0, Math.min(2, e[6])), 0, "Per audio block").help(Help.EVBUF_INTAKE),
                        number("evbuf.step", "Steady step (\u00B5s)", e[7], SynthMidiRoute.STEP_MIN_US, SynthMidiRoute.STEP_MAX_US, SynthMidiRoute.STEP_DEFAULT_US, "50000").help(Help.EVBUF_STEP),
                        choice("evbuf.timing", "Timing", EVBUF_TIMING_NAMES, e[8] == 1 ? 1 : 0, 0, "Bursts").help(Help.EVBUF_TIMING))
                // (project decision of 12-14: keep "the original grid layout intention"; the lead: pair lone cards): Intake
                // and Player waited no longer stretch alone across the page; Intake stays right under Take events, and Not played sits
                // beside Player waited (what When full did: dropped or waited). The compact table keeps the same order.
                .row(stat("evbuf.ceiling", "Intake", intakeCeilingText(e[0], e[6], e[7])).help(Help.EVBUF_CEILING),
                        stat("evbuf.fill", "Waiting", on ? num(fill) + (size > 0 ? " (" + pct(fill, size) + ")" : "") : NONE).help(Help.EVBUF_FILL),
                        stat("evbuf.peak", "Most waiting", on ? num(peak) : NONE).help(Help.EVBUF_PEAK))
                .row(stat("evbuf.dropped", UiWords.NOT_PLAYED, on ? num(dropped) : NONE, dropped > 0).help(Help.EVBUF_DROPPED),
                        stat("evbuf.wait", "Player waited", on ? (waits > 0 ? PairText.longest(num(waits) + " x, " + ms(waitUs), ms(waitMaxUs)) : "never") : NONE).help(Help.EVBUF_WAIT));
        // (decision 11): the two Drop-mode breakdowns go to the details' EVENT BUFFER part (Not played above counts them all)
        into.detail(EVENT_BUFFER_TITLE, stat("evbuf.oldest", "Oldest dropped", on ? num(oldest) : NONE, oldest > 0).help(Help.EVBUF_OLDEST));
        into.detail(EVENT_BUFFER_TITLE, stat("evbuf.kept", "Note-offs kept", on ? num(kept) : NONE).help(Help.EVBUF_KEPT));
        return g;
    }

    /** True when "Sonivox (Built-in)" is already the selected output (the view sets it; changes the not-running message). */
    static boolean outputIsSonivox = false;

    /** The phone's memory in bytes (0 = unknown); the view sets it, for the memory warning. */
    static long ramBytes = 0;

    /** Memory the buffer takes: size x 16 bytes + 128 KB, with the warning from 1/8 of the RAM and the refusal above 1/4. */
    static String memoryText(long size, long ram) {
        final long b = size * 16L + 131072L;
        final String m = b >= 1048576 ? FastFormat.fixed(b / 1048576.0, 1) + " MB" : FastFormat.num((b + 1023) / 1024) + " KB";
        if (ram > 0 && b > ram / 4) return m + " (too much; will be cut)";
        if (ram > 0 && b > ram / 8) return m + " (a lot)";
        return m;
    }

    /** Like indexOf, but an unknown value gives the position of the default value. */
    private static int indexOfOr(int[] a, int v, int def) { for (int i = 0; i < a.length; i++) if (a[i] == v) return i; return indexOf(a, def); }

    private static int indexOf(int[] a, int v) { for (int i = 0; i < a.length; i++) if (a[i] == v) return i; return 0; }

    /** The event buffer's rare refusals, for the details (both synths). */
    private static void eventBufferDetails(SynthTabModel m, boolean on, long timedOut, long other) {
        m.detail(EVENT_BUFFER_TITLE, stat("evbuf.limit", UiWords.NOT_PLAYED_REFUSED_AFTER_WAITING, on ? num(timedOut) : NONE, on && timedOut > 0).help(Help.EVBUF_LIMIT));
        m.detail(EVENT_BUFFER_TITLE, stat("evbuf.other", "Refused, other", on ? num(other) : NONE, on && other > 0).help(Help.EVBUF_OTHER));
    }

    // ------------------------------------------------------------------------------------------------ Sonivox

    static SynthTabModel sonivox(long[] st, int[] s, String bank, long queueSizeSet, int sdk) {
        return sonivox(st, s, bank, queueSizeSet, sdk, -1, null, 0);
    }

    /**
     * The Sonivox tab.
     * @param st {@link SynthMidiRoute#statistics()} (after {@link SynthStatsReset#apply}), or null when the synth is not open
     * @param s {@link SynthMidiRoute#settings()} (volume, voice limit, reverb on, preset, amount, build maximum, buffer, output, limiter)
     * @param bank name of the loaded sound bank, or null for the built-in sounds
     * @param queueSizeSet the queue size the user set, in messages, or -1 for none (the size in force is shown while the synth runs; when it is not running, the one set or 6,000)
     * @param sdk the Android version (decides which sound outputs exist)
     * @param liveRenderUs the rendering time of the latest buffers, microseconds per buffer (-1 = none yet)
     * @param eb {@link SynthMidiRoute#eventBuffer()} or null (the starting values)
     * @param fixedDelay {@link SynthMidiRoute#eventDelayBuffers()}
     */
    static SynthTabModel sonivox(long[] st, int[] s, String bank, long queueSizeSet, int sdk, long liveRenderUs, int[] eb, int fixedDelay) {
        return sonivox(st, s, bank, queueSizeSet, sdk, liveRenderUs, -1, eb, fixedDelay);
    }

    /**
     * The Sonivox tab, as above, with {@code livePermille}: the rendering time of the latest buffers as a share of the sound they
     * made, in thousandths ({@link SynthStatsReset#livePermille}; -1 = worked out from {@code liveRenderUs} and the average
     * length of a call, which is what the picture build and the tests give).
     */
    static SynthTabModel sonivox(long[] st, int[] s, String bank, long queueSizeSet, int sdk, long liveRenderUs, long livePermille, int[] eb, int fixedDelay) {
        final SynthTabModel m = new SynthTabModel();
        final boolean on = st != null && st.length >= SynthMidiRoute.STAT_COUNT;
        m.soundLine = bank != null ? "Sound bank: " + bank : "Sounds: built-in";
        if (!on) m.message = (outputIsSonivox ? "The synth is not running. Press Play to start it" : "The synth is not running. Choose \"Sonivox (Built-in)\" as the output and press Play")
                + "; the settings on this page are kept and used when it starts.";

        long rate = 22050, bufferFrames = 0, blocks = 0, buffers = 0, kind = 0, cap = 0, pend = 0;
        if (on) {
            rate = Math.max(1, st[SynthMidiRoute.STAT_SAMPLE_RATE]);
            bufferFrames = st[SynthMidiRoute.STAT_BUFFER_FRAMES];
            blocks = st[SynthMidiRoute.STAT_BLOCKS];
            buffers = st[SynthMidiRoute.STAT_BUFFERS];
            kind = st[SynthMidiRoute.STAT_SINK_KIND];
            cap = st[SynthMidiRoute.STAT_RING_CAPACITY];
            pend = st[SynthMidiRoute.STAT_RING_PENDING];
        }
        final double bufferMs = 1000.0 * bufferFrames / rate;
        final boolean made = on && buffers > 0 && blocks > 0 && bufferMs > 0;
        // a render call is not always one configured buffer (AAudio at the phone's own rate asks for 128 frames per call whatever
        // the Sound buffer), so the time of a call is judged against the length of the calls actually made
        final double callMs = made ? SynthStatsText.callMs(blocks, buffers, rate) : bufferMs;
        final String callWord = SynthStatsText.callWord(callMs, bufferMs);
        // (review P2-1): Render time and its red are the latest buffers as a share of the sound they made, not of the
        // average call length since the reset (a mix of two lengths after a Sound buffer, Output or Mode change mid-song)
        final double liveShare = !made ? -1 : (livePermille >= 0 ? livePermille : (liveRenderUs >= 0 ? liveRenderUs / callMs : -1));   // thousandths
        final double audioUs = made ? blocks * 128.0 * 1000000.0 / rate : 0;   // the sound made since the reset, microseconds
        final boolean timed = on && st[SynthMidiRoute.STAT_TIMED_EVENTS] != 0;
        final String sinkName = kind == 2 ? "AAudio" : (kind == 1 ? "OpenSL ES" : "unknown");

        // ---- VOICES: the limit (editable) and what sounds, one row
        int voiceMax = Math.max(1, s[5]);
        final long stolen = on ? st[SynthMidiRoute.STAT_NOTES_STOLEN] : 0;
        m.groups.add(new Group(TITLES[0])
                .row(number("voices.limit", UiWords.VOICE_LIMIT, Math.max(1, Math.min(s[1], voiceMax)), 1, voiceMax, Math.min(SynthMidiRoute.DEFAULT_VOICES, voiceMax), String.valueOf(voiceMax)).help(Help.VOICE_LIMIT),
                        stat("voices.sounding", UiWords.SOUNDING, on ? soundingText(st) : NONE).help(Help.SOUNDING),
                        stat("voices.peak", UiWords.MOST_AT_ONCE, on ? num(st[SynthMidiRoute.STAT_PEAK_VOICES]) : NONE).help(Help.MOST_VOICES),
                        stat("voices.stolen", UiWords.NOTES_STOLEN, on ? num(stolen) : NONE).help(Help.STOLEN))
                // Voices per key and Automatic voice limit side by side (they were two lone boxes of
                // different widths under each other); right after Voice limit; s[16] = 1 on (off by default)
                .row(sameKeyCell(s.length > 11 ? s[11] : 0), autoVoicesCell(s.length > 16 && s[16] != 0)));

        // ---- SOUND: reverb, buffer, output and fixed delay (all editable)
        int bufferIndex = 0;
        for (int i = 0; i < SynthMidiRoute.BUFFER_SCALES.length; i++) if (SynthMidiRoute.BUFFER_SCALES[i] == s[6]) bufferIndex = i;
        final String[] outNames = SynthTab.outputNames(sdk);
        final int[] outChoices = SynthTab.outputChoices(sdk);
        int outIndex = 0, shownOut = SynthTab.effectiveOutput(s[7], sdk), defOut = 0;
        for (int i = 0; i < outChoices.length; i++) { if (outChoices[i] == shownOut) outIndex = i; if (outChoices[i] == SynthTab.defaultOutput(sdk)) defOut = i; }
        Cell reverbAmount = number("reverb.amount", "Amount (%)", s[4], 0, 100, -1, "100").help(Help.REVERB_AMOUNT);
        reverbAmount.dim = s[2] == 0;
        final int modeSetting = s.length > 9 ? s[9] : 0;
        final int modeIndex = SynthTab.modeIndex(modeSetting, shownOut), modeDefault = SynthTab.modeIndex(0, shownOut);
        Cell bufferCell = choice("sound.buffer", UiWords.SOUND_BUFFER, bufferChoices(), bufferIndex, 0, "Largest (139ms; 139ms in use)").help(Help.BUFFER);
        Cell mode = choice("sound.mode", "Mode", SynthTab.MODE_NAMES, modeIndex, modeDefault, "Lowest delay, no FX (effects on)").help(Help.MODE);
        if (on && st != null && st.length > SynthMidiRoute.STAT_EFFECTS_GRANTED && st[SynthMidiRoute.STAT_EFFECTS_GRANTED] >= 0) {
            final boolean granted = st[SynthMidiRoute.STAT_EFFECTS_GRANTED] == 1;
            if (granted != (modeIndex == 0)) mode.value = SynthTab.MODE_NAMES[modeIndex] + (granted ? " (effects on)" : " (effects off)");
        }
        // with effects Android keeps a longer queue of its own: show the delay really in use, as the Output row does
        if (on && st != null && st.length > SynthMidiRoute.STAT_QUEUE_FRAMES && st[SynthMidiRoute.STAT_QUEUE_FRAMES] > 0) {
            final int inUseMs = Math.round(1000f * st[SynthMidiRoute.STAT_QUEUE_FRAMES] / 22050f);
            if (Math.abs(inUseMs - bufferDelayMs(SynthMidiRoute.BUFFER_SCALES[bufferIndex])) > 5)
                bufferCell.value = bufferChoices()[bufferIndex].replace("ms)", "ms; " + inUseMs + "ms in use)");
        }
        // "restarts sound" under the names of the settings whose change restarts the audio output (checked in SynthMidiRoute: setBufferScale,
        // setSoundOutput, setOutputMode and setEventDelayBuffers each end in applyOutputSettings(), which restarts a running output)
        bufferCell.note(UiWords.RESTARTS_SOUND);
        mode.note(UiWords.RESTARTS_SOUND);
        Cell output = choice("sound.output", UiWords.OUTPUT, outNames, outIndex, defOut, "OpenSL ES").help(Help.OUTPUT).note(UiWords.RESTARTS_SOUND);
        // Output, then Mode, on one line; each says all it can show, so the line does not change while a song plays
        output.mayShow("AAudio", "OpenSL ES", "AAudio (OpenSL ES)", "OpenSL ES (AAudio)", OUTPUT_STOPPED);
        mode.mayShow(SynthTab.MODE_NAMES[0], SynthTab.MODE_NAMES[1], SynthTab.MODE_NAMES[0] + " (effects off)", SynthTab.MODE_NAMES[1] + " (effects on)");
        if (on && !outNames[outIndex].equals(sinkName) && kind != 0) output.value = outNames[outIndex] + " (" + sinkName + ")";
        final boolean outputLost = on && st[SynthMidiRoute.STAT_OUTPUT_LOST] == 1;   //
        if (outputLost) { output.value = OUTPUT_STOPPED; output.problem = true; }
        m.groups.add(new Group(TITLES[1])
                .row(choice("reverb.type", UiWords.REVERB, SynthTab.reverbTypes(SynthMidiRoute.REVERB_PRESETS),
                                SynthTab.reverbIndex(s[2] != 0, s[3], SynthMidiRoute.REVERB_PRESETS.length), -1, "Large hall").help(Help.REVERB),
                        reverbAmount)
                // project decision and "16,000 HZ (FASTER, DULLER)" "are below each other rather
                // than beside each other"): the two sound choices side by side, right under Reverb (what the user changes most first);
                // s[14], s[15] = 1 while the Mono / 16,000 Hz build plays (automatic resolved)
                .row(speedCell(MONO_ID, UiWords.SONIVOX_MONO, Help.SPEED_MONO, s != null && s.length > 14 && s[14] > 0),
                        speedCell(RATE16K_ID, UiWords.SONIVOX_RATE16K, Help.SPEED_16K, s != null && s.length > 15 && s[15] > 0))
                // three editable boxes fill a phone's width, so a statistic beside them was squeezed to no width, its text
                // wrapped letter by letter and stretched the whole row (empty height under every box): the delay pair has its own row
                // its "Automatic" tick box beside the Sound buffer
                .row(bufferCell,
                        autoBufferCell(autoBuffer))
                .row(output, mode)
                // W4: the fixed delay is a list in milliseconds ("1 block, about 12 ms (default)"), worked out from the sound buffer chosen;
                // "Catch up evenly when behind" beside the fixed delay (on the same row now);
                // s[13]: % per second, above 0 = on (off by default)
                .row(choice("fixed.delay", UiWords.FIXED_DELAY, fixedDelayChoices(Math.max(1, s[6])), fixedDelay, SynthMidiRoute.DELAY_BUFFERS_DEFAULT,
                        "4 blocks, ~186ms").help(Help.FIXED_DELAY).note(UiWords.RESTARTS_SOUND),
                        evenCatchUpCell(s != null && s.length > 13 && s[13] > 0)));

        // ---- QUEUE: what arrives
        // the size is the synth's own queue in MESSAGES. While the synth runs the box shows the size really in force
        // a new size is applied at once, keeping the waiting messages).
        final long qLimit = on ? st[SynthMidiRoute.STAT_QUEUE_LIMIT] : 0;
        final long qNow = on ? st[SynthMidiRoute.STAT_QUEUE_PENDING] : 0;
        long shownSize = qLimit > 0 ? qLimit : (queueSizeSet > 0 ? queueSizeSet : SynthMidiRoute.QUEUE_DEFAULT);   // not running: the size that will be used at the start
        Cell queueSize = number("queue.size", "Size (messages)", shownSize, QUEUE_MIN, QUEUE_MAX, SynthMidiRoute.QUEUE_DEFAULT, String.valueOf(QUEUE_MAX)).help(Help.QUEUE_SIZE);
        final long queueDropped = on ? st[SynthMidiRoute.STAT_QUEUE_DROP_FULL] + st[SynthMidiRoute.STAT_QUEUE_DROP_OLDEST] + st[SynthMidiRoute.STAT_QUEUE_DROP_LATE] : 0;
        final long full = on ? st[SynthMidiRoute.STAT_DROPPED_WRITES] : 0, stopped = on ? st[SynthMidiRoute.STAT_DROPPED_STOPPED] : 0;
        final long droppedAll = full + queueDropped;
        // (review LOADGRP P3-1): both boxes stay on the page for the whole song, like the LOAD group's (they used to be
        // added only while a size waited or something was dropped, so they came and went and the whole page was built again)
        final long noOutput = on ? st[SynthMidiRoute.STAT_NO_OUTPUT_DROPS] : 0;   
        // the size is applied at once now, so the "Size (not applied yet)" box is gone
        // (project decision of 12-14: keep "the original grid layout intention"; the lead: pair lone cards): Size and
        // Fill, then the two Not played counts side by side, so "Not played, no sound output" no longer stretches alone
        Group queueGroup = new Group(TITLES[2])
                .row(queueSize,
                        stat("queue.fill", "Fill", on ? (qLimit > 0 ? pct(Math.min(qNow, qLimit), qLimit) : "0.0 %") : NONE).help(Help.QUEUE_FILL));
        queueGroup.row(stat("queue.full", UiWords.NOT_PLAYED, on ? num(droppedAll) : NONE, droppedAll > 0).help(Help.QUEUE_DROPPED),
                stat("queue.nooutput", UiWords.NOT_PLAYED_NO_OUTPUT, on ? num(noOutput) : NONE, noOutput > 0).help(Help.NO_OUTPUT_DROPPED));
        m.groups.add(queueGroup);

        // ---- LOAD: the rendering time (live and the longest buffer), then does it keep up
        final long slow = on ? st[SynthMidiRoute.STAT_SLOW_BUFFERS] : 0, underruns = on ? st[SynthMidiRoute.STAT_UNDERRUNS] : 0;
        final long errors = on ? st[SynthMidiRoute.STAT_ERRORS] : 0, late = on ? st[SynthMidiRoute.STAT_LATE_EVENTS] : 0;
        final long shed = on ? st[SynthMidiRoute.STAT_VOICES_SHED] : 0;
        boolean longProblem = made && st[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] >= 1000;   // a call that took longer than itself
        Cell now = stat("render.now", UiWords.RENDER_TIME, liveShare >= 0 ? pct(liveShare, 1000.0) : (on ? "none yet" : NONE),
                liveShare >= 1000.0).big().help(Help.RENDER_NOW);
        final String slowest = made ? SynthStatsText.slowestPercent(st) : (on ? "none yet" : NONE);
        // every LOAD box stays on the page for the whole song (showed Slowest block, the relief, Cut short
        // and Errors only while they were a problem: they flashed in and out as the figures changed and the page jumped)
        Cell max = stat("render.max", UiWords.SLOWEST_BLOCK, slowest, longProblem).big().help(Help.RENDER_MAX);
        m.groups.add(new Group(TITLES[3])
                .row(now, max)
                .row(stat("load.late", UiWords.SLOW_BLOCKS, on ? PairText.of(num(slow), num(buffers)) : NONE, slow > 0).help(Help.LATE_BUFFERS),
                        // AAudio and OpenSL ES both give a count, so -1 only means "no output open just now" (being opened, or lost
                        // and retried): a dash, the box keeps its place
                        stat("load.android", UiWords.SOUND_GAPS, on && underruns >= 0 ? num(underruns) : NONE, underruns > 0).help(Help.LATE_AUDIO),
                        stat("load.midi", UiWords.LATE_MESSAGES, !on ? NONE : (!timed ? "not timed" : (late > 0 ? PairText.worst(num(late), ms(st[SynthMidiRoute.STAT_LATE_MAX_US])) : "0")), timed && late > 0).help(Help.LATE_MIDI))
                // how late the sound is now; no output open (no gap count): nothing plays, so a dash
                .row(stat("load.lateness", UiWords.LATENESS, !on || underruns < 0 ? NONE : (!timed ? "not timed" : SynthStatsText.lateNow(st)), on && underruns >= 0 && timed && st[SynthMidiRoute.STAT_LATE_NOW_US] > 0).help(Help.LATENESS),
                        stat("load.shed", UiWords.CUT_SHORT, on ? num(shed) : NONE, shed > 0).help(Help.SHED),
                        stat("load.errors", "Errors", on ? num(errors) : NONE, errors > 0).help(Help.ERRORS)));
        // (decision 12): the figures of the status line at the top, the same ones these boxes show
        if (on) {
            final SynthStatusLine.Reading r = m.status;
            r.known = true;
            r.renderBox = "render.now";
            r.renderOver = liveShare >= 1000.0;
            r.slowBlocks = slow;
            r.gaps = underruns;   // (-1: no output open just now)
            r.late = timed ? late : -1;
            r.outputLost = outputLost;
            r.noOutputDrops = noOutput;
            r.busyHeldMs = st[SynthMidiRoute.STAT_EVBUF_WAIT_US] / 1000;
            r.bufferFull = st[SynthMidiRoute.STAT_EVBUF_WHEN_FULL] == SynthMidiRoute.FULL_WAIT && st[SynthMidiRoute.STAT_EVBUF_SIZE] > 0
                    && st[SynthMidiRoute.STAT_EVBUF_FILL] >= st[SynthMidiRoute.STAT_EVBUF_SIZE];
            r.mixHeldMs = st.length > SynthMidiRoute.STAT_RW_HELD_US ? st[SynthMidiRoute.STAT_RW_HELD_US] / 1000 : -1;
        }

        // ---- EVENT BUFFER (the two Drop-mode breakdowns, Oldest dropped and Note-offs kept, are in the details)
        final Group evGroup = eventBufferGroup(on ? st : null, SynthMidiRoute.STAT_EVBUF_SIZE, eb, m);
        // "Stop and jump" (project decision "Advanced settings to add" item 5), last row of the group as in the companion; s[10]: 1 cut, 0 fade
        // "Keep each audio block on time" was a lone box on its own row; it shares the last row with
        // "Stop and jump" (both say how the audio blocks behave), so no box of the group stands alone at an odd width
        Cell keepCell = null;
        for (java.util.Iterator<java.util.List<Cell>> it = evGroup.rows.iterator(); it.hasNext(); ) {
            final java.util.List<Cell> r = it.next();
            if (r.size() == 1 && KEEP_BLOCK_ID.equals(r.get(0).id)) { keepCell = r.get(0); it.remove(); }
        }
        final Cell stopCell = choice(STOP_FADE_ID, UiWords.STOP_AND_JUMP, UiWords.STOP_AND_JUMP_CHOICES, s != null && s.length > 10 && s[10] == 0 ? 1 : 0,
                UiWords.STOP_AND_JUMP_DEFAULT, UiWords.STOP_AND_JUMP_CHOICES[1]).help(Help.STOP_FADE);
        // (the pair sits right after "When full", so the group's settings come before its figures, not under them)
        final java.util.List<Cell> stopRow = new java.util.ArrayList<Cell>();
        stopRow.add(stopCell);
        if (keepCell != null) stopRow.add(keepCell);
        int stopAt = evGroup.rows.size();
        for (int r = 0; r < evGroup.rows.size(); r++) if (!evGroup.rows.get(r).isEmpty() && "evbuf.full".equals(evGroup.rows.get(r).get(0).id)) stopAt = r + 1;
        evGroup.rows.add(stopAt, stopRow);
        m.groups.add(evGroup);
        // "Lets put them under Performance."): the PERFORMANCE group, after EVENT BUFFER; s[12]: 1 on (the default is off)
        final boolean fast = s != null && s.length > 12 && s[12] != 0;
        final Cell fastRelease = choice(FAST_RELEASE_ID, UiWords.FAST_RELEASE, new String[] { "Off", "On" }, fast ? 1 : 0, -1, "Off").help(Help.FAST_RELEASE);
        fastRelease.tick = true;
        fastRelease.checkOnly = true;
        fastRelease.ticked = fast;
        m.groups.add(new Group(TITLES[5]).row(fastRelease));

        // ---- NOT PLAYED
        final long dropped = on ? st[SynthMidiRoute.STAT_NOTES_DROPPED] : 0, none = on ? st[SynthMidiRoute.STAT_NO_INSTRUMENT] : 0;
        m.groups.add(new Group(TITLES[6])
                .row(stat("np.notstarted", "Not started", on ? num(dropped) : NONE, dropped > 0).help(Help.NOT_STARTED),
                        stat("np.nobank", "Not in bank", on ? num(st[SynthMidiRoute.STAT_DLS_MISSING]) : NONE).help(Help.NOT_IN_BANK),
                        stat("np.novariation", "No variation", on ? num(st[SynthMidiRoute.STAT_BANK_FALLBACKS]) : NONE).help(Help.NO_VARIATION),
                        stat("np.nosound", "No sound", on ? num(none) : NONE, none > 0).help(Help.NO_SOUND)));
        // project decision and "move LOAD up ...
        // viewable at the same time as the level meter and/or the voices group"): what is watched and changed most first (VOICES,
        // LOAD), then the sound settings, what was not played, and the advanced event-timing settings last
        orderGroups(m.groups, TITLES[0], TITLES[3], TITLES[1], TITLES[2], TITLES[6], TITLES[4], TITLES[5]);

        // ---- details (decision 11): in parts that follow the page's groups, then MIDI In and About the synth
        final String pV = TITLES[0], pS = TITLES[1], pQ = TITLES[2], pL = TITLES[3];
        final long clippedSamples = on ? st[SynthMidiRoute.STAT_CLIP_SAMPLES] : 0, lv = on ? st[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] : 0;
        // SOUND: the output and its delays, then clipping and the limiter
        long cf = on ? st[SynthMidiRoute.STAT_CALLBACK_FRAMES] : 0, qf = on ? st[SynthMidiRoute.STAT_QUEUE_FRAMES] : 0;
        long db = on ? st[SynthMidiRoute.STAT_DELAY_BUFFERS] : 0, outUs = on ? st[SynthMidiRoute.STAT_OUT_LATENCY_US] : -1, inNotes = on ? st[SynthMidiRoute.STAT_MIDI_IN_NOTES] : 0;
        m.detail(pS, stat("d.rate", "Sample rate", on ? num(rate) + " Hz" : NONE));
        m.detail(pS, stat("d.audiobuffers", "Audio buffers", on ? st[SynthMidiRoute.STAT_BUFFER_COUNT] + " x " + FastFormat.fixed(bufferMs, 1) + " ms" : NONE));
        if (on && kind != 0) {   // (kind 0: no output seen yet, so nothing is known about what it gives)
            bufferNever = cf <= 0 && qf <= 0;
            SynthTabText.delayNever = kind == 1 && outUs < 0 && inNotes == 0;   // only AAudio measures the delay to the speaker, and MIDI In needs it
        }
        final boolean delayNever = SynthTabText.delayNever;
        if (!bufferNever) m.detail(pS, stat("d.buffer", "Sound buffer in use", !on ? NONE : ((cf > 0 ? num(cf) + " frames per callback" : "") + (cf > 0 && qf > 0 ? ", " : "")
                        + (qf > 0 ? num(qf) + " queued (" + FastFormat.fixed(1000.0 * qf / rate, 1) + " ms)" : ""))).wide());
        m.detail(pS, stat("d.queuedelay", "Queue delay", on ? FastFormat.fixed(st[SynthMidiRoute.STAT_QUEUE_TENTHS_MS] / 10.0, 0) + " ms" : NONE).help(Help.QUEUE_DELAY));
        if (!delayNever) m.detail(pS, stat("d.tospeaker", "Delay to the speaker", !on ? NONE : (outUs >= 0 ? ms(outUs) + " (measured)" : "not measured yet")).wide());
        m.detail(pS, stat("d.delaysetting", "Fixed delay in use", !on ? NONE : (db == 0 ? "none" : num(db) + (db == 1 ? " block" : " blocks"))));
        m.detail(pS, stat("d.timing", "Note timing", !on ? NONE : (timed ? "arrival time + fixed " + ms(st[SynthMidiRoute.STAT_EVENT_DELAY_US]) : "start of the next audio buffer")).wide());
        m.detail(pS, stat("d.stream", "Output stream", !on ? NONE : (st[SynthMidiRoute.STAT_STREAM_RATE] > 0 ? num(st[SynthMidiRoute.STAT_STREAM_RATE]) + " Hz" + (st[SynthMidiRoute.STAT_NATIVE_RATE] != 0 ? " (converted)" : "") + ", " : "")
                + (st[SynthMidiRoute.STAT_LOW_LATENCY] != 0 ? "low-latency path" : "normal path")).wide());
        long session = on ? st[SynthMidiRoute.STAT_SESSION_ID] : 0;
        m.detail(pS, stat("d.eq", "Equalizer apps", !on ? NONE : (st.length > SynthMidiRoute.STAT_EFFECTS_GRANTED
                ? SynthStatsText.equalizerText(session, kind, st[SynthMidiRoute.STAT_EFFECTS_GRANTED], st[SynthMidiRoute.STAT_OUTPUT_MODE], st[SynthMidiRoute.STAT_SOUND_OUTPUT])
                : SynthStatsText.equalizerText(session, kind, -1, 0, 0))).wide());
        m.detail(pS, stat("d.clipsamples", "Clipped samples", on ? num(clippedSamples) : NONE, clippedSamples > 0));
        m.detail(pS, stat("d.clipmax", "Highest clip", !on ? NONE : (lv > 1000 ? "+" + FastFormat.fixed(20.0 * Math.log10(lv / 1000.0), 1) + " dB" : "none"), lv > 1000));
        m.detail(pS, stat("d.limited", UiWords.LIMITED_BLOCKS, on ? num(st[SynthMidiRoute.STAT_LIMITED_BLOCKS]) : NONE));
        // QUEUE: the synth's own queue (the figures of the QUEUE box in detail) and what it dropped in the Drop modes, with the
        // releases (note-offs, pedal up, all notes off) apart from the note-ons; then what came in and what went to the synth
        m.detail(pQ, stat("d.q.pending", "Waiting past their time", on ? PairText.of(num(qNow), num(qLimit) + " messages") : NONE).help(Help.QUEUE_NOW));
        m.detail(pQ, stat("d.q.peak", "Most waiting", on ? num(st[SynthMidiRoute.STAT_QUEUE_PEAK]) + " messages" : NONE).help(Help.QUEUE_MOST));
        m.detail(pQ, queueDropCell("d.q.full", UiWords.NOT_PLAYED_SYNTH_QUEUE_FULL, on ? st : null, SynthMidiRoute.STAT_QUEUE_DROP_FULL));
        m.detail(pQ, queueDropCell("d.q.oldest", "Queue dropped, oldest", on ? st : null, SynthMidiRoute.STAT_QUEUE_DROP_OLDEST));
        m.detail(pQ, queueDropCell("d.q.late", "Queue dropped, too late", on ? st : null, SynthMidiRoute.STAT_QUEUE_DROP_LATE));
        m.detail(pQ, stat("d.q.lateLimit", "Lateness limit", on ? (st[SynthMidiRoute.STAT_LATE_DROP_MS] > 0 ? num(st[SynthMidiRoute.STAT_LATE_DROP_MS]) + " ms" : "off") : NONE));
        m.detail(pQ, stat("d.stopped", UiWords.NOT_PLAYED_WHILE_STOPPED, on ? num(stopped) : NONE, stopped > 0).help(Help.DROPPED_STOPPED));
        m.detail(pQ, stat("d.received", "Received", on ? bytes(st[SynthMidiRoute.STAT_BYTES_IN]) : NONE).help(Help.RECEIVED));
        m.detail(pQ, stat("d.given", "Given to Sonivox", on ? bytes(st[SynthMidiRoute.STAT_BYTES_RENDERED]) : NONE).help(Help.GIVEN));
        m.detail(pQ, stat("d.discarded", "Discarded on Stop or jump", on ? bytes(st[SynthMidiRoute.STAT_DISCARDED_BYTES]) : NONE).help(Help.DISCARDED).wide());
        // LOAD: the averages and the parts of the work, then copies of the page's problem figures (counted on the page, not twice)
        m.detail(pL, stat("d.time", UiWords.RENDER_TIME_AVERAGE, made ? pct(st[SynthMidiRoute.STAT_RENDER_US], audioUs) + " (" + FastFormat.fixed(st[SynthMidiRoute.STAT_RENDER_US] / 1000.0 / buffers, 1)
                + " ms of " + FastFormat.fixed(callMs, 1) + " ms per " + callWord + ")" : (on ? "no audio yet" : NONE)).wide());
        m.detail(pL, stat("d.slowest", UiWords.SLOWEST_BLOCK, slowest, longProblem).help(Help.RENDER_MAX).onPage(true));
        // what was true at each sound gap (the output's own under-runs; here "slow block" or "output ran dry")
        if (!on || st.length > SynthMidiRoute.STAT_LAST_GAP_REASON) m.detail(pL, stat("d.gapwhy", UiWords.SOUND_GAP_REASON, !on ? NONE
                : gapReasonText(st[SynthMidiRoute.STAT_GAPS_SLOW], 0, st[SynthMidiRoute.STAT_GAPS_DRY], (int) st[SynthMidiRoute.STAT_LAST_GAP_REASON])).help(Help.GAP_WHY_SONIVOX).wide());
        m.detail(pL, stat("d.parse", "Parsing MIDI", made ? ms(st[SynthMidiRoute.STAT_DRAIN_US] / blocks) + " per block average, " + ms(st[SynthMidiRoute.STAT_MAX_DRAIN_US]) + " longest" : (on ? "no audio yet" : NONE)).wide());
        m.detail(pL, stat("d.mix", "Mixing voices", made ? ms(st[SynthMidiRoute.STAT_MIX_US] / blocks) + " per block average" : (on ? "no audio yet" : NONE)).wide());
        m.detail(pL, stat("d.shed", UiWords.CUT_SHORT, on ? num(shed) : NONE, shed > 0).help(Help.SHED).onPage(true));
        m.detail(pL, stat("d.errors", "Errors", on ? num(errors) : NONE, errors > 0).help(Help.ERRORS).onPage(true));
        // EVENT BUFFER: the rare refusals (with Oldest dropped and Note-offs kept from eventBufferGroup)
        eventBufferDetails(m, on, on ? st[SynthMidiRoute.STAT_EVBUF_TIMED_OUT] : 0, on ? st[SynthMidiRoute.STAT_EVBUF_OTHER] : 0);
        // MIDI IN (the whole part is left out when the output never measures it, OpenSL ES)
        if (!delayNever) {
        m.detail(SynthTabModel.PART_MIDI_IN, stat("d.midiin", "MIDI In latency", !on ? NONE : (inNotes > 0 ? ms(st[SynthMidiRoute.STAT_MIDI_IN_AVERAGE_US]) + " average of " + num(inNotes) + " notes"
                : "no MIDI In note yet")).wide());
        m.detail(SynthTabModel.PART_MIDI_IN, stat("d.midiinrange", "MIDI In range", inNotes > 0 ? ms(st[SynthMidiRoute.STAT_MIDI_IN_BEST_US]) + " to " + ms(st[SynthMidiRoute.STAT_MIDI_IN_WORST_US]) + ", last " + ms(st[SynthMidiRoute.STAT_MIDI_IN_LAST_US]) : NONE).wide());
        m.detail(SynthTabModel.PART_MIDI_IN, stat("d.midiinstages", "MIDI In stages (last)", inNotes > 0 ? ms(st[SynthMidiRoute.STAT_MIDI_IN_ENGINE_US]) + " + " + ms(st[SynthMidiRoute.STAT_MIDI_IN_BLOCK_US])
                + " + " + ms(st[SynthMidiRoute.STAT_MIDI_IN_SPEAKER_US]) : NONE).wide());
        }
        // ABOUT THE SYNTH
        long ver = on ? st[SynthMidiRoute.STAT_LIBRARY_VERSION] : 0;
        m.detail(SynthTabModel.PART_ABOUT, stat("d.version", "Synth", !on ? NONE : "Sonivox (EAS) " + ((ver >> 24) & 255) + "." + ((ver >> 16) & 255) + "." + ((ver >> 8) & 255) + "." + (ver & 255)).wide());
        // the build's most voices is a fact about the synth, so it is in ABOUT THE SYNTH (was in VOICES)
        m.detail(SynthTabModel.PART_ABOUT, stat("d.voicesmax", "Voice limit allowed", on ? "up to " + num(st[SynthMidiRoute.STAT_MAX_VOICES]) : NONE));
        m.collectAlerts();
        return m;
    }

    // ------------------------------------------------------------------------------------------------ BASSMIDI

    private static String dbText(double db) { return db <= -119.5 ? "-- dB" : FastFormat.fixed(db, 1) + " dB"; }

    /**
     * (project decision of 12-23): a box or line that could only say "not counted" is left out. What the running
     * output was last seen never to give; kept while the synth is stopped, so the page does not change at every Stop and Play.
     */
    static volatile boolean bufferNever, delayNever;

    /** What the BASSMIDI box measures: the sound rendered ahead of the speaker, as a share of the amount the renderer aims to keep ahead. */
    static final String BUFFER_FILL_CAPTION = "Ahead (of target)";

    /** The line under the sound bank buttons: nothing while a remembered bank loads with no synth as the output, else the bank. */
    static String bankLine(int kind, boolean busy, String bankName) {
        if (kind == SynthTab.NONE && busy) return "";
        if (busy) return "Loading the sound bank...";
        return bankName != null ? "Sound bank: " + bankName : "Sounds: built-in";
    }

    private static String pctText(double p) { return FastFormat.fixed(p, 1) + " %"; }

    private static String msText(double v) { return FastFormat.fixed(v, 1) + " ms"; }

    /** The event buffer's group for the BASSMIDI companion (same ids and captions as the built-in synth's; read-only there). */
    static Group bassEventBufferGroup(CompanionSynthModel c, boolean on) {
        final boolean rep = on && c.eventBufferReported;
        final String how = !rep ? NONE : (c.evWait ? "Wait" : "Drop");
        return new Group(EVENT_BUFFER_TITLE)
                .row(stat("evbuf.size", "Size", rep ? num(c.evSize) : NONE).help(Help.EVBUF_SIZE),
                        stat("evbuf.full", "When full", how).help(Help.EVBUF_FULL),
                        stat("evbuf.thread", "Emptied by", !rep ? NONE : (c.evAudioThread ? "Audio thread" : "Own thread")).help(Help.EVBUF_THREAD))
                .row(stat("evbuf.fill", "Waiting", rep ? num(c.evFill) + (c.evSize > 0 ? " (" + pct(c.evFill, c.evSize) + ")" : "") : NONE).help(Help.EVBUF_FILL),
                        stat("evbuf.peak", "Most waiting", rep ? num(c.evPeak) : NONE).help(Help.EVBUF_PEAK),
                        stat("evbuf.dropped", UiWords.NOT_PLAYED, rep ? num(c.evDropped) : NONE, rep && c.evDropped > 0).help(Help.EVBUF_DROPPED))
                .row(stat("evbuf.wait", "Player waited", rep ? (c.evWaited > 0 ? PairText.longest(num(c.evWaited) + " x, " + msText(c.evWaitTotalMs), msText(c.evWaitMaxMs)) : "never") : NONE).help(Help.EVBUF_WAIT));
    }

    /** "73 %" (messages in flight over the send limit), or the placeholder while no limit is in force. */
    static String sendLimitUsed(HeldFigures f) { final int p = f.usedPercent(); return p < 0 ? NONE : p + " %"; }

    /** "12 x, 340 ms" over "longest 52 ms"; "never". Only for figures that are {@link HeldFigures#counted}: else the line is left out. */
    static String heldBySendLimit(HeldFigures f) {
        final String t = f.sendWaits > 0 ? PairText.longest(num(f.sendWaits) + " x, " + num(f.sendMs) + " ms", num(f.sendLongestMs) + " ms") : "never";
        return f.sendHeldNow ? "holding now\n" + t : t;
    }

    /** "3 x, 120 ms"; "never" (only for counted figures, as above). {@code holdingNow}: the busy-synth hold is running. */
    static String heldByBusySynth(HeldFigures f, boolean holdingNow) {
        final String t = f.busyWaits > 0 ? num(f.busyWaits) + " x, " + num(f.busyMs) + " ms" : "never";
        return holdingNow ? "holding now\n" + t : t;
    }

    static SynthTabModel bass(CompanionSynthModel c) { return bass(c, -1); }

    /**
     * The BASSMIDI tab, from {@link CompanionSynthModel}. {@code mostVoices}: the most voices seen sounding since the last reset
     * ({@link SynthStatsReset#bassMostVoices}; -1 = the current figure). The companion has no control channel yet, so every box
     * is read-only; its settings are changed in the companion app ("BASSMIDI settings / Open app").
     */
    static SynthTabModel bass(CompanionSynthModel c, long mostVoices) { return bass(c, mostVoices, -1); }

    /**
     * As above, with {@code worstPercent}: the slowest block seen since the last reset ({@link SynthStatsReset#bassWorstPercent};
     * -1 = the companion's latest report only).
     */
    static SynthTabModel bass(CompanionSynthModel c, long mostVoices, double worstPercent) {
        // the same companion model (the reader hands out the same object until something changed) and the same
        // "most voices" give the same texts: the model built last time is returned (about sixty texts not built again)
        final BassMemo memo = lastBass;
        if (c != null && memo != null && memo.in == c && memo.most == mostVoices && memo.worst == worstPercent) return memo.out;
        final SynthTabModel built = buildBass(c, mostVoices, worstPercent);
        if (c != null) lastBass = new BassMemo(c, mostVoices, worstPercent, built);
        return built;
    }

    private static final class BassMemo {
        final CompanionSynthModel in; final long most; final double worst; final SynthTabModel out;
        BassMemo(CompanionSynthModel in, long most, double worst, SynthTabModel out) { this.in = in; this.most = most; this.worst = worst; this.out = out; }
    }
    private static volatile BassMemo lastBass;

    private static SynthTabModel buildBass(CompanionSynthModel c, long mostVoices, double worstPercent) {
        final SynthTabModel m = new SynthTabModel();
        m.bass = true;
        final boolean on = c != null && c.available;
        final boolean v2 = on && c.extended, v4 = on && c.v4;
        if (c == null) c = CompanionSynthModel.from(null, false, -1);
        m.message = on ? "" : c.message;
        m.soundLine = !on ? "Soundfonts: set in the MIDIBottleneck Synth app"
                : (!v2 ? "Soundfonts: set in the MIDIBottleneck Synth app (an older version of it, only the basic figures)"
                : (c.fontsLoading ? "Loading the soundfonts..." + (c.samplesLoading > 0 ? " (" + num(c.samplesLoading) + " samples)" : "")
                : (c.fontsReady ? "Soundfonts: " + c.fontsLoaded + " loaded" + (c.fontLoadMs > 0 ? " in " + num(c.fontLoadMs) + " ms" : "")
                        + (c.fontsFailed > 0 ? ", " + c.fontsFailed + " refused" : "")
                : (c.fontsEnabled == 0 ? "Soundfonts: none switched on in the MIDIBottleneck Synth app" : "Soundfonts: not loaded yet"))));
        if (on) {
            m.levelAvailable = v2; m.outLevel = Math.pow(10, c.peakOutDb / 20.0); m.preLimiter = Math.pow(10, c.peakDb / 20.0); m.clippedBlocks = c.clippedBlocks;
            m.limiterOn = c.limiterOn; m.limiterDb = c.limiting ? c.limiterReductionDb : 0;
        }
        // (design Q4 A): the companion's volume and Limiter, read-only, as one line under the meter (they were boxes in SOUND)
        if (v2) m.volumeLine = "Volume " + num(c.volumePercent) + " % \u00b7 Limiter "
                + (c.limiterOn ? (c.limiting ? "limiting " + FastFormat.fixed(c.limiterReductionDb, 1) + " dB" : "on") : "off") + " (set in the MIDIBottleneck Synth app)";

        // ---- VOICES: sounding and the limit in one box; the most at once is the largest "sounding" seen
        final long most = mostVoices >= 0 ? Math.max(mostVoices, on ? c.voices : 0) : (on ? c.voices : 0);
        m.groups.add(new Group(TITLES[0])
                .row(stat("voices.sounding", UiWords.SOUNDING, on ? PairText.slash(withLimitNow(c.voices, c.voiceLimitNow), c.voiceLimit > 0 ? num(c.voiceLimit) : "no limit") : NONE).help(Help.BASS_SOUNDING),
                        stat("voices.peak", UiWords.MOST_AT_ONCE, on ? num(most) : NONE).help(Help.BASS_MOST)));

        // ---- SOUND (set in the companion app)
        if (v2 || !on) {
            m.groups.add(new Group(TITLES[1])
                    .row(stat("sound.buffer", "Sound buffer", on ? num(c.bufferMs) + " ms" : NONE).help(Help.BASS_BUFFER),
                            stat("sound.latency", "Device latency", on ? num(c.deviceLatencyMs) + " ms" : NONE).help(Help.BASS_LATENCY),
                            stat("sound.clipped", UiWords.CLIPPED_BLOCKS, on ? num(c.clippedBlocks) : NONE, on && c.clippedBlocks > 0)));
        }

        // ---- QUEUE
        Group queue = new Group(TITLES[2]);
        // in Wait mode the limit is the app's hard maximum (the player's own send limit stops the music long before), so the
        // share stays small and is not the slowdown trigger; the captions say what the figure is (messages waiting for their time to play).
        final boolean waitMode = on && c.eventBufferReported && c.evWait;
        Cell qSize = stat("queue.size", waitMode ? "Size (hard limit)" : "Size", on ? (c.queueLimit > 0 ? num(c.queueLimit) : "no limit") : NONE).help(waitMode ? Help.BASS_QUEUE_SIZE_WAIT : Help.BASS_QUEUE_SIZE);
        Cell qFill = stat("queue.fill", waitMode ? UiWords.QUEUE_FILL_OF_HARD_LIMIT : UiWords.QUEUE_FILL, !on ? NONE : (c.queueLimit > 0 ? pctText(c.queueFillPercent) : num(c.queueDepth)) + (c.busy ? " (busy)" : ""), on && c.busy).help(waitMode ? Help.BASS_QUEUE_FILL_WAIT : Help.BASS_QUEUE_FILL);
        // in Wait mode a second line inside this box (no new box): how much of the player's send limit is used; the box is
        // tinted while the player is being held now (by the send limit or by a busy synth)
        if (on) qFill.held(c.holding || c.figures.sendHeldNow);
        if (waitMode && c.figures.counted) qFill.line2(UiWords.SEND_LIMIT_USED + " " + sendLimitUsed(c.figures));
        // (decision 11): in Wait mode the hard limit is a developer figure (the send limit acts long before it): in the details
        // only; Most waiting and Oldest waiting are in the details too
        qSize.hidden(waitMode);
        if (v2 || !on) queue.row(qSize, qFill, stat("queue.buffer", BUFFER_FILL_CAPTION, on ? pctText(c.bufferFillPercent) : NONE).help(Help.BASS_AHEAD));
        else queue.row(qSize, qFill);
        m.groups.add(queue);
        final String pQ = TITLES[2];
        if (waitMode) m.detail(pQ, stat("d.q.size", "Size (hard limit)", c.queueLimit > 0 ? num(c.queueLimit) : "no limit").help(Help.BASS_QUEUE_SIZE_WAIT));
        m.detail(pQ, stat("queue.most", "Most waiting", on ? num(c.queuePeak) : NONE));
        m.detail(pQ, stat("queue.age", "Oldest waiting", on ? num(c.queueAgeMs) + " ms" : NONE));
        if (on && c.keepBlockReported) m.detail(pQ, stat("queue.keep", UiWords.KEEP_BLOCK_ON_TIME, c.keepBlock ? "On" : "Off").help(Help.BASS_KEEP_BLOCK));   // an older companion: no line (no box only to say "not reported")

        // ---- LOAD: BASS's own live reading of the render time (status v4), the worst block, then does it keep up
        final String late = !on ? NONE : (c.late > 0 ? PairText.worst(num(c.late), msText(c.worstLateMs)) : "0");
        Cell renderNow = v4 ? stat("render.bass", UiWords.RENDER_TIME, (c.cpuLimitPercent > 0 ? PairText.limit(pctText(c.streamCpuPercent), c.cpuLimitPercent + " %") : pctText(c.streamCpuPercent)), c.cpuLimitPercent > 0 && c.streamCpuPercent >= c.cpuLimitPercent).big().help(Help.BASS_RENDER_NOW)
                : stat("render.bass", v2 ? UiWords.RENDER_TIME_AVERAGE : UiWords.RENDER_TIME, v2 ? pctText(c.renderAvgPercent) : (on ? pctText(c.cpuPercent) : NONE)).big().help(Help.BASS_RENDER_OLD);
        Group load = new Group(TITLES[3]);
        final String pL = TITLES[3];
        // (review P2-3, decided for the user): Slowest block is the largest the companion reported since the reset
        // (its own figure is the slowest block of its latest report only), as on the built-in synth; the status line still
        // follows the latest report (a slow block now)
        final double worst = on ? Math.max(worstPercent, c.renderPeakPercent) : 0;
        final boolean worstProblem = on && worst >= 100, reportOver = on && c.renderPeakPercent >= 100;
        // Slowest block stays beside Render time for the whole song (showed it only while over 100 %; the
        // companion's figure is the slowest block of its last report, so the box flashed in and out). The keep-up figures in the
        // order of the built-in synth's (Slow blocks, Sound gaps, Late messages), the delay on its own row
        load.row(renderNow, v2 || !on ? stat("render.max", UiWords.SLOWEST_BLOCK, on ? pctText(worst) : NONE, worstProblem).big().help(Help.BASS_WORST)
                : stat("load.cpu", "Synth CPU", pctText(c.cpuPercent)).big());
        final Cell lateCell = stat("load.late", UiWords.LATE_MESSAGES, late, on && c.late > 0).help(Help.BASS_LATE);
        final Cell gapsCell = stat("load.gaps", UiWords.SOUND_GAPS, on ? num(c.outputGaps) : NONE, on && c.outputGaps > 0);
        final Cell delayCell = stat("load.delay", "Delay", !on ? NONE : (v4 ? msText(c.latTotalMs) : (c.meanDelayMs == 0 && c.accepted == 0 ? "none yet" : msText(c.meanDelayMs)))).help(Help.BASS_DELAY);
        if (v2 || !on) {
            load.row(stat("load.slow", UiWords.SLOW_BLOCKS, on ? num(c.slowBlocks) : NONE, on && c.slowBlocks > 0), gapsCell, lateCell);
            load.row(delayCell);
        } else {
            load.row(gapsCell, lateCell, delayCell);
        }
        m.groups.add(load);
        // (decision 12): the figures of the status line at the top, the same ones these boxes show
        if (on) {
            final SynthStatusLine.Reading r = m.status;
            r.known = true;
            r.bass = true;
            r.renderBox = "render.bass";
            r.renderOver = v4 ? c.streamCpuPercent >= 100 : (v2 ? c.renderAvgPercent >= 100 : c.cpuPercent >= 100);   // what the Render time box shows
            r.peakOver = v2 && reportOver;
            r.slowBlocks = v2 ? c.slowBlocks : -1;
            r.gaps = c.outputGaps;
            r.late = c.late;
            r.companionBusy = c.busy;
            r.busyHoldNow = c.holding || c.figures.busyHeldNow;
            r.busyHeldMs = c.figures.counted ? c.figures.busyMs : -1;
            r.sendHeldNow = c.figures.sendHeldNow;
            r.sendHeldMs = c.figures.counted ? c.figures.sendMs : -1;
        }
        if (v2 || !on) m.detail(pL, stat("d.slowest", UiWords.SLOWEST_BLOCK, on ? pctText(worst) : NONE, worstProblem).help(Help.BASS_WORST).onPage(true));
        // what was true at each sound gap (the companion records it; an older companion does not report it)
        // (left out for an older companion, like the event buffer group: no box only to say "not reported")
        if (!on || c.gapReasonReported) m.detail(pL, stat("d.gapwhy", UiWords.SOUND_GAP_REASON, !on ? NONE : gapReasonText(c.gapsSlow, c.gapsLittle, c.gapsDry, c.lastGapReason)).help(Help.GAP_WHY_BASS).wide());

        // ---- EVENT BUFFER (an older companion without its figures: the group is left out rather than filled with "not reported")
        if (!on || c.eventBufferReported) m.groups.add(bassEventBufferGroup(c, on));

        // ---- details: in parts that follow the page's groups, then About the synth
        final String pS = TITLES[1], pE = EVENT_BUFFER_TITLE, pN = TITLES[6], pA = SynthTabModel.PART_ABOUT;
        // NOT PLAYED: the companion reports these as running counts; rarely above zero
        m.detail(pN, stat("np.dropped", UiWords.NOT_PLAYED, on ? num(c.dropped) : NONE, on && c.dropped > 0));
        m.detail(pN, stat("np.refused", "Refused", on ? num(c.refused) : NONE, on && c.refused > 0));
        m.detail(pN, stat("np.offs", "Lost note-offs", on ? num(c.lostNoteOffs) : NONE, on && c.lostNoteOffs > 0));
        if (v2 || !on) m.detail(pN, stat("np.restored", "State re-applied", on ? num(c.stateRestored) : NONE));
        // EVENT BUFFER: the rare refusals, then the two holds of the player's own sending, counted apart, and the companion's own count
        if (on && c.eventBufferReported) eventBufferDetails(m, true, c.evTimedOut, c.evAborted);
        final boolean held = !on || c.figures.counted;   // the two lines are left out when the player has no such counters
        if (held) m.detail(pE, stat("held.send", UiWords.HELD_BY_SEND_LIMIT, !on ? NONE : heldBySendLimit(c.figures), false).wide().help(Help.HELD_BY_SEND_LIMIT));
        if (held) m.detail(pE, stat("held.busy", UiWords.HELD_BY_BUSY_SYNTH, !on ? NONE : heldByBusySynth(c.figures, c.holding), false).wide().help(Help.HELD_BY_BUSY_SYNTH));
        if (v2 || !on) m.detail(pE, stat("load.held", "Blocked by the synth", on ? num(c.blockedMs) + " ms" : NONE).help(Help.BASS_BLOCKED));
        // LOAD
        if (v4) {
            m.detail(pL, stat("d.renderavg", UiWords.RENDER_TIME_AVERAGE, v2 ? pctText(c.renderAvgPercent) : NONE));
            m.detail(pL, stat("d.stages", "Delay stages", msText(c.latQueueMs) + " until played + " + msText(c.latOutMs) + " to the speaker (estimate)").wide().help(Help.BASS_STAGES));
            m.detail(pL, stat("d.margin", "Live margin", msText(c.liveMarginMs)));
        }
        m.detail(pL, stat("d.cpu", "Synth CPU", on ? pctText(c.cpuPercent) : NONE));
        m.detail(pL, stat("d.busy", "Time spent making sound", on ? pctText(c.renderBusyPercent) : NONE));
        m.detail(pL, stat("d.error", "Error", !on ? NONE : (c.hasError() ? c.errorSentence : "none"), on && c.hasError()).wide());
        if (on && c.hasError()) m.detail(pL, stat("d.errordetail", "Error details", c.errorDetails.isEmpty() ? "none" : c.errorDetails).wide());
        // SOUND
        if (v2 || !on) {
            m.detail(pS, stat("d.rate", "Sample rate", on ? num(c.sampleRate) + " Hz" : NONE));
            m.detail(pS, stat("d.block", "Block", on ? num(c.blockFrames) + " frames" : NONE));
        }
        if (v2) {
            m.detail(pS, stat("d.ahead", "Buffer ahead", PairText.of(FastFormat.fixed(c.bufferAheadMs, 1), FastFormat.fixed(c.bufferTargetMs, 1) + " ms")).wide());
            m.detail(pS, stat("d.fixed", "Fixed delay", msText(c.fixedDelayMs)));
            m.detail(pS, stat("d.level", "Level (RMS)", dbText(c.levelDb)));
            m.detail(pS, stat("d.peakpre", UiWords.PEAK_BEFORE_LIMITER, dbText(c.peakDb)));
            m.detail(pS, stat("d.peakout", "Peak after limiter", dbText(c.peakOutDb)));
        }
        // QUEUE
        m.detail(pQ, stat("d.accepted", "Messages accepted", on ? num(c.accepted) : NONE));
        m.detail(pQ, stat("d.ready", "Ready events", on ? num(c.readyEvents) : NONE));
        // ABOUT THE SYNTH
        if (v2) m.detail(pA, stat("d.fonts", "Soundfonts (on / loaded / refused)", c.fontsEnabled + " / " + c.fontsLoaded + " / " + c.fontsFailed).wide());
        m.detail(pA, stat("d.state", "State", !on ? NONE : (c.fontsLoading ? "loading soundfonts" : (c.starting ? "starting" : "running"))
                + (c.asyncOn ? ", own render thread" : "") + (v2 && c.effectsOn ? ", effects on" : "") + (v2 && c.volumeBoost ? ", volume boost" : "")
                + (v2 && c.foreground ? ", app in front" : "") + (v2 && c.clockFallback ? ", clock fallback" : "")).wide());
        m.detail(pA, stat("d.age", "Status age", on ? num(c.ageMs) + " ms" : NONE));
        m.collectAlerts();
        return m;
    }

    // ------------------------------------------------------------------------------------------------ descriptions

    /**
     * The descriptions behind the help buttons. Style (shared with the companion's Advanced panel): the first block is one
     * plain-English line that says what it is; then at most three short blocks (what a high or low value means, what to do),
     * each a sentence or two; no internal names; units spelled as on the box.
     */
    /** What the Output box says while Android has taken the sound output away. */
    static final String OUTPUT_STOPPED = "Stopped by Android \u2014 retrying";

    static final class Help {
        private Help() { }
        static final String VOICE_LIMIT = "The most notes the synth plays at the same time.\n\nWhen a new note would go over the limit, a note is cut off to make room: at first the one heard least (counted under Notes stolen). \"Voice cutting\" in Advanced... changes the rule.\n\nA lower limit eases the load on a slow phone.\n\nValues above 16,384 are shown in orange and are extreme: the phone may fall behind, with crackles or late notes. They are for experiments.";
        static final String SAME_KEY = UiWords.VOICES_PER_KEY_HELP + "\n\nTakes effect with the next notes, also while playing.";   //
        static final String SOUNDING = "How many voices sound right now.\n\nOne note can use more than one voice.";
        static final String MOST_VOICES = "The most voices that sounded at once since the statistics were reset.";
        static final String STOLEN = "Notes that took over a sounding voice because the limit was reached.\n\nIf this grows, raise the limit (if the phone keeps up).";
        static final String REVERB = "The room sound added to the music.\n\nNone switches the reverb off.";
        static final String REVERB_AMOUNT = "How strong the reverb is, 0 to 100 %.\n\nHas no effect while Reverb is None.";
        static final String BUFFER = "How much sound is prepared ahead of the speaker.\n\nLarger can stop crackling on a busy phone; notes then sound a little later (the delay is in brackets). With effects, Android may keep a longer queue of its own; the delay really in use is then shown too.\n\nA playing synth restarts its sound output when you change this.";
        static final String AUTO_BUFFER = "Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to Largest. Each step stops the sound for a moment.\n\nIt never lowers the value; you can always set it yourself.\n\nA step that would give no more sound than Android already keeps ready is skipped. While \"Low latency while playing live\" is in use, the box does nothing.";
        static final String MODE = "Whether sound effects, such as an equalizer app, work on the synth.\n\nLow delay w/ effects: equalizer apps and other effects work; notes sound later (on some phones about a tenth of a second later).\nLowest delay, no FX: the shortest path to the speaker; effects are skipped. Some phones apply them anyway; the statistics show what happened.\n\nThe default is Low delay with effects. A playing synth restarts its sound output when you change this.";
        static final String OUTPUT = "The Android sound system the synth plays through.\n\nOpenSL ES is the older route (the only one before Android 8.1) and the default. Both can work with equalizer apps; see Mode. Only AAudio also tells equalizer apps that attach to one app's sound (such as Poweramp) about the synth's sound.\n\nIn brackets: what is really in use, when it differs.";
        static final String FIXED_DELAY = "File playback: every note waits this many audio buffers, so the notes keep their exact spacing.\n\nA larger delay is steadier but later. Live MIDI In never waits for it.";
        static final String QUEUE_SIZE = "The most MIDI messages that may wait past their time to play in the synth's own queue. Messages scheduled ahead do not count. The box shows the size really in use.\n\nIn the Drop choices of \"When full\", a message that finds more than this size waiting past its time is dropped by the chosen rule. In Wait nothing is dropped: the message waits in the event buffer.\n\nA new size is applied at once, also while a song plays; the messages already waiting are kept. Reset: 6,000 messages.";
        static final String NO_OUTPUT_DROPPED = "Messages dropped because Android had stopped the sound output.\n\nIn the Drop modes every such message is dropped, except the ones that release notes (note-offs, sustain pedal up, all notes off, a reset), which still go through while the event buffer has room; a release that finds it full is dropped too.\n\nIn Wait the music is held until the sound is back and nothing is lost, for at most the Wait limit; a message still waiting then is dropped and counted here.\n\nThis includes releases: they go in at once while the event buffer has room, and one that finds it full waits like any other message.\n\nOnly Stop, Pause and moving to another place in the song never wait: their releases that find the event buffer full are dropped. Live MIDI In waits at most 2 seconds in total, even with No limit.\n\nAt every message dropped while the sound output is stopped, a \"release every note\" is placed in the event buffer at that point, after everything sent before it.\n\nSo when the sound returns, every note that was sounding is released and none stays stuck, even if nothing more is sent (for example after Stop or at the end of the song).\n\nIn the rare case that the event buffer has no spare room even for that, every note is released when the sound is back, before the next message.";
        static final String QUEUE_FILL = "How full the synth's own queue is right now: messages waiting past their time to play (normally 0), not messages scheduled ahead.\n\nNear 100 %, new MIDI is dropped (counted under Not played) in the Drop choices; in Wait it waits in the event buffer.";
        static final String QUEUE_DROPPED = "MIDI messages that were dropped, for one of these reasons:\n\nMore messages were waiting past their time in the synth's own queue than its Size allows.\n\nThe message was too late (only if the lateness limit is on).\n\nA live MIDI In message found the memory in front of the synth full.\n\nThe details show each reason on its own line, with note-offs counted apart from note-ons. If this grows, make the queue larger.";
        static final String QUEUE_DELAY = "How long the sound waits in the audio queue before the speaker.";
        // names and sentences of the Windows page (sonivox_panel.cpp)
        static final String QUEUE_NOW = "Messages whose time has come but which the synthesizer has not played yet.";
        static final String QUEUE_MOST = "The most messages that waited in the synthesizer's queue at the same time.";
        static final String RECEIVED = "All MIDI data that reached the synth.";
        static final String GIVEN = "How much MIDI data the synthesizer has worked through.";
        static final String DISCARDED = "MIDI data that was thrown away unplayed at Stop or at a jump in the song. This is normal.";
        static final String DROPPED_STOPPED = "Messages that arrived while the synth was stopped; they were not played.";
        static final String RENDER_NOW = "How much of an audio buffer's time the synth needs right now to make it.\n\nUnder 100 % the phone keeps up. Over 100 % the sound arrives late and can crackle.\n\nThis is the live value of the latest buffers; the average is in the details.";
        static final String RENDER_MAX = "The longest any single buffer took, as a share of its own time, since the statistics were reset.\n\nOver 100 % means that buffer was late.";
        static final String LATE_BUFFERS = "Blocks that took longer to make than they last.\n\nA few are normal at the start; many mean the phone cannot keep up (try a larger sound buffer or a lower voice limit).";
        static final String LATE_AUDIO = "Times the sound output ran out of sound (a gap or a click).\n\nWith AAudio, Android counts them. OpenSL ES gives no count, so the player counts them itself from how far the output has played: a gap shorter than about 15 ms can be missed, and at most five are counted per second.\n\nA dash means no count can be had.";
        static final String LATE_MIDI = "MIDI messages that reached the synth later than their place in the music, and the worst delay.";
        static final String LATENESS = "How late messages reach the sound now.\n\nThe worst of about the last half second, 0 when on time.\n\nWith a Lateness limit, notes later than the limit are not played, but note endings always are, so this can be above the limit.";
        static final String SHED = "Fading notes that \"Keep up under heavy load\" (in Advanced) ended early because the phone could not keep up. Never a held note.";
        static final String ERRORS = "Errors the synth reported while making sound.\n\nAnything above 0 is worth a look in the details.";
        static final String EVBUF_SIZE = "How many MIDI messages can wait for the synth.\n\nA small buffer fills sooner; then messages are skipped or the music slows down, as chosen in When full.\n\nOnly memory limits the size (16 bytes for each message, plus 128 KB).";
        /** the size box's help (the box the user can change); the BASSMIDI tab shows the size read-only and keeps {@link #EVBUF_SIZE}. */
        static final String EVBUF_SIZE_BOX = EVBUF_SIZE + "\n\nSizes 1 and 2 are shown in orange and are extreme: almost every burst of notes is lost or makes the music wait.";
        static final String EVBUF_FULL_S = "What happens to a message that does not fit because the event buffer is full.\n\nDrop newest events: the new message is skipped and counted; the music keeps its tempo.\n\nDrop oldest events (the default): the oldest waiting message goes instead, so the newest is kept.\n\nDrop newest notes: like Drop newest events, but note-offs still get in through a small reserve.\n\nDrop oldest notes: like Drop oldest events, but a note-off that is thrown away is still played in its place.\n\nThe two \"events\" choices are the fastest, but under heavy overload a note may be left sounding. The two \"notes\" choices make sure every note ends.\n\nWait so nothing is missed: the player waits for room; the music then plays slower, for at most the wait limit. The same limit applies while Android has stopped the sound output: the player holds the music until the sound is back, and a message still waiting at the limit is dropped and counted.";
        static final String FAST_RELEASE = UiWords.FAST_RELEASE_HELP + "\n\nIt takes effect at once, also while playing.";   //
        static final String AUTO_VOICES = "When the phone cannot keep up (making the sound takes longer than it lasts, and not only for a moment), the voice limit is lowered for a while: the oldest notes end, as with a lower Voice limit.\n\nWhen there is time to spare it rises again, never above your Voice limit. Every Stop, jump and new song starts again from your Voice limit.\n\nWhile it is lowered, Sounding shows the limit in force.\n\n\"Keep up under heavy load\" works beside it: that one first ends notes that are already fading out.\n\nOff by default.";   //
        static final String EVEN_CATCHUP = UiWords.EVEN_CATCH_UP_HELP + "\n\nIt takes effect at once, also while playing.";   //
        static final String SPEED_MONO = UiWords.SONIVOX_MONO_HELP, SPEED_16K = UiWords.SONIVOX_RATE16K_HELP;   //
        static final String EVBUF_LATELIMIT = UiWords.LATENESS_LIMIT_HELP;   // the desktop pages' words
        static final String KEEP_BLOCK = UiWords.KEEP_BLOCK_ON_TIME_HELP + "\n\nIt takes effect at once, also while playing.";   // every "When full" choice
        static final String EVBUF_WAITLIMIT = "How long the player waits for room at most (only used with Wait).\n\nPick 0.5 s, 1 s, 2 s (the default), 5 s or 10 s, or Custom... for any time from 50 ms to 10 s. Untick the box beside it for no limit: the player then waits until there is room, and Stop still ends the wait at once. It also limits the wait while Android has stopped the sound output.";
        static final String EVBUF_INTAKE = "When the synth takes the waiting messages.\n\nImmediately: as soon as they arrive.\n\nPer audio block: once for each block of sound.\n\nSteadily: at even steps of time, as long as Steady step says, however many messages are waiting.";
        static final String EVBUF_STEP = "For Steadily: the time between two takes, in microseconds (500 = 0.5 ms, 1000 = 1 ms, up to 50000 = 50 ms).";
        static final String STOP_FADE = UiWords.STOP_AND_JUMP_HELP + "\n\nCut at once ends each note with a fade of 5.8 ms, so there is no click. The reverb dies away on its own either way. It takes effect at once, also while playing.";   
        // (review P3-7): "Why the sound gapped"
        static final String GAP_WHY_SONIVOX = "What was true at each sound gap (a moment the sound output ran out of sound).\n\nSlow block: making the sound took longer than the sound lasts. Output ran out: the sound was made in time, but the output still ran out (another app, Android or power saving held it up).\n\nOn Sonivox this split is an estimate: every 25 ms the player compares the new sound gaps with the new slow blocks, so now and then a gap is put under the wrong reason. It starts again with Reset statistics, a new playback and a seek, like Sound gaps.\n\nWith OpenSL ES the player notices a gap about half a second late, so it compares the gap with the slow blocks of about the last half second.";
        static final String GAP_WHY_BASS = "What was true at each sound gap (a moment the sound output ran out of sound), as MIDIBottleneck Synth records it at the gap itself.\n\nSlow block: making the sound took longer than the sound lasts. Too little prepared: less than one block of sound was ready ahead. Output ran out: sound was ready, but the output still ran out (another app, Android or power saving held it up).\n\nIt starts again with Reset statistics, a new playback and a seek, like Sound gaps.";
        static final String EVBUF_TIMING = "Even (the default): the synth takes messages at the moment they come due. Bursts: each time the synth takes messages (see Take events), it takes all that are waiting together.";
        static final String EVBUF_MEMORY = "The memory the event buffer takes at this size.\n\nYou are warned when it needs one eighth of the phone's memory or more; above one quarter, the size is reduced.";
        static final String EVBUF_CEILING = "The most messages the synth can take in a second with your choices (only Steadily has a ceiling).";
        static final String EVBUF_OLDEST = "Messages dropped to make room for newer ones (Drop oldest events, Drop oldest notes).";
        static final String EVBUF_KEPT = "Note-offs let in through the reserve while the buffer was full (Drop newest notes).";
        static final String EVBUF_FULL = "What happens when the event buffer is full.\n\nDrop: the messages that do not fit are skipped and counted; the music keeps its tempo.\n\nWait: the player waits while the MIDIBottleneck Synth app's event buffer is full or its sound has fallen behind, so nothing is missed; the music then plays slower.\n\nA wait lasts at most the app's Wait limit (no limit: until there is room); Stop and Pause end it at once. While the MIDIBottleneck Synth app loads or restarts its sound, Wait holds the song until it is ready.";
        static final String EVBUF_THREAD = "Who takes the messages out of the event buffer.\n\nOwn thread: each message as soon as it arrives.\n\nAudio thread: once per audio buffer. With a small event buffer, this slows the music down much more.";
        static final String EVBUF_FILL = "Messages waiting in the event buffer right now.";
        static final String EVBUF_PEAK = "The most messages that waited at once since the statistics were reset.";
        static final String EVBUF_DROPPED = "Messages skipped because the event buffer was full (Drop).";
        static final String EVBUF_WAIT = "How often the player had to wait for room (Wait), the total time and the longest wait.";
        static final String HELD_BY_SEND_LIMIT = "How often the player stopped sending because too many messages were already on their way to the synth (the send limit), the total time it stopped, and the longest single stop. In Wait mode this keeps the music from running ahead of the sound. It is a normal response, not an error.";
        static final String HELD_BY_BUSY_SYNTH = "How often the player stopped sending because the synth said it was busy, and the total time it stopped. It is counted apart from the send limit above. It is a normal response, not an error.";
        static final String BASS_BLOCKED = "The time the MIDIBottleneck Synth app says it blocked the player's sending (its own count, in the synth's Drop and Wait handling).";
        static final String EVBUF_LIMIT ="Waits that ran into the wait limit (set in When full); those messages were not played.";
        static final String EVBUF_OTHER = "Messages refused for another reason (a wait cut short by Stop, or an unusable message).";
        static final String NOT_STARTED = "Notes that could not start at all.";
        static final String NOT_IN_BANK = "Instrument changes whose sound is not in the loaded sound bank; the built-in sound was used.";
        static final String NO_VARIATION = "Instrument changes whose variation was missing; the basic sound was used.";
        static final String NO_SOUND = "Instrument changes for which no sound exists at all; the piano was used.";
        static final String LIMITER = "Turns loud passages down smoothly instead of clipping them.\n\nWhile it is on, Level and Peak show how much it turns down (positive dB), and LIMIT lights up when it works.";
        static final String BASS_SOUNDING = "Voices sounding right now, then (after the slash) the voice limit set in the MIDIBottleneck Synth app.";
        static final String BASS_MOST = "The most voices seen sounding at once since the statistics were reset.\n\nThe MIDIBottleneck Synth app reports the voices sounding now; this is the largest of those the player saw.";
        static final String BASS_BUFFER = "How much sound the MIDIBottleneck Synth app prepares ahead of the speaker (set in that app).";
        static final String BASS_LATENCY = "The delay Android reports for the sound device.";
        static final String BASS_QUEUE_FILL = "Messages the MIDIBottleneck Synth app has taken in that are waiting for their moment to play, as a share of the limit (Size).\n\nNear 100 %, new MIDI is dropped (counted under Not played). \"busy\" means the app asks the player to slow down.";
        static final String BASS_QUEUE_FILL_WAIT = "Messages the MIDIBottleneck Synth app has taken in that are waiting for their moment to play, as a share of the app's hard limit.\n\nIn Wait mode this share stays small and is not what slows the music: the player holds itself back when the messages on their way reach the Event buffer size plus 64.\n\nMessages on their way are those sent and still in the MIDIBottleneck Synth app's event buffer, or past their moment to be heard and not yet played. Watch Event buffer \"Waiting\" and \"Player waited\" for that.";
        static final String BASS_QUEUE_SIZE_WAIT = "The most messages the MIDIBottleneck Synth app can hold while they wait to play (its fixed maximum in Wait mode).\n\nThe player slows itself long before this: see the Event buffer size.";
        static final String BASS_QUEUE_SIZE ="How many MIDI messages can wait in the MIDIBottleneck Synth app (set in that app).";
        static final String BASS_KEEP_BLOCK = "Whether each audio block in the MIDIBottleneck Synth app hands messages to the synth only while there is time left to mix it. This is set in the MIDIBottleneck Synth app (main page, under When full), not here.";
        static final String BASS_AHEAD = "Sound made ahead of the speaker, as a share of the amount the app aims to keep ahead.\n\nIt can sit a little above 100 %.";
        static final String BASS_RENDER_NOW = "How much of real time BASSMIDI needs right now to make the sound, as BASS itself measures it.\n\nUnder 100 % it keeps up. When a render-time limit is set in the MIDIBottleneck Synth app, notes are cut to stay under it.";
        static final String BASS_RENDER_OLD = "How much of a block's time the MIDIBottleneck Synth app needs to make it.\n\nThis version of the app sends only an average; a newer one sends BASS's own live reading.";
        static final String BASS_WORST = "The longest any single block took, as a share of its own time, since the statistics were reset.\n\nOver 100 % means that block was late.";
        static final String BASS_LATE = "MIDI messages that were played later than their place in the music, and the worst delay.";
        static final String BASS_DELAY = "How long a message takes from arriving in the MIDIBottleneck Synth app to the speaker.\n\nThe stages are in the details.";
        static final String BASS_STAGES = "Where the delay comes from: waiting until it is played, then the sound on its way to the speaker (the app's estimate).";
    }

    /** (Moved here from SynthHooks so the host tests can compile it without Android.) Text for the "Take events" line on the tab (the ceiling of the steady intake), for example "At most 4,095 events every 2 ms = about 2.0 million per second." */
    static String intakeCeilingText(long size, int intake, int stepUs) {
        final long holds = Math.max(1, size - 1);
        if (intake == SynthMidiRoute.INTAKE_STEADY) {
            final double perSecond = holds * 1e6 / Math.max(1, stepUs);
            final String step = stepUs % 1000 == 0 ? (stepUs / 1000) + " ms" : FastFormat.fixed(stepUs / 1000.0, 1) + " ms";
            // (project decision of 12-14: the sentences made the box wider than it needs; a dash when there is no ceiling)
            return "\u2264 " + FastFormat.num(holds) + " / " + step + " (~"
                    + (perSecond >= 1e6 ? FastFormat.fixed(perSecond / 1e6, 1) + " million" : FastFormat.num(Math.round(perSecond))) + "/s)";
        }
        if (intake == SynthMidiRoute.INTAKE_PER_BLOCK) return "\u2264 " + FastFormat.num(holds) + " / block";
        return "\u2014";
    }

    /** (look review P3-5): " event" for one (size 2 holds one), " events" otherwise. */


    /** the line under the status line after a failed restart of the Sonivox output, in the words of Windows and Linux; "" = none.
     *  {@code ended}: the synth is not tried again by itself (the next Play opens it). */
    static String outputProblem(String why, boolean ended) {
        if (why == null || why.isEmpty()) return "";
        return "The sound output stopped, so nothing can be heard. "
                + (ended ? "Stop and start playback to open it again." : "It is tried again about every 2 seconds; the sound comes back by itself.")
                + "\nDetails: " + why;
    }
}
