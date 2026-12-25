package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.view.View;
import android.view.ViewGroup;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.midibottleneck.core.PlayerBridge;

/**
 * MIDI In (post-2.0), the small dialog behind the "MIDI In" row of the Pages sheet: a switch "Use MIDI In" (off at every
 * start) and one check box per input device. The choices live in the core; this dialog only shows them and forwards the
 * taps. The same-device question (Yes / No, default No, never a refusal) is asked here when the switch is turned on or
 * a ticked input is also the output.
 */
final class MidiInDialog {
    interface Listener {
        /** An input was ticked or unticked by the user (its name, the new state): the caller remembers it. */
        void onDeviceChosen(String name, boolean ticked);
        /** Something changed that the Pages row shows. */
        void onChanged();
        /** P16: the option "Show Android's own entries too" was changed (the caller remembers it; same preference key as before). */
        default void showAndroidEntriesToggled(boolean on) { }
        /** "Connect a Bluetooth MIDI device..." was tapped. */
        default void connectBluetooth() { }
    }

    private final Activity activity;
    private final PlayerHost host;
    private final PlayerBridge bridge;
    private final Listener listener;
    private AlertDialog dialog;
    private LinearLayout box;
    private boolean applying;

    MidiInDialog(Activity activity, PlayerHost host, Listener listener) {
        this.activity = activity;
        this.host = host;
        this.bridge = host.bridge();
        this.listener = listener;
    }

    void show() {
        box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * activity.getResources().getDisplayMetrics().density);
        box.setPadding(pad, pad / 2, pad, 0);
        rebuild();
        // the content scrolls: on a small screen or with a large font the device list and the last check box stay reachable
        android.widget.ScrollView scroll = new android.widget.ScrollView(activity);
        scroll.addView(box, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        dialog = new AlertDialog.Builder(activity).setTitle("MIDI In").setView(scroll)
                .setPositiveButton("Close", null).create();
        dialog.show();
    }

    /** The screen is going away: close the dialog. */
    void dismiss() {
        try { if (dialog != null && dialog.isShowing()) dialog.dismiss(); } catch (RuntimeException ignored) { }
    }

    /** The control that had the keyboard's or the screen reader's place when the list was built again; null = none waits for it. */
    private Object keysAt, readerAt;

    /** Remembers which control has the keyboard's and the screen reader's place (both fell back to the top of the list). */
    private void rememberPlaces() {
        for (int i = 0; i < box.getChildCount(); i++) {
            final View v = box.getChildAt(i);
            if (v.getTag() == null) continue;
            if (v.isFocused()) keysAt = v.getTag();
            if (v.isAccessibilityFocused()) readerAt = v.getTag();
        }
    }

    /** Gives both places back; while the inputs open, the switch is grey and takes the keyboard back only afterwards. */
    private void returnPlaces(boolean opening) {
        final View keys = keysAt == null ? null : box.findViewWithTag(keysAt);
        if (keys != null && keys.isEnabled()) keys.requestFocus();
        if (!opening || (keys != null && keys.isEnabled())) keysAt = null;
        final View reader = readerAt == null ? null : box.findViewWithTag(readerAt);
        readerAt = null;
        if (reader != null) box.post(new Runnable() {
            @Override public void run() { reader.performAccessibilityAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS, null); }
        });
    }

    private void rebuild() {
        applying = true;
        rememberPlaces();
        box.removeAllViews();
        final String[] entries = bridge.liveItems();
        builtFrom = java.util.Arrays.toString(entries);
        CheckBox use = new CheckBox(activity);   // P16: every toggle is a checkbox
        final boolean opening = host.midiInOpening();
        use.setText(opening ? "Opening the MIDI inputs..." : "Use MIDI In (play live from the inputs below)");
        use.setChecked(bridge.liveOn());           // always the real state: a failed switch-on leaves it off
        use.setEnabled(!opening);   // may be on with no input device chosen (it waits)
        use.setMinHeight((int) (48 * activity.getResources().getDisplayMetrics().density));
        use.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) useChanged(on); }
        });
        use.setTag("use");
        box.addView(use, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        String problem = host.midiInProblem();
        if (!opening && !bridge.liveOn() && !problem.isEmpty()) {   // the plain sentence of the failed switch-on (Details below it)
            TextView failed = new TextView(activity);
            failed.setText("MIDI In is off. " + problem);
            box.addView(failed);
        }
        if (!opening && bridge.liveOn() && MidiInModel.tickedNames(entries).isEmpty()) {   // on, nothing chosen: one plain line
            TextView waiting = new TextView(activity);
            waiting.setText(MidiInModel.WAITING_LINE);
            box.addView(waiting);
        }
        // "Live notes skip the song's queue" (on at first; remembered; the built-in synth has the separate queue, other outputs have one queue)
        CheckBox skip = new CheckBox(activity);
        skip.setText("Live notes skip the song's queue");
        skip.setChecked(host.liveSkipsQueueOn());
        skip.setMinHeight((int) (48 * activity.getResources().getDisplayMetrics().density));
        skip.setContentDescription("Live notes skip the song's queue. On: keys you play sound at once, without the song's fixed delay. Off: while a song plays, they wait in the song's queue, in exact order with the song; they follow Channels and are counted in the statistics.");
        skip.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) host.setLiveSkipsQueue(on); }
        });
        skip.setTag("skip");
        box.addView(skip, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView skipHint = new TextView(activity);
        skipHint.setText(LiveSkipsQueue.note(host.builtInSynthOutput(), host.companionSelected()));
        skipHint.setTextSize(13);
        skipHint.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);   // whole words at large text too
        box.addView(skipHint);
        // "Low latency while playing live" (off at first; remembered; only the built-in synth is affected)
        CheckBox low = new CheckBox(activity);
        low.setText("Low latency while playing live");
        low.setChecked(host.lowLatencyOn());
        low.setMinHeight((int) (48 * activity.getResources().getDisplayMetrics().density));
        low.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) { host.setLowLatency(on); afterChange(); } }
        });
        low.setTag("low");
        box.addView(low, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextView lowHint = new TextView(activity);
        lowHint.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);
        final boolean companionOutput = host.companionSelected();   // the two live options do nothing for the BASSMIDI Synth app
        lowHint.setText(MidiInModel.lowLatencyHint(host.lowLatencyOn(), bridge.liveOn(), host.lowLatencyActive(), companionOutput, host.liveMode()));
        lowHint.setTextSize(13);
        box.addView(lowHint);
        // P16 (moved here from the Pages sheet, same preference key): the smaller sound queue is part of Low latency
        final float dens = activity.getResources().getDisplayMetrics().density;
        CheckBox smallQueue = new CheckBox(activity);
        smallQueue.setText("Smaller sound queue while playing live (16 ms; may crackle)");
        smallQueue.setChecked(host.smallLiveQueueOn());
        smallQueue.setMinHeight((int) (48 * dens));
        smallQueue.setEnabled(host.lowLatencyOn());   // greyed (system disabled look, ignores touches) while Low latency is off; the saved value is kept; the dialog is rebuilt on every Low latency change
        smallQueue.setContentDescription("Smaller sound queue while playing live. Only with Low latency while playing live, MIDI In on and the built-in synth with AAudio. Cuts the delay by about 16 milliseconds; a busy song may crackle.");
        smallQueue.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) host.setSmallLiveQueue(on); }
        });
        LinearLayout.LayoutParams indent = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        indent.leftMargin = (int) (24 * dens);   // a sub-option of Low latency
        smallQueue.setTag("small");
        box.addView(smallQueue, indent);
        String queueNoteText = MidiInModel.smallQueueNote(host.lowLatencyOn(), host.lowLatencyActive(), companionOutput, SynthTab.aaudioAvailable(android.os.Build.VERSION.SDK_INT), host.liveMode());
        if (!queueNoteText.isEmpty()) {   // say on screen when the option does nothing (the companion case, keeps its own text)
            TextView queueNote = new TextView(activity);
            queueNote.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);
            queueNote.setText(queueNoteText);
            queueNote.setTextSize(13);
            box.addView(queueNote, indent);
        }
        if (entries.length == 0) {
            TextView none = new TextView(activity);
            none.setText("No MIDI input devices found. Connect a keyboard or interface, then open this again.");
            box.addView(none);
        }
        for (int i = 0; i < entries.length; i++) {
            final String name = MidiInModel.name(entries[i]);
            CheckBox c = new CheckBox(activity);
            c.setText(name);
            c.setChecked(MidiInModel.ticked(entries[i]));
            c.setMinHeight((int) (48 * activity.getResources().getDisplayMetrics().density));
            c.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) deviceChanged(name, on); }
            });
            c.setTag("input " + name);
            box.addView(c, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        // a Bluetooth keyboard: Android's device picker (or the Android 6-7 paired list); once connected it is listed above
        if (host.bluetoothOffered()) {
            // a thin line above it, as above the Bluetooth entries of the Output list
            View line = new View(activity);
            line.setBackgroundColor(0x60808080);   // a grey that shows on the light and the dark window
            float dp = activity.getResources().getDisplayMetrics().density;
            android.widget.LinearLayout.LayoutParams lineLp = new android.widget.LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp)));
            lineLp.setMargins(0, Math.round(6 * dp), 0, Math.round(2 * dp));
            box.addView(line, lineLp);
            android.widget.Button bt = new android.widget.Button(activity);
            bt.setText(BluetoothTexts.CONNECT_ENTRY);
            bt.setAllCaps(false);
            bt.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { listener.connectBluetooth(); }
            });
            bt.setTag("bluetooth");
            box.addView(bt, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        // P16 (moved here from the Pages sheet, same preference key): which entries the list above shows
        CheckBox androidEntries = new CheckBox(activity);
        androidEntries.setText("Show Android's own entries too");
        androidEntries.setChecked(MidiInDuplicates.showAndroidEntries);
        androidEntries.setMinHeight((int) (48 * dens));
        androidEntries.setContentDescription("Show Android's own entries too. Off: a USB device that has a direct USB entry in the MIDI In list shows only that entry.");
        androidEntries.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (!applying) { listener.showAndroidEntriesToggled(on); afterChange(); } }
        });
        androidEntries.setTag("android");
        box.addView(androidEntries, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        applying = false;
        returnPlaces(opening);
    }

    private void useChanged(boolean on) {
        host.midiInUserAction();
        if (!on) {
            host.midiInTurnOff();
            afterChange();
            return;
        }
        // Turning on opens the output and the inputs in the background (never on this thread); the switch is redrawn from the
        // real state when that has finished, whether it worked or not.
        final Runnable turnOn = new Runnable() {
            @Override public void run() {
                host.midiInTurnOn(new Runnable() { @Override public void run() { afterChange(); } });
                afterChange();   // shows "Opening the MIDI inputs..."
            }
        };
        String question = bridge.liveFeedback();
        if (question == null) { turnOn.run(); return; }
        ask(question, turnOn, new Runnable() { @Override public void run() { afterChange(); } });
    }

    private void deviceChanged(String name, boolean on) {
        final boolean wasOn = bridge.liveOn();
        if (wasOn) host.midiInTurnOff();   // a change while on takes effect by turning off and on again (opened in the background)
        final String[] now = bridge.liveItems();
        final int at = MidiInDuplicates.placeOf(now, name);   // the list may have changed since it was drawn
        if (at >= 0 && MidiInModel.ticked(now[at]) != on) bridge.liveToggle(at);
        listener.onDeviceChosen(name, on);
        if (!wasOn) { afterChange(); return; }
        String question = bridge.liveFeedback();
        final Runnable turnOn = new Runnable() {
            @Override public void run() {
                host.midiInTurnOn(new Runnable() { @Override public void run() { afterChange(); } });
                afterChange();
            }
        };
        if (question == null) { turnOn.run(); return; }
        ask(question, turnOn, new Runnable() { @Override public void run() { afterChange(); } });
    }

    /** Yes / No; "No" is the default (it has the focus and is the answer of Back). */
    private void ask(String question, final Runnable yes, final Runnable no) {
        final AlertDialog d = new AlertDialog.Builder(activity).setTitle("MIDI In").setMessage(question)
                .setPositiveButton("Yes", new DialogInterface.OnClickListener() { @Override public void onClick(DialogInterface x, int w) { yes.run(); } })
                .setNegativeButton("No", new DialogInterface.OnClickListener() { @Override public void onClick(DialogInterface x, int w) { no.run(); } })
                .setOnCancelListener(new DialogInterface.OnCancelListener() { @Override public void onCancel(DialogInterface x) { no.run(); } })
                .create();
        d.show();
        d.getButton(AlertDialog.BUTTON_NEGATIVE).requestFocus();
    }

    private void afterChange() {
        if (dialog != null && dialog.isShowing()) rebuild();
        listener.onChanged();
    }

    private String builtFrom;   // the input list the window shows (redrawn when a Bluetooth keyboard was connected meanwhile)

    /** Redraws the window when the input list changed while it is open (cheap otherwise: one list read). */
    void refreshIfChanged() {
        if (dialog == null || !dialog.isShowing() || applying) return;
        if (!java.util.Arrays.toString(bridge.liveItems()).equals(builtFrom)) rebuild();
    }
}
