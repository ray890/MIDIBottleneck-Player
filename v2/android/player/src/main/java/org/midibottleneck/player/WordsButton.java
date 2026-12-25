package org.midibottleneck.player;

import android.content.Context;
import android.widget.Button;

/** a button whose label takes the lines it needs but never breaks inside a word: a word wider than the button gets smaller ("Can" / "cel"). */
class WordsButton extends Button {
    private final OneLineFit fit = new OneLineFit(this, true);

    WordsButton(Context c) { super(c); }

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
