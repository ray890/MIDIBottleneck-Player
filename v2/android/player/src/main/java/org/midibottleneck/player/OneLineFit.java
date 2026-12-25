package org.midibottleneck.player;

import android.graphics.Paint;
import android.util.TypedValue;
import android.view.View;
import android.widget.TextView;

/**
 * a label that stays on one line at any system font size (the G6 at font scale 1.3 broke "Stop" into "Sto" / "p" and
 * "+5 s" into "+5" / "s"): when the text is wider than its box the size shrinks (never under 60 percent of the size it was given)
 * so it fits, like {@link FitText}. Shared by {@link FitButton}, {@link FitLine} and, for whole
 * words on as many lines as they need, {@link WordsButton}.
 */
final class OneLineFit {
    private final TextView view;
    private float basePx = -1;
    private boolean fitting;
    /** True when the caller lets a line that is still too wide wrap. */
    boolean mayWrap;
    /** True when, after the shrinking, the text is still wider than its box (a caller may then let it wrap). */
    boolean stillTooWide;
    private final Paint paint = new Paint();

    /** true for a label that may take more lines: only its widest word has to fit. */
    private final boolean words;

    OneLineFit(TextView view) { this(view, false); }
    OneLineFit(TextView view, boolean words) { this.view = view; this.words = words; }

    private float widest(CharSequence t) { return words ? FitText.widestPiece(t, paint) : paint.measureText(t, 0, t.length()); }

    /** A size set from outside is the new base size. */
    void sizeGiven() { if (!fitting) basePx = -1; }

    /** The text size to use for {@code text} in {@code avail} pixels (pure: host-tested). */
    static float wanted(float basePx, float normalPx, float widestAtBase, float avail) { return PairFit.fittedSizeLarge(basePx, normalPx, widestAtBase + 2f, avail); }

    /** Called before the view measures itself. */
    void beforeMeasure(int widthSpec) {
        final CharSequence t = view.getText();
        if (t == null || t.length() == 0 || View.MeasureSpec.getMode(widthSpec) == View.MeasureSpec.UNSPECIFIED) return;
        if (basePx < 0) basePx = view.getTextSize();
        final float avail = View.MeasureSpec.getSize(widthSpec) - view.getPaddingLeft() - view.getPaddingRight();
        paint.set(view.getPaint());
        paint.setTextSize(basePx);
        // a line that may wrap instead (FitLine) keeps its old smallest size, so it never gets tiny
        final float want = wanted(basePx, mayWrap ? basePx : Ui.normalPx(view, basePx), widest(t), avail);
        paint.setTextSize(want);
        stillTooWide = widest(t) + 2f > avail;   // even the smallest size does not fit
        if (Math.abs(want - view.getTextSize()) > 0.4f) {
            fitting = true;
            view.setTextSize(TypedValue.COMPLEX_UNIT_PX, want);
            fitting = false;
        }
    }

    /** Called when the text changed: the next measure has to fit it again. */
    void textChanged() { if (basePx > 0 && !fitting) view.requestLayout(); }
}
