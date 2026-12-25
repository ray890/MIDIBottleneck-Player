package org.midibottleneck.words;

/**
 * 2026-11-18): the settings that are "extreme": a value that works but has a known real cost. The value's own
 * text is drawn in orange; no word is added under the box; the meaning is in the help text and in the list of common
 * values ("(extreme)"). Pure Java, shared by the player and the BASSMIDI Companion; the same numbers as
 * core/include/midibn/app/extreme_values.h (a host test checks that they agree). A default is never extreme.
 */
public final class ExtremeValues {
    private ExtremeValues() {}

    /** The phone's voice limit is extreme above this (the phone may fall behind: crackles, late notes). 16,384 on every platform (was 4,096). */
    public static final int PHONE_VOICES_ABOVE = 16384;
    /** the companion's voice limit is extreme above this (measured on the Sony: above it BASSMIDI falls behind with a dense song). */
    public static final int COMPANION_VOICES_ABOVE = 3000;
    /** The incoming message buffer is extreme at this size or smaller (1 and 2 hold a single waiting message). */
    public static final int EVENT_BUFFER_AT_MOST = 2;
    /** The companion's sound buffer is extreme below this many milliseconds (most phones crackle). */
    public static final int COMPANION_BUFFER_BELOW_MS = 20;

    /** The colour of the value text, 0xAARRGGBB: #9C4400 on a light background, #FFA040 on a dark one. */
    public static final int LIGHT = 0xFF9C4400, DARK = 0xFFFFA040;

    public static int colour(boolean dark) { return dark ? DARK : LIGHT; }

    public static boolean phoneVoices(long v) { return v > PHONE_VOICES_ABOVE; }
    public static boolean eventBuffer(long v) { return v <= EVENT_BUFFER_AT_MOST; }
    public static boolean companionSoundBuffer(long v) { return v < COMPANION_BUFFER_BELOW_MS; }
    public static boolean companionVoices(long v) { return v > COMPANION_VOICES_ABOVE; }

    /** The number boxes by id: the player's synth tab ("voices.limit", "evbuf.size") and the companion's voice limit ("companion.voices") and sound buffer ("companion.buffer"); false for every other box. */
    public static boolean phoneBox(String id, long v) {
        if ("voices.limit".equals(id)) return phoneVoices(v);
        if ("evbuf.size".equals(id)) return eventBuffer(v);
        if ("companion.voices".equals(id)) return companionVoices(v);
        if ("companion.buffer".equals(id)) return companionSoundBuffer(v);
        return false;
    }

    /**
     * (post-merge review P3-3): a number being typed into a phone box is orange only when the box would take it (1 or more,
     * within the box's range) and it is extreme, as on Windows and Linux (a typed 0 is not a size, so it keeps the usual colour).
     */
    public static boolean phoneTyped(String id, long v, long min, long max) { return v >= Math.max(1, min) && v <= max && phoneBox(id, v); }

    /** The text the common-values list appends to an extreme entry. */
    public static final String LIST_MARK = " (extreme)";
}
