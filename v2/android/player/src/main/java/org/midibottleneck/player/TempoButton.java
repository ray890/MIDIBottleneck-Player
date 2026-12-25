package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Typeface;
import android.text.Spannable;
import android.text.SpannableStringBuilder;
import android.text.style.AbsoluteSizeSpan;
import android.text.style.StyleSpan;
import android.text.style.TypefaceSpan;
import android.widget.Button;

/**
 * The compact tempo button of the transport: a small "TEMPO" over the current percentage ("100 %"). Tapping it opens the
 * tempo control (10 to 400 %, a drag on the number or a typed value). The width is reserved for the longest text ("400 %"),
 * so a percentage that changes length never moves the buttons beside it.
 */
final class TempoButton extends Button {
    private int percent = -1;

    TempoButton(Context c, Palette p) {
        super(c);
        Ui.compactButton(this, p, false);
        setPadding(Ui.dp(c, 6), 0, Ui.dp(c, 6), 0);
        setSingleLine(false);
        setMaxLines(2);
        setGravity(android.view.Gravity.CENTER);
        setTextSize(Ui.LABEL);
        setLineSpacing(0, 0.9f);
        setIncludeFontPadding(false);
        setMinWidth(Ui.dp(c, 64));   // "TEMPO" and "400 %" in monospace fit
        setMinimumWidth(Ui.dp(c, 64));
        setPercent(100);
    }

    /** Shows the percentage; the text is only rebuilt when it changed. */
    void setPercent(int value) {
        if (value == percent) return;
        percent = value;
        String number = value + " %";
        SpannableStringBuilder s = new SpannableStringBuilder("TEMPO\n" + number);
        // at a larger font size the line break is as small as the word, else its line is as high as the number's and pushes it out of the button
        s.setSpan(new AbsoluteSizeSpan(10, true), 0, getResources().getConfiguration().fontScale > 1f ? 6 : 5, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new TypefaceSpan("monospace"), 6, s.length(), Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new StyleSpan(Typeface.BOLD), 6, s.length(), Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        setText(s);
        setContentDescription("Tempo " + value + " percent. Opens the tempo control");
    }
}
