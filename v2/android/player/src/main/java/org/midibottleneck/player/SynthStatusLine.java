package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;

/**
 * Decision 12: the one-line status at the top of the synth tab, worked out from the figures the tab already shows.
 * Five states, as in the mock-up the user approved (without its pause icon): "Playing normally", "Held by the send limit",
 * "Synth busy", "Synth too slow" and "Sound gaps". Each state outlines the box that explains it. Pure Java (no Android
 * classes), host-tested ({@code SynthStatusLineHostTest}).
 * <p>
 * The rules (one place; the tab and the help say the same):
 * <ul>
 * <li><b>Synth too slow (render over 100 %)</b>: the Render time box is at or above 100 % now, the slowest block of the
 *     companion's last report is at or above 100 %, or the Slow blocks count went up.</li>
 * <li><b>Sound gaps</b>: the Sound gaps count went up (Sonivox: as Android counted them with AAudio, as the player counted them
 *     with OpenSL ES; BASSMIDI: as the companion counted
 *     them), or Android stopped the built-in synth's sound output.</li>
 * <li><b>Synth busy</b>: BASSMIDI: the companion said it is busy, or the player's busy-synth hold ran (at least 50 ms in a row,
 *     or at least 20 ms in the last second). Sonivox in Wait: the event buffer is full, or the player waited for it at least
 *     20 ms in the last second; the experimental render wait (a test switch) holding the player at least 20 ms in the last
 *     second also counts here (no sixth state: the closest decided one).</li>
 * <li><b>Held by the send limit</b> (BASSMIDI only; Sonivox has no send limit): the send limit held the player at least
 *     50 ms in a row, or at least 20 ms in the last second.</li>
 * <li><b>Playing normally</b>: none of these.</li>
 * </ul>
 * Priority when several apply: too slow, then sound gaps, then busy, then send limit (the cause before its consequence: a
 * synth that is too slow makes gaps; the mock-up's "too slow" example has gaps too and says "too slow"). A cause counts for
 * {@link #HOLD_MS} after it was last seen, so a state stays at least that long and the line does not flicker; a more
 * important state replaces a less important one at once.
 */
final class SynthStatusLine {
    static final int NORMAL = 0, SEND = 1, BUSY = 2, SLOW = 3, GAPS = 4, STOPPED = 5;
    /** The decided words (project decision of 2026-11-17); never renamed without the user. */
    static final String[] NAMES = { "Playing normally", "Held by the send limit", "Synth busy", "Synth too slow", "Sound gaps", "Stopped" };
    /** A cause counts this long after it was last seen (milliseconds). */
    static final long HOLD_MS = 750;   // was 2000
    /**
     * (review F1): readings further apart than this (milliseconds) are not one run: the line watches the figures only
     * while the synth tab is shown, so what happened while another tab was shown must not count as happening now. After such a
     * break everything is forgotten and the reading only sets the starting points, as at the start of a song.
     */
    static final long BREAK_MS = 1000;
    /** A hold counts from this much held time within the last second (milliseconds), */
    static final long HELD_MS_PER_SECOND = 20;
    /** or from one hold running this long without a break (milliseconds). */
    static final long HELD_RUN_MS = 50;
    /** Box outlines: none, warning (amber), danger (red). */
    static final int OUTLINE_NONE = 0, OUTLINE_WARN = 1, OUTLINE_DANGER = 2;

    /** One refresh's figures (either synth), filled by {@link SynthTabText}; -1 = not known. Counters are running totals. */
    static final class Reading {
        boolean known;            // the synth reports figures now (false: no line)
        boolean bass;             // the BASSMIDI companion (else the built-in synth)
        String renderBox = "";    // the id of the Render time box
        boolean renderOver;       // the Render time box is at or above 100 % now
        boolean peakOver;         // BASSMIDI: the slowest block of the last report is at or above 100 % (box "render.max")
        long slowBlocks = -1, gaps = -1;
        long late = -1;           // the Late messages count (outlined only when it went up)
        boolean outputLost;       // Sonivox: Android stopped the sound output
        long noOutputDrops = -1;  // Sonivox: the "Dropped, no sound output" count (the figure outlined while the output is stopped)
        boolean companionBusy;    // BASSMIDI: the companion's BUSY flag
        boolean busyHoldNow;      // BASSMIDI: the player's busy-synth hold is running
        long busyHeldMs = -1;     // BASSMIDI: time held by a busy synth; Sonivox: time the player waited for the event buffer
        boolean bufferFull;       // Sonivox, Wait: the event buffer is full now
        long mixHeldMs = -1;      // Sonivox: time the experimental render wait held the player
        boolean sendHeldNow;      // BASSMIDI: the send limit holds the player now
        long sendHeldMs = -1;     // BASSMIDI: time held by the send limit
    }

    /** What the line shows: the state, its text, and the boxes it outlines. */
    static final class Shown {
        final int state;
        final String text;
        final List<String> warn = new ArrayList<String>(), danger = new ArrayList<String>();
        Shown(int state, String text) { this.state = state; this.text = text; }
        int outline(String id) { return danger.contains(id) ? OUTLINE_DANGER : (warn.contains(id) ? OUTLINE_WARN : OUTLINE_NONE); }
        /** Same text and the same outlines (nothing to redraw). */
        boolean same(Shown o) { return o != null && o.state == state && o.text.equals(text) && o.warn.equals(warn) && o.danger.equals(danger); }
    }

    /** A running total of held time: how much it rose within the last second. */
    static final class Rise {
        private final long[] at = new long[64], by = new long[64];
        private int n;
        private long last = -1;
        /**
         * Feeds the total now (-1 = not known); a total that fell (a reset or a restart) starts again without counting. Returns
         * true when the total went up at this reading.
         */
        boolean feed(long total, long nowMs) {
            if (total < 0) { last = -1; return false; }
            final boolean up = last >= 0 && total > last;
            if (up) {
                if (n == at.length) { System.arraycopy(at, 1, at, 0, n - 1); System.arraycopy(by, 1, by, 0, n - 1); n--; }
                at[n] = nowMs; by[n] = total - last; n++;
            }
            last = total;
            return up;
        }
        long lastSecond(long nowMs) {
            long sum = 0;
            for (int i = 0; i < n; i++) if (nowMs - at[i] < 1000) sum += by[i];
            return sum;
        }
        void clear() { n = 0; last = -1; }
    }

    /** A running count: did it go up at this reading. */
    static final class Count {
        private long last = -1;
        boolean rose(long total) {
            if (total < 0) { last = -1; return false; }
            final boolean up = last >= 0 && total > last;
            last = total;
            return up;
        }
        void clear() { last = -1; }
    }

    /** A "now" flag: true after it has been set without a break for {@link #HELD_RUN_MS}. */
    static final class Run {
        private long since = -1;
        boolean longEnough(boolean now, long nowMs) {
            if (!now) { since = -1; return false; }
            if (since < 0) since = nowMs;
            return nowMs - since >= HELD_RUN_MS;
        }
        void clear() { since = -1; }
    }

    // the causes, each with the time it was last seen
    private static final int C_RENDER = 0, C_PEAK = 1, C_SLOWBLOCK = 2, C_GAPS = 3, C_LOST = 4, C_COMPANION = 5, C_BUFFER = 6,
            C_MIX = 7, C_SEND = 8, C_LATE = 9, C_NOOUTPUT = 10, C_COUNT = 11;
    private final long[] seen = new long[C_COUNT];
    private final Count slowCount = new Count(), gapCount = new Count(), lateCount = new Count(), noOutputCount = new Count();
    private final Rise busyRise = new Rise(), mixRise = new Rise(), sendRise = new Rise();
    private final Run busyRun = new Run(), sendRun = new Run();
    private boolean bass;
    private Shown shown;
    /** The sixth state: nothing plays (stopped or paused). Never changed after it is made. */
    static final Shown STOPPED_SHOWN = new Shown(STOPPED, NAMES[STOPPED]);
    private long lastMs = Long.MIN_VALUE;   // the time of the previous reading (Long.MIN_VALUE: none)

    SynthStatusLine() { clearSeen(); }

    private void clearSeen() { for (int i = 0; i < C_COUNT; i++) seen[i] = Long.MIN_VALUE / 2; }

    /** Forgets everything (the synth changed, nothing plays, or the readings had a break). */
    void clear() {
        clearSeen();
        slowCount.clear(); gapCount.clear(); lateCount.clear(); noOutputCount.clear();
        busyRise.clear(); mixRise.clear(); sendRise.clear(); busyRun.clear(); sendRun.clear();
        shown = null;
        lastMs = Long.MIN_VALUE;
    }

    /**
     * Takes one refresh. {@code playing}: the song is playing (paused or stopped: the "Stopped" line). Returns what to show, or null for
     * no line (nothing playing, or the synth reports no figures).
     */
    Shown update(Reading r, boolean playing, long nowMs) {
        if (r == null || !r.known) { clear(); return null; }
        if (!playing) { clear(); return STOPPED_SHOWN; }   // (handoff question 6, C): "Stopped" while stopped or paused
        if (r.bass != bass) { clear(); bass = r.bass; }
        if (lastMs != Long.MIN_VALUE && nowMs - lastMs > BREAK_MS) clear();   // F1: back on the tab after a break: start afresh
        lastMs = nowMs;
        if (r.renderOver) seen[C_RENDER] = nowMs;
        if (r.peakOver) seen[C_PEAK] = nowMs;
        if (slowCount.rose(r.slowBlocks)) seen[C_SLOWBLOCK] = nowMs;
        if (gapCount.rose(r.gaps)) seen[C_GAPS] = nowMs;
        if (lateCount.rose(r.late)) seen[C_LATE] = nowMs;
        if (noOutputCount.rose(r.noOutputDrops)) seen[C_NOOUTPUT] = nowMs;
        if (r.outputLost) seen[C_LOST] = nowMs;
        // F6: a held time counts on the refresh where its total rose (so its state clears 2 s after the last rise, not up to 3 s)
        final boolean busyUp = busyRise.feed(r.busyHeldMs, nowMs), mixUp = mixRise.feed(r.mixHeldMs, nowMs), sendUp = sendRise.feed(r.sendHeldMs, nowMs);
        final boolean busyLong = busyRun.longEnough(r.busyHoldNow, nowMs);
        final boolean busyHeld = busyUp && busyRise.lastSecond(nowMs) >= HELD_MS_PER_SECOND;
        if (!r.bass && (r.bufferFull || busyHeld)) seen[C_BUFFER] = nowMs;
        if (r.bass && (r.companionBusy || busyLong || busyHeld)) seen[C_COMPANION] = nowMs;
        if (mixUp && mixRise.lastSecond(nowMs) >= HELD_MS_PER_SECOND) seen[C_MIX] = nowMs;
        if (sendRun.longEnough(r.sendHeldNow, nowMs) || (sendUp && sendRise.lastSecond(nowMs) >= HELD_MS_PER_SECOND)) seen[C_SEND] = nowMs;

        final Shown s = decide(r, nowMs);
        if (!s.same(shown)) shown = s;
        return shown;
    }

    private boolean on(int cause, long nowMs) { return nowMs - seen[cause] < HOLD_MS; }

    /**
     * (review F2, F3): a state outlines only the boxes that explain it now: a count's box only while that count went
     * up (a box that shows 0 explains nothing), the Render time box only while it is at or over 100 %, and only figures (the
     * Output setting is a choice box, which takes no outline; while the output is stopped the figure is "Dropped, no sound
     * output", when something was dropped).
     */
    private Shown decide(Reading r, long nowMs) {
        final String gapsBox = "load." + (r.bass ? "gaps" : "android"), lateBox = r.bass ? "load.late" : "load.midi", slowBox = r.bass ? "load.slow" : "load.late";
        if (on(C_RENDER, nowMs) || on(C_PEAK, nowMs) || on(C_SLOWBLOCK, nowMs)) {
            final Shown s = new Shown(SLOW, "Synth too slow (render over 100 %)");
            if (on(C_RENDER, nowMs)) s.danger.add(r.renderBox);
            if (on(C_PEAK, nowMs) || (!r.bass && on(C_SLOWBLOCK, nowMs))) s.danger.add("render.max");   // the box that shows the block over 100 %
            if (on(C_SLOWBLOCK, nowMs)) s.danger.add(slowBox);
            if (on(C_GAPS, nowMs)) s.danger.add(gapsBox);   // the gaps a slow synth makes: their count went up too
            if (on(C_LATE, nowMs)) s.warn.add(lateBox);
            return s;
        }
        if (on(C_GAPS, nowMs) || on(C_LOST, nowMs)) {
            final Shown s = new Shown(GAPS, on(C_GAPS, nowMs) ? "Sound gaps (sound ran dry)" : "Sound gaps (sound output stopped)");
            if (on(C_GAPS, nowMs)) s.danger.add(gapsBox);
            if (!r.bass && on(C_LOST, nowMs) && on(C_NOOUTPUT, nowMs)) s.danger.add("queue.nooutput");
            return s;
        }
        if (r.bass ? on(C_COMPANION, nowMs) : (on(C_BUFFER, nowMs) || on(C_MIX, nowMs))) {
            final Shown s;
            if (r.bass) { s = new Shown(BUSY, "Synth busy (MIDIBottleneck Synth asked to wait)"); s.warn.add("queue.fill"); }
            else if (on(C_BUFFER, nowMs)) { s = new Shown(BUSY, "Synth busy (event buffer full)"); s.warn.add("evbuf.fill"); if (on(C_MIX, nowMs)) s.warn.add(r.renderBox); }
            else { s = new Shown(BUSY, "Synth busy (mixing near its limit)"); s.warn.add(r.renderBox); }
            return s;
        }
        if (r.bass && on(C_SEND, nowMs)) {
            final Shown s = new Shown(SEND, NAMES[SEND]);
            s.warn.add("queue.fill");
            return s;
        }
        return new Shown(NORMAL, NAMES[NORMAL]);
    }

    // ---- colours (pure; the view and the contrast test use them)

    /** The line's text colour for a state (the meter's text shades: 4.5:1 on the surface in both modes). */
    static int textColor(boolean dark, int state) { return state == STOPPED ? (dark ? 0xFFB9C1C9 : 0xFF4A5159) : MeterColors.text(dark, level(state)); }

    /** The line's fill: the state's colour, faint over the page's surface. */
    static int fillColor(boolean dark, int state, int surface) { return mix(state == STOPPED ? MeterColors.outline(dark) : MeterColors.fill(dark, level(state)), surface, dark ? 0.20 : 0.14); }

    /** A box outline: the same shades as the line's text (3:1 or better on a tile in both modes). */
    static int outlineColor(boolean dark, int outline) { return MeterColors.text(dark, outline == OUTLINE_DANGER ? MeterColors.HIGH : MeterColors.WATCH); }

    private static int level(int state) {
        return state == NORMAL ? MeterColors.OK : (state == SLOW || state == GAPS ? MeterColors.HIGH : MeterColors.WATCH);
    }

    /** {@code share} of colour {@code a} over {@code b} (opaque result). */
    static int mix(int a, int b, double share) {
        int out = 0xFF000000;
        for (int sh = 0; sh <= 16; sh += 8) {
            final double v = ((a >> sh) & 0xFF) * share + ((b >> sh) & 0xFF) * (1 - share);
            out |= ((int) Math.round(v) & 0xFF) << sh;
        }
        return out;
    }

    /** the reading for the Built-in synth (FM) engine from FmMidiRoute.load() (running, busy %, voices, peak, limit, in force) and counts() (dropped, in, blocks, slow blocks). */
    static Reading fmReading(int[] load, int[] counts) {
        Reading r = new Reading();
        r.known = load != null && load.length >= 2 && load[0] != 0;
        if (!r.known) return r;
        r.renderBox = "fm.load";
        r.renderOver = load[1] >= 100;
        if (counts != null && counts.length >= 4) { r.late = counts[0]; r.slowBlocks = counts[3]; }
        return r;
    }
}
