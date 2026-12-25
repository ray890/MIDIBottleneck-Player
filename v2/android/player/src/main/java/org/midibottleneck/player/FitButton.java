package org.midibottleneck.player;

import android.content.Context;
import android.widget.Button;

/** a button whose label is one line and shrinks to fit (see {@link OneLineFit}). */
class FitButton extends Button {
    private final OneLineFit fit = new OneLineFit(this);

    FitButton(Context c) { super(c); setSingleLine(true); }

    @Override public void setTextSize(int unit, float size) { super.setTextSize(unit, size); if (fit != null) fit.sizeGiven(); }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        if (fit != null) fit.beforeMeasure(widthSpec);
        super.onMeasure(widthSpec, heightSpec);
    }

    @Override protected void onTextChanged(CharSequence text, int start, int before, int after) {
        super.onTextChanged(text, start, before, after);
        if (fit != null) fit.textChanged();
    }
}
