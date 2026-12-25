package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

/**
 * The few most important playback figures for the Setup tab's PLAYBACK STATISTICS box, taken from the texts the player core
 * already made for the Live tab's tiles (so the two can never disagree): output rate, queue now, current lag and events dropped.
 * Also the one unit spelling of the app ("events/s", never "events/sec"). Pure Java, host-tested.
 */
final class PlaybackSummary {
    private PlaybackSummary() { }

    static final String[] CAPTIONS = { "Output rate", UiWords.PLAYER_QUEUE, "Current lag", "Events dropped" };
    /** The longest form of each figure, so the box reserves its width once (1 and 1,000,000 take the same room). */
    static final String[] LONGEST = { "99,999.9 events/s", "1,000,000", "99,999.999 ms", "1,000,000" };

    /** The one rate unit of the app: "events/s". The core's long form "events/sec" is shortened for display only. */
    static String unit(String text) {
        return text == null ? "" : StatUnits.unify(text);
    }

    /** The part before " / " (the "now" or "current" half of a pair), or the whole text when there is no pair. */
    static String first(String pair) {
        if (pair == null) return "";
        int i = pair.indexOf(" / ");
        return i < 0 ? pair : pair.substring(0, i);
    }

    /** The part after " / " (the second half of a pair), or "" when there is none. */
    static String second(String pair) {
        if (pair == null) return "";
        int i = pair.indexOf(" / ");
        return i < 0 ? "" : pair.substring(i + 3);
    }

    /**
     * The four values, in the order of {@link #CAPTIONS}, from the core's tile texts for output rate, queue "now / maximum",
     * lag "current / maximum" and events "sent / dropped". An empty source gives an empty value, never an invented one.
     */
    static String[] of(String outputRate, String queue, String lag, String events) {
        return new String[] { unit(outputRate), first(queue), first(lag), second(events) };
    }
}
