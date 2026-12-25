package org.midibottleneck.player;

/**
 * A short hold for a value that is only shown, never measured: the figure on the screen changes at most once per hold time
 * (about seven times a second), so a number that jumps on every display frame can be read. The measured value is never touched;
 * what waits is only its picture, and the newest value is always the one that comes out when the hold ends (nothing is dropped:
 * the last value of a run shows up at most one hold time after it was measured). Pure Java, host-tested.
 * <p>
 * Use: {@link #offer} with the new text and the clock; a non-null result is shown now. When the result is null and
 * {@link #waitMillis} is positive, call {@link #offer} again with {@link #pending()} after that many milliseconds.
 */
final class DisplayHold {
    /** Default hold: a figure changes at most about 7 times a second. */
    static final long DEFAULT_MS = 140;

    private final long holdMs;
    private String shown;       // what the screen shows now (null before the first value)
    private String waiting;     // the newest value that has not been shown yet
    private long shownAt;       // clock of the last change of the picture

    DisplayHold(long holdMs) { this.holdMs = Math.max(0, holdMs); }

    /** The newest value; returns the text to put on the screen now, or null when nothing is to change yet. */
    String offer(String text, long nowMs) {
        if (text == null) text = "";
        if (shown == null || nowMs - shownAt >= holdMs || nowMs < shownAt) return take(text, nowMs);
        if (text.equals(shown)) { waiting = null; return null; }
        waiting = text;
        return null;
    }

    /** Shows a value at once (a state change such as Stop or a new file must not wait). */
    String force(String text, long nowMs) { return take(text == null ? "" : text, nowMs); }

    private String take(String text, long nowMs) {
        waiting = null;
        if (text.equals(shown)) return null;
        shown = text;
        shownAt = nowMs;
        return text;
    }

    /** The value waiting for the end of the hold, or null. */
    String pending() { return waiting; }

    /** Milliseconds until the waiting value may be shown (0 when none is waiting or the hold is over). */
    long waitMillis(long nowMs) {
        if (waiting == null) return 0;
        return Math.max(0, holdMs - (nowMs - shownAt));
    }

    String shown() { return shown; }
}
