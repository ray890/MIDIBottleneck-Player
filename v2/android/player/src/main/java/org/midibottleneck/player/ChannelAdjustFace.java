package org.midibottleneck.player;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.text.InputType;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.style.StyleSpan;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.midibottleneck.core.PlayerBridge;

/**
 * "Adjust channels", the counterpart of the small window beside the Channels page on the PC, as a face of the page's
 * sheet: the table and the playback bar stay in sight and in use. The parts and their order are the window's: the channels with
 * All, Transpose, Value, then Scale, Shift, Minimum and Maximum. Where the window has five boxes, a phone has five buttons that show
 * the numbers, and one large slider for the pressed one: every change is made with the thumb at the lower edge. A number in bold is
 * changed; an empty one differs on the chosen channels. Numbers, limits, words and lists are the shared core's.
 */
final class ChannelAdjustFace extends LinearLayout {
    interface Listener {
        /** A number was changed: the page shows the table again. */
        void onAdjusted();
        void onDone();
    }

    private static final long SEND_GAP_MS = 40;

    private final Palette pal;
    private final PlayerBridge bridge;
    private final ChannelAdjustModel model;
    private final Listener listener;
    private final boolean strip, small;
    private final int touch;
    private final float density;
    private final String[] names = PlayerBridge.channelsAdjustNames();
    private final int[] n = new int[1 + PlayerBridge.ADJ_NUMBERS * PlayerBridge.ADJ_FIELDS];
    private String[] texts = new String[0];

    private final Button[] channels = new Button[16], numbers = new Button[PlayerBridge.ADJ_NUMBERS];
    private final Button all, done, valueButton, type, less, more;
    private final ValueSlider slider;
    private final TextView error;
    private int shownChannels = -1, shownReady = -1;
    private final String[] shownNumbers = new String[PlayerBridge.ADJ_NUMBERS];
    private String shownValue = "";
    private long lastSend = -1000;
    private int lastSent;
    private AlertDialog dialog;

    private int dp(float v) { return Math.round(v * density); }

    ChannelAdjustFace(Context c, Palette p, PlayerBridge b, ChannelAdjustModel m, boolean strip, boolean small, Listener l) {
        super(c);
        pal = p;
        bridge = b;
        model = m;
        listener = l;
        this.strip = strip;
        this.small = small;
        touch = small ? 34 : 42;
        density = c.getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        final int gap = dp(small ? 3 : 4);

        all = button("All", new OnClickListener() { @Override public void onClick(View v) { closeDialog(); model.toggleAll(); refresh(); } });
        all.setContentDescription("All channels");
        done = button("Done", new OnClickListener() { @Override public void onClick(View v) { closeDialog(); listener.onDone(); } });
        Ui.compactButton(done, pal, true);
        tight(done);
        for (int i = 0; i < 16; i++) {
            final int channel = i;
            channels[i] = button(Integer.toString(i + 1), new OnClickListener() { @Override public void onClick(View v) { closeDialog(); model.toggle(channel); refresh(); } });
            channels[i].setPadding(0, 0, 0, 0);
            channels[i].setSingleLine(true);
            channels[i].setContentDescription("Channel " + (i + 1));
            Ui.capToBox(channels[i], touch);
        }
        final TextView title = new FitLine(c);
        title.setText(ChannelAdjustModel.TITLE);
        title.setTextSize(small ? Ui.LABEL : Ui.HEADING);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(pal.accentText);
        if (strip) {   // sideways: all in three low lines
            final LinearLayout one = line();
            for (int i = 0; i < 16; i++) put(one, channels[i], 0, 1, i == 0 ? 0 : dp(3));
            put(one, all, ViewGroup.LayoutParams.WRAP_CONTENT, 0, gap);
            put(one, done, ViewGroup.LayoutParams.WRAP_CONTENT, 0, gap);
            row(one, 0);
        } else {
            final LinearLayout head = line();
            head.setMinimumHeight(dp(small ? 30 : touch));   // the buttons take the line's height, and the title alone is only 19 dp high
            put(head, title, 0, 1, 0);
            put(head, all, ViewGroup.LayoutParams.WRAP_CONTENT, 0, gap);
            put(head, done, ViewGroup.LayoutParams.WRAP_CONTENT, 0, gap);
            row(head, 0);
            for (int r = 0; r < 2; r++) {
                final LinearLayout eight = line();
                for (int i = 0; i < 8; i++) put(eight, channels[r * 8 + i], 0, 1, i == 0 ? 0 : gap);
                row(eight, r == 0 ? 2 : 3);
            }
        }
        for (int i = 0; i < numbers.length; i++) {
            final int number = i;
            numbers[i] = button("", new OnClickListener() {
                @Override public void onClick(View v) {
                    if (model.number == number) { ask(); return; }   // pressed again: type it, or pick a common one
                    closeDialog();
                    model.number = number;
                    error("");
                    refresh();
                }
            });
        }
        valueButton = button("", new OnClickListener() { @Override public void onClick(View v) { pickValue(); } });
        type = button("Type a value", new OnClickListener() { @Override public void onClick(View v) { ask(); } });
        final LinearLayout five = line();
        put(five, numbers[ChannelAdjustModel.TRANSPOSE], 0, strip ? 1.15f : 1, 0);
        put(five, valueButton, 0, strip ? 1.15f : 1, gap);
        if (!strip) { put(five, type, 0, 1, gap); row(five, small ? 4 : 8); }
        final LinearLayout four = strip ? five : line();
        for (int i = ChannelAdjustModel.SCALE; i <= ChannelAdjustModel.MAXIMUM; i++) put(four, numbers[i], 0, 1, i == ChannelAdjustModel.SCALE && !strip ? 0 : gap);
        row(four, small ? 3 : 4);

        less = button("−", new OnClickListener() { @Override public void onClick(View v) { step(-1); } });
        more = button("+", new OnClickListener() { @Override public void onClick(View v) { step(1); } });
        for (Button x : new Button[] { less, more }) {
            x.setTextSize(24);
            x.setPadding(0, 0, 0, 0);
            Ui.capToBox(x, small ? 34 : 48);
        }
        slider = new ValueSlider(c, pal);
        if (small) slider.setSmall(0.8f);
        slider.setListener(new ValueSlider.Listener() {
            @Override public void onValue(int value, boolean finished) { slide(value, finished); }
            @Override public void onStep(int direction) { step(direction); }
        });
        final LinearLayout move = line();
        put(move, less, dp(strip ? 40 : 48), 0, 0);
        move.addView(slider, new LayoutParams(0, dp(small ? 36 : strip ? 42 : 48), 1));
        put(move, more, dp(strip ? 40 : 48), 0, 0);
        if (strip) put(move, type, ViewGroup.LayoutParams.WRAP_CONTENT, 0, gap);
        row(move, small ? 2 : 4);

        error = Ui.text(c, pal, "", Ui.LABEL, false, pal.warn);
        error.setVisibility(GONE);
        row(error, 2);
    }

    private Button button(String text, OnClickListener click) {
        final Button b = new WordsButton(getContext());
        b.setText(text);
        Ui.compactButton(b, pal, false);
        tight(b);
        b.setOnClickListener(click);
        return b;
    }

    private void tight(Button b) {
        b.setMinHeight(dp(touch));
        b.setMinimumHeight(dp(touch));
        b.setMinWidth(dp(touch));
        b.setMinimumWidth(dp(touch));
        b.setPadding(dp(6), 0, dp(6), 0);
        b.setTextSize(small || strip ? Ui.CAPTION : Ui.LABEL);
    }

    private LinearLayout line() {
        final LinearLayout l = new LinearLayout(getContext());
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    private void put(LinearLayout l, View v, int width, float weight, int left) {
        final LayoutParams p = new LayoutParams(width, v instanceof Button ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT, weight);
        p.leftMargin = left;
        if (weight > 0) v.setMinimumWidth(0);
        if (weight > 0 && v instanceof TextView) ((TextView) v).setMinWidth(0);
        l.addView(v, p);
    }

    private void row(View v, int topDp) {
        final LayoutParams p = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = dp(topDp);
        addView(v, p);
    }

    // ------------------------------------------------------------------------------------------------ showing

    private int of(int number, int field) { return n[1 + number * PlayerBridge.ADJ_FIELDS + field]; }

    private boolean ready() { return n[0] != 0; }

    /** Shows what the chosen channels have now; touches only what changed (called at the display rate while a song plays). */
    void refresh() {
        if (names.length < PlayerBridge.ADJ_VALUES + PlayerBridge.ADJ_NUMBERS) return;   // no core: the page is not open either
        texts = bridge.channelsAdjust(model.channels, model.value, n);
        if (shownChannels != model.channels) {
            for (int i = 0; i < 16; i++) if (shownChannels < 0 || (shownChannels >> i & 1) != (model.channels >> i & 1)) mark(channels[i], model.chosen(i));
            mark(all, model.all());
            shownChannels = model.channels;
        }
        final String value = names[model.value];
        if (!value.equals(shownValue)) {
            shownValue = value;
            valueButton.setText(two("Value", value + " ▾", false));
            valueButton.setContentDescription("Value, " + value);
        }
        for (int i = 0; i < numbers.length; i++) {
            final boolean changed = ready() && (of(i, PlayerBridge.ADJ_MIXED) != 0 || of(i, PlayerBridge.ADJ_VALUE) != of(i, PlayerBridge.ADJ_UNCHANGED));
            final String key = texts[i] + "|" + changed + "|" + (model.number == i) + "|" + ready() + "|" + value;
            if (key.equals(shownNumbers[i])) continue;
            shownNumbers[i] = key;
            mark(numbers[i], model.number == i);
            numbers[i].setText(two(names[PlayerBridge.ADJ_VALUES + i], texts[i].isEmpty() ? " " : texts[i], changed));
            numbers[i].setContentDescription(ChannelAdjustModel.spoken(names, model.value, i, texts[i], ready()));
        }
        if (shownReady != n[0]) {
            shownReady = n[0];
            for (View v : new View[] { less, more, slider, type }) { v.setEnabled(ready()); }
            slider.setAlpha(ready() ? 1 : 0.4f);
        }
        final int min = of(model.number, PlayerBridge.ADJ_MIN), max = of(model.number, PlayerBridge.ADJ_MAX);
        slider.setRange(min, max);
        slider.setEnds(Integer.toString(min), Integer.toString(max));
        slider.setValue(of(model.number, PlayerBridge.ADJ_VALUE), false);
        slider.setContentDescription(ChannelAdjustModel.fullName(names, model.value, model.number));
    }

    private void mark(Button b, boolean on) {
        Ui.compactButton(b, pal, on);
        tight(b);
        if (b != all) {
            b.setMinWidth(0);
            b.setMinimumWidth(0);
            if (b.getText().length() <= 2) b.setPadding(0, 0, 0, 0);
        }
        b.setSelected(on);
    }

    private static CharSequence two(String name, String text, boolean bold) {
        final SpannableString s = new SpannableString(name + "\n" + text);
        if (bold) s.setSpan(new StyleSpan(Typeface.BOLD), name.length() + 1, s.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return s;
    }

    private void error(String text) {
        error.setText(text);
        error.setVisibility(text.isEmpty() ? GONE : VISIBLE);
        if (!text.isEmpty()) announceForAccessibility(text);
    }

    // ------------------------------------------------------------------------------------------------ changing

    boolean dragging() { return model.dragging(); }

    private void send(int value) {
        lastSent = value;
        lastSend = SystemClock.uptimeMillis();
        error(bridge.channelsAdjustSet(model.channels, model.value, model.number, value));
        refresh();
        listener.onAdjusted();
    }

    private void slide(int value, boolean finished) {
        final boolean first = model.touch(ready(), finished);
        if (!ready()) return;
        if (first || ChannelSheetModel.shouldSend(SystemClock.uptimeMillis(), lastSend, value, lastSent, finished, SEND_GAP_MS)) send(value);
        else if (finished) refresh();
    }

    private void step(int direction) {
        if (!ready()) return;
        final int i = model.number;
        send(ChannelAdjustModel.step(of(i, PlayerBridge.ADJ_VALUE), direction, of(i, PlayerBridge.ADJ_MIN), of(i, PlayerBridge.ADJ_MAX)));
    }

    private void pickValue() {
        closeDialog();
        final String[] items = java.util.Arrays.copyOf(names, PlayerBridge.ADJ_VALUES);
        dialog = new AlertDialog.Builder(getContext()).setTitle("Value").setSingleChoiceItems(items, model.value, new DialogInterface.OnClickListener() {
            @Override public void onClick(DialogInterface d, int which) {
                d.dismiss();
                model.value = which;
                if (model.number == ChannelAdjustModel.TRANSPOSE) model.number = ChannelAdjustModel.SCALE;   // Transpose does not belong to the value
                error("");
                refresh();
            }
        }).setNegativeButton("Cancel", null).show();
    }

    /** The number as text, with the PC's list of common values under it; the entry "(default)" undoes the number. */
    private void ask() {
        closeDialog();
        refresh();
        if (!ready()) return;
        final int number = model.number;
        final String[] list = bridge.channelsAdjustCommon(model.channels, model.value, number);
        final LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(VERTICAL);
        box.setPadding(dp(20), dp(8), dp(20), 0);
        final EditText field = new EditText(getContext());
        field.setSingleLine(true);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);   // a number keyboard has no minus and no % on some phones
        field.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        field.setText(texts[number]);
        field.setSelectAllOnFocus(true);
        field.setContentDescription(ChannelAdjustModel.fullName(names, model.value, number));
        box.addView(field, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final TextView problem = new TextView(getContext());
        problem.setTextColor(pal.warn);
        problem.setVisibility(GONE);
        box.addView(problem);
        final android.util.TypedValue press = new android.util.TypedValue();
        getContext().getTheme().resolveAttribute(android.R.attr.selectableItemBackground, press, true);
        for (int i = 0; i + 1 < list.length; i += 2) {
            final int v = Integer.parseInt(list[i]);
            final TextView row = new TextView(getContext());
            row.setText(list[i + 1]);
            row.setTextSize(Ui.BODY);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setMinHeight(dp(44));
            row.setClickable(true);
            row.setFocusable(true);
            row.setBackgroundResource(press.resourceId);
            if (texts[number].length() > 0 && v == of(number, PlayerBridge.ADJ_VALUE)) row.setTypeface(Typeface.DEFAULT_BOLD);
            row.setOnClickListener(new OnClickListener() { @Override public void onClick(View x) { closeDialog(); send(v); } });
            box.addView(row, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        final android.widget.ScrollView scroll = new android.widget.ScrollView(getContext());
        scroll.addView(box);
        dialog = new AlertDialog.Builder(getContext()).setTitle(ChannelAdjustModel.fullName(names, model.value, number)).setView(scroll)
                .setNegativeButton("Cancel", null).setPositiveButton("Apply", null).create();
        dialog.show();
        org.midibottleneck.words.HalfTyped.dialog((android.app.Activity) getContext(), KIND, dialog, field);
        final Runnable apply = new Runnable() {
            @Override public void run() {
                final String wrong = bridge.channelsAdjustType(model.channels, model.value, number, field.getText().toString());
                if (!wrong.isEmpty()) {
                    problem.setText(wrong);
                    problem.setVisibility(VISIBLE);
                    problem.announceForAccessibility(wrong);
                    return;
                }
                closeDialog();
                error("");
                refresh();
                listener.onAdjusted();
            }
        };
        dialog.getButton(DialogInterface.BUTTON_POSITIVE).setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { apply.run(); } });
        field.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int action, android.view.KeyEvent e) { apply.run(); return true; }
        });
    }

    private static final String KIND = "adjust.number";

    /** After a turn of the phone: opens the number again that was being typed; its text comes back by itself. */
    void openAgain(String kind) { if (KIND.equals(kind)) ask(); }

    void closeDialog() {
        if (dialog != null) dialog.dismiss();
        dialog = null;
    }
}
