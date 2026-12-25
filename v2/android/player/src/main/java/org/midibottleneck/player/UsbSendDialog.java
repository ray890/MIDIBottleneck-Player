package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import org.midibottleneck.core.route.UsbMidiRoute;
import org.midibottleneck.core.route.UsbSendChoice;
import org.midibottleneck.core.route.UsbSendMode;
import org.midibottleneck.core.route.UsbSendStats;

/**
 * The "USB sending" dialog opened from the Pages sheet: the four ways of sending to a USB MIDI device (Honest, Adaptive,
 * Classic, Large batches) and, for Large batches, the three numbers. Every change applies at once, also to a device
 * that is already open and while a song plays; {@link Remembered} stores each choice. The only button is Close.
 *
 * Two remembered choices (P16): the normal one for all devices, and a separate one for devices the user has marked with the
 * tick "This device loses notes when several messages share a transfer" (only possible while a direct USB device is open;
 * the mark is remembered by the device's USB numbers and name). The dialog edits the choice of the group of the open device.
 * Layout: one line of summary per block, always visible, and a "?" button that opens the short help (same style as the synth
 * tabs). The words are in {@link UsbSendTexts}. Built from plain framework views.
 */
final class UsbSendDialog {
    interface Listener {
        /** The user changed something: apply and remember {@code mode} for the normal devices, or (forMarked) for the marked ones. */
        void onChosen(UsbSendMode mode, boolean forMarked);

        /** The user ticked or unticked the mark for the device with this key (see UsbSendChoice.key). */
        void onMarked(String deviceKey, boolean marked);
    }

    private final Activity activity;
    private final Palette pal;
    private final Listener listener;
    private final AlertDialog dialog;
    private final RadioButton honest, adaptive, classic, large;
    private final SeekBar perTransfer, wait, inFlight;
    private final TextView perText, waitText, flightText, figure;
    private final CheckBox markBox;
    private final TextView groupNote;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final String deviceKey;
    private boolean editMarked;
    private boolean loading;
    private boolean showing;

    UsbSendDialog(Activity a, Palette p, Listener l) {
        activity = a;
        pal = p;
        listener = l;
        deviceKey = UsbMidiRoute.activeDeviceKey();
        editMarked = !deviceKey.isEmpty() && UsbSendChoice.isMarked(deviceKey);
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(Ui.dp(a, Ui.S3), Ui.dp(a, Ui.S1), Ui.dp(a, Ui.S3), 0);

        TextView summary = Ui.text(a, p, UsbSendTexts.SUMMARY, Ui.DETAIL, false, p.textSecondary);
        summary.setPadding(0, 0, 0, Ui.dp(a, Ui.S1));
        box.addView(summary, new LinearLayout.LayoutParams(MATCH, WRAP));

        // the mark for the open device
        markBox = new CheckBox(a);
        markBox.setText(UsbSendTexts.MARK_TITLE);
        Ui.checkBox(markBox, p);
        markBox.setEnabled(!deviceKey.isEmpty());
        box.addView(withHelp(markBox, UsbSendTexts.MARK_HELP), new LinearLayout.LayoutParams(MATCH, WRAP));
        groupNote = Ui.text(a, p, "", Ui.DETAIL, false, p.textSecondary);
        groupNote.setPadding(0, 0, 0, Ui.dp(a, Ui.S1));
        box.addView(groupNote, new LinearLayout.LayoutParams(MATCH, WRAP));

        honest = radio("Honest (default)");
        adaptive = radio("Adaptive");
        classic = radio("Classic");
        large = radio("Large batches");
        box.addView(block(honest, UsbSendTexts.HONEST_SUMMARY, UsbSendTexts.HONEST_HELP));
        box.addView(block(adaptive, UsbSendTexts.ADAPTIVE_SUMMARY, UsbSendTexts.ADAPTIVE_HELP));
        box.addView(block(classic, UsbSendTexts.CLASSIC_SUMMARY, UsbSendTexts.CLASSIC_HELP));
        box.addView(block(large, UsbSendTexts.LARGE_SUMMARY, UsbSendTexts.LARGE_HELP));

        View.OnClickListener pick = new View.OnClickListener() {
            @Override public void onClick(View v) {
                honest.setChecked(v == honest);
                adaptive.setChecked(v == adaptive);
                classic.setChecked(v == classic);
                large.setChecked(v == large);
                sync();
                apply();
            }
        };
        honest.setOnClickListener(pick);
        adaptive.setOnClickListener(pick);
        classic.setOnClickListener(pick);
        large.setOnClickListener(pick);

        perText = label();
        perTransfer = bar(UsbSendMode.MIN_PER_TRANSFER, UsbSendMode.MAX_PER_TRANSFER);
        waitText = label();
        wait = bar(0, UsbSendMode.MAX_WAIT_MS);
        flightText = label();
        boolean queueing = Build.VERSION.SDK_INT >= 26;
        inFlight = bar(UsbSendMode.MIN_IN_FLIGHT, queueing ? UsbSendMode.MAX_IN_FLIGHT : UsbSendMode.MIN_IN_FLIGHT);
        box.addView(sliderBlock(perText, perTransfer, UsbSendTexts.PER_SUMMARY, UsbSendTexts.PER_HELP));
        box.addView(sliderBlock(waitText, wait, UsbSendTexts.WAIT_SUMMARY, UsbSendTexts.WAIT_HELP));
        box.addView(sliderBlock(flightText, inFlight, UsbSendTexts.FLIGHT_SUMMARY, UsbSendTexts.FLIGHT_HELP));
        if (!queueing) box.addView(note(UsbSendTexts.overQueueNote()));

        figure = Ui.text(a, p, "", Ui.LABEL, true, p.text);
        figure.setPadding(0, Ui.dp(a, Ui.S2), 0, Ui.dp(a, Ui.S1));
        box.addView(withHelp(figure, UsbSendTexts.FIGURE_HELP), new LinearLayout.LayoutParams(MATCH, WRAP));

        markBox.setChecked(editMarked);
        markBox.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) {
                if (loading || deviceKey.isEmpty()) return;
                editMarked = on;
                if (listener != null) listener.onMarked(deviceKey, on);
                load(currentMode());
                sync();
            }
        });
        load(currentMode());
        sync();
        updateFigure();

        ScrollView scroll = new ScrollView(a);
        scroll.addView(box, new ViewGroup.LayoutParams(MATCH, WRAP));
        dialog = new AlertDialog.Builder(a)
                .setTitle("USB sending")
                .setView(scroll)
                .setNegativeButton("Close", null)
                .create();
        dialog.setOnDismissListener(new DialogInterface.OnDismissListener() {
            @Override public void onDismiss(DialogInterface d) { showing = false; handler.removeCallbacks(ticker); }
        });
    }

    /** The stored choice of the group this dialog edits. */
    private UsbSendMode currentMode() {
        UsbSendMode m = (editMarked ? UsbSendChoice.MARKED : UsbSendChoice.NORMAL).get();
        return m == null ? UsbSendMode.HONEST_MODE : m;
    }

    /** Shows {@code shown} in the controls (no change is reported). */
    private void load(UsbSendMode shown) {
        loading = true;
        boolean queueing = Build.VERSION.SDK_INT >= 26;
        UsbSendMode numbers = shown.kind == UsbSendMode.LARGE ? shown : UsbSendChoice.largeFor(editMarked);   // the user's own numbers come back
        perTransfer.setProgress(numbers.perTransfer - UsbSendMode.MIN_PER_TRANSFER);
        wait.setProgress(numbers.waitMs);
        inFlight.setProgress(Math.min(numbers.inFlight, queueing ? UsbSendMode.MAX_IN_FLIGHT : 1) - UsbSendMode.MIN_IN_FLIGHT);
        honest.setChecked(shown.kind == UsbSendMode.HONEST);
        adaptive.setChecked(shown.kind == UsbSendMode.ADAPTIVE);
        classic.setChecked(shown.kind == UsbSendMode.CLASSIC);
        large.setChecked(shown.kind == UsbSendMode.LARGE);
        loading = false;
    }

    /** The screen is going away: stop the ticker and close the dialog (the ticker must not outlive its activity). */
    void close() {
        showing = false;
        handler.removeCallbacks(ticker);
        try { if (dialog.isShowing()) dialog.dismiss(); } catch (RuntimeException ignored) { }
    }

    /** The screen is in the background: no ticker (the dialog stays). */
    void pause() { handler.removeCallbacks(ticker); }

    /** The screen is back: the ticker runs again when the dialog is still up. */
    void resume() {
        if (!showing) return;
        handler.removeCallbacks(ticker);
        handler.postDelayed(ticker, 500);
    }

    void show() {
        showing = true;
        dialog.show();
        handler.postDelayed(ticker, 500);
    }

    /**
     * (project decision of 12-07):
     * while the main screen behind this dialog runs its live updates (playing, and the settling after), the figure is
     * refreshed in each of them, so it follows the display under the one drawing rule, its cost counted with the main
     * screen's. The figure keeps its meaning however often it is read: "now" is over a window of one to two seconds that
     * UsbSendStats.Meter moves by the clock, "overall" is since the device was opened. The half-second timer below stays as
     * the slow look while nothing is playing.
     */
    void frame() { if (showing) updateFigure(); }

    private final Runnable ticker = new Runnable() {
        @Override public void run() {
            if (!showing) return;
            updateFigure();
            handler.postDelayed(this, 500);
        }
    };

    /** "Messages per transfer right now": the real counts of the open device, or a plain line when none is open. */
    private void updateFigure() {
        UsbSendStats s = UsbMidiRoute.statistics();
        final String text = s == null ? "Messages per transfer: no direct USB device is open now."
            : "Messages per transfer: " + s.text() + (s.transfers == 0 ? " (play a song to see it)" : "")
                + (s.capacity > 0 ? "\nThis device takes up to " + s.capacity + " messages in one transfer." : "");
        if (!text.contentEquals(figure.getText())) figure.setText(text);
    }

    /** The mode the dialog now shows. */
    UsbSendMode chosen() {
        if (adaptive.isChecked()) return UsbSendMode.ADAPTIVE_MODE;
        if (classic.isChecked()) return UsbSendMode.CLASSIC_MODE;
        if (large.isChecked()) {
            return UsbSendMode.large(perTransfer.getProgress() + UsbSendMode.MIN_PER_TRANSFER, wait.getProgress(),
                    inFlight.getProgress() + UsbSendMode.MIN_IN_FLIGHT);
        }
        return UsbSendMode.HONEST_MODE;
    }

    /** Applies and remembers what the dialog shows, now, for the group it edits. */
    private void apply() {
        if (!loading && listener != null) listener.onChosen(chosen(), editMarked);
    }

    private void sync() {
        boolean on = large.isChecked();
        for (View v : new View[] { perTransfer, wait, inFlight }) v.setEnabled(on);
        float alpha = on ? 1f : 0.5f;
        for (View v : new View[] { perText, perTransfer, waitText, wait, flightText, inFlight }) v.setAlpha(alpha);
        perText.setText("Messages per transfer: " + (perTransfer.getProgress() + UsbSendMode.MIN_PER_TRANSFER));
        int w = wait.getProgress();
        waitText.setText("Wait to fill a transfer: " + (w == 0 ? "none" : w + " ms"));
        flightText.setText("Transfers in flight: " + (inFlight.getProgress() + UsbSendMode.MIN_IN_FLIGHT));
        groupNote.setText(deviceKey.isEmpty() ? UsbSendTexts.MARK_NONE
            : editMarked ? "These choices are for this marked device only: " + UsbMidiRoute.activeDeviceLabel()
            : "These choices are for all devices that are not marked. Open device: " + UsbMidiRoute.activeDeviceLabel());
    }

    // ---- building blocks

    /** A control with its "?" button on the right and the help text below it (closed at first). */
    private View withHelp(View control, String help) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.addView(control, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView helpText = Ui.text(activity, pal, help, Ui.DETAIL, false, pal.textSecondary);
        helpText.setPadding(Ui.dp(activity, 12), Ui.dp(activity, Ui.HALF), 0, Ui.dp(activity, Ui.S1));
        helpText.setVisibility(View.GONE);
        final Button q = new Button(activity);
        q.setText("?");
        q.setContentDescription("About this setting");
        Ui.compactButton(q, pal, false);
        q.setPadding(0, 0, 0, 0);
        q.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { helpText.setVisibility(helpText.getVisibility() == View.GONE ? View.VISIBLE : View.GONE); }
        });
        row.addView(Ui.helpSlot(q));
        column.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        column.addView(helpText, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return column;
    }

    /** A choice: the radio button, its one-line summary and the "?" help. */
    private View block(RadioButton radio, String summary, String help) {
        LinearLayout inner = new LinearLayout(activity);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.addView(radio, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        inner.addView(note(summary));
        return withHelp(inner, help);
    }

    /** A slider with its value label, a one-line summary and the "?" help. */
    private View sliderBlock(TextView valueLabel, SeekBar slider, String summary, String help) {
        LinearLayout inner = new LinearLayout(activity);
        inner.setOrientation(LinearLayout.VERTICAL);
        inner.addView(valueLabel, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        inner.addView(slider, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView s = Ui.text(activity, pal, summary, Ui.DETAIL, false, pal.textSecondary);
        inner.addView(s);
        return withHelp(inner, help);
    }

    private RadioButton radio(String text) {
        RadioButton r = new RadioButton(activity);
        r.setText(text);
        r.setTextColor(pal.text);
        r.setTextSize(Ui.BODY);
        r.setButtonTintList(Ui.colors(pal.accent, pal.disabledText));
        return r;
    }

    private TextView note(String text) {
        TextView t = Ui.text(activity, pal, text, Ui.DETAIL, false, pal.textSecondary);
        t.setPadding(Ui.dp(activity, 32), 0, 0, Ui.dp(activity, Ui.S1));
        return t;
    }

    private TextView label() {
        TextView t = Ui.text(activity, pal, "", Ui.LABEL, false, pal.text);
        t.setPadding(0, Ui.dp(activity, Ui.S1), 0, 0);
        return t;
    }

    private SeekBar bar(int min, int max) {
        SeekBar s = new SeekBar(activity);
        Ui.seekBar(s, pal);
        s.setMax(Math.max(0, max - min));
        s.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int progress, boolean fromUser) {
                sync();
                if (fromUser) apply();   // heard at once while a song plays
            }
            @Override public void onStartTrackingTouch(SeekBar b) { }
            @Override public void onStopTrackingTouch(SeekBar b) { }
        });
        return s;
    }
}
