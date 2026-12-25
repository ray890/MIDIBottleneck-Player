package org.midibottleneck.player;

/**
 * The arithmetic of the Channels grid, without any Android class: which cell lies under a touch, how far the grid may be
 * scrolled, how a column grows to fit a longer value, and the cell reached by a key. The grid is 16 columns by 16 rows.
 * The Ch column (column 0) and the heading row stay in place while the rest scrolls, so the channel number and the column
 * name are always in view.
 */
final class ChannelGridLayout {
    private ChannelGridLayout() { }

    static final int COLUMNS = 16, ROWS = 16;
    /** {@link #rowAt} for a position in the heading row. */
    static final int HEADER = -1;
    /** {@link #rowAt} and {@link #columnAt} for a position outside the grid. */
    static final int NONE = -2;

    /** The width of the first {@code count} columns. */
    static int sum(int[] widths, int from, int to) {
        int w = 0;
        for (int i = from; i < to && i < widths.length; i++) w += widths[i];
        return w;
    }

    /**
     * The column under a horizontal position of the view. Column 0 is fixed at the left edge; the others are shifted left by
     * {@code scrollX}. A position under the fixed column that belongs to a scrolled column is not reachable (the fixed one is on top).
     */
    static int columnAt(int x, int scrollX, int[] widths) {
        if (x < 0) return NONE;
        if (x < widths[0]) return 0;
        int at = x - widths[0] + scrollX;
        int left = 0;
        for (int c = 1; c < widths.length; c++) {
            if (at < left + widths[c]) return c;
            left += widths[c];
        }
        return NONE;
    }

    /** The row under a vertical position of the view: {@link #HEADER}, 0 to 15, or {@link #NONE}. */
    static int rowAt(int y, int scrollY, int headerHeight, int rowHeight) {
        if (y < 0) return NONE;
        if (y < headerHeight) return HEADER;
        int row = (y - headerHeight + scrollY) / rowHeight;
        return row >= ROWS ? NONE : row;
    }

    /** The largest scroll offset: how much of the content does not fit into the viewport (never negative). */
    static int maxScroll(int content, int viewport) { return Math.max(0, content - viewport); }

    static int clamp(int value, int max) { return value < 0 ? 0 : value > max ? max : value; }

    /** Left edge of column {@code c} in the scrolled area (column 1 starts at 0), or the fixed column's 0 for column 0. */
    static int scrolledLeft(int c, int[] widths) { return c <= 0 ? 0 : sum(widths, 1, c); }

    /**
     * A column only ever grows: when a value needs {@code needed} pixels and the column is narrower, the column becomes that
     * wide (so a growing number never cuts off, and the neighbours move only the first time a longer value shows up).
     */
    static boolean widen(int[] widths, int column, int needed) {
        if (column < 0 || column >= widths.length || needed <= widths[column]) return false;
        widths[column] = needed;
        return true;
    }

    /** The scroll offset that brings the column fully into view (the smallest change from {@code scrollX}). */
    static int scrollToColumn(int column, int scrollX, int[] widths, int viewportWidth) {
        if (column <= 0) return scrollX;
        int left = scrolledLeft(column, widths), right = left + widths[column];
        int visible = viewportWidth - widths[0];
        if (left < scrollX) return left;
        if (right > scrollX + visible) return Math.max(0, right - visible);
        return scrollX;
    }

    // ---- the lines above the table, on a small screen

    /**
     * Whether the lines above the table (Presets, Track routing, the hint) are put away while the sheet with a value is open, so that the
     * cell being edited stays in sight. {@code body} is the room of table, lines and sheet together; none of the heights depends on whether
     * the lines are away now, so the answer cannot flip to and fro by itself. They go when fewer than three rows would be left, and come back
     * only when four fit: a message that appears in the sheet does not move the table twice.
     */
    static boolean linesAway(boolean awayNow, boolean sheetOpen, int body, int sheet, int lines, int header, int rowHeight) {
        if (!sheetOpen) return false;
        return body - sheet - lines - header < (awayNow ? 4 : 3) * rowHeight;
    }

    /**
     * how high the sheet under the table may get: 55 % of the screen, and never more than the room the page has ({@code room},
     * less than 0: not known). With the keyboard open the room is much smaller; the sheet took its 55 % all the same, so its typing field
     * and "Apply" lay below the edge, and it did not scroll because it believed it had the height.
     */
    static int sheetLimit(int screen, int room) {
        final int limit = (int) (screen * 0.55f);
        return room < 0 ? limit : Math.min(limit, room);
    }

    // ---- "Fit to screen" (the user's)

    static final int HEAD_LINE = 0, HEAD_WRAPPED = 1, HEAD_TURNED = 2;
    /** Row and heading heights, and the gap at the sides of a cell, for a text size of 1. */
    static final float FIT_ROW = 1.24f, FIT_HEAD = 0.85f, FIT_PAD = 0.3f, FIT_PAD_SHORT = 0.2f;
    /** Below this text size, in dp, the fitted table writes its long values short ({@link #shortText}), when that gives a tenth larger text or more. */
    static final int FIT_FULL_LEAST = 9;

    /** How the whole table is drawn in a given room. */
    static final class Fit {
        float text;       // the text size of the cells
        float pad;        // the gap at the sides of a cell, for a text size of 1
        boolean shorter;  // the cells show shortText()
        int head;         // HEAD_...
        int header;       // the heading row's height
        int[] tops;       // as tops()
        int[] widths;     // of the columns on show
        boolean whole;    // false: at the smallest text the table is larger than the room, so it scrolls
    }

    /**
     * The largest text with which all 16 rows and all the columns are in the room. {@code cell} is what a column's values need, {@code word} its
     * heading's longest word, {@code line} its whole heading, all as widths for a text size of 1 (the headings' own size is {@link #FIT_HEAD} of
     * the cells'); {@code lines} is how many lines a heading broken at its words takes. The headings stand on one line, on several, or turned
     * upright, whichever leaves the largest text. The room that is left over goes to the rows and columns; a row is never higher than {@code rowMost}.
     */
    static Fit fit(int width, int height, float least, float most, int rowMost, float[] cell, float[] word, float[] line, int lines) {
        return fit(width, height, least, most, rowMost, cell, word, line, lines, FIT_PAD);
    }

    /**
     * {@link #fit(int, int, float, float, int, float[], float[], float[], int)}, but where that text would be smaller than {@code fullLeast} the long
     * values are written short ({@code shortCell} is what they need then) with a smaller gap, if the text really gets larger by it.
     */
    static Fit fitReadable(int width, int height, float least, float fullLeast, float most, int rowMost, float[] cell, float[] shortCell, float[] word, float[] line, int lines) {
        final Fit full = fit(width, height, least, most, rowMost, cell, word, line, lines, FIT_PAD);
        if (full.whole && full.text >= fullLeast) return full;
        final Fit s = fit(width, height, least, most, rowMost, shortCell, word, line, lines, FIT_PAD_SHORT);
        if (s.text < full.text * 1.1f && (full.whole || !s.whole)) return full;
        s.shorter = true;
        return s;
    }

    /** A value as the fitted table writes it where room is short: Program without the instrument's name, Position without its thousandths. */
    static String shortText(int column, String text) {
        final int cut = column == PROGRAM ? text.indexOf(" \u2014 ") : column == POSITION ? text.lastIndexOf('.') : -1;
        return cut <= 0 ? text : text.substring(0, cut);
    }

    /** The song's value in a fitted cell, without the core's word "song": it stands small and grey beside the sent value. */
    static String shortSong(String song) { return song == null ? null : song.replace("song ", ""); }

    private static final int PROGRAM = 8, POSITION = 15;

    private static Fit fit(int width, int height, float least, float most, int rowMost, float[] cell, float[] word, float[] line, int lines, float pad) {
        final int n = cell.length;
        Fit best = null;
        float[] bestUnits = null;
        for (int head = HEAD_LINE; head <= HEAD_TURNED; head++) {
            float longest = 0, sum = 0;
            final float[] units = new float[n];
            for (int i = 0; i < n; i++) {
                longest = Math.max(longest, line[i]);
                final float h = head == HEAD_LINE ? line[i] : head == HEAD_WRAPPED ? word[i] : 1.2f;
                units[i] = Math.max(cell[i], h * FIT_HEAD) + 2 * pad;
                sum += units[i];
            }
            final float headUnits = head == HEAD_TURNED ? longest * FIT_HEAD + 2 * FIT_PAD : (head == HEAD_LINE ? 1 : lines) * FIT_HEAD * 1.2f + FIT_PAD;
            final float text = Math.min(most, Math.min(width / sum, height / (ROWS * FIT_ROW + headUnits)));
            if (best != null && text <= best.text * 1.02f) continue;   // turned headings only for a text that is really larger
            best = new Fit();
            best.text = text;
            best.head = head;
            best.pad = pad;
            best.header = (int) Math.ceil(headUnits * Math.max(text, least));
            bestUnits = units;
        }
        best.whole = best.text >= least;
        if (!best.whole) best.text = least;
        final int rowLeast = (int) Math.ceil(FIT_ROW * best.text), rows = Math.max(0, height - best.header);
        best.tops = new int[ROWS + 1];
        final boolean roomy = rows >= ROWS * rowMost;
        for (int r = 1; r <= ROWS; r++) best.tops[r] = roomy ? r * rowMost : best.whole ? (int) ((long) rows * r / ROWS) : r * Math.max(rowLeast, rows / ROWS);
        final int[] natural = new int[n], ids = new int[n];
        for (int i = 0; i < n; i++) { natural[i] = (int) (bestUnits[i] * best.text); ids[i] = i; }
        best.widths = ChannelGroups.fit(natural, ids, width);
        return best;
    }

    /** The line each child of a wrapping row stands on, from its width (less than 0: not shown, line -1). */
    static int[] flowLines(int[] widths, int room, int gap) {
        final int[] out = new int[widths.length];
        int line = 0, x = 0;
        for (int i = 0; i < widths.length; i++) {
            if (widths[i] < 0) { out[i] = -1; continue; }
            if (x > 0 && x + widths[i] > room) { line++; x = 0; }
            out[i] = line;
            x += widths[i] + gap;
        }
        return out;
    }

    /**
     * {@link #flowLines}, but when one line is too short the children from {@code from} on start a line of their own, so that two switches do
     * not stand on two lines. Not where that would take one line more.
     */
    static int[] flowTogether(int[] widths, int from, int room, int gap) {
        final int[] out = flowLines(widths, room, gap);
        int last = 0;
        for (int l : out) last = Math.max(last, l);
        if (last == 0 || from <= 0) return out;
        final int[] left = flowLines(java.util.Arrays.copyOfRange(widths, 0, from), room, gap);
        final int[] right = flowLines(java.util.Arrays.copyOfRange(widths, from, widths.length), room, gap);
        int start = -1, end = -1;
        for (int l : left) start = Math.max(start, l);
        start++;   // 0 when nothing before it is shown
        for (int i = 0; i < right.length; i++) if (right[i] >= 0) { right[i] += start; end = Math.max(end, right[i]); }
        if (end > last) return out;
        System.arraycopy(left, 0, out, 0, from);
        System.arraycopy(right, 0, out, from, right.length);
        return out;
    }

    /**
     * Whether the value changer on a wide screen is one line: names, value, slider and buttons take about 340 dp plus 320 dp of text, which leaves
     * the slider about 120 dp or more. Else, and for a setting with "Fine", the slider gets a line of its own.
     */
    static boolean stripOneLine(int widthDp, float fontScale, boolean fine) { return !fine && widthDp >= 340 + 320 * Math.max(1f, fontScale); }

    // ---- rows of different heights (a row that shows a song value under a sent value is taller)

    /** The top of each row from the row heights: tops[0] = 0, tops[r + 1] = tops[r] + heights[r] (ROWS + 1 entries). */
    static int[] tops(int[] heights) {
        final int[] t = new int[ROWS + 1];
        for (int r = 0; r < ROWS; r++) t[r + 1] = t[r] + heights[r];
        return t;
    }

    /** {@link #rowAt(int, int, int, int)} for rows of different heights. */
    static int rowAt(int y, int scrollY, int headerHeight, int[] tops) {
        if (y < 0) return NONE;
        if (y < headerHeight) return HEADER;
        final int at = y - headerHeight + scrollY;
        if (at >= tops[ROWS]) return NONE;
        int r = 0;
        while (r + 1 < ROWS && at >= tops[r + 1]) r++;
        return r;
    }

    /** {@link #scrollToRow(int, int, int, int)} for rows of different heights. */
    static int scrollToRow(int row, int scrollY, int[] tops, int viewportBodyHeight) {
        if (row < 0) return scrollY;
        final int top = tops[row], bottom = tops[row + 1];
        if (top < scrollY) return top;
        if (bottom > scrollY + viewportBodyHeight) return Math.max(0, bottom - viewportBodyHeight);
        return scrollY;
    }

    /** The first row at least partly below {@code scrollY} (content position), and the last row that starts above {@code scrollY + bodyHeight}. */
    static int firstRow(int scrollY, int[] tops) {
        int r = 0;
        while (r + 1 < ROWS && scrollY >= tops[r + 1]) r++;
        return r;
    }

    static int lastRow(int scrollY, int bodyHeight, int[] tops) {
        int r = firstRow(scrollY, tops);
        while (r + 1 < ROWS && tops[r + 1] < scrollY + bodyHeight) r++;
        return r;
    }

    /** The scroll offset that brings the row fully into view. */
    static int scrollToRow(int row, int scrollY, int rowHeight, int viewportBodyHeight) {
        if (row < 0) return scrollY;
        int top = row * rowHeight, bottom = top + rowHeight;
        if (top < scrollY) return top;
        if (bottom > scrollY + viewportBodyHeight) return Math.max(0, bottom - viewportBodyHeight);
        return scrollY;
    }
}
