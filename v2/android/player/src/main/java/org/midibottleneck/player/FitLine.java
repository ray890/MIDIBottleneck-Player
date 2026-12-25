package org.midibottleneck.player;

import android.content.Context;
import android.widget.TextView;

/** a text of one line that shrinks to fit its box instead of being cut with "..." (see {@link OneLineFit}). */
class FitLine extends TextView {
    private final OneLineFit fit = new OneLineFit(this);
    private boolean wrapped;

    FitLine(Context c) { super(c); setSingleLine(true); fit.mayWrap = true; }

    @Override public void setTextSize(int unit, float size) { super.setTextSize(unit, size); if (fit != null) fit.sizeGiven(); }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        if (fit != null) {
            fit.beforeMeasure(widthSpec);
            // at the smallest size the long "Touch and hold a Ch number to select channels." was still cut at 1.3: wrap it then
            final boolean wrap = fit.stillTooWide;
            if (wrap != wrapped) {
                wrapped = wrap;
                setSingleLine(!wrap);
                if (wrap) setMaxLines(3);
            }
        }
        super.onMeasure(widthSpec, heightSpec);
    }

    @Override protected void onTextChanged(CharSequence text, int start, int before, int after) {
        super.onTextChanged(text, start, before, after);
        if (fit != null) fit.textChanged();
    }
}
