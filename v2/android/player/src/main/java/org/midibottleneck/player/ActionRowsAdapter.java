package org.midibottleneck.player;

import android.graphics.Typeface;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.SpinnerAdapter;
import android.widget.TextView;

/**
 * the entries at the end of a list that are actions, not choices (the Output list's Bluetooth entries,
 * "Connect NAME (Bluetooth)" and "Connect a Bluetooth MIDI device..."), set apart in the open list: a thin line above the
 * first one, and their text in the accent colour and italic. The closed box and every other row are the wrapped adapter's.
 */
final class ActionRowsAdapter extends BaseAdapter implements SpinnerAdapter {
    private static final Object ACTION_ROW = new Object();
    private final SpinnerAdapter base;
    private final int start, lineColour, textColour;

    ActionRowsAdapter(SpinnerAdapter base, int start, Palette pal) {
        this.base = base;
        this.start = start;
        this.lineColour = pal.outline;
        this.textColour = pal.accentText;
        this.greyColour = pal.disabledText;
    }

    private final int greyColour;

    @Override public int getCount() { return base.getCount(); }
    @Override public Object getItem(int position) { return base.getItem(position); }
    @Override public long getItemId(int position) { return position; }
    @Override public View getView(int position, View convertView, ViewGroup parent) { return base.getView(position, convertView, parent); }

    @Override public View getDropDownView(int position, View convertView, ViewGroup parent) {
        if (position < start) {   // an ordinary entry: never hand it one of this adapter's own rows to reuse
            return base.getDropDownView(position, convertView != null && convertView.getTag() == ACTION_ROW ? null : convertView, parent);
        }
        View v = base.getDropDownView(position, null, parent);
        if (v instanceof TextView) {
            TextView t = (TextView) v;
            t.setTypeface(t.getTypeface(), Typeface.ITALIC);
            t.setTextColor(BluetoothTexts.isOffEntry(String.valueOf(base.getItem(position))) ? greyColour : textColour);   // Bluetooth is off: greyed
        }
        LinearLayout row = new LinearLayout(v.getContext());
        row.setOrientation(LinearLayout.VERTICAL);
        row.setTag(ACTION_ROW);
        if (position == start) {
            View line = new View(v.getContext());
            line.setBackgroundColor(lineColour);
            float dp = v.getResources().getDisplayMetrics().density;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp)));
            lp.setMargins(Math.round(8 * dp), Math.round(4 * dp), Math.round(8 * dp), 0);
            row.addView(line, lp);
        }
        if (v.getParent() instanceof ViewGroup) ((ViewGroup) v.getParent()).removeView(v);
        row.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return row;
    }
}
