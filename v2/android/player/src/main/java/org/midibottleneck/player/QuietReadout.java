package org.midibottleneck.player;

import android.content.Context;
import android.text.Layout;
import android.view.ViewGroup;
import android.widget.TextView;

/**
 * a plain read-out whose text changes on every display frame (the playback bar's position, "01:23.456") but whose box
 * never moves: its width is reserved for its longest form ({@link SteadyText#reserveWidth}). A wrap-content TextView asks the
 * whole window for a new measure and layout on every setText; on the main screen that pass ran on every live update only for
 * this read-out once the statistics stopped asking. The same rule as the statistics ({@link QuietText#sameBox}):
 * when the new text fits the reserved box on the same lines it is only redrawn (TextView lays the text out again at its
 * unchanged width before that draw); anything else asks for the pass as before. What is shown is unchanged.
 */
final class QuietReadout extends TextView {
    private boolean quietSet;
    private final DigitsInPlace digits = new DigitsInPlace(this);

    QuietReadout(Context c) {
        super(c);
    }

    /** Shows {@code s} when it differs from the present text. */
    void put(String s) {
        if (s == null) s = "";
        if (digits.write(s) != DigitsInPlace.DIFFERENT) return;   // only digits changed, no new text layout
        final ViewGroup.LayoutParams lp = getLayoutParams();
        final Layout layout = getLayout();
        quietSet = lp != null && QuietText.sameBox(lp.width, getWidth(), getMinWidth(), FitText.widestLine(s, getPaint()),
                getCompoundPaddingLeft() + getCompoundPaddingRight(), QuietText.lines(s), QuietText.lines(getText()),
                layout == null ? 0 : layout.getLineCount(), true);
        try {
            digits.set(s);
        } finally {
            quietSet = false;
        }
    }

    @Override protected void onTextChanged(CharSequence text, int start, int before, int after) {
        if (digits != null) digits.replaced();   // (null while TextView's own constructor sets its first text)
        super.onTextChanged(text, start, before, after);
    }

    @Override public void requestLayout() {
        if (quietSet) return;
        super.requestLayout();
    }
}
