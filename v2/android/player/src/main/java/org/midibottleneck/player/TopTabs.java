package org.midibottleneck.player;

import android.content.Context;
import android.content.res.TypedArray;
import android.graphics.drawable.Drawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The tab strip of the main screen (design option F, three tabs): equal-width tabs in small capitals, the selected one in the accent colour
 * with a 3 dp bar under it. Hand-built from plain views (no Material library). Each tab takes a finger over at least 40 dp and tells a
 * screen reader its name, that it is a tab and whether it is selected.
 */
final class TopTabs extends LinearLayout {
    interface Listener { void tabSelected(int index); }

    /** Shown when a greyed tab is tapped (the Synth tab while no synth is the output). */
    static final String GREY_NOTE = "The Synth tab is for the built-in synths; choose Sonivox or MIDIBottleneck Synth as the output first.";

    private final Palette pal;
    private final String[] names;
    private final boolean[] grey;
    private final TextView[] labels;
    private final View[] bars;
    private Listener listener;
    private int selected;

    TopTabs(Context c, Palette p, String[] names, int selected) {
        super(c);
        pal = p;
        this.selected = selected;
        setOrientation(HORIZONTAL);
        setBackgroundColor(p.surface);
        this.names = names.clone();
        grey = new boolean[names.length];
        labels = new TextView[names.length];
        bars = new View[names.length];
        for (int i = 0; i < names.length; i++) {
            final int index = i;
            LinearLayout tab = new LinearLayout(c);
            tab.setOrientation(VERTICAL);
            tab.setClickable(true);
            tab.setFocusable(true);
            TypedArray a = c.obtainStyledAttributes(new int[] { android.R.attr.selectableItemBackground });
            try {
                Drawable d = a.getDrawable(0);
                if (d != null) tab.setBackground(d);
            } finally {
                a.recycle();
            }
            TextView t = Ui.text(c, p, names[i], 13.5f, true, p.textSecondary);
            t.setAllCaps(true);
            t.setLetterSpacing(0.04f);
            t.setGravity(Gravity.CENTER);
            t.setMinHeight(Ui.dp(c, 36 - 3));   // 36 dp with the bar; see giveRoom
            t.setPadding(Ui.dp(c, 2), Ui.dp(c, 4), Ui.dp(c, 2), Ui.dp(c, 4));
            tab.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
            View bar = new View(c);
            tab.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(c, 3)));
            tab.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    if (grey[index]) { android.widget.Toast.makeText(v.getContext(), GREY_NOTE, android.widget.Toast.LENGTH_SHORT).show(); return; }   // a greyed tab cannot be selected
                    select(index, true);
                }
            });
            tab.setAccessibilityDelegate(new View.AccessibilityDelegate() {   // a greyed tab is announced as disabled and TalkBack's double-tap does nothing
                @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                    super.onInitializeAccessibilityNodeInfo(host, info);
                    if (grey[index]) {
                        info.setEnabled(false);
                        info.removeAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_CLICK);
                        info.setClickable(false);
                    }
                }
                @Override public boolean performAccessibilityAction(View host, int action, android.os.Bundle args) {
                    if (grey[index] && action == android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK) return false;
                    return super.performAccessibilityAction(host, action, args);
                }
            });
            labels[i] = t;
            bars[i] = bar;
            addView(tab, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            tab.setContentDescription(names[i] + " tab");
            tab.setTag(names[i]);
        }
        paint();
    }

    void setListener(Listener l) { listener = l; }

    /** The tabs take a finger a little above and below them too; {@code box} is a box around them with that room. */
    void giveRoom(ViewGroup box) {
        final View[] all = new View[getChildCount()];
        for (int i = 0; i < all.length; i++) all[i] = getChildAt(i);
        TouchRoom.give(box, all);
    }

    int selected() { return selected; }

    /** Selects a tab; {@code notify} tells the listener (not done when the screen restores its own state). */
    void select(int index, boolean notify) {
        if (index < 0 || index >= labels.length) return;
        boolean changed = index != selected;
        selected = index;
        paint();
        if (changed && notify && listener != null) listener.tabSelected(index);
    }

    /** Renames a tab and greys it (or not): the synth tab shows "Synth" greyed while no synth is the output. */
    void setLabel(int index, String text, boolean greyed) {
        if (index < 0 || index >= labels.length) return;
        if (text.equals(names[index]) && greyed == grey[index]) return;
        names[index] = text;
        grey[index] = greyed;
        labels[index].setText(text);
        ((View) labels[index].getParent()).setTag(text);
        paint();
    }

    private void paint() {
        for (int i = 0; i < labels.length; i++) {
            boolean on = i == selected;
            labels[i].setTextColor(grey[i] ? pal.disabledText : on ? pal.accentText : pal.textSecondary);
            bars[i].setBackgroundColor(on ? pal.accent : 0x00000000);
            ((View) labels[i].getParent()).setSelected(on);
            ((View) labels[i].getParent()).setContentDescription(labels[i].getText() + " tab" + (on ? ", selected" : "") + (grey[i] ? ", no synth is the output" : ""));
        }
    }
}
