package org.midibottleneck.player;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;

/**
 * Two columns that become one: side by side with a hairline between them in landscape, stacked in portrait. The main
 * screen's tabs use it so that landscape (wide and short) shows two groups at once instead of one long scroll. The
 * orientation changes in place ({@link #setLandscape}), because the main activity handles rotation itself (no restart).
 */
final class AdaptiveColumns extends LinearLayout {
    private final LinearLayout first, second;
    private final View divider;
    private boolean landscape, spanFirst;

    AdaptiveColumns(Context c, Palette p) {
        super(c);
        first = new LinearLayout(c);
        first.setOrientation(VERTICAL);
        second = new LinearLayout(c);
        second.setOrientation(VERTICAL);
        divider = new View(c);
        divider.setBackgroundColor(p.outline);
        addView(first);
        addView(divider);
        addView(second);
        setLandscape(false);
    }

    LinearLayout first() { return first; }

    LinearLayout second() { return second; }

    boolean isLandscape() { return landscape; }

    /** The page puts its own two columns inside the first one (the synth tab): in landscape the first column spans the whole width. */
    void setSpanFirst(boolean value) {
        spanFirst = value;
        setLandscape(landscape);
    }

    void setLandscape(boolean value) {
        landscape = value;
        if (value && spanFirst) {
            setOrientation(VERTICAL);
            first.setLayoutParams(new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            second.setLayoutParams(new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            divider.setVisibility(GONE);
            requestLayout();
            return;
        }
        setOrientation(value ? HORIZONTAL : VERTICAL);
        int hair = Math.max(1, Ui.dp(getContext(), 1));
        if (value) {
            first.setLayoutParams(new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            second.setLayoutParams(new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            LayoutParams dp = new LayoutParams(hair, ViewGroup.LayoutParams.MATCH_PARENT);
            dp.setMargins(0, Ui.dp(getContext(), Ui.S1), 0, Ui.dp(getContext(), Ui.S1));
            divider.setLayoutParams(dp);
            divider.setVisibility(VISIBLE);
        } else {
            first.setLayoutParams(new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            second.setLayoutParams(new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            divider.setVisibility(GONE);
        }
        requestLayout();
    }
}
