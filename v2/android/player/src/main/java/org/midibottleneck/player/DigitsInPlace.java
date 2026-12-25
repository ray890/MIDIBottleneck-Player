package org.midibottleneck.player;

import android.content.Context;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.widget.TextView;

/**
 * a live figure of which only digits changed is written into the characters the view already draws.
 *
 * Every TextView.setText measures the new text and builds a new text layout. On the Sony that was 28 % of the main thread
 * during play, although most changes are one digit for another ("83,678 events/s", "83,912 events/s"): with equally wide
 * digits the new layout is the old one, line for line. TextView.setText(char[], start, length) keeps the caller's
 * characters and draws from them, so new digits written there appear with the next drawing, by Android's own drawing code,
 * from the same layout.
 *
 * Only for a text of the same length in which every character is the same or one digit stands for another, in a view whose
 * font shows all ten digits equally wide (measured, not assumed). Everything else takes the ordinary way.
 */
final class DigitsInPlace {
    private final TextView view;
    private char[] chars;         // what the view draws while live
    private boolean live;         // the view's text is chars (set through set(), nothing else set since)
    private float size = -1;      // the paint the digits were compared with
    private android.graphics.Typeface face;
    private boolean equalDigits;

    DigitsInPlace(TextView view) { this.view = view; }

    static final int DIFFERENT = QuietText.DIFFERENT, SAME = QuietText.SAME, DIGITS_ONLY = QuietText.DIGITS_ONLY;

    /** SAME: the view shows {@code s} already. DIGITS_ONLY: it is written and will be drawn. DIFFERENT: call {@link #set}. */
    int write(String s) {
        if (!live) return s.contentEquals(view.getText()) ? SAME : DIFFERENT;
        final int r = QuietText.compare(chars, s);
        if (r != DIGITS_ONLY) return r;
        // a layout of a copy (a line break shown as a space in a one-line view, a text ended with "...") would never show them
        final android.text.Layout layout = view.getLayout();
        if (layout == null || layout.getText() != view.getText() || view.isLayoutRequested() || !digitsEquallyWide()) return DIFFERENT;
        s.getChars(0, chars.length, chars, 0);
        view.invalidate();
        tellAccessibility();
        return DIGITS_ONLY;
    }

    /** The ordinary way: a new text, measured and laid out by the view; it draws from our characters from now on. */
    void set(String s) {
        final char[] c = s.toCharArray();
        view.setText(c, 0, c.length);   // (calls replaced())
        chars = c;
        live = true;
    }

    /** From the view's onTextChanged: another text was set. */
    void replaced() { live = false; }

    private boolean digitsEquallyWide() {
        final android.text.TextPaint p = view.getPaint();
        if (size != p.getTextSize() || face != p.getTypeface()) {
            size = p.getTextSize();
            face = p.getTypeface();
            final float[] w = new float[10];
            p.getTextWidths("0123456789", w);
            equalDigits = w[0] > 0;
            for (int i = 1; i < 10; i++) if (w[i] != w[0]) equalDigits = false;
        }
        return equalDigits;
    }

    // setText tells accessibility services about a new text, at most every 100 ms; the same is done here
    private static final long TELL_MS = 100;
    private AccessibilityManager manager;
    private boolean telling;
    private final Runnable tell = new Runnable() {
        @Override public void run() {
            telling = false;
            if (!manager.isEnabled() || !view.isShown()) return;
            final AccessibilityEvent e = AccessibilityEvent.obtain(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
            e.setContentChangeTypes(AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT);
            view.sendAccessibilityEventUnchecked(e);
        }
    };

    private void tellAccessibility() {
        if (telling) return;
        if (manager == null) manager = (AccessibilityManager) view.getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (manager == null || !manager.isEnabled()) return;
        telling = view.postDelayed(tell, TELL_MS);
    }
}
