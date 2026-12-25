package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.midibottleneck.words.CommonValues;

import java.util.List;

/**
 * the small dialog the "Output-paced timeline allowance" row of the Pages sheet opens. A number
 * box in milliseconds (type any value from 0 to 1,000 ms, decimals allowed, or "None") and the common values (None, 5, 10, 20, 50,
 * 100 ms) as buttons that fill the box; OK applies and the choice is remembered. None (0) keeps today's behaviour.
 * Built from plain framework views.
 */
final class OutputPacedDialog {
    interface Listener { void onChosen(int microseconds); }

    static final String TITLE = "Output-paced timeline allowance";
    // (project decision of 12-17: the "Output-paced timeline" UI is still verbose): the same short line as the PC players
    static final String HINT = "How late notes may get before the song waits (0 to 1,000 ms). None: the song waits on every send.";

    private OutputPacedDialog() {}

    static void show(final Activity a, Palette pal, long currentUs, final Listener listener) {
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = Ui.dp(a, Ui.S2);
        box.setPadding(pad, pad, pad, 0);
        TextView hint = Ui.text(a, pal, HINT, Ui.BODY - 2, false, pal.text);
        box.addView(hint);
        final EditText edit = new EditText(a);
        edit.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        edit.setSingleLine(true);
        edit.setText(currentUs <= 0 ? "None" : CommonValues.allowanceText(currentUs).replace(" ms", ""));
        edit.setSelectAllOnFocus(true);
        edit.setContentDescription("Output-paced timeline allowance in milliseconds: type a value from 0 to 1,000, or None");
        org.midibottleneck.words.NumberField.speak(edit);   // a screen reader hears the text too
        box.addView(edit);
        TextView unit = Ui.text(a, pal, "ms (common values below)", Ui.BODY - 2, false, pal.text);
        box.addView(unit);
        LinearLayout row = null;
        List<CommonValues.Entry> list = CommonValues.outputPacedList(currentUs);
        for (int i = 0; i < list.size(); i++) {
            if (i % 3 == 0) {
                row = new LinearLayout(a);
                row.setOrientation(LinearLayout.HORIZONTAL);
                box.addView(row);
            }
            final CommonValues.Entry e = list.get(i);
            Button b = new Button(a);
            b.setAllCaps(false);
            b.setText(e.label);
            b.setContentDescription("Common value " + e.label);
            b.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    edit.setText(e.value == 0 ? "None" : CommonValues.allowanceText(e.value).replace(" ms", ""));
                    edit.setError(null);
                }
            });
            row.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        }
        // the list of values is higher than a phone held sideways or large texts leave room for: it scrolls
        final android.widget.ScrollView scroll = new android.widget.ScrollView(a);
        scroll.addView(box);
        final AlertDialog d = new AlertDialog.Builder(a).setTitle(TITLE).setView(scroll)
                .setNegativeButton("Cancel", null).setPositiveButton("OK", null).create();
        d.show();
        org.midibottleneck.words.HalfTyped.dialog(a, "paced", d, edit);   
        // OK stays open (with a message) when the text is not a value from 0 to 1,000 ms
        d.getButton(DialogInterface.BUTTON_POSITIVE).setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                long us = CommonValues.parseAllowanceUs(edit.getText().toString());
                if (us < 0) { edit.setError("Enter 0 to 1,000 ms, or None."); return; }
                listener.onChosen((int) us);
                d.dismiss();
            }
        });
    }
}
