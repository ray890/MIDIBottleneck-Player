package org.midibottleneck.player;

import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.FrameLayout;
import android.widget.SpinnerAdapter;

/**
 * "add the thin line"): a thin line in the open Output list where the MIDI output devices meet
 * the built-in synth. The line lies over the top edge of the entry below it, so no entry changes height and no row is
 * added (positions stay the core's). The closed box and every other row are the wrapped adapter's.
 */
final class DividerRowsAdapter extends BaseAdapter implements SpinnerAdapter {
    private static final Object DIVIDER_ROW = new Object();
    private final SpinnerAdapter base;
    private final int[] above;
    private final int lineColour;

    DividerRowsAdapter(SpinnerAdapter base, int[] above, Palette pal) {
        this.base = base;
        this.above = above;
        this.lineColour = pal.outline;
    }

    private boolean lineAbove(int position) {
        for (int p : above) if (p == position) return true;
        return false;
    }

    @Override public int getCount() { return base.getCount(); }
    @Override public Object getItem(int position) { return base.getItem(position); }
    @Override public long getItemId(int position) { return position; }
    @Override public View getView(int position, View convertView, ViewGroup parent) { return base.getView(position, convertView, parent); }

    @Override public View getDropDownView(int position, View convertView, ViewGroup parent) {
        if (!lineAbove(position)) {   // an ordinary entry: never hand it one of this adapter's own rows to reuse
            return base.getDropDownView(position, convertView != null && convertView.getTag() == DIVIDER_ROW ? null : convertView, parent);
        }
        View v = base.getDropDownView(position, null, parent);
        if (v.getParent() instanceof ViewGroup) ((ViewGroup) v.getParent()).removeView(v);
        FrameLayout row = new FrameLayout(v.getContext());
        row.setTag(DIVIDER_ROW);
        row.addView(v, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        View line = new View(v.getContext());
        line.setBackgroundColor(lineColour);
        float dp = v.getResources().getDisplayMetrics().density;
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp)), Gravity.TOP);
        lp.setMargins(Math.round(8 * dp), 0, Math.round(8 * dp), 0);
        row.addView(line, lp);
        return row;
    }
}
