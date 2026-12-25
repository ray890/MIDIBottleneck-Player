package org.midibottleneck.player;

/**
 * how a row of boxes that you can change shares a width that is too small for all of them (pure Java, host-tested).
 * Before, the first box took all it wanted and the last got what was left: on the LG G6 the Output box beside the Sound buffer
 * was a sliver ("OUT-PUT" over "A" / "A"). Now: when every box fits as wide as it wants, nothing changes; otherwise every box
 * first gets its narrowest width (its widest word, so no word is cut), and what is left is shared in proportion to how much
 * more each box wants; when even the narrowest widths do not fit, they are scaled down together.
 */
final class FairShare {
    private FairShare() { }

    /** The part of its normal size an addition in brackets may shrink to. */
    static final float BRACKET = 0.88f;

    /** Measures a text at a box's normal size (the paint on a phone, a table of the font's widths in the host test). */
    interface Width { float of(CharSequence text); }

    /** the width in which every one of these values shows without a word being cut: the widest piece that never breaks ({@link StatUnits#boxValue}).
     *  An addition in brackets ("(OpenSL ES)" after AAudio, rare) may be drawn a little smaller, as the box does by itself, so it does not cost the usual values their one line (sideways on the LG G6 it was 10 pixels short). */
    static float widestPiece(String[] values, boolean tick, Width width) {
        float w = 0;
        for (String v : values) for (String piece : StatUnits.boxValue(v, tick).split(" ")) w = Math.max(w, width.of(piece) * (piece.startsWith("(") ? BRACKET : 1f));
        return w;
    }

    /**
     * project decision: Output and Mode "should fit on their own line if their width weren't excessive"): boxes that
     * say every value they can show ({@code need}: the width each takes for all of them) share one line whenever these widths fit. Worked
     * out from what they CAN show, never from what they show now, so nothing moves sideways or to another line when Play starts.
     * @param space the row's width, gaps included
     * @return equal widths when every box fits its share (the page's columns), else each its need and an equal part of the rest;
     *         null when they do not fit on one line (large text, a narrow window): each then takes a line of its own
     */
    static int[] steady(int[] need, int space, int gap) {
        final int n = need.length, room = space - (n - 1) * gap;
        if (n == 0) return null;
        final int[] out = new int[n];
        long sum = 0;
        boolean equal = true;
        for (int w : need) { sum += w; equal &= w <= room / n; }
        if (room <= 0 || sum > room) return null;
        final int spare = equal ? room : (int) (room - sum);
        for (int i = 0; i < n; i++) out[i] = (equal ? 0 : need[i]) + spare / n + (!equal && i < spare % n ? 1 : 0);
        return out;
    }

    /**
     * @param want   the width each box wants (its longest value on one line)
     * @param least  the narrowest width each box can take without cutting a word (at most its {@code want})
     * @param space  the width the boxes share (the row's width less the gaps between them)
     * @return the width of each box, or null when every box can have what it wants
     */
    static int[] widths(int[] want, int[] least, int space) {
        final int n = want.length;
        long sumWant = 0, sumLeast = 0;
        for (int i = 0; i < n; i++) { sumWant += want[i]; sumLeast += Math.min(least[i], want[i]); }
        if (sumWant <= space || n == 0) return null;
        final int[] out = new int[n];
        if (sumLeast >= space) {
            for (int i = 0; i < n; i++) out[i] = (int) (sumLeast <= 0 ? space / n : Math.min(least[i], want[i]) * (long) Math.max(0, space) / sumLeast);
        } else {
            final long extra = space - sumLeast, room = sumWant - sumLeast;
            for (int i = 0; i < n; i++) {
                final int lo = Math.min(least[i], want[i]);
                out[i] = (int) (lo + (want[i] - lo) * extra / room);
            }
        }
        return out;
    }
}
