package org.midibottleneck.player;

import android.graphics.Typeface;
import android.view.View;
import android.widget.TextView;

/**
 * Keeps a fast-changing value from moving anything else. Three measures together:
 * (1) every character of the value has the same width (a monospaced typeface, plus the "tnum" tabular-digits font feature
 *     for fonts that have it), so 9% and 10% differ only by the one extra character at the end;
 * (2) the value sits in a cell of fixed width (the statistics cells are weighted columns, never wrap-content), left aligned,
 *     so a longer value grows into the free space of its own cell and never pushes a neighbour;
 * (3) a value that once needed two lines keeps two lines ("high-water mark" of the line count, for the run of the app), so
 *     the height of the cell, and with it everything below, changes at most once per cell and never flickers back and forth;
 * (4) a value that sits beside something that must not move (a timeline, a slider, a button) reserves the width of the
 *     longest value it can ever show ({@link #reserveWidth}), so a longer value never pushes its neighbour.
 */
final class SteadyText {
    private SteadyText() { }

    /** Fixed-width digits and characters for a value that changes often. */
    static void steady(TextView t) {
        t.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        t.setFontFeatureSettings("tnum");
    }

    /** The view never gets fewer lines than it needed so far. */
    static void holdLines(final TextView t) {
        t.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            private int lastWidth = -1;
            @Override public void onLayoutChange(View v, int l, int tp, int r, int b, int ol, int ot, int or, int ob) {
                int width = r - l;
                int want = CaptionFit.heldLines(lastWidth, width, t.getLineCount(), t.getMinLines());
                lastWidth = width;
                if (want != t.getMinLines()) t.setMinLines(want);   // one more layout pass, once per box width
            }
        });
    }

    /**
     * Reserves the width of the longest value the view can show, in its own typeface and size, so a value that changes
     * length (9, 10, 100 ...) leaves its neighbours where they are. Call after {@link #steady} and the text size are set.
     */
    static void reserveWidth(TextView t, String longest) {
        int w = (int) Math.ceil(FitText.widestLine(longest, t.getPaint())) + t.getPaddingLeft() + t.getPaddingRight();
        t.setMinWidth(w);
        t.setMinimumWidth(w);
    }
}
