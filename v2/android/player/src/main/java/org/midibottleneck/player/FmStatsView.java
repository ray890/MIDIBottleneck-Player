package org.midibottleneck.player;

import android.content.Context;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;

/**
 * the lines of {@link FmStats}, in the look of the Sonivox tab's table (name left, value at the right edge). The
 * views are made once; a look writes only the values that changed. A value's width does not follow its text, so a new number
 * neither moves anything sideways nor has the page measured again.
 */
final class FmStatsView extends LinearLayout {
    private static final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
    private final Palette pal;
    private final FmStats stats = new FmStats();
    private final List<Line> lines = new ArrayList<Line>();
    private final TextView notes;

    private static final class Line { FmStats.Figure figure; LinearLayout row; TextView value; }

    FmStatsView(Context c, Palette pal, boolean twoColumns) {
        super(c);
        this.pal = pal;
        setOrientation(VERTICAL);
        LinearLayout left = this, right = this;
        if (twoColumns) {
            left = column(c);
            right = column(c);
            final LinearLayout both = new LinearLayout(c);
            both.setBaselineAligned(false);
            both.addView(left, new LayoutParams(0, WRAP, 1));
            final LayoutParams rp = new LayoutParams(0, WRAP, 1);
            rp.leftMargin = Ui.dp(c, Ui.S3);
            both.addView(right, rp);
            addView(both, new LayoutParams(MATCH, WRAP));
        }
        for (int i = 0; i < stats.groups.size(); i++) {
            final FmStats.Group g = stats.groups.get(i);
            final LinearLayout to = i == 0 || i == 2 ? left : right;   // sideways: Voices and Engine beside Messages and Sound, about equally long
            final LayoutParams gp = new LayoutParams(MATCH, WRAP);
            gp.topMargin = Ui.dp(c, Ui.S2);
            gp.bottomMargin = Ui.dp(c, Ui.HALF);
            to.addView(Look.caption(c, pal, g.title), gp);
            for (FmStats.Figure f : g.figures) to.addView(line(c, f), new LayoutParams(MATCH, WRAP));
        }
        notes = Ui.text(c, pal, "", Ui.DETAIL, false, pal.textSecondary);   // last, so that a sentence that comes in moves no figure
        notes.setPadding(0, Ui.dp(c, Ui.S1), 0, 0);
        notes.setVisibility(GONE);
        addView(notes, new LayoutParams(MATCH, WRAP));
    }

    private static LinearLayout column(Context c) {
        final LinearLayout l = new LinearLayout(c);
        l.setOrientation(VERTICAL);
        return l;
    }

    private LinearLayout line(Context c, FmStats.Figure f) {
        final Line l = new Line();
        l.figure = f;
        l.row = new LinearLayout(c);
        l.row.setPadding(Ui.dp(c, f.part ? 18 : 6), Ui.dp(c, 3), Ui.dp(c, 6), Ui.dp(c, 3));
        l.row.setGravity(Gravity.CENTER_VERTICAL);
        final int size = f.part ? 13 : 14;
        l.row.addView(Ui.text(c, pal, f.caption, size, false, f.part ? pal.textSecondary : pal.text), new LayoutParams(WRAP, WRAP));
        l.value = Ui.text(c, pal, f.value, size, false, pal.text);
        l.value.setGravity(Gravity.END);
        final LayoutParams vp = new LayoutParams(0, WRAP, 1);   // the rest of the line, whatever the number is
        vp.leftMargin = Ui.dp(c, 8);
        l.row.addView(l.value, vp);
        l.row.setVisibility(f.hidden ? GONE : VISIBLE);
        lines.add(l);
        return l.row;
    }

    /** One look; true when something shown changed. */
    boolean show(String[] reading, boolean autoOn) {
        if (!stats.take(reading, autoOn)) return false;
        boolean changed = false;
        for (Line l : lines) {
            final int shown = l.figure.hidden ? GONE : VISIBLE;
            if (l.row.getVisibility() != shown) { l.row.setVisibility(shown); changed = true; }
            if (!l.figure.value.contentEquals(l.value.getText())) { l.value.setText(l.figure.value); changed = true; }
        }
        if (!stats.notes.contentEquals(notes.getText())) {
            notes.setText(stats.notes);
            notes.setVisibility(stats.notes.isEmpty() ? GONE : VISIBLE);
            changed = true;
        }
        return changed;
    }
}
