package org.midibottleneck.player;

/**
 * The arithmetic and wording behind the touch editor of the Channels page, without any Android class: where a slider position
 * lands in the editor's range, the text the shared editor is given to set an exact value (the editor types the displayed value,
 * which for Program is the value plus one), which controls a range needs, what a reset is called, how often a dragged slider
 * may send, and the neighbours the sheet's arrows move to. Pure Java, host-tested.
 */
final class ChannelSheetModel {
    private ChannelSheetModel() { }

    /** 0.0 at the minimum, 1.0 at the maximum. */
    static float fraction(int value, int min, int max) {
        if (max <= min) return 0f;
        final double f = ((double) value - min) / ((double) max - min);
        return f < 0 ? 0f : f > 1 ? 1f : (float) f;
    }

    /** The value a slider position stands for (rounded, kept inside the range). */
    static int valueAt(float fraction, int min, int max) {
        if (max <= min) return min;
        final long r = Math.round(min + (double) fraction * ((double) max - min));
        return (int) Math.max(min, Math.min(max, r));
    }

    /** The number as the editor shows and parses it (Program shows 1 to 128 for 0 to 127). */
    static String shown(int value, int displayOffset) { return Integer.toString(value + displayOffset); }

    /** The text that makes the shared editor set exactly {@code value}. */
    static String typedText(int value, int displayOffset, boolean toggle) {
        return toggle ? (value == 0 ? "Off" : "On") : shown(value, displayOffset);
    }

    /** A range this wide also offers the Fine switch (pitch bend: coarse steps of 16, fine steps of 1). */
    static boolean showFine(int min, int max) { return (long) max - min > 255; }

    /** Whether the range has a natural middle worth marking (pitch bend: from minus to plus). */
    static boolean hasCentre(int min, int max) { return min < 0 && max > 0; }

    /**
     * A dragged slider sends at most every {@code gapMs} milliseconds and never the same value twice; the last value of a drag
     * (finger lifted) is always sent when it differs from the one sent before.
     */
    static boolean shouldSend(long nowMs, long lastMs, int value, int lastValue, boolean finished, long gapMs) {
        if (value == lastValue) return false;
        return finished || nowMs - lastMs >= gapMs;
    }

    /** Neighbour channel for the sheet's arrows: -1 where there is none (no wrap around). */
    static int neighbourChannel(int row, int direction) {
        final int to = row + direction;
        return to < 0 || to > 15 ? -1 : to;
    }

    /** The next editable column in a direction, skipping the others; -1 where there is none. {@code attribute[c]} says editable. */
    static int neighbourAttribute(int column, int direction, boolean[] attribute) {
        for (int c = column + direction; c >= 0 && c < attribute.length; c += direction) if (attribute[c]) return c;
        return -1;
    }

    /** "Undo 3 changes" (or "No changes"): forced values and what "Adjust channels" changed on one channel. */
    static String resetLabel(int count) {
        if (count <= 0) return "No changes";
        return "Undo " + count + (count == 1 ? " change" : " changes");
    }

    /** The top-bar action: "Reset all (3)", or empty when nothing is changed. */
    static String resetAllLabel(int count) { return count <= 0 ? "" : "Reset all (" + count + ")"; }

    /** The question before the reset of all channels. */
    static String resetAllQuestion(int count) {
        return "Undo " + (count == 1 ? "the change" : "all " + count + " changes") + " to the channels? Forced values return to Auto, and the notes and values that Adjust channels changed are the song's own again.";
    }
}
