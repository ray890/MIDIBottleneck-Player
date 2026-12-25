package org.midibottleneck.player;

/** the arithmetic of {@link FitText} (pure Java, host-tested): which size makes the widest line of a pair fit its box. */
final class PairFit {
    private PairFit() { }

    /** The size (px) that makes a widest line of {@code widestAtBase} fit {@code avail}: the base size, or smaller, never under 60 percent. */
    static float fittedSize(float basePx, float widestAtBase, float avail) {
        if (widestAtBase <= avail || avail <= 0) return basePx;
        return Math.max(basePx * 0.6f, basePx * avail / widestAtBase);
    }

    /**
     * the size that makes a line of {@code widestAtBase} fit {@code avail} with a safety margin. A line measured exactly as
     * wide as the box (or a hair narrower) still broke when drawn, inside its last word ("worst 3.0 m" / "s" in the Late messages box on
     * the Sony): the line breaker's rounding and the letter spacing after the last letter are not in the measured width. The same margin
     * as the captions' (Look.fitWords): the letter spacing plus 2 pixels.
     */
    static float fittedSize(float basePx, float widestAtBase, float avail, float letterSpacingEm) {
        return fittedSize(basePx, widestAtBase + margin(basePx, letterSpacingEm), avail);
    }

    /**
     * the size of a value in a setting's box ({@link #fittedSizeLarge}), with the same margin: beside a tick box, sideways at a
     * large text size, a word made exactly as wide as its room was drawn broken inside ("No l" / "imit", "Of" / "f" on the LG G6).
     */
    static float boxValueSize(float basePx, float normalPx, float widestAtBase, float avail, float letterSpacingEm) {
        return fittedSizeLarge(basePx, normalPx, widestAtBase + margin(basePx, letterSpacingEm), avail);
    }

    /** The widest piece of a text at a text size, as Android measures it there. */
    interface WidthAt { float of(float px); }

    /**
     * {@link #boxValueSize} checked at the size it gives. Android can round every letter's width to a whole pixel, so a word may be
     * wider at the smaller size than the scaled number says ("limit": 5 letters of 37 px in 182 px of room); then half a pixel smaller until it fits,
     * at most 10 percent.
     */
    static float boxValueSize(float basePx, float normalPx, float avail, float letterSpacingEm, WidthAt width) {
        final float size = boxValueSize(basePx, normalPx, width.of(basePx), avail, letterSpacingEm);
        if (size >= basePx) return size;   // measured at this very size
        for (float s = size; s >= size * 0.9f; s -= 0.5f) if (width.of(s) + margin(s, letterSpacingEm) <= avail) return s;
        return size;
    }

    /** The margin a line needs to be drawn whole: the letter spacing (in em, at {@code px}) plus 2 pixels. */
    static float margin(float px, float letterSpacingEm) { return Math.max(0f, letterSpacingEm) * px + 2f; }

    /**
     * The size of the one-line status text: shrinks to 75 % when it is too wide, and with a large font size of the phone on
     * down to what a phone at the normal font size may use ({@code normalPx} is the text's size there), so the end of a
     * long status is not cut off just because the user made the texts larger.
     */
    static float statusSize(float basePx, float normalPx, float widestAtBase, float avail) {
        if (widestAtBase <= avail || avail <= 0) return basePx;
        return Math.max(Math.min(basePx, normalPx) * 0.75f, basePx * avail / widestAtBase);
    }

    /**
     * {@link #fittedSize(float, float, float)} for a phone set to larger texts: down to 60 percent of the size at the normal
     * font size ({@code normalPx}), because at 60 percent of twice the size the last letters were cut off ("Sto", "-5 s"). At the normal
     * font size the same number as before.
     */
    static float fittedSizeLarge(float basePx, float normalPx, float widestAtBase, float avail) {
        if (widestAtBase <= avail || avail <= 0) return basePx;
        return Math.max(Math.min(basePx, normalPx) * 0.6f, basePx * avail / widestAtBase);
    }

    /**
     * a piece that cannot wrap (a number with its unit) is never cut: when {@code size} still leaves it wider than the box,
     * the size that fits the piece; else {@code size}.
     */
    static float wholePiece(float size, float basePx, float pieceAtBase, float avail) {
        if (avail <= 0 || basePx <= 0 || pieceAtBase * size / basePx <= avail) return size;
        return basePx * avail / pieceAtBase;
    }

    /** The lines of {@code text}, split at line breaks (a value of one line gives one entry). */
    static String[] lines(String text) { return text.split("\n", -1); }
}
