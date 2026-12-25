package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.view.GestureDetector;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;
import android.widget.OverScroller;

import org.midibottleneck.core.PlayerBridge;

import java.util.ArrayList;
import java.util.List;

/**
 * The table of the Channels page, drawn by hand: the 16 columns of the desktop Channels window (Ch, Polyphony, Peak polyphony,
 * Sent, Dropped, Override filtered, Bank MSB, Bank LSB, Program, Volume, Expr, Pan, Sustain, Pitch bend, Aftertouch, Position)
 * for the 16 channels. The text, the kind of each cell (normal, forced, historical) and whether a channel is off all come from the
 * shared core; this view draws them and turns touches into cell actions.
 * <p>
 * Touch design: rows are 48 dp (44 dp in landscape) so a finger can hit them; the grid is drawn with lines that keep 3:1 against
 * every fill ({@link ChannelPalette}), odd rows are banded, a forced value has a blue wash and a bar at its left edge besides blue
 * bold, a channel that is off has a darker row with an outlined Ch chip. Not every column shows at once: {@link ChannelGroups}
 * picks the columns (Mix, Sound, Activity, All) and stretches a narrow group to the width of the screen; a wider one scrolls
 * sideways, with the Ch column and the heading row staying in place. A column only ever gets wider (to fit a longer value), so values
 * that change while the song plays never move their neighbours. A tap on a cell is {@link Listener#cellTapped}, a long press
 * {@link Listener#cellLongPressed}; a tap on a heading has the row {@link ChannelGridLayout#HEADER}. When no song is attached the
 * view shows the core's message instead of the table.
 */
final class ChannelGridView extends View {
    interface Listener {
        /** Row is {@link ChannelGridLayout#HEADER} for a heading; the column is the core's column number (0 to 15). */
        void cellTapped(int row, int column);
        void cellLongPressed(int row, int column);
    }

    /** The smallest text of the fitted table, in dp: below it the figures cannot be read, so the table scrolls again. */
    static final int FIT_LEAST = 6;

    private final Palette pal;
    private final String[] columnFlags;
    private final float density, fontScale;
    private final TextPaint regular = new TextPaint(Paint.ANTI_ALIAS_FLAG), bold = new TextPaint(Paint.ANTI_ALIAS_FLAG),
            italic = new TextPaint(Paint.ANTI_ALIAS_FLAG), head = new TextPaint(Paint.ANTI_ALIAS_FLAG),
            message = new TextPaint(Paint.ANTI_ALIAS_FLAG), tipPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG),
            small = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(), stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF box = new RectF();
    private final Rect clip = new Rect();
    private final GestureDetector gestures;
    private final OverScroller scroller;
    private final int pad, rowHeight, minWidthPx, thin, strong;

    private final String[] captions = new String[ChannelGridLayout.COLUMNS], columnTips = new String[ChannelGridLayout.COLUMNS];
    private final Layout[] headings = new Layout[ChannelGridLayout.COLUMNS];
    private final int[] headingWidth = new int[ChannelGridLayout.COLUMNS];
    private final int[] canonical = new int[ChannelGridLayout.COLUMNS];
    private final String[] texts = new String[256];
    private final long[] lastSounding = new long[16];   // when each channel last had notes sounding (for the activity mark)
    private final int[] styles = new int[PlayerBridge.CELL_STYLES];
    /** The width each column needs (by column number); it only grows. */
    private final int[] natural = new int[ChannelGridLayout.COLUMNS];
    /** The columns on show (column numbers, Ch first) and their widths on screen. */
    private int[] shown = ChannelGroups.columns(ChannelGroups.ALL);
    private int[] widths = new int[ChannelGridLayout.COLUMNS];
    private int headerHeight;
    /** "Fit to screen": all rows and columns at once, the text drawn at the size that allows it. Null: the usual table. */
    private final boolean fitting, compactRows;
    private ChannelGridLayout.Fit fit;
    private final float[] cellUnit = new float[ChannelGridLayout.COLUMNS];   // what a column's values need for a text size of 1; it only grows
    private final float[] shortUnit = new float[ChannelGridLayout.COLUMNS];   // the same for ChannelGridLayout.shortText
    private float d;                    // the density, smaller in a fitted cell: rings, bars and the Ch chip shrink with the text
    private int aimRow = -1, aimColumn = -1;   // the cell under a finger that slides over the fitted table
    private boolean aiming;
    private int scrollX, scrollY;
    private boolean hasCells;
    /** The song value under a sent value (second line of a cell), when the core gives one; row tops for rows of different heights. */
    private final String[] songTexts = new String[256];
    private final int[] rowTops = new int[ChannelGridLayout.ROWS + 1];
    private final TextPaint songPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private int songLineHeight;
    private int selectionMask;

    private String detachedMessage = "";
    private Layout detachedLayout;
    private boolean detachedMode;

    private int editRow = -1, editColumn = -1;
    private boolean editRowGrew;
    private int keyRow = 0, keyColumn = 0;
    private boolean keyboardUsed;

    private String tipText;
    private int tipRow = -1, tipColumn = -1;
    private String statusText;
    private Listener listener;
    private final Runnable clearTip = new Runnable() {
        @Override public void run() { tipText = null; invalidate(); }
    };
    private final Runnable clearStatus = new Runnable() {
        @Override public void run() { statusText = null; invalidate(); }
    };

    ChannelGridView(Context c, Palette p, String[] columns, boolean compact, boolean fitToScreen) {
        super(c);
        fitting = fitToScreen;
        compactRows = compact;
        pal = p;
        columnFlags = columns;
        density = c.getResources().getDisplayMetrics().density;
        d = density;
        fontScale = c.getResources().getConfiguration().fontScale;
        pad = Math.round(8 * density);
        rowHeight = Math.round((compact ? 40 : 48) * density);
        minWidthPx = Math.round(52 * density);
        thin = Math.max(1, Math.round(density));
        strong = Math.max(2, Math.round(2 * density));
        regular.setTextSize(Ui.BODY * density * fontScale);
        regular.setTypeface(Typeface.DEFAULT);
        bold.setTextSize(Ui.BODY * density * fontScale);
        bold.setTypeface(Typeface.DEFAULT_BOLD);
        italic.setTextSize(Ui.BODY * density * fontScale);
        italic.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.ITALIC));
        head.setTextSize(Ui.CAPTION * density * fontScale);
        head.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
        head.setColor(ChannelPalette.headerText(p));
        message.setTextSize(Ui.BODY * density * fontScale);
        message.setColor(p.textSecondary);
        tipPaint.setTextSize(Ui.LABEL * density * fontScale);
        small.setTextSize(11 * density * fontScale);
        small.setTypeface(Typeface.DEFAULT_BOLD);
        songPaint.setTextSize(11 * density * fontScale);
        songPaint.setTypeface(Typeface.DEFAULT);
        songLineHeight = Math.round(songPaint.getFontSpacing());
        for (int r = 0; r <= ChannelGridLayout.ROWS; r++) rowTops[r] = r * rowHeight;
        stroke.setStyle(Paint.Style.STROKE);
        fill.setStyle(Paint.Style.FILL);
        for (int i = 0; i < ChannelGridLayout.COLUMNS; i++) {
            captions[i] = columns != null && columns.length >= (i + 1) * PlayerBridge.COLUMN_FIELDS ? columns[i * PlayerBridge.COLUMN_FIELDS] : "";
            columnTips[i] = columns != null && columns.length >= (i + 1) * PlayerBridge.COLUMN_FIELDS ? columns[i * PlayerBridge.COLUMN_FIELDS + 1] : "";
            int w = 72;
            try {
                if (columns != null && columns.length >= (i + 1) * PlayerBridge.COLUMN_FIELDS) w = Integer.parseInt(columns[i * PlayerBridge.COLUMN_FIELDS + 2]);
            } catch (NumberFormatException ignored) {
            }
            canonical[i] = w;
        }
        for (int i = 0; i < styles.length; i++) styles[i] = 0;
        for (int r = 0; r < 16; r++) styles[256 + r] = 1;
        for (int i = 0; i < texts.length; i++) texts[i] = i % 16 == 0 ? String.valueOf(i / 16 + 1) : "—";
        buildHeadings();
        if (fitting) for (int i = 0; i < ChannelGridLayout.COLUMNS; i++) {
            shortUnit[i] = bold.measureText(i == 0 ? "16" : "127") / bold.getTextSize() + (i == 0 ? 0.6f : 0);
            cellUnit[i] = i == 0 ? (bold.measureText("16") + small.measureText(" off")) / bold.getTextSize() : shortUnit[i];
        }
        for (int col = 0; col < ChannelGridLayout.COLUMNS; col++) {
            for (int r = 0; r < 16; r++) fitCell(r, col);
        }
        relayout();
        scroller = new OverScroller(c);
        gestures = new GestureDetector(c, new GestureDetector.SimpleOnGestureListener() {
            @Override public boolean onDown(MotionEvent e) {
                if (!scroller.isFinished()) scroller.abortAnimation();
                return true;
            }
            @Override public boolean onSingleTapUp(MotionEvent e) {
                final int row = ChannelGridLayout.rowAt(Math.round(e.getY()), scrollY, headerHeight, rowTops);
                final int col = columnNumberAt(Math.round(e.getX()));
                if (hasCells && listener != null && row != ChannelGridLayout.NONE && col != ChannelGridLayout.NONE) {
                    performClick();
                    listener.cellTapped(row, col);
                }
                return true;
            }
            @Override public void onShowPress(MotionEvent e) { if (fits()) aim(e); }
            @Override public void onLongPress(MotionEvent e) {
                final int row = ChannelGridLayout.rowAt(Math.round(e.getY()), scrollY, headerHeight, rowTops);
                final int col = columnNumberAt(Math.round(e.getX()));
                if (hasCells && listener != null && row >= 0 && col != ChannelGridLayout.NONE) {
                    performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
                    listener.cellLongPressed(row, col);
                }
            }
            @Override public boolean onScroll(MotionEvent e1, MotionEvent e2, float dx, float dy) {
                if (fits()) {   // nothing to scroll: the finger looks for its cell, lifting it takes the cell
                    aiming = true;
                    aim(e2);
                    return true;
                }
                scrollTo(scrollX + Math.round(dx), scrollY + Math.round(dy));
                return true;
            }
            @Override public boolean onFling(MotionEvent e1, MotionEvent e2, float vx, float vy) {
                if (fits()) return true;
                scroller.fling(scrollX, scrollY, Math.round(-vx), Math.round(-vy), 0, maxX(), 0, maxY());
                postInvalidateOnAnimation();
                return true;
            }
        });
        setFocusable(true);
        setFocusableInTouchMode(false);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        setContentDescription("Channels table, 16 channels");
        // the hold's fill sweeps across the cell whose long press opens its menu
        HoldFill.attach(this, p.accent, 0, new HoldFill.Area() {
            @Override public android.graphics.Rect at(float x, float y) { return heldCell(Math.round(x), Math.round(y)); }
        });
    }

    /** The on-screen rectangle of the cell at (x, y) when a long press there acts (as {@code onLongPress} decides), else null. */
    private android.graphics.Rect heldCell(int x, int y) {
        if (detached() || !hasCells || listener == null) return null;
        final int row = ChannelGridLayout.rowAt(y, scrollY, headerHeight, rowTops);
        final int idx = ChannelGridLayout.columnAt(x, scrollX, widths);
        if (row < 0 || idx < 0 || idx >= shown.length) return null;
        // an attribute cell's hold is the right-click (a forced value back to Auto, a historical one back to the
        // song's value); on a cell that is neither it does nothing, so it shows no fill (the Volume cell showing a dash opened nothing)
        if (shown[idx] != 0 && isAttribute(shown[idx]) && ChannelColors.color(styles[row * 16 + shown[idx]]) == ChannelColors.NORMAL) return null;
        int left = 0;
        if (idx > 0) {
            left = widths[0] - scrollX;
            for (int i = 1; i < idx; i++) left += widths[i];
        }
        final int top = headerHeight + rowTops[row] - scrollY;
        final android.graphics.Rect r = new android.graphics.Rect(left, top, left + widths[idx], top + rowH(row));
        // the scrolled body is drawn only right of the fixed column and below the heading row
        if (!r.intersect(idx > 0 ? widths[0] : 0, headerHeight, getWidth(), getHeight())) return null;
        return r;
    }

    /** The whole table is on the screen (the fit mode, unless even the smallest text is too large for it). */
    private boolean fits() { return fit != null && fit.whole && hasCells && !detached(); }

    private void aim(MotionEvent e) {
        int row = ChannelGridLayout.rowAt(Math.round(e.getY()), scrollY, headerHeight, rowTops), col = columnNumberAt(Math.round(e.getX()));
        if (row < 0 || col < 0) row = col = -1;
        if (row == aimRow && col == aimColumn) return;
        aimRow = row;
        aimColumn = col;
        invalidate();
    }

    private void aimDone() {
        aiming = false;
        if (aimRow < 0) return;
        aimRow = aimColumn = -1;
        invalidate();
    }

    void setListener(Listener l) { listener = l; }

    // ------------------------------------------------------------------------------------------------ columns on show

    /** Shows these columns (the core's column numbers, Ch first). */
    void setColumns(int[] ids) {
        shown = ids.clone();
        relayout();
        clampScroll();
        if (ChannelGroups.indexOf(shown, keyColumn) < 0) keyColumn = shown.length > 1 ? shown[1] : 0;
        if (editRow >= 0) ensureVisible(editRow, editColumn);
        invalidate();
        invalidateAccessibility();
    }

    int[] columnsShown() { return shown.clone(); }

    private int columnNumberAt(int x) {
        final int idx = ChannelGridLayout.columnAt(x, scrollX, widths);
        return idx < 0 || idx >= shown.length ? ChannelGridLayout.NONE : shown[idx];
    }

    /** Recomputes the on-screen widths: the natural width of each shown column, stretched to the view's width when it is narrower. */
    private void relayout() {
        if (fitting && getWidth() > 0 && getHeight() > 0) {
            final int n = shown.length;
            final float[] cell = new float[n], shortCell = new float[n], word = new float[n], line = new float[n];
            int lines = 1;
            for (int i = 0; i < n; i++) {
                cell[i] = cellUnit[shown[i]];
                shortCell[i] = shortUnit[shown[i]];
                line[i] = head.measureText(captions[shown[i]]) / head.getTextSize();
                final String[] words = captions[shown[i]].split(" ");
                lines = Math.max(lines, words.length);
                for (String w : words) word[i] = Math.max(word[i], head.measureText(w) / head.getTextSize());
            }
            fit = ChannelGridLayout.fitReadable(getWidth(), getHeight(), FIT_LEAST * density, ChannelGridLayout.FIT_FULL_LEAST * density, Ui.BODY * density * fontScale, rowHeight, cell, shortCell, word, line, lines);
            for (TextPaint p : new TextPaint[] { regular, bold, italic }) p.setTextSize(fit.text);
            head.setTextSize(fit.text * ChannelGridLayout.FIT_HEAD);
            songPaint.setTextSize(fit.text * 0.75f);
            small.setTextSize(fit.text * 0.75f);
            d = density * Math.min(1, fit.text / (Ui.BODY * density));
            headerHeight = fit.header;
            widths = fit.widths;
            System.arraycopy(fit.tops, 0, rowTops, 0, rowTops.length);
            return;
        }
        widths = ChannelGroups.fit(natural, shown, getWidth());
    }

    // ------------------------------------------------------------------------------------------------ data

    /** What the shared grid model has now: the style numbers of every cell and the text of the cells that changed ({@code null} elsewhere). */
    void setCells(String[] changed, int[] newStyles) {
        boolean different = !hasCells;
        for (int i = 0; i < styles.length && i < newStyles.length; i++) {
            if (styles[i] != newStyles[i]) { styles[i] = newStyles[i]; different = true; }
        }
        boolean widened = false, heights = false;
        for (int i = 0; i < 256 && i < changed.length; i++) {
            if (changed[i] == null) continue;
            final int nl = changed[i].indexOf('\n');
            final String first = nl < 0 ? changed[i] : changed[i].substring(0, nl);
            final String song = nl < 0 ? null : changed[i].substring(nl + 1);
            texts[i] = first;
            if ((song == null) != (songTexts[i] == null)) heights = true;
            songTexts[i] = song;
            different = true;
            if (fitCell(i / 16, i % 16)) widened = true;
        }
        if (heights && !fitting) rebuildRowTops();   // fitted: the song's value stands beside the sent one, all rows are as high as they were
        hasCells = true;
        if (widened) { relayout(); clampScroll(); }
        if (!different) return;   // nothing moved: no repaint
        invalidate();
        invalidateAccessibility();
    }

    boolean isAttribute(int column) {
        return columnFlags != null && columnFlags.length >= (column + 1) * PlayerBridge.COLUMN_FIELDS
                && "1".equals(columnFlags[column * PlayerBridge.COLUMN_FIELDS + 3]);
    }

    boolean channelEnabled(int row) { return row >= 0 && row < 16 && styles[256 + row] != 0; }

    /** The core's message instead of the table (no song attached), or null to show the table. */
    void setDetached(String messageOrNull) {
        final boolean detached = messageOrNull != null;
        final String text = detached ? messageOrNull : "";
        if (detached == detachedMode && text.equals(detachedMessage)) return;
        detachedMessage = text;
        detachedMode = detached;
        detachedLayout = null;
        if (detached) { scrollX = 0; scrollY = 0; }
        invalidate();
        invalidateAccessibility();
    }

    private boolean detached() { return detachedMode; }

    /** The cell the editor is open on (row -1: none); it is outlined, and scrolled into view. */
    void setEditCell(int row, int column) {
        if (row == editRow && column == editColumn) return;
        editRow = row;
        editColumn = column;
        if (row >= 0) ensureVisible(row, column);
        invalidate();
    }

    /**
     * a forced value shows the song's value under it, which makes the row taller: on a small screen its lower part was cut off.
     * The page calls this when no finger drags the value. Only once after the row grew: the user may scroll the table while a value is open.
     */
    void keepEditedRowInSight() {
        if (!editRowGrew) return;
        editRowGrew = false;
        if (editRow >= 0) ensureVisible(editRow, editColumn);
    }

    /** A short message under a cell (the desktop's cell tooltip after a refused request). */
    void showTip(int row, int column, String text, int milliseconds) {
        tipText = ChannelText.touch(text);
        tipRow = row;
        tipColumn = column;
        removeCallbacks(clearTip);
        postDelayed(clearTip, Math.max(1000, milliseconds + 1500));
        if (row >= 0) ensureVisible(row, column);
        invalidate();
    }

    /** The status line at the lower left corner of the table. */
    void showStatus(String text, int milliseconds) {
        statusText = ChannelText.touch(text);
        removeCallbacks(clearStatus);
        postDelayed(clearStatus, Math.max(1500, milliseconds + 1500));
        invalidate();
    }

    String columnCaption(int column) { return captions[column]; }
    String columnTip(int column) { return columnTips[column]; }
    String cellText(int row, int column) { return texts[row * 16 + column]; }

    /** The height of a row: the usual one, plus a line for the song values when any cell of the row has one. */
    private int rowH(int row) { return rowTops[row + 1] - rowTops[row]; }

    private void rebuildRowTops() {
        final int[] h = new int[ChannelGridLayout.ROWS];
        for (int r = 0; r < h.length; r++) {
            boolean song = false;
            for (int c = 1; c < 16 && !song; c++) song = songTexts[r * 16 + c] != null && !songTexts[r * 16 + c].isEmpty();
            h[r] = rowHeight + (song ? songLineHeight : 0);
        }
        final int[] t = ChannelGridLayout.tops(h);
        if (editRow >= 0 && h[editRow] > rowH(editRow)) editRowGrew = true;
        System.arraycopy(t, 0, rowTops, 0, t.length);
        clampScroll();
    }

    /** The channels that are selected (bit n = channel n + 1): drawn on the Ch cell. */
    void setSelection(int mask) {
        if (mask == selectionMask) return;
        selectionMask = mask;
        invalidate();
        if (isAttachedToWindow()) sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
    }

    /** Whether any row shows a song value. */
    boolean hasSongLines() { return rowTops[ChannelGridLayout.ROWS] > ChannelGridLayout.ROWS * rowHeight; }

    void ensureVisible(int row, int column) {
        final int idx = ChannelGroups.indexOf(shown, column);
        int x = scrollX;
        if (idx >= 0) x = ChannelGridLayout.scrollToColumn(idx, scrollX, widths, getWidth());
        final int y = ChannelGridLayout.scrollToRow(row, scrollY, rowTops, Math.max(rowHeight, getHeight() - headerHeight));
        if (x != scrollX || y != scrollY) scrollTo(x, y);
    }

    /** The height of the heading, and of a row without a song value: what the page needs to know how many rows a room holds. */
    int headingPixels() { return headerHeight; }
    int rowPixels() { return rowHeight; }

    // ------------------------------------------------------------------------------------------------ measuring

    /** Makes column {@code col} wide enough for the text of the cell; true when the column grew. */
    private boolean fitCell(int row, int col) {
        if (fitting) {
            if (col == 0) return false;
            final TextPaint fp = font(styles[row * 16 + col]);
            final String under = songTexts[row * 16 + col];
            final float beside = under == null || under.isEmpty() ? 0 : songPaint.measureText(ChannelGridLayout.shortSong(under)) / songPaint.getTextSize() * 0.75f + 0.3f;
            final float unit = fp.measureText(texts[row * 16 + col]) / fp.getTextSize() + beside;
            final float shorter = fp.measureText(ChannelGridLayout.shortText(col, texts[row * 16 + col])) / fp.getTextSize()
                    + (beside == 0 ? 0 : songPaint.measureText(ChannelGridLayout.shortText(col, ChannelGridLayout.shortSong(under))) / songPaint.getTextSize() * 0.75f + 0.3f);
            boolean grew = false;
            if (unit > cellUnit[col] + 0.01f) { cellUnit[col] = unit; grew = true; }
            if (shorter > shortUnit[col] + 0.01f) { shortUnit[col] = shorter; grew = true; }
            return grew;
        }
        final int style = styles[row * 16 + col];
        final TextPaint p = font(style);
        final String text = col == 0 ? channelNumber(texts[row * 16 + col]) : texts[row * 16 + col];
        final int need = Math.round(p.measureText(text)) + 2 * pad + (col == 0 ? Math.round(8 * density) : 0);
        final String song = songTexts[row * 16 + col];
        final int needSong = song == null ? 0 : Math.round(songPaint.measureText(song)) + 2 * pad;
        return ChannelGridLayout.widen(natural, col, Math.max(need, needSong));
    }

    private TextPaint font(int style) {
        final int f = ChannelColors.font(style);
        return f == ChannelColors.BOLD ? bold : f == ChannelColors.ITALIC ? italic : regular;
    }

    private void buildHeadings() {
        int tallest = 0;
        for (int c = 0; c < ChannelGridLayout.COLUMNS; c++) {
            // a heading wraps at its words, so a column is at least as wide as the longest word
            int longest = 0;
            for (String word : captions[c].split(" ")) longest = Math.max(longest, Math.round(head.measureText(word)));
            final int base = Math.round(canonical[c] * density * (c == 8 ? 1.25f : 0.9f));
            natural[c] = c == 0 ? Math.round(52 * density) : Math.max(Math.max(minWidthPx, base), longest + 2 * pad);
            headingWidth[c] = Math.max(1, natural[c] - 2 * pad);
            headings[c] = StaticLayout.Builder.obtain(captions[c], 0, captions[c].length(), head, headingWidth[c])
                    .setAlignment(c == 0 ? Layout.Alignment.ALIGN_CENTER : Layout.Alignment.ALIGN_OPPOSITE).build();
            tallest = Math.max(tallest, headings[c].getHeight());
        }
        headerHeight = Math.max(rowHeight, tallest + (compactRows ? pad / 2 : 2 * pad));
    }

    private int contentWidth() { return ChannelGridLayout.sum(widths, 0, shown.length); }

    private int maxX() { return ChannelGridLayout.maxScroll(contentWidth() - widths[0], Math.max(0, getWidth() - widths[0])); }

    private int maxY() { return ChannelGridLayout.maxScroll(rowTops[ChannelGridLayout.ROWS], Math.max(0, getHeight() - headerHeight)); }

    private void clampScroll() {
        scrollX = ChannelGridLayout.clamp(scrollX, maxX());
        scrollY = ChannelGridLayout.clamp(scrollY, maxY());
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        detachedLayout = null;
        relayout();
        clampScroll();
        if (editRow >= 0 && h != oh) ensureVisible(editRow, editColumn);   // the sheet opened or closed: keep the edited cell in view
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        // fills the room it is given; at least four rows and the heading when the parent lets it be small
        final int w = MeasureSpec.getSize(widthSpec);
        int h = MeasureSpec.getSize(heightSpec);
        if (MeasureSpec.getMode(heightSpec) == MeasureSpec.UNSPECIFIED) h = headerHeight + 6 * rowHeight;
        setMeasuredDimension(w, h);
    }

    // ------------------------------------------------------------------------------------------------ scrolling

    @Override public void scrollTo(int x, int y) {
        final int nx = ChannelGridLayout.clamp(x, maxX()), ny = ChannelGridLayout.clamp(y, maxY());
        if (nx == scrollX && ny == scrollY) return;
        scrollX = nx;
        scrollY = ny;
        postInvalidateOnAnimation();
    }

    @Override public void computeScroll() {
        if (scroller.computeScrollOffset()) {
            scrollX = ChannelGridLayout.clamp(scroller.getCurrX(), maxX());
            scrollY = ChannelGridLayout.clamp(scroller.getCurrY(), maxY());
            postInvalidateOnAnimation();
        }
    }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        if (detached()) return super.onTouchEvent(ev);
        final boolean slid = aiming;
        final int toRow = aimRow, toColumn = aimColumn;
        boolean handled = gestures.onTouchEvent(ev);
        if (ev.getActionMasked() == MotionEvent.ACTION_UP || ev.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            aimDone();
            if (slid && ev.getActionMasked() == MotionEvent.ACTION_UP && toRow >= 0 && listener != null) listener.cellTapped(toRow, toColumn);
        }
        if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) getParent().requestDisallowInterceptTouchEvent(true);
        return handled || super.onTouchEvent(ev);
    }

    @Override public boolean performClick() { return super.performClick(); }

    // ------------------------------------------------------------------------------------------------ keys (a hardware keyboard)

    @Override public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (detached()) return super.onKeyDown(keyCode, event);
        int nav = -1;
        final boolean ctrl = event.isCtrlPressed();
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_LEFT: nav = PlayerBridge.NAV_LEFT; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: nav = PlayerBridge.NAV_RIGHT; break;
            case KeyEvent.KEYCODE_DPAD_UP: nav = PlayerBridge.NAV_UP; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: nav = PlayerBridge.NAV_DOWN; break;
            case KeyEvent.KEYCODE_MOVE_HOME: nav = ctrl ? PlayerBridge.NAV_CTRL_HOME : PlayerBridge.NAV_HOME; break;
            case KeyEvent.KEYCODE_MOVE_END: nav = ctrl ? PlayerBridge.NAV_CTRL_END : PlayerBridge.NAV_END; break;
            case KeyEvent.KEYCODE_PAGE_UP: nav = PlayerBridge.NAV_PAGE_UP; break;
            case KeyEvent.KEYCODE_PAGE_DOWN: nav = PlayerBridge.NAV_PAGE_DOWN; break;
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_F2:
                keyboardUsed = true;
                if (listener != null) listener.cellTapped(keyRow, keyColumn);
                invalidate();
                return true;
            case KeyEvent.KEYCODE_SPACE:   // the desktop's Space: the channel of the current cell
                keyboardUsed = true;
                if (listener != null) listener.cellTapped(keyRow, 0);
                return true;
            case KeyEvent.KEYCODE_FORWARD_DEL:   // the desktop's Delete: the right-click
            case KeyEvent.KEYCODE_DEL:
                keyboardUsed = true;
                if (listener != null) listener.cellLongPressed(keyRow, keyColumn);
                return true;
            default: return super.onKeyDown(keyCode, event);
        }
        keyboardUsed = true;
        final int pageRows = Math.max(1, (getHeight() - headerHeight) / rowHeight);
        int to = PlayerBridge.channelsNavigate(keyRow, keyColumn, nav, pageRows);
        // a column that is not on show is passed over (left and right keep going the same way)
        for (int guard = 0; guard < 16 && ChannelGroups.indexOf(shown, to % 16) < 0; guard++) {
            final int step = nav == PlayerBridge.NAV_LEFT || nav == PlayerBridge.NAV_END ? -1 : 1;
            final int next = PlayerBridge.channelsNavigate(to / 16, to % 16, step < 0 ? PlayerBridge.NAV_LEFT : PlayerBridge.NAV_RIGHT, pageRows);
            if (next == to) { to = (to / 16) * 16 + (shown.length > 1 ? shown[1] : 0); break; }
            to = next;
        }
        keyRow = to / 16;
        keyColumn = to % 16;
        ensureVisible(keyRow, keyColumn);
        invalidate();
        return true;
    }

    // ------------------------------------------------------------------------------------------------ drawing

    /** "3 off" (the core's text for a channel that is off) to "3". */
    static String channelNumber(String coreText) {
        final int space = coreText.indexOf(' ');
        return space < 0 ? coreText : coreText.substring(0, space);
    }

    private void ensureDetachedLayout() {
        if (detachedLayout != null || getWidth() <= 0) return;
        final int w = Math.max(1, getWidth() - 4 * pad);
        detachedLayout = StaticLayout.Builder.obtain(detachedMessage, 0, detachedMessage.length(), message, w).setAlignment(Layout.Alignment.ALIGN_CENTER).build();
    }

    @Override protected void onDraw(Canvas canvas) {
        canvas.drawColor(pal.surface);
        if (detached()) {
            ensureDetachedLayout();
            if (detachedLayout != null) {
                canvas.save();
                canvas.translate(2 * pad, Math.max(pad, (getHeight() - detachedLayout.getHeight()) / 2f));
                detachedLayout.draw(canvas);
                canvas.restore();
            }
            return;
        }
        final int w = getWidth(), h = getHeight(), fixedW = widths[0];
        if (!canvas.getClipBounds(clip)) return;
        // the scrolled body
        canvas.save();
        canvas.clipRect(fixedW, headerHeight, w, h);
        final int firstRow = ChannelGridLayout.firstRow(scrollY, rowTops), lastRow = ChannelGridLayout.lastRow(scrollY, h - headerHeight, rowTops);
        int left = fixedW - scrollX;
        for (int i = 1; i < shown.length; i++) {
            if (left + widths[i] > fixedW && left < w) {
                for (int r = firstRow; r <= lastRow; r++) drawCell(canvas, r, shown[i], left, headerHeight + rowTops[r] - scrollY, widths[i]);
            }
            left += widths[i];
        }
        canvas.restore();
        // the fixed Ch column
        canvas.save();
        canvas.clipRect(0, headerHeight, fixedW, h);
        for (int r = firstRow; r <= lastRow; r++) drawCell(canvas, r, 0, 0, headerHeight + rowTops[r] - scrollY, fixedW);
        canvas.restore();
        // the headings, drawn last so scrolled rows never show through
        fill.setColor(ChannelPalette.headerFill(pal));
        canvas.drawRect(0, 0, w, headerHeight, fill);
        canvas.save();
        canvas.clipRect(fixedW, 0, w, headerHeight);
        left = fixedW - scrollX;
        for (int i = 1; i < shown.length; i++) {
            if (left + widths[i] > fixedW && left < w) drawHeading(canvas, shown[i], left, widths[i]);
            left += widths[i];
        }
        canvas.restore();
        drawHeading(canvas, 0, 0, fixedW);
        // the strong lines: under the headings, beside the Ch column, around the table
        fill.setColor(ChannelPalette.gridStrong(pal));
        canvas.drawRect(0, headerHeight - strong, w, headerHeight, fill);
        canvas.drawRect(fixedW - strong, 0, fixedW, h, fill);
        canvas.drawRect(0, 0, w, strong, fill);
        canvas.drawRect(0, 0, strong, h, fill);
        canvas.drawRect(w - strong, 0, w, h, fill);
        // a sign that there is more to the right or below
        drawEdgeShadow(canvas, w, h, fixedW);
        drawEditOutline(canvas);
        drawAim(canvas);
        drawTip(canvas);
        drawStatus(canvas);
    }

    /** A soft strong-coloured edge where the table continues beyond the view, so a hidden column is not a surprise. */
    private void drawEdgeShadow(Canvas canvas, int w, int h, int fixedW) {
        if (scrollX < maxX()) {
            fill.setColor(ChannelPalette.gridStrong(pal));
            final float x = w - strong - 6 * density;
            box.set(x, headerHeight + 8 * density, w - strong - 2 * density, headerHeight + 8 * density + 28 * density);
            canvas.drawRoundRect(box, 2 * density, 2 * density, fill);
        }
    }

    /** While the finger rests on or slides over the fitted table: a frame around the cell under it, and its name and value in full size above the finger. */
    private void drawAim(Canvas canvas) {
        if (aimRow < 0 || !cellBounds(aimRow, aimColumn, clip)) return;
        stroke.setColor(pal.accent);
        stroke.setStrokeWidth(2 * density);
        canvas.drawRect(clip, stroke);
        final float x = clip.left - 40 * density, y = clip.top - 28 * density;
        final String text = aimColumn == 0 ? ChannelText.describeCell(aimRow, 0, "", texts[aimRow * 16], null) : ChannelText.cellWords(aimRow, captions[aimColumn], texts[aimRow * 16 + aimColumn], songTexts[aimRow * 16 + aimColumn]);
        if (y > 40 * density) drawBubble(canvas, text, x, y, true); else drawBubble(canvas, text, clip.right + 44 * density, clip.top, false);
    }

    private void drawFitHeading(Canvas canvas, int col, int left, int width) {
        final Paint.FontMetrics fm = head.getFontMetrics();
        final String caption = captions[col];
        final float pad = fit.pad * fit.text, mid = -(fm.ascent + fm.descent) / 2;
        canvas.save();
        if (fit.head == ChannelGridLayout.HEAD_TURNED && col != 0) {   // read from below upwards
            canvas.translate(left + width / 2f + mid, headerHeight - pad);
            canvas.rotate(-90);
            canvas.drawText(caption, 0, 0, head);
        } else {
            final String[] lines = fit.head == ChannelGridLayout.HEAD_WRAPPED ? caption.split(" ") : new String[] { caption };
            final float high = head.getTextSize() * 1.2f;
            for (int i = 0; i < lines.length; i++) {
                final float tw = head.measureText(lines[i]);
                canvas.drawText(lines[i], col == 0 ? left + (width - tw) / 2 : left + width - pad - tw, headerHeight / 2f + (i - (lines.length - 1) / 2f) * high + mid, head);
            }
        }
        canvas.restore();
        fill.setColor(ChannelPalette.gridLine(pal));
        canvas.drawRect(left + width - thin, 0, left + width, headerHeight, fill);
    }

    private void drawHeading(Canvas canvas, int col, int left, int width) {
        if (fit != null) { drawFitHeading(canvas, col, left, width); return; }
        canvas.save();
        final float x = col == 0 ? left + (width - headingWidth[col]) / 2f : left + width - pad - headingWidth[col];
        canvas.translate(x, (headerHeight - headings[col].getHeight()) / 2f);
        headings[col].draw(canvas);
        canvas.restore();
        fill.setColor(ChannelPalette.gridLine(pal));
        canvas.drawRect(left + width - thin, 0, left + width, headerHeight, fill);
    }

    private void drawCell(Canvas canvas, int row, int col, int left, int top, int width) {
        final int rh = rowH(row), rowHeight = fit != null ? rh : this.rowHeight, pad = fit != null ? Math.round(fit.pad * fit.text) : this.pad;
        final float density = d;
        final int index = row * 16 + col;
        final int style = styles[index];
        final boolean enabled = styles[256 + row] != 0;
        fill.setColor(ChannelPalette.rowFill(pal, row, enabled));
        canvas.drawRect(left, top, left + width, top + rh, fill);
        final int wash = ChannelPalette.cellWash(pal, style);
        if (wash != 0) {
            fill.setColor(wash);
            canvas.drawRect(left, top, left + width, top + rh, fill);
            fill.setColor(ChannelPalette.forcedBar(pal));
            canvas.drawRect(left, top, left + Math.round(4 * density), top + rh, fill);
        }
        fill.setColor(ChannelPalette.gridLine(pal));
        canvas.drawRect(left + width - thin, top, left + width, top + rh, fill);
        canvas.drawRect(left, top + rh - thin, left + width, top + rh, fill);
        final TextPaint p = col == 0 ? bold : font(style);
        final String text = fit != null && fit.shorter ? ChannelGridLayout.shortText(col, texts[index]) : texts[index];
        final Paint.FontMetrics fm = p.getFontMetrics();
        final float baseline = top + ((col == 0 ? rh : rowHeight) - fm.ascent - fm.descent) / 2f;
        if (col == 0) {
            // the Ch chip: filled while the channel is on, outlined while it is off (the core's text then says "off" too)
            box.set(left + 5 * density, top + (fit != null ? 1.5f : 6) * density, left + width - 5 * density, top + rh - (fit != null ? 2.5f : 6) * density);
            if (enabled) {
                fill.setColor(pal.tonal);
                canvas.drawRoundRect(box, 8 * density, 8 * density, fill);
                final int mark = activityAlpha(row);
                if (mark > 0) {   // notes sound on this channel now: a soft accent wash and a small dot, fading out after the last note
                    fill.setColor((pal.accent & 0x00FFFFFF) | ((mark * 90 / 255) << 24));
                    canvas.drawRoundRect(box, 8 * density, 8 * density, fill);
                    fill.setColor((pal.accent & 0x00FFFFFF) | (mark << 24));
                    canvas.drawCircle(box.right - 6.5f * density, box.top + 6.5f * density, 2.8f * density, fill);
                }
                p.setColor(pal.accentText);
            } else {
                stroke.setColor(ChannelPalette.gridStrong(pal));
                stroke.setStrokeWidth(strong);
                canvas.drawRoundRect(box, 8 * density, 8 * density, stroke);
                p.setColor(ChannelPalette.text(pal, style, false));
            }
            final String number = channelNumber(text);
            if ((selectionMask >> row & 1) != 0) {   // a selected channel: an accent frame and a wash on the whole Ch cell
                fill.setColor((pal.accent & 0x00FFFFFF) | (70 << 24));
                canvas.drawRect(left, top, left + width, top + rh, fill);
                stroke.setColor(pal.accent);
                stroke.setStrokeWidth(strong);
                canvas.drawRect(left + strong / 2f, top + strong / 2f, left + width - strong / 2f, top + rh - strong / 2f, stroke);
            }
            final float tw = p.measureText(number);
            if (enabled || fit != null && fit.shorter) {   // short: the outlined number, without "off", says it (its name while the finger is on it says "off")
                canvas.drawText(number, left + (width - tw) / 2f, baseline, p);
            } else if (fit != null) {   // beside it: a fitted row has no room for a second line
                small.setColor(p.getColor());
                final float all = tw + small.measureText(" off");
                canvas.drawText(number, left + (width - all) / 2f, baseline, p);
                canvas.drawText(" off", left + (width - all) / 2f + tw, baseline, small);
            } else {   // the number with a small "off" under it
                canvas.drawText(number, left + (width - tw) / 2f, baseline - 7 * density, p);
                small.setColor(p.getColor());
                canvas.drawText("off", left + (width - small.measureText("off")) / 2f, baseline + 9 * density, small);
            }
        } else {
            p.setColor(ChannelPalette.text(pal, style, enabled));
            final float tw = p.measureText(text);
            canvas.drawText(text, Math.max(left + 2, left + width - pad - tw), baseline, p);
            String song = songTexts[index];
            if (fit != null) song = fit.shorter ? ChannelGridLayout.shortText(col, ChannelGridLayout.shortSong(song == null ? "" : song)) : ChannelGridLayout.shortSong(song);
            if (song != null && !song.isEmpty()) {   // the song's own value, small, under the sent value (only forced cells have one)
                songPaint.setColor(pal.textSecondary);
                final float sw = songPaint.measureText(song);
                if (fit != null) canvas.drawText(song, Math.max(left + 2, left + width - pad - tw - sw - 0.3f * fit.text), baseline, songPaint);
                else
                canvas.drawText(song, Math.max(left + 2, left + width - pad - sw), top + rowHeight - 6 * density + songLineHeight * 0.55f, songPaint);
            }
            if (ChannelColors.pending(style) && (fit == null || song == null || song.isEmpty())) {   // a request is on its way: a small ring in the corner (fitted: at the left, clear of the figure; the song's value there begins with the core's own ring)
                stroke.setColor(p.getColor());
                stroke.setStrokeWidth(Math.max(1, density));
                canvas.drawCircle(fit != null ? left + 9 * density : left + width - 8 * density, fit != null ? top + rh / 2f : top + 8 * density, 3 * density, stroke);
            }
        }
        if (keyboardUsed && hasFocus() && row == keyRow && col == keyColumn) {
            stroke.setColor(pal.text);
            stroke.setStrokeWidth(density);
            canvas.drawRect(left + 3 * density, top + 3 * density, left + width - 3 * density, top + rh - 3 * density, stroke);
        }
    }

    /**
     * The strength (0..255) of the activity mark of a channel's number: full while notes sound on it (its Polyphony figure, which
     * the core reports for every channel also while that column is hidden), then fading out ({@link ChannelActivityMark}).
     * While one is fading the view asks for the next frame itself.
     */
    private int activityAlpha(int row) {
        final long now = SystemClock.uptimeMillis();
        final boolean sounding = ChannelActivityMark.polyphony(texts[row * 16 + 1]) > 0;
        if (sounding) lastSounding[row] = now;
        final int a = ChannelActivityMark.alpha(sounding, now, lastSounding[row]);
        if (a > 0 && !sounding) postInvalidateOnAnimation();
        return a;
    }

    private boolean cellBounds(int row, int col, Rect out) {
        final int idx = ChannelGroups.indexOf(shown, col);
        if (idx < 0) return false;
        final int left = idx == 0 ? 0 : widths[0] - scrollX + ChannelGridLayout.scrolledLeft(idx, widths);
        final int top = headerHeight + rowTops[row] - scrollY;
        out.set(left, top, left + widths[idx], top + rowH(row));
        return true;
    }

    private void drawEditOutline(Canvas canvas) {
        if (editRow < 0 || editColumn < 0) return;
        if (!cellBounds(editRow, editColumn, clip)) return;
        canvas.save();
        canvas.clipRect(editColumn == 0 ? 0 : widths[0], headerHeight, getWidth(), getHeight());
        stroke.setColor(pal.accent);
        final float thick = fit != null ? 1.5f : 3;   // fitted: a thick frame would hide the figure in it
        stroke.setStrokeWidth(thick * density);
        box.set(clip);
        if (fit == null) box.inset(thick / 2 * density, thick / 2 * density); else box.inset(0, -thick / 2 * density);
        canvas.drawRoundRect(box, 4 * density, 4 * density, stroke);
        canvas.restore();
    }

    private void drawBubble(Canvas canvas, String text, float x, float y, boolean above) {
        tipPaint.setColor(pal.onBar);
        final int maxW = Math.max(1, Math.min(getWidth() - 4 * pad, Math.round(280 * density)));
        final StaticLayout layout = StaticLayout.Builder.obtain(text, 0, text.length(), tipPaint, maxW).build();
        final float bw = Math.min(maxW, (float) Math.ceil(maxLineWidth(layout))) + 2 * pad, bh = layout.getHeight() + pad;
        float bx = Math.max(pad, Math.min(x, getWidth() - bw - pad));
        float by = above ? y - bh : y;
        by = Math.max(pad, Math.min(by, getHeight() - bh - pad));
        fill.setColor(pal.bar);
        box.set(bx, by, bx + bw, by + bh);
        canvas.drawRoundRect(box, 8 * density, 8 * density, fill);
        canvas.save();
        canvas.translate(bx + pad, by + pad / 2f);
        layout.draw(canvas);
        canvas.restore();
    }

    private static float maxLineWidth(StaticLayout layout) {
        float m = 0;
        for (int i = 0; i < layout.getLineCount(); i++) m = Math.max(m, layout.getLineWidth(i));
        return m;
    }

    private void drawTip(Canvas canvas) {
        if (tipText == null || tipText.isEmpty() || tipRow < 0) return;
        if (!cellBounds(tipRow, tipColumn, clip)) return;
        drawBubble(canvas, tipText, clip.left, clip.bottom, false);
    }

    private void drawStatus(Canvas canvas) {
        if (statusText == null || statusText.isEmpty()) return;
        drawBubble(canvas, statusText, pad, getHeight() - pad, true);
    }

    // ------------------------------------------------------------------------------------------------ screen readers

    private void invalidateAccessibility() {
        sendAccessibilityEvent(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
    }

    // the cells were there for a screen reader, but it could not stand on one: the request was refused and a finger's way over the table told it nothing
    private int readerNode = View.NO_ID, hoverNode = View.NO_ID;

    private String spokenNode(int id) {
        final int col = (id - 1) % 16, r = (id - 1) / 16 - 1;
        return r < 0 ? captions[col] : ChannelText.describeCell(r, col, captions[col], texts[r * 16 + col], songTexts[r * 16 + col]) + (col == 0 && (selectionMask >> r & 1) != 0 ? ", selected" : "");
    }

    private void tellReader(int type, int id) {
        final android.view.accessibility.AccessibilityManager am = (android.view.accessibility.AccessibilityManager) getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (id == View.NO_ID || am == null || !am.isEnabled() || getParent() == null) return;
        final AccessibilityEvent e = AccessibilityEvent.obtain(type);
        e.setPackageName(getContext().getPackageName());
        e.setClassName("android.widget.Button");
        e.setContentDescription(spokenNode(id));
        e.setSource(this, id);
        getParent().requestSendAccessibilityEvent(this, e);
    }

    @Override public boolean dispatchHoverEvent(MotionEvent ev) {
        final android.view.accessibility.AccessibilityManager am = (android.view.accessibility.AccessibilityManager) getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (detached() || am == null || !am.isTouchExplorationEnabled()) return super.dispatchHoverEvent(ev);
        int now = View.NO_ID;
        if (ev.getActionMasked() != MotionEvent.ACTION_HOVER_EXIT) {
            final int row = ChannelGridLayout.rowAt(Math.round(ev.getY()), scrollY, headerHeight, rowTops), col = columnNumberAt(Math.round(ev.getX()));
            if (row != ChannelGridLayout.NONE && col != ChannelGridLayout.NONE) now = nodeId(row, col);
        }
        if (now != hoverNode) {
            tellReader(AccessibilityEvent.TYPE_VIEW_HOVER_EXIT, hoverNode);
            hoverNode = now;
            tellReader(AccessibilityEvent.TYPE_VIEW_HOVER_ENTER, now);
        }
        return true;
    }

    private static int nodeId(int row, int col) { return 1 + (row + 1) * 16 + col; }

    @Override public AccessibilityNodeProvider getAccessibilityNodeProvider() {
        if (detached()) return null;
        return new AccessibilityNodeProvider() {
            @Override public AccessibilityNodeInfo createAccessibilityNodeInfo(int virtualViewId) {
                final AccessibilityNodeInfo info;
                if (virtualViewId == View.NO_ID) {
                    info = AccessibilityNodeInfo.obtain(ChannelGridView.this);
                    onInitializeAccessibilityNodeInfo(info);
                    for (int r = -1; r < 16; r++) for (int c : shown) info.addChild(ChannelGridView.this, nodeId(r, c));
                    return info;
                }
                info = AccessibilityNodeInfo.obtain();
                info.setPackageName(getContext().getPackageName());
                info.setClassName("android.widget.Button");
                info.setSource(ChannelGridView.this, virtualViewId);
                info.setParent(ChannelGridView.this);
                final int col = (virtualViewId - 1) % 16, r = (virtualViewId - 1) / 16 - 1;   // r == -1: a heading
                final boolean picked = r >= 0 && col == 0 && (selectionMask >> r & 1) != 0;   // a selected channel's Ch cell
                info.setContentDescription(spokenNode(virtualViewId));
                info.setSelected(picked);
                final Rect local = new Rect();
                final int idx = ChannelGroups.indexOf(shown, col);
                if (idx >= 0) {
                    if (r >= 0) cellBounds(r, col, local);
                    else {
                        final int l = idx == 0 ? 0 : widths[0] - scrollX + ChannelGridLayout.scrolledLeft(idx, widths);
                        local.set(l, 0, l + widths[idx], headerHeight);
                    }
                }
                final Rect inView = new Rect(local);
                final int[] at = new int[2];
                getLocationOnScreen(at);
                info.setBoundsInParent(inView);
                inView.offset(at[0], at[1]);
                info.setBoundsInScreen(inView);
                info.setVisibleToUser(idx >= 0 && local.right > 0 && local.bottom > 0 && local.left < getWidth() && local.top < getHeight());
                info.setEnabled(true);
                info.setClickable(true);
                info.addAction(AccessibilityNodeInfo.ACTION_CLICK);
                if (r >= 0) { info.setLongClickable(true); info.addAction(AccessibilityNodeInfo.ACTION_LONG_CLICK); }
                info.setAccessibilityFocused(readerNode == virtualViewId);
                info.addAction(readerNode == virtualViewId ? AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS : AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS);
                return info;
            }

            @Override public boolean performAction(int virtualViewId, int action, Bundle arguments) {
                if (virtualViewId == View.NO_ID) return performAccessibilityAction(action, arguments);
                final int col = (virtualViewId - 1) % 16, r = (virtualViewId - 1) / 16 - 1;
                if (action == AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS && readerNode != virtualViewId) {
                    readerNode = virtualViewId;
                    if (r >= 0) ensureVisible(r, col);
                    invalidate();
                    tellReader(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED, virtualViewId);
                    return true;
                }
                if (action == AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS && readerNode == virtualViewId) {
                    readerNode = View.NO_ID;
                    invalidate();
                    tellReader(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED, virtualViewId);
                    return true;
                }
                if (listener == null) return false;
                if (action == AccessibilityNodeInfo.ACTION_CLICK) { listener.cellTapped(r, col); return true; }
                if (action == AccessibilityNodeInfo.ACTION_LONG_CLICK && r >= 0) { listener.cellLongPressed(r, col); return true; }
                return false;
            }

            @Override public List<AccessibilityNodeInfo> findAccessibilityNodeInfosByText(String text, int virtualViewId) {
                return new ArrayList<AccessibilityNodeInfo>();
            }
        };
    }
}
