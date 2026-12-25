package org.midibottleneck.player;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.view.Gravity;
import android.view.SoundEffectConstants;
import android.view.View;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityEvent;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.ListAdapter;
import android.widget.RadioButton;
import android.widget.Spinner;
import android.widget.SpinnerAdapter;

/**
 * project decision): a
 * list box that opens its entries as a choice dialog instead of a drop-down: the same title, single-choice list and Cancel button
 * as the other choice dialogs ({@link EditableValueBox}, {@link CommonPicker}). The closed box, the adapter, the selection and the
 * owner's OnItemSelectedListener stay those of a Spinner, so a pick reaches the owner exactly as a drop-down pick did
 * ({@link #setSelection(int)}); the values, defaults and stored keys behind the list are unchanged. The rows are the adapter's own
 * drop-down rows (their colours, divider lines and action rows kept) with a radio mark at the start; entries the adapter disables
 * (a divider caption) and entries from {@link #setFirstAction} on (actions, not choices) get no radio mark.
 */
final class ChoiceSpinner extends Spinner {
    private final String title;
    private int firstAction = -1, action = -1;
    private AlertDialog open;
    private final DialogGuards.ListGuard guard = new DialogGuards.ListGuard();   // host-tested decisions

    ChoiceSpinner(Context c, String title) {
        super(c);
        this.title = title;
    }

    /** Entries from this position on are actions (no radio mark); -1 = none. */
    void setFirstAction(int position) { firstAction = position; }

    /** One entry among the choices that is an action (no radio mark); -1 = none. */
    void setAction(int position) { action = position; }

    @Override public boolean performClick() {
        playSoundEffect(SoundEffectConstants.CLICK);
        sendAccessibilityEvent(AccessibilityEvent.TYPE_VIEW_CLICKED);
        showChoices();
        return true;
    }

    private void showChoices() {
        final SpinnerAdapter base = getAdapter();
        if (base == null || (open != null && open.isShowing())) return;
        final int selected = getSelectedItemPosition();
        open = Ui.wholeList(new AlertDialog.Builder(getContext())
                .setTitle(title)
                .setSingleChoiceItems(new Rows(base, selected), selected, new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        d.dismiss();
                        if (!guard.tapApplies(getAdapter())) return;   // the list changed under the open dialog: that row is not that position now
                        setSelection(which);   // the owner's listener applies it, as after a drop-down pick
                    }
                })
                .setNegativeButton("Cancel", null)
                .show());
        guard.opened(base);
        open.setOnDismissListener(new DialogInterface.OnDismissListener() {
            @Override public void onDismiss(DialogInterface d) { guard.closed(); }
        });
    }

    /** A new adapter (devices or Bluetooth changed) would make an open dialog's rows differ from what a tap selects: close it. */
    @Override public void setAdapter(SpinnerAdapter adapter) {
        if (guard.closeOnReplace(open != null && open.isShowing(), getAdapter(), adapter)) open.dismiss();
        super.setAdapter(adapter);
    }

    @Override protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        if (open != null && open.isShowing()) open.dismiss();
        open = null;
    }

    /**
     * the texts of a row show their whole label on as many lines as it needs. The platform's drop-down row
     * (simple_spinner_dropdown_item) is one line with a marquee ellipsis, which the dialog drew as ".." at the end
     * ("Sonivox native FM sounds (def.." on the LG G6).
     */
    static void wrapAll(View v) {
        if (v instanceof android.widget.TextView) {
            android.widget.TextView t = (android.widget.TextView) v;
            t.setSingleLine(false);
            t.setHorizontallyScrolling(false);
            t.setMaxLines(Integer.MAX_VALUE);
            t.setEllipsize(null);
        } else if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) wrapAll(g.getChildAt(i));
        }
    }

    /** The dialog's rows: a radio mark, then the adapter's drop-down row. */
    private final class Rows extends BaseAdapter {
        private final SpinnerAdapter base;
        private final int selected;

        Rows(SpinnerAdapter base, int selected) { this.base = base; this.selected = selected; }

        @Override public int getCount() { return base.getCount(); }
        @Override public Object getItem(int position) { return base.getItem(position); }
        @Override public long getItemId(int position) { return base.getItemId(position); }
        @Override public boolean areAllItemsEnabled() { return base instanceof ListAdapter && ((ListAdapter) base).areAllItemsEnabled(); }
        @Override public boolean isEnabled(int position) { return !(base instanceof ListAdapter) || ((ListAdapter) base).isEnabled(position); }

        @Override public View getView(int position, View convertView, ViewGroup parent) {
            Context c = parent.getContext();
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(Ui.dp(c, 12), 0, Ui.dp(c, 16), 0);
            boolean choice = isEnabled(position) && (firstAction < 0 || position < firstAction) && position != action;
            RadioButton mark = new RadioButton(c);
            mark.setClickable(false);
            mark.setFocusable(false);
            mark.setChecked(choice && position == selected);
            mark.setVisibility(choice ? View.VISIBLE : View.INVISIBLE);
            mark.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            row.addView(mark, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            View v = base.getDropDownView(position, null, row);   // a fresh row each time: the wrapped adapters' own rows never mix
            if (v.getParent() instanceof ViewGroup) ((ViewGroup) v.getParent()).removeView(v);
            wrapAll(v);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            if (v.getPaddingStart() < Ui.dp(c, 4)) lp.setMarginStart(Ui.dp(c, 8));   // rows of the closed-box layout have no side padding of their own
            row.addView(v, lp);
            return row;
        }
    }
}
