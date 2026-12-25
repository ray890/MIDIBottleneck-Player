package org.midibottleneck.player;

/**
 * may a live value take a new text without asking the whole window for a new measure and layout?
 *
 * A TextView whose width is wrap-content asks for a full layout pass on every setText, even when its box keeps its size. The
 * Sony profile (12-06) found that pass, set off by the live values on every display frame, at about 21 % of the
 * main thread. A value that reserves the width of its longest form ({@link SteadyText#reserveWidth}) keeps its box whenever
 * the new text fits that reserved width on the same number of lines at the same text size: its measured width is then the
 * reserved width (or the parent's limit below it) and its height the same lines. Only then is the pass skipped; the view is
 * still redrawn, and the text is laid out again at its unchanged width before that draw (TextView does this by itself when
 * its text layout was dropped). Anything else (a longer text, another line count, another fitted size) asks as before.
 */
final class QuietText {
    private QuietText() { }

    /** WRAP_CONTENT of ViewGroup.LayoutParams (kept here so the rule can be tested without Android). */
    static final int WRAP_CONTENT = -2;

    /**
     * @param lpWidth      the view's layout-params width
     * @param viewWidth    its present width in pixels (0 before its first layout)
     * @param reservedPx   the width reserved for its longest value, padding included (0 = none reserved)
     * @param newWidest    the widest line of the new text in the present paint
     * @param paddingH     left plus right padding
     * @param newLines     lines of the new text (line breaks plus one)
     * @param oldLines     lines of the present text (line breaks plus one)
     * @param layoutLines  lines of the present text layout (0 = no layout now)
     * @param keepsSize    the new text keeps the present text size ({@link FitText#keepsSize})
     */
    static boolean sameBox(int lpWidth, int viewWidth, int reservedPx, float newWidest, int paddingH, int newLines,
                           int oldLines, int layoutLines, boolean keepsSize) {
        if (!keepsSize || lpWidth != WRAP_CONTENT || reservedPx <= 0 || viewWidth <= 0 || viewWidth > reservedPx) return false;
        final int want = (int) Math.ceil(newWidest) + paddingH;
        if (want > viewWidth) return false;                       // it would grow its box or wrap
        return newLines == oldLines && layoutLines == oldLines;   // the present text did not wrap either: the same height
    }

    // may a new text be written over the characters a view draws (DigitsInPlace)?
    static final int DIFFERENT = 0, SAME = 1, DIGITS_ONLY = 2;

    /** How {@code s} differs from {@code c}: not at all, only in digits, or otherwise (length included). */
    static int compare(char[] c, String s) {
        final int n = c.length;
        if (s.length() != n) return DIFFERENT;
        int r = SAME;
        for (int i = 0; i < n; i++) {
            final char a = c[i], b = s.charAt(i);
            if (a == b) continue;
            if (a < '0' || a > '9' || b < '0' || b > '9') return DIFFERENT;
            r = DIGITS_ONLY;
        }
        return r;
    }

    /** Lines of {@code t} as written (line breaks plus one). */
    static int lines(CharSequence t) {
        int n = 1;
        if (t != null) for (int i = 0; i < t.length(); i++) if (t.charAt(i) == '\n') n++;
        return n;
    }
}
