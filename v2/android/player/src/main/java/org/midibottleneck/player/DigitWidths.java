package org.midibottleneck.player;

/**
 * (third cut): the widths of live statistics texts by their digit pattern. The statistics are drawn in a monospaced
 * font with tabular digits ({@link SteadyText#steady}), so "203 / 0" and "517 / 9" are equally wide: once the width of a
 * pattern ("000 / 0") has been measured, a new text of the same pattern needs no measuring for the size fit (on the LG G6 that
 * measuring was about a tenth of the interface thread per live update).
 *
 * The equal width is not assumed, it is seen: a pattern is trusted only after two different texts of it were measured and gave
 * exactly the same width; if two texts of one pattern ever give different widths, this view's font does not have equal digits
 * and the shortcut is switched off for good (every text is measured, as before). So the width handed back is always one that
 * a real measuring of a text of the same pattern gave, bit for bit.
 *
 * Plain Java (no Android): the measuring is passed in, so the host tests check the rule.
 */
final class DigitWidths {
    interface Measure { float width(CharSequence text); }

    private static final int MAX_PATTERNS = 64;   // a live cell shows a handful of patterns; more is a cell of free text
    private final java.util.HashMap<String, Entry> seen = new java.util.HashMap<String, Entry>();
    private boolean off;
    /** Diagnostics: widths handed back without measuring, and measurings. */
    long saved, measured;

    private static final class Entry {
        final float width;
        final String text;   // the text that was measured for it
        boolean trusted;
        Entry(float width, String text) { this.width = width; this.text = text; }
    }

    /** The text with every digit 1-9 written as 0, or null when it has none (nothing to share then). */
    static String pattern(CharSequence t) {
        char[] c = null;
        final int n = t.length();
        for (int i = 0; i < n; i++) {
            final char ch = t.charAt(i);
            if (ch >= '1' && ch <= '9') {
                if (c == null) { c = new char[n]; for (int k = 0; k < n; k++) c[k] = t.charAt(k); }
                c[i] = '0';
            }
        }
        return c == null ? null : new String(c);
    }

    /** Everything a width depends on besides the text changed (size, font, paint): the widths seen are forgotten. */
    void clear() { seen.clear(); }

    boolean isOff() { return off; }

    /** The width of {@code t}: from its trusted pattern, else measured (and recorded for the pattern). */
    float width(CharSequence t, Measure m) {
        if (off) { measured++; return m.width(t); }
        final String key = pattern(t);
        if (key == null) { measured++; return m.width(t); }
        final Entry e = seen.get(key);
        if (e != null && e.trusted) { saved++; return e.width; }
        measured++;
        final float w = m.width(t);
        if (e == null) {
            if (seen.size() >= MAX_PATTERNS) seen.clear();
            seen.put(key, new Entry(w, t.toString()));
        } else if (!e.text.contentEquals(t)) {
            if (Float.floatToIntBits(w) == Float.floatToIntBits(e.width)) e.trusted = true;
            else { off = true; seen.clear(); }
        }
        return w;
    }
}
