package org.midibottleneck.player;

import android.content.Context;
import android.os.SystemClock;
import android.view.Gravity;
import android.widget.TextView;

/**
 * A value that stays put while it changes (design rule of an earlier change): right aligned, equal-width characters, the width of its
 * longest form reserved once ({@link #reserve}; 1 and 100 take the same room), a height that never shrinks back
 * ({@link SteadyText#holdLines}), and, for display only, a short hold ({@link DisplayHold}) so a number that jumps on every
 * display frame is readable. The measured value is never changed: {@link #show} only decides when the picture is redrawn, and
 * the newest value always comes out when the hold ends. {@link #showNow} skips the hold (a state change, a message).
 */
final class StableValueText extends FitText {
    // P16 step 1.2: no display hold any more. The 140 ms hold capped every statistic at about 7 changes a second (with the
    // half-statistics tier of the pacer, about 4 on the phone); the rule is now that statistics follow the display-paced
    // refresh (PlayerBridge.RefreshPacing). A value is still set only when its text changed, which keeps the cost low.
    static final long HOLD_MS = 0;
    /** Diagnostics (main thread only): how many times a statistic text really changed on screen; MainActivity logs the count per second at the end of a run. */
    static long changes;
    /**
     * (main thread only): the changes that count as movement for the main screen's settling after a run. The output
     * stays open across Stop (project decision "the output device stays open across Stop"), so the synth keeps rendering silence and
     * two of its figures never rest: its load (the latest buffers, 0.1 to 1.4 % on the Sony) and the count of buffers made
     * ("0 of 1,288", "0 of 1,289", ...). They are still drawn while the screen settles, but they no longer keep it settling: on
     * the Sony every settle with Sonivox ran its full 5 s at 60 updates a second because of them.
     */
    static long moves;
    private int moveLines = -1;   // -1: every change is movement; 0: none; n: only a change within the first n lines

    /** Which changes of this figure are movement (see {@link #moves}): -1 all, 0 none, n those within its first n lines. */
    void movesFromLines(int n) { moveLines = n; }

    /** True when the first {@code n} lines (n >= 1) of the two texts are the same. */
    static boolean sameLines(CharSequence a, CharSequence b, int n) {
        final int ea = lineEnd(a, n), eb = lineEnd(b, n);
        if (ea != eb) return false;
        for (int i = 0; i < ea; i++) if (a.charAt(i) != b.charAt(i)) return false;
        return true;
    }

    private static int lineEnd(CharSequence s, int n) {
        for (int i = 0; i < s.length(); i++) if (s.charAt(i) == '\n' && --n <= 0) return i;
        return s.length();
    }

    private final DisplayHold hold = new DisplayHold(HOLD_MS);
    private final Runnable release = new Runnable() {
        @Override public void run() {
            String s = hold.offer(hold.pending(), SystemClock.uptimeMillis());
            if (s != null) put(s);
            long wait = hold.waitMillis(SystemClock.uptimeMillis());
            if (hold.pending() != null) postDelayed(this, Math.max(10, wait));
        }
    };

    StableValueText(Context c, float sp, int color) {
        super(c);
        setTextSize(sp);
        setTextColor(color);
        SteadyText.steady(this);
        SteadyText.holdLines(this);
        setGravity(Gravity.END | Gravity.TOP);
    }

    /** Diagnostics (main thread only): text changes that kept their box and so asked for no new layout (see {@link QuietText}). */
    static long quiet;
    private int reservedPx;
    private boolean quietSet;

    private final DigitsInPlace digits = new DigitsInPlace(this);

    @Override protected void onTextChanged(CharSequence text, int start, int before, int after) {
        if (digits != null) digits.replaced();   // (null while TextView's own constructor sets its first text)
        super.onTextChanged(text, start, before, after);
    }

    private void put(String s) {
        // only digits changed: written into the characters this view draws, no new text layout
        final CharSequence before = moveLines > 0 ? getText().toString() : null;
        final int way = digits.write(s);
        if (way == DigitsInPlace.SAME) return;
        if (moveLines < 0 || (moveLines > 0 && !sameLines(before, s, moveLines))) moves++;
        if (way == DigitsInPlace.DIGITS_ONLY) { changes++; quiet++; return; }
        final android.view.ViewGroup.LayoutParams lp = getLayoutParams();
        final android.text.Layout layout = getLayout();
        // the fit first, so the box test takes the widest line from the same measuring (widestLineNow), and
        // onTextChanged below finds the fit already worked out: the new text is measured once here, not three times
        // The box test is asked first with a width of nothing: a wider text can only fail it too, so a view that would get
        // a new layout anyway (fixed width, no reserved width, another line count) is not measured for it at all
        final boolean keeps = keepsSize(s);
        if (lp != null) {
            final int padH = getCompoundPaddingLeft() + getCompoundPaddingRight(), newLines = QuietText.lines(s),
                    oldLines = QuietText.lines(getText()), layoutLines = layout == null ? 0 : layout.getLineCount();
            quietSet = QuietText.sameBox(lp.width, getWidth(), reservedPx, 0f, padH, newLines, oldLines, layoutLines, keeps)
                    && QuietText.sameBox(lp.width, getWidth(), reservedPx, widestLineNow(s), padH, newLines, oldLines,
                            layoutLines, keeps);
        } else {
            quietSet = false;
        }
        try {
            digits.set(s);
        } finally {
            if (quietSet) quiet++;
            quietSet = false;
        }
        changes++;
    }

    /** a text change that keeps the box (see {@link QuietText}) is only redrawn, not measured and laid out again. */
    @Override public void requestLayout() {
        if (quietSet) return;
        super.requestLayout();
    }

    /** The newest value; redrawn at most about seven times a second, the last one always (see {@link DisplayHold}). */
    void show(String text) {
        if (text == null) text = "";
        // with no hold nothing is ever pending, so no timer is touched (removeCallbacks scans the message queue
        // on every call): the text is put at once, and only when it changed
        if (HOLD_MS == 0 && hold.pending() == null) { put(text); return; }
        final long now = SystemClock.uptimeMillis();
        final String s = hold.offer(text, now);
        if (s != null) {
            removeCallbacks(release);
            put(s);
        } else if (hold.pending() != null) {
            removeCallbacks(release);
            postDelayed(release, Math.max(10, hold.waitMillis(now)));
        } else {
            removeCallbacks(release);
        }
    }

    private String lastRaw, lastWrapped;

    /** {@link #show} of the text with its wrap points ({@link StatUnits#breakBetweenValues}); the wrap is worked out again only when the text changed. */
    void showWrapped(String raw, boolean unifyUnits) {
        if (raw == null) raw = "";
        if (!raw.equals(lastRaw)) {
            lastRaw = raw;
            lastWrapped = StatUnits.breakBetweenValues(unifyUnits ? StatUnits.unify(raw) : raw);
        }
        show(lastWrapped);
    }

    /** A value that must be on the screen at once. */
    void showNow(String text) {
        removeCallbacks(release);
        final String s = hold.force(text, SystemClock.uptimeMillis());
        if (s != null) put(s);
    }

    /** Reserves the width of the longest value in this view's own typeface and size. */
    void reserve(String longest) {
        SteadyText.reserveWidth(this, longest);
        reservedPx = getMinWidth();
    }

    @Override protected void onDetachedFromWindow() {
        removeCallbacks(release);
        super.onDetachedFromWindow();
        // a value that was still waiting is shown when the view returns: put it back now
        String p = hold.pending();
        if (p != null) { hold.force(p, SystemClock.uptimeMillis()); setText(p); }
    }
}
