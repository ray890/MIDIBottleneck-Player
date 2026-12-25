package org.midibottleneck.player;

import android.app.Activity;
import android.content.res.TypedArray;
import android.graphics.drawable.Drawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The top bar of a sub page in design option F: a Back arrow, the page title and, if wanted, views on the right. The bar is a
 * horizontal LinearLayout in the palette's bar colour; the caller adds the window insets as padding (the same listener as
 * before) and puts the bar at the top of its page. The Back arrow only calls finish(), exactly what the old "Back" text button did.
 */
final class PageBar {
    private PageBar() { }

    /** Builds the bar for {@code title}; extra views can be added to the returned layout afterwards. */
    static LinearLayout create(final Activity a, Palette p, String title) {
        LinearLayout bar = new LinearLayout(a);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(p.bar);
        bar.setElevation(Ui.dp(a, 4));
        bar.setMinimumHeight(Ui.dp(a, Ui.HEADING_BAR));   // was 56
        View back = backButton(a, p);
        bar.addView(back, new LinearLayout.LayoutParams(Ui.dp(a, Ui.TOUCH), Ui.dp(a, Ui.HEADING_BAR)));
        TextView t = new FitText(a);   // at a large font size beside "Reset all" it was broken inside the word ("Chann" / "els")
        t.setText(title);
        t.setTextSize(Ui.TITLE);
        t.setTextColor(p.onBar);
        t.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        t.setPadding(Ui.dp(a, Ui.HALF), 0, 0, 0);
        bar.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        return bar;
    }

    /** The Back arrow: a button 48 dp wide and as high as the heading, with a ripple that closes the page. */
    static View backButton(final Activity a, Palette p) {
        PageIcon icon = new PageIcon(a, PageIcon.BACK, p.onBar);
        icon.setClickable(true);
        icon.setFocusable(true);
        icon.setContentDescription("Back");
        TypedArray ta = a.obtainStyledAttributes(new int[] { android.R.attr.selectableItemBackgroundBorderless });
        try {
            Drawable d = ta.getDrawable(0);
            if (d != null) icon.setBackground(d);
        } finally {
            ta.recycle();
        }
        icon.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);
        icon.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { a.finish(); }
        });
        return icon;
    }
}
