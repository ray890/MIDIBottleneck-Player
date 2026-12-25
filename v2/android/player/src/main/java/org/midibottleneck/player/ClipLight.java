package org.midibottleneck.player;

/**
 * The state of the CLIP light, one {@link #step} per screen refresh (pure Java, no Android classes, so the host tests run it).
 * Bright only on a refresh in which the count of clipped audio buffers has grown since the refresh before (clipping really
 * happened in the time between the two screen frames); a lighter red for the rest of the hold time after it; off afterwards.
 * A count that went down (the counters were cleared by a tap) is not clipping: it only moves the baseline.
 */
final class ClipLight {
    static final int OFF = 0, HOLD = 1, BRIGHT = 2;
    /** How long the light stays red after the last clipped refresh. */
    static final long HOLD_MS = 1000;

    private long last = -1;
    private long holdUntil;

    /** {@code clippedBuffers} is the synth's running count, or -1 when the synth is not running. */
    int step(long clippedBuffers, long nowMs) {
        if (clippedBuffers < 0) { last = -1; holdUntil = 0; return OFF; }
        boolean clipping = last >= 0 && clippedBuffers > last;   // (the first reading only sets the baseline)
        last = clippedBuffers;
        if (clipping) {
            holdUntil = nowMs + HOLD_MS;
            return BRIGHT;
        }
        return nowMs < holdUntil ? HOLD : OFF;
    }

    /**
     * How much the limiter turns down now, for the Level figure: {@code highestDb} (the most since the figures started) while the
     * light is lit and something sounds, else 0. Without this rule Level kept its last figure after a song ended by itself.
     */
    static double limitNow(int state, double level, double highestDb) {
        return state != OFF && level >= LevelText.SILENT ? highestDb : 0;
    }

    /** What a screen reader says for the light: its state first, then what a tap does. {@code counted}: something was clipped (limited) since the figures were cleared. */
    static String spoken(boolean limiter, boolean external, int state, boolean counted) {
        final String is = limiter ? (state != OFF ? "on, the limiter is working" : counted ? "off, the limiter has worked before" : "off")
                : (state != OFF ? "on, the sound is clipping" : counted ? "off, the sound has clipped before" : "off");
        final String does = external ? "The volume is set in the MIDIBottleneck Synth app."
                : limiter ? "Lights while the limiter works. Tap: clear. Hold: the same as a tap."
                : "Tap to lower the synth volume so the loudest clipped level fits, and clear the clip counter. "
                    + "Hold for a second, when nothing has clipped, to raise a volume that is too low until the loudest level reaches 0 dB.";
        return (limiter ? "LIMIT light: " : "CLIP light: ") + is + ". " + does;
    }

    /** After a tap cleared the counters: forget the old count and the hold. */
    void cleared() { last = -1; holdUntil = 0; }
}
