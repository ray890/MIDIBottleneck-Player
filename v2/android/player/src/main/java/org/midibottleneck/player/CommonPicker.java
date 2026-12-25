package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;

import org.midibottleneck.words.UiWords;

import java.util.List;

/**
 * the list of common values for a main-screen number box (Tempo, Queue length, Processing value), shown when
 * the box is touched and held. The list follows what the box means now ({@link CommonValues#listForKind}). A pick goes through the
 * same function as typed text (the owner's apply, as the box's own focus listener calls), "Custom..." starts typing like a tap, and
 * Reset applies the default (when the box has one).
 */
final class CommonPicker {
    private CommonPicker() {}

    interface Apply { void apply(long value); }

    static void show(Context c, String title, final int kind, long min, long max, long def, long current, final NumberBox box, final Apply apply) {
        show(c, title, CommonValues.listForKind(kind, min, max, def, current), min, max, def, current, box, apply);
    }

    /** The same for a box whose list the caller has made (the FM settings' Sound buffer). */
    static void show(Context c, String title, final List<CommonValues.Entry> list, long min, long max, long def, long current,
            final NumberBox box, final Apply apply) {
        if (list == null) return;
        final int n = list.size();
        String[] items = new String[n + 1];
        for (int i = 0; i < n; i++) items[i] = list.get(i).label;
        items[n] = UiWords.CUSTOM;
        final long reset = def;
        Ui.wholeList(new AlertDialog.Builder(c)
                .setTitle(title)
                .setSingleChoiceItems(items, CommonValues.indexOf(list, current), new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        d.dismiss();
                        if (which < n) apply.apply(list.get(which).value); else box.typeNow();
                    }
                })
                .setNegativeButton("Cancel", null)
                .setPositiveButton(reset >= min && reset <= max ? "Reset" : null, reset < min || reset > max ? null : new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { apply.apply(reset); }
                })
                .show());
    }
}
