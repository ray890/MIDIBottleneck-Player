package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Paint;
import android.util.TypedValue;
import android.view.View;
import android.widget.TextView;

/**
 * a value of one or more lines (a pair is two, see {@link PairText}) that never breaks inside a word or number: when its
 * widest line is wider than the box, the text size shrinks (down to 60 percent of the size it was given) so the line fits, like
 * the existing one-line values. a value with one line may still wrap at an ordinary space, but a piece between
 * spaces that is wider than the box is made smaller the same way (it was cut in the middle: "events/" / "s").
 */
class FitText extends TextView {
    private float basePx = -1;
    private boolean fitting;
    private Paint fitPaint;

    FitText(Context c) { super(c); Ui.noHyphens(this); }

    @Override public void setTextSize(int unit, float size) {
        super.setTextSize(unit, size);
        if (!fitting) basePx = -1;
    }

    /** The widest line of {@code text} (measured with {@code paint}). */
    static float widestLine(CharSequence text, Paint paint) {
        float w = 0;
        String s = text.toString();
        int from = 0;
        while (from <= s.length()) {
            int to = s.indexOf('\n', from);
            if (to < 0) to = s.length();
            w = Math.max(w, paint.measureText(s, from, to));
            from = to + 1;
        }
        return w;
    }

    /** the widest piece of {@code text} between ordinary spaces and line breaks (a no-break space joins). */
    static float widestPiece(CharSequence text, Paint paint) {
        float w = 0;
        int from = 0;
        final int n = text.length();
        for (int i = 0; i <= n; i++) {
            if (i == n || text.charAt(i) == ' ' || text.charAt(i) == '\n') {
                if (i > from) w = Math.max(w, paint.measureText(text, from, i));
                from = i + 1;
            }
        }
        return w;
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        CharSequence t = getText();
        if (t != null && View.MeasureSpec.getMode(widthSpec) != View.MeasureSpec.UNSPECIFIED) {
            if (basePx < 0) basePx = getTextSize();
            lastAvail = View.MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight();
            final float want = wantedSize(t, lastAvail);
            if (Math.abs(want - getTextSize()) > 0.4f) {
                fitting = true;
                setTextSize(TypedValue.COMPLEX_UNIT_PX, want);
                fitting = false;
            }
        }
        super.onMeasure(widthSpec, heightSpec);
    }

    /** The room for the text at the last measure (-1 = not measured yet). */
    private float lastAvail = -1;

    /*
     * the last answer of wantedSize, kept with everything it depends on (the text, the room, the given size and the
     * paint's measuring state). One live update used to measure the same new text three times (StableValueText.put's box test,
     * keepsSize, onTextChanged) and every layout pass measured every unchanged cell again; the G6 profile put that at about
     * 13 % of the interface thread. The answer is the same number, so nothing on screen changes.
     */
    private String memoText;
    private float memoAvail, memoBase, memoWant, memoWidest;
    private boolean memoWidestIsLine;
    private android.graphics.Typeface memoFace;
    private float memoSpacing, memoScaleX, memoSkew;
    private int memoFlags;
    private String memoFeatures;
    private java.util.Locale memoLocale;

    private boolean memoHolds(CharSequence t, float avail) {
        if (memoText == null || memoAvail != avail || memoBase != basePx || !memoText.contentEquals(t)) return false;
        final Paint g = getPaint();
        return memoFace == g.getTypeface() && memoSpacing == g.getLetterSpacing() && memoScaleX == g.getTextScaleX()
                && memoSkew == g.getTextSkewX() && memoFlags == g.getFlags()
                && java.util.Objects.equals(memoFeatures, g.getFontFeatureSettings())
                && java.util.Objects.equals(memoLocale, g.getTextLocale());
    }

    /** The text size that makes {@code t} fit {@code avail} (see the class description). */
    private float wantedSize(CharSequence t, float avail) {
        if (t.length() == 0) return basePx;
        if (memoHolds(t, avail)) return memoWant;
        boolean pair = false, space = false;
        for (int i = 0; i < t.length(); i++) {
            final char c = t.charAt(i);
            if (c == '\n') pair = true;
            else if (c == ' ') space = true;
        }
        if (fitPaint == null) fitPaint = new Paint();
        final Paint p = fitPaint;
        p.set(getPaint());   // (one Paint kept per view: a statistic is measured several times a second)
        p.setTextSize(basePx);
        // a one-line value may wrap at a space, but a piece without a space ("83,678 events/s", where the
        // space is a no-break one) is never cut: it is made smaller until it fits (the G6 showed "events/" / "s").
        // with a margin, so a line exactly as wide as the box is not cut when drawn ("worst 3.0 m" / "s")
        final float widest = digitWidest(t, p, pair);
        float want = PairFit.fittedSizeLarge(basePx, Ui.normalPx(this, basePx), widest + PairFit.margin(basePx, getLetterSpacing()), avail);
        // a pair is measured line by line and may still be too wide at the smallest size; it then wraps, never inside a piece
        if (pair && widest * want / basePx > avail) want = PairFit.wholePiece(want, basePx, widestPiece(t, p) + PairFit.margin(basePx, getLetterSpacing()), avail);
        final Paint g = getPaint();
        memoText = t.toString();
        memoAvail = avail;
        memoBase = basePx;
        memoWant = want;
        memoWidest = widest;
        // a pair is measured line by line, and a one-line text without an ordinary space is one piece: either way the
        // number is the text's widest line at the given size
        memoWidestIsLine = pair || !space;
        memoFace = g.getTypeface();
        memoSpacing = g.getLetterSpacing();
        memoScaleX = g.getTextScaleX();
        memoSkew = g.getTextSkewX();
        memoFlags = g.getFlags();
        memoFeatures = g.getFontFeatureSettings();
        memoLocale = g.getTextLocale();
        return want;
    }

    /*
     * (third cut): the widest line or piece of a new text, shared with earlier texts of the same digit pattern once
     * the font showed them equally wide (see DigitWidths). The widths are forgotten when the size or anything of the paint
     * that changes a width changes. {@code p} is fitPaint at basePx.
     */
    private final DigitWidths digitWidths = new DigitWidths();
    private float dwBase = -1, dwSpacing, dwScaleX, dwSkew;
    private android.graphics.Typeface dwFace;
    private int dwFlags;
    private String dwFeatures;
    private java.util.Locale dwLocale;
    private boolean dwPair;
    private final DigitWidths.Measure dwMeasure = new DigitWidths.Measure() {
        @Override public float width(CharSequence text) { return dwPair ? widestLine(text, fitPaint) : widestPiece(text, fitPaint); }
    };

    private float digitWidest(CharSequence t, Paint p, boolean pair) {
        if (dwBase != p.getTextSize() || dwFace != p.getTypeface() || dwSpacing != p.getLetterSpacing() || dwScaleX != p.getTextScaleX()
                || dwSkew != p.getTextSkewX() || dwFlags != p.getFlags() || !java.util.Objects.equals(dwFeatures, p.getFontFeatureSettings())
                || !java.util.Objects.equals(dwLocale, p.getTextLocale())) {
            digitWidths.clear();
            dwBase = p.getTextSize();
            dwFace = p.getTypeface();
            dwSpacing = p.getLetterSpacing();
            dwScaleX = p.getTextScaleX();
            dwSkew = p.getTextSkewX();
            dwFlags = p.getFlags();
            dwFeatures = p.getFontFeatureSettings();
            dwLocale = p.getTextLocale();
        }
        dwPair = pair;   // (a pattern keeps the text's line breaks, so a pattern is always measured the same way)
        return digitWidths.width(t, dwMeasure);
    }

    /**
     * {@link #widestLine} of {@code t} in this view's present paint, taken from the last fit when that fit measured the
     * same text at the same size (the size was not made smaller), else measured.
     */
    float widestLineNow(CharSequence t) {
        if (t != null && t.length() > 0 && memoWidestIsLine && basePx > 0 && getTextSize() == basePx && lastAvail > 0
                && memoHolds(t, lastAvail)) return memoWidest;
        return widestLine(t, getPaint());
    }

    /** true when {@code t} keeps the current text size in the room of the last measure (no refit is needed). */
    boolean keepsSize(CharSequence t) {
        if (fitPaint == null || basePx <= 0 || lastAvail <= 0 || t == null) return false;
        return Math.abs(wantedSize(t, lastAvail) - getTextSize()) <= 0.4f;
    }

    /**
     * a new text that needs another size is measured again at once. A TextView whose width is fixed and whose height
     * does not change (a box that already holds three lines keeps that height) lays a new text out by itself without measuring
     * again, so its size was not fitted and the text could break inside a number and its unit ("worst 3.0 m" / "s" on the Sony).
     */
    @Override protected void onTextChanged(CharSequence text, int start, int before, int after) {
        super.onTextChanged(text, start, before, after);
        // (called from TextView's own constructor too, before this class's fields are set: nothing is measured then)
        if (fitPaint == null || basePx <= 0 || lastAvail <= 0 || text == null || fitting) return;
        if (Math.abs(wantedSize(text, lastAvail) - getTextSize()) > 0.4f) requestLayout();
    }
}
