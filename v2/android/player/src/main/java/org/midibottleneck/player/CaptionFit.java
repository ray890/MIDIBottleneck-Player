package org.midibottleneck.player;

/**
 * a statistics caption in a narrow box wraps only at spaces. When one word is wider than the box the text is
 * made smaller until that word fits (a word is never cut in the middle: "DROP PED", "LATE BU FFERS"). Pure Java (host-tested).
 */
final class CaptionFit {
    private CaptionFit() { }

    /** The smallest size, as a fraction of the normal one. */
    static final float FLOOR = 0.55f;

    /**
     * @param longestWord the width of the widest word at the normal size
     * @param available the width the text may use
     * @return 1 when the word fits, else the fraction (never below {@link #FLOOR}) that makes it fit
     */
    static float scale(float longestWord, float available) {
        if (longestWord <= 0 || available <= 0 || longestWord <= available) return 1f;
        return Math.max(FLOOR, available / longestWord);
    }

    /** The width of the widest word at a text size. */
    interface Measure { float at(float size); }

    /**
     * the text size at which the widest word fits. The width does not shrink exactly with the size (each letter's width is
     * rounded), so the word is measured again at the smaller size and the size goes down in small steps until it really fits
     * ("SOUNDING" broke as "SOUN / DING" at text size 1.3).
     */
    static float size(float wanted, float margin, float available, Measure word) {
        final float least = wanted * FLOOR;
        float size = wanted * scale(word.at(wanted) + margin, available);
        while (size < wanted && size > least && word.at(size) + margin > available) size = Math.max(least, size - 0.5f);
        return size;
    }

    /** The words of a caption, split at spaces. */
    static String[] words(CharSequence text) {
        String s = text == null ? "" : text.toString().trim();
        return s.isEmpty() ? new String[0] : s.replace(SHY, " ").split("\\s+");   // a soft hyphen is a place to break: each piece must fit
    }

    /** the soft hyphen (a possible line break that shows a hyphen). */
    static final String SHY = "­";

    // the earlier change's displayCaption (a soft hyphen in "No variation" and "Sounding") was removed by an earlier change: captions break
    // only between words (project decision of 12-14; see Look.balancedCaption).

    /**
     * The lines a value keeps reserving (SteadyText.holdLines). At the same box width a value never gets fewer lines than it needed
     * (nothing flickers); when the box width changed (rotation, a box that became wider) the reserve starts again from what the
     * text needs now, so a box never keeps empty height from a time when it was narrower.
     * @return the minimum number of lines to reserve
     */
    static int heldLines(int lastWidth, int width, int lines, int held) {
        if (width != lastWidth) return Math.max(1, lines);
        return Math.max(held, lines);
    }
}
