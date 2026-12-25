package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;

/**
 * The sheet of the Channels page: the panel that opens when a cell is tapped. It sits under the table: a sheet
 * in portrait, a low strip in landscape (beside the table it took half the width). It has four faces: the value editor (big value, a slider with - and + buttons, Type a value, Auto, Done, arrows to
 * the neighbouring channels), the channel face (the on/off switch, the reset of that channel's forced values, the arrows), the
 * information face (what a heading or a read-only value means) and the legend (how to read the table, opened with "?" in
 * landscape). The sheet knows nothing of the player: the page tells it what to show and gets the touches back through
 * {@link Listener}; every value still goes through the shared editor of the core.
 */
final class ChannelSheet extends LinearLayout {
    interface Listener {
        void onSlider(int value, boolean finished);
        void onSliderStep(int direction);
        void onStep(int direction);
        void onToggle(boolean on);
        void onType();
        void onApply(String text);
        void onCancelType();
        void onAuto();
        void onDone();
        void onChannel(int direction);
        void onOpenChannel();
        void onEnabled(boolean enabled);
        void onResetChannel();
        void onFineChanged(boolean fine);
    }

    /** What the value face shows (filled by the page from the core's editor state). */
    static final class ValueFace {
        String title = "", valueText = "", help = "", error = "", cellTip = "", autoLabel = "Auto", typingText = "";
        int min, max, value, offset;
        boolean forced, historical, toggle, typing, bold, canFine, prevChannel, nextChannel, autoEnabled;
    }

    static final int NONE = 0, VALUE = 1, CHANNEL = 2, INFO = 3, IDLE = 4, ADJUST = 5;

    private final Palette pal;
    private final float density;
    private Listener listener;
    private int mode = NONE;
    private final boolean strip, small;   // strip: the wide, low form; small: "Fit to screen"
    private final int touch;              // the height of what a finger takes (dp)
    private final int widthDp;
    private final float fontScale;

    private final LinearLayout valueFace = new LinearLayout(getContext()), channelFace = new LinearLayout(getContext()),
            infoFace = new LinearLayout(getContext()), idleFace = new LinearLayout(getContext());
    // value face
    private TextView title, valueView, stateChip, help, error, cellTip;
    private Button less, more, prev, next, typeButton, autoButton, doneButton, applyButton, cancelButton, offButton, onButton, helpButton;
    private ValueSlider slider;
    private CheckBox fine;
    private EditText typed;
    private View sliderRow, toggleRow, typeRow, actionRow, valueRow;
    private LinearLayout topRow, secondRow, center, acts;
    private boolean oneLine = true;
    private boolean helpOpen;
    // channel face
    private TextView channelTitle, channelTip;
    private Switch enabledSwitch;
    private Button channelPrev, channelNext, resetChannel, channelDone;
    private boolean quiet;   // true while the page sets the controls (no echo to the listener)
    // info face
    private TextView infoTitle, infoText;

    ChannelSheet(Context c, Palette p, boolean strip, boolean small) {
        super(c);
        pal = p;
        this.strip = strip;
        this.small = small;
        touch = small ? 36 : 48;
        widthDp = c.getResources().getConfiguration().screenWidthDp;
        fontScale = c.getResources().getConfiguration().fontScale;
        density = c.getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        final GradientDrawable bg = new GradientDrawable();
        bg.setColor(p.surface);
        bg.setStroke(Math.max(1, Math.round(density)), ChannelPalette.gridStrong(p));
        final float r = strip ? 0 : 12 * density;
        bg.setCornerRadii(new float[] { r, r, r, r, 0, 0, 0, 0 });
        setBackground(bg);
        setElevation(8 * density);
        setPadding(dp(8), dp(small ? 2 : strip ? 2 : 4), dp(8), dp(small || strip ? 2 : 4));
        buildValueFace(c);
        buildChannelFace(c);
        buildInfoFace(c);
        buildIdleFace(c);
        addView(valueFace, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        addView(channelFace, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        addView(infoFace, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        addView(idleFace, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        show(NONE);
    }

    private int dp(float v) { return Math.round(v * density); }

    void setListener(Listener l) { listener = l; }

    int mode() { return mode; }

    private View adjustFace;

    /** "Adjust channels": the page makes the face, because it works on the core itself. */
    void setAdjustFace(View v) {
        adjustFace = v;
        v.setVisibility(GONE);
        addView(v, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    /** Shows one face; NONE hides the whole sheet. */
    void show(int m) {
        mode = m;
        if (m != VALUE) lastKey = "";
        valueFace.setVisibility(m == VALUE ? VISIBLE : GONE);
        channelFace.setVisibility(m == CHANNEL ? VISIBLE : GONE);
        infoFace.setVisibility(m == INFO ? VISIBLE : GONE);
        idleFace.setVisibility(m == IDLE ? VISIBLE : GONE);
        if (adjustFace != null) adjustFace.setVisibility(m == ADJUST ? VISIBLE : GONE);
        setVisibility(m == NONE ? GONE : VISIBLE);
    }

    // ------------------------------------------------------------------------------------------------ building

    private LayoutParams lp(int w, int h, float weight, int topDp) {
        final LayoutParams p = new LayoutParams(w, h, weight);
        p.topMargin = dp(topDp);
        return p;
    }

    private TextView label(Context c, float sp, boolean bold, int color) {
        final TextView t = Ui.text(c, pal, "", sp, bold, color);
        return t;
    }

    private Button button(Context c, String text, boolean primary) {
        final Button b = new WordsButton(c);
        b.setText(text);
        Ui.compactButton(b, pal, primary);
        b.setMinHeight(dp(touch));
        b.setMinimumHeight(dp(touch));
        b.setPadding(dp(4), 0, dp(4), 0);
        if (small || strip) b.setTextSize(Ui.CAPTION);
        return b;
    }

    /** A line of controls. */
    private LinearLayout line(Context c) {
        final LinearLayout l = new LinearLayout(c);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    /** A width that follows the system's text size, up to the largest at which the buttons still stand beside each other. */
    private int textDp(float w) { return dp(w * Math.max(1, Math.min(1.3f, fontScale))); }

    private static LayoutParams left(LayoutParams p, int px) { p.leftMargin = px; return p; }

    private Button arrow(Context c, String glyph, String description) {
        final Button b = button(c, glyph, false);
        b.setTextSize(20);
        Ui.capToBox(b, small ? 30 : 40);
        b.setPadding(0, 0, 0, 0);
        b.setContentDescription(description);
        return b;
    }

    /**
     * names and value share one line with the arrows and the "?", the ends of the range stand in the slider's own height, and nothing is
     * taller than a finger needs: three lines of 48 dp upright (about 60 dp less than before), one in the strip where the width allows it.
     */
    private void buildValueFace(Context c) {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        final int gap = dp(small ? 4 : strip ? 4 : 6), rowGap = small ? 2 : 4;
        valueFace.setOrientation(VERTICAL);
        topRow = line(c);
        secondRow = line(c);
        prev = arrow(c, "‹", "Previous channel");
        next = arrow(c, "›", "Next channel");
        prev.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onChannel(-1); } });
        next.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onChannel(1); } });
        // the cell's name (a tap: the channel's settings) over its value and where the value comes from
        final LinearLayout names = new LinearLayout(c);
        names.setOrientation(VERTICAL);
        names.setGravity(Gravity.CENTER);
        title = new FitLine(c);
        title.setTextSize(small ? Ui.DETAIL : strip ? Ui.LABEL : Ui.HEADING);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(pal.accentText);
        title.setGravity(Gravity.CENTER);
        title.setClickable(true);
        Ui.keys(title, pal);
        title.setPadding(0, 0, 0, 0);
        title.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) { if (listener != null) listener.onOpenChannel(); }
        });
        title.setContentDescription("Channel settings");
        names.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { title.performClick(); } });   // the finger's target is the whole height; keys and a screen reader go to the name itself
        names.setFocusable(false);
        names.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        final LinearLayout row = line(c);
        row.setGravity(Gravity.CENTER);
        valueView = label(c, small ? Ui.LABEL : strip ? Ui.BODY : 18, false, pal.text);
        valueView.setSingleLine(true);
        valueView.setEllipsize(TextUtils.TruncateAt.END);
        valueView.setIncludeFontPadding(false);
        stateChip = label(c, small ? 11 : Ui.CAPTION, true, pal.text);
        stateChip.setGravity(Gravity.CENTER);
        stateChip.setSingleLine(true);
        stateChip.setIncludeFontPadding(false);
        stateChip.setPadding(dp(6), dp(small ? 1 : 2), dp(6), dp(small ? 1 : 2));
        row.addView(valueView, new LayoutParams(WRAP, WRAP));
        row.addView(stateChip, left(new LayoutParams(WRAP, WRAP), dp(6)));
        valueRow = row;
        names.addView(title, new LayoutParams(MATCH, WRAP));
        names.addView(row, new LayoutParams(MATCH, WRAP));
        names.setMinimumHeight(dp(touch));
        helpButton = button(c, "?", false);
        helpButton.setContentDescription("About this value");
        helpButton.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) { helpOpen = !helpOpen; applyHelp(); }
        });
        final android.widget.FrameLayout help36 = Ui.helpSlot(helpButton);
        if (small) helpButton.getLayoutParams().height = helpButton.getLayoutParams().width = dp(30);

        // typing (replaces the slider)
        typed = new EditText(c);
        Ui.edit(typed, pal);
        typed.setSingleLine(true);
        typed.setTextSize(small ? Ui.BODY : 20);
        typed.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        typed.setImeOptions(EditorInfo.IME_ACTION_DONE);
        typed.setContentDescription("Value");
        org.midibottleneck.words.NumberField.speak(typed);   // a screen reader hears the text too
        typed.setVisibility(GONE);
        typed.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int actionId, android.view.KeyEvent event) {
                if (listener != null) listener.onApply(typed.getText().toString());
                return true;
            }
        });
        typed.setMinHeight(dp(touch));
        typed.setMinimumHeight(dp(touch));
        final LinearLayout tr = line(c);
        cancelButton = button(c, "Cancel", false);
        applyButton = button(c, "Apply", true);
        tr.addView(cancelButton, strip ? new LayoutParams(textDp(64), MATCH) : new LayoutParams(0, MATCH, 1));
        tr.addView(applyButton, left(strip ? new LayoutParams(textDp(64), MATCH) : new LayoutParams(0, MATCH, 1), gap));
        cancelButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onCancelType(); } });
        applyButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onApply(typed.getText().toString()); } });
        typeRow = tr;

        // - slider +
        final LinearLayout sr = line(c);
        less = button(c, "−", false);
        more = button(c, "+", false);
        for (Button b : new Button[] { less, more }) {
            b.setTextSize(24);
            b.setPadding(0, 0, 0, 0);
            Ui.capToBox(b, small ? 34 : 48);
        }
        slider = new ValueSlider(c, pal);
        if (small) slider.setSmall(0.8f);
        final int stepDp = strip ? 40 : 48;
        sr.addView(less, new LayoutParams(dp(stepDp), dp(touch)));
        sr.addView(slider, new LayoutParams(0, dp(touch), 1));
        sr.addView(more, new LayoutParams(dp(stepDp), dp(touch)));
        less.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onStep(-1); } });
        more.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onStep(1); } });
        slider.setListener(new ValueSlider.Listener() {
            @Override public void onValue(int value, boolean finished) { if (listener != null) listener.onSlider(value, finished); }
            @Override public void onStep(int direction) { if (listener != null) listener.onSliderStep(direction); }
        });
        sliderRow = sr;
        fine = new CheckBox(c);
        Ui.checkBox(fine, pal);
        fine.setText("Fine (1 at a time)");
        fine.setTextSize(small ? Ui.CAPTION : Ui.LABEL);
        fine.setMinHeight(dp(touch));
        fine.setMinimumHeight(dp(touch));
        fine.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton b, boolean checked) { if (!quiet && listener != null) listener.onFineChanged(checked); }
        });

        // Off / On for a two-valued setting (Sustain)
        final LinearLayout tg = line(c);
        offButton = button(c, "Off", false);
        onButton = button(c, "On", false);
        tg.addView(offButton, new LayoutParams(0, MATCH, 1));
        tg.addView(onButton, left(new LayoutParams(0, MATCH, 1), gap));
        offButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onToggle(false); } });
        onButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onToggle(true); } });
        toggleRow = tg;

        // Type a value / Auto / Done
        final LinearLayout ar = line(c);
        typeButton = button(c, "Type a value", false);
        autoButton = button(c, "Auto", false);
        doneButton = button(c, "Done", true);
        ar.addView(typeButton, strip ? new LayoutParams(textDp(54), MATCH) : new LayoutParams(0, MATCH, 1.15f));
        ar.addView(autoButton, left(strip ? new LayoutParams(textDp(76), MATCH) : new LayoutParams(0, MATCH, 1.2f), gap));
        ar.addView(doneButton, left(strip ? new LayoutParams(textDp(52), MATCH) : new LayoutParams(0, MATCH, 0.8f), gap));
        for (Button b : new Button[] { typeButton, autoButton, doneButton }) b.setSingleLine(false);
        typeButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onType(); } });
        autoButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onAuto(); } });
        doneButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onDone(); } });
        actionRow = ar;

        center = line(c);
        for (View v : new View[] { typed, sliderRow, toggleRow }) center.addView(v, new LayoutParams(0, v == toggleRow ? MATCH : WRAP, 1));
        offButton.setMinimumHeight(dp(touch));
        acts = line(c);
        acts.addView(typeRow, new LayoutParams(strip ? WRAP : MATCH, WRAP));
        acts.addView(actionRow, new LayoutParams(strip ? WRAP : MATCH, WRAP));
        final int arrowDp = strip || small ? 36 : 48;
        oneLine = strip && ChannelGridLayout.stripOneLine(widthDp, fontScale, false);
        topRow.addView(prev, new LayoutParams(dp(arrowDp), dp(touch)));
        topRow.addView(names, oneLine ? new LayoutParams(textDp(126), WRAP) : new LayoutParams(0, WRAP, 1));
        topRow.addView(next, new LayoutParams(dp(arrowDp), dp(touch)));
        if (oneLine) topRow.addView(center, left(new LayoutParams(0, WRAP, 1), gap));
        if (strip) topRow.addView(acts, left(new LayoutParams(WRAP, WRAP), gap));
        topRow.addView(help36);
        if (!oneLine) secondRow.addView(center, new LayoutParams(0, WRAP, 1));
        if (strip) secondRow.addView(fine, left(new LayoutParams(WRAP, WRAP), dp(8)));
        valueFace.addView(topRow, lp(MATCH, WRAP, 0, 0));
        valueFace.addView(secondRow, lp(MATCH, WRAP, 0, rowGap));
        if (!strip) {
            valueFace.addView(fine, lp(MATCH, WRAP, 0, 0));
            valueFace.addView(acts, lp(MATCH, WRAP, 0, rowGap));
        }

        error = label(c, Ui.LABEL, false, pal.warn);
        valueFace.addView(error, lp(MATCH, WRAP, 0, rowGap));
        help = label(c, Ui.DETAIL, false, pal.textSecondary);
        valueFace.addView(help, lp(MATCH, WRAP, 0, rowGap));
        cellTip = label(c, Ui.DETAIL, false, pal.textSecondary);
        valueFace.addView(cellTip, lp(MATCH, WRAP, 0, rowGap));
    }

    /** In a one-line strip a setting with "Fine" (a long range) gives the slider a line of its own. */
    private void arrange(boolean wantOne) {
        if (!strip || wantOne == oneLine) return;
        oneLine = wantOne;
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        ((ViewGroup) center.getParent()).removeView(center);
        if (wantOne) topRow.addView(center, 3, left(new LayoutParams(0, WRAP, 1), dp(4)));
        else secondRow.addView(center, 0, new LayoutParams(0, WRAP, 1));
        topRow.getChildAt(1).setLayoutParams(wantOne ? new LayoutParams(textDp(126), WRAP) : new LayoutParams(0, WRAP, 1));
    }

    private void buildChannelFace(Context c) {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        final int gap = dp(6), arrowDp = strip || small ? 36 : 48;
        channelFace.setOrientation(VERTICAL);
        final LinearLayout top = line(c);
        channelPrev = arrow(c, "‹", "Previous channel");
        channelNext = arrow(c, "›", "Next channel");
        channelTitle = label(c, small || strip ? Ui.LABEL : Ui.HEADING, true, pal.accentText);
        channelTitle.setGravity(Gravity.CENTER);
        top.addView(channelPrev, new LayoutParams(dp(arrowDp), dp(touch)));
        top.addView(channelTitle, strip ? new LayoutParams(textDp(86), WRAP) : new LayoutParams(0, WRAP, 1));
        top.addView(channelNext, new LayoutParams(dp(arrowDp), dp(touch)));
        channelPrev.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onChannel(-1); } });
        channelNext.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onChannel(1); } });
        channelFace.addView(top, lp(MATCH, WRAP, 0, 0));
        enabledSwitch = new Switch(c);
        Look.switchStyle(enabledSwitch, pal);
        enabledSwitch.setTextSize(small || strip ? Ui.LABEL : Ui.BODY);
        enabledSwitch.setMinHeight(dp(touch));
        enabledSwitch.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton b, boolean checked) { if (!quiet && listener != null) listener.onEnabled(checked); }
        });
        channelTip = label(c, Ui.DETAIL, false, pal.textSecondary);
        resetChannel = button(c, "", false);
        resetChannel.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onResetChannel(); } });
        channelDone = button(c, "Done", true);
        channelDone.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onDone(); } });
        final LinearLayout end = line(c);
        end.addView(resetChannel, strip ? new LayoutParams(textDp(150), MATCH) : new LayoutParams(0, MATCH, 2));
        end.addView(channelDone, left(strip ? new LayoutParams(textDp(60), MATCH) : new LayoutParams(0, MATCH, 1), gap));
        if (strip) {
            top.addView(enabledSwitch, left(new LayoutParams(0, WRAP, 1), dp(8)));
            top.addView(end, left(new LayoutParams(WRAP, WRAP), dp(8)));
            channelFace.addView(channelTip, lp(MATCH, WRAP, 0, 2));
        } else {
            channelFace.addView(enabledSwitch, lp(MATCH, WRAP, 0, 0));
            channelFace.addView(channelTip, lp(MATCH, WRAP, 0, 2));
            channelFace.addView(end, lp(MATCH, WRAP, 0, 4));
        }
    }

    /** A heading with "Done" beside it. */
    private LinearLayout headed(Context c, TextView heading) {
        final LinearLayout top = line(c);
        final Button close = button(c, "Done", true);
        close.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { if (listener != null) listener.onDone(); } });
        top.addView(heading, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        top.addView(close, new LayoutParams(textDp(84), ViewGroup.LayoutParams.WRAP_CONTENT));
        return top;
    }

    private void buildInfoFace(Context c) {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        infoFace.setOrientation(VERTICAL);
        infoTitle = label(c, Ui.HEADING, true, pal.accentText);
        infoText = label(c, Ui.LABEL, false, pal.text);
        infoFace.addView(headed(c, infoTitle), lp(MATCH, WRAP, 0, 0));
        infoFace.addView(infoText, lp(MATCH, WRAP, 0, 4));
    }

    private TextView idleText;

    private void buildIdleFace(Context c) {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        idleFace.setOrientation(VERTICAL);
        idleFace.addView(headed(c, Look.caption(c, pal, "How to read the table")), lp(MATCH, WRAP, 0, 0));
        final View[] samples = samples(c);
        for (int i = 0; i < samples.length; i += 2) {   // two beside each other: the strip is wide and low
            final LinearLayout pair = line(c);
            pair.addView(samples[i], new LayoutParams(0, WRAP, 1));
            pair.addView(samples[i + 1], left(new LayoutParams(0, WRAP, 1), dp(12)));
            idleFace.addView(pair, lp(MATCH, WRAP, 0, 4));
        }
        idleText = label(c, Ui.DETAIL, false, pal.textSecondary);
        idleFace.addView(idleText, lp(MATCH, WRAP, 0, 8));
    }

    private View[] samples(Context c) {
        return new View[] {
            legendLine(c, "64", ChannelColors.NORMAL, "Sent by the player", false),
            legendLine(c, "64", ChannelColors.FORCED, "Forced by you", false),
            legendLine(c, "64", ChannelColors.HISTORICAL, "From earlier in the song (may not be what you hear)", false),
            legendLine(c, "3 off", ChannelColors.NORMAL, "Channel is off (its messages are filtered)", true) };
    }

    /** The same help for a box over the page: in the fitted mode a sheet with it would leave the table no room. */
    View helpView(Context c, String text) {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        final LinearLayout all = new LinearLayout(c);
        all.setOrientation(VERTICAL);
        all.setPadding(dp(24), dp(8), dp(24), 0);
        for (View s : samples(c)) all.addView(s, lp(MATCH, WRAP, 0, 4));
        final TextView t = label(c, Ui.DETAIL, false, pal.text);
        t.setText(text);
        all.addView(t, lp(MATCH, WRAP, 0, 8));
        final android.widget.ScrollView scroll = new android.widget.ScrollView(c);
        scroll.addView(all);
        return scroll;
    }

    /** The legend sample: a small cell as the table draws it, then its meaning. */
    private View legendLine(Context c, String sample, int kind, String meaning, boolean off) {
        final LinearLayout row = new LinearLayout(c);
        row.setGravity(Gravity.CENTER_VERTICAL);
        final TextView s = label(c, Ui.LABEL, kind == ChannelColors.FORCED, 0);
        final int style = kind | (kind == ChannelColors.FORCED ? ChannelColors.BOLD << 2 : kind == ChannelColors.HISTORICAL ? ChannelColors.ITALIC << 2 : 0);
        s.setTextColor(ChannelPalette.text(pal, style, !off));
        s.setTypeface(Typeface.create(Typeface.DEFAULT, kind == ChannelColors.FORCED ? Typeface.BOLD : kind == ChannelColors.HISTORICAL ? Typeface.ITALIC : Typeface.NORMAL));
        s.setText(sample);
        s.setGravity(Gravity.CENTER);
        final GradientDrawable g = new GradientDrawable();
        final int wash = ChannelPalette.cellWash(pal, style);
        g.setColor(off ? ChannelPalette.rowFill(pal, 0, false) : wash != 0 ? wash : pal.surface);
        g.setStroke(Math.max(1, Math.round(density)), ChannelPalette.gridLine(pal));
        s.setBackground(g);
        s.setMinHeight(dp(36));
        row.addView(s, new LayoutParams(dp(64), ViewGroup.LayoutParams.WRAP_CONTENT));
        final TextView m = label(c, Ui.LABEL, false, pal.text);
        m.setText(meaning);
        m.setPadding(dp(12), 0, 0, 0);
        row.addView(m, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        return row;
    }

    // ------------------------------------------------------------------------------------------------ showing

    void showLegend() { show(IDLE); }

    void setIdleText(String text) { idleText.setText(text); }

    void showInfo(String caption, String text) {
        infoTitle.setText(caption);
        infoText.setText(text);
        show(INFO);
    }

    void showChannel(int row, boolean enabled, String tip, int changes, boolean hasPrev, boolean hasNext) {
        quiet = true;
        channelTitle.setText("Channel " + (row + 1));
        enabledSwitch.setText(enabled ? "Channel is on" : "Channel is off (messages filtered)");
        // Only a change: each call starts Android's slide of the knob again, and while a song plays this runs all the time, so after a tap
        // the knob stayed on its old side until Stop (seen on an LG G6 with Android 9).
        if (enabledSwitch.isChecked() != enabled) enabledSwitch.setChecked(enabled);
        channelTip.setText(tip);
        channelTip.setVisibility(tip.isEmpty() ? GONE : VISIBLE);
        resetChannel.setText(ChannelSheetModel.resetLabel(changes));
        resetChannel.setEnabled(changes > 0);
        channelPrev.setEnabled(hasPrev);
        channelNext.setEnabled(hasNext);
        quiet = false;
        show(CHANNEL);
    }

    private String lastKey = "";

    void showValue(ValueFace f) {
        // The page refreshes this every 50 ms while a song plays; nothing is touched when nothing changed.
        final String key = f.title + "|" + f.valueText + "|" + f.value + "|" + f.min + "|" + f.max + "|" + f.offset + "|" + f.forced + f.historical
                + f.toggle + f.typing + f.bold + f.canFine + f.prevChannel + f.nextChannel + f.autoEnabled + "|" + f.autoLabel + "|" + f.error
                + "|" + f.help + "|" + f.cellTip;
        if (mode == VALUE && key.equals(lastKey)) return;
        lastKey = key;
        quiet = true;
        title.setText(f.title);
        prev.setEnabled(f.prevChannel);
        next.setEnabled(f.nextChannel);
        valueView.setText(f.typing ? "" : f.valueText);
                valueView.setTextColor(f.bold ? ChannelPalette.text(pal, ChannelColors.FORCED, true) : pal.text);
        valueView.setTypeface(f.bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        stateChip.setText(f.forced ? "Forced by you" : f.historical ? "From the song" : "Automatic");
        final GradientDrawable chip = new GradientDrawable();
        chip.setCornerRadius(10 * density);
        chip.setColor(f.forced ? ChannelPalette.cellWash(pal, ChannelColors.FORCED) : pal.tonal);
        chip.setStroke(Math.max(1, Math.round(density)), f.forced ? ChannelPalette.forcedBar(pal) : ChannelPalette.gridLine(pal));
        stateChip.setBackground(chip);
        stateChip.setTextColor(f.forced ? ChannelPalette.text(pal, ChannelColors.FORCED, true) : pal.text);
        final boolean typing = f.typing;
        typed.setVisibility(typing ? VISIBLE : GONE);
        typeRow.setVisibility(typing ? VISIBLE : GONE);
        sliderRow.setVisibility(typing || f.toggle ? GONE : VISIBLE);
        fine.setVisibility(f.canFine && !typing ? VISIBLE : GONE);
        if (!typing) arrange(ChannelGridLayout.stripOneLine(widthDp, fontScale, f.canFine));
        if (strip) secondRow.setVisibility(oneLine ? GONE : VISIBLE);
        toggleRow.setVisibility(typing || !f.toggle ? GONE : VISIBLE);
        actionRow.setVisibility(typing ? GONE : VISIBLE);
        valueRow.setVisibility(typing ? GONE : VISIBLE);
        slider.setRange(f.min, f.max);
        slider.setValue(f.value, f.forced);
        slider.setContentDescription("Value " + f.valueText + ", from " + ChannelSheetModel.shown(f.min, f.offset) + " to " + ChannelSheetModel.shown(f.max, f.offset));
        slider.setEnds(ChannelSheetModel.shown(f.min, f.offset), ChannelSheetModel.shown(f.max, f.offset));
        offButton.setSelected(f.value == 0);
        onButton.setSelected(f.value != 0);
        styleSegment(offButton, f.value == 0);
        styleSegment(onButton, f.value != 0);
        autoButton.setText(f.autoLabel);
        autoButton.setEnabled(f.autoEnabled);
        error.setText(f.error);
        error.setVisibility(f.error.isEmpty() ? GONE : VISIBLE);
        help.setText(f.help);
        cellTip.setText(f.cellTip);
        helpText = f.help;
        cellTipText = f.cellTip;
        applyHelp();
        quiet = false;
        show(VALUE);
    }

    private String helpText = "", cellTipText = "";

    private void applyHelp() {
        final boolean open = helpOpen && !helpText.isEmpty();
        help.setVisibility(open ? VISIBLE : GONE);
        cellTip.setVisibility(helpOpen && !cellTipText.isEmpty() ? VISIBLE : GONE);
        helpButton.setSelected(helpOpen);
        Ui.button(helpButton, pal, helpOpen);
        helpButton.setPadding(0, 0, 0, 0);   // the style gives 16 dp at each side of a 36 dp button: the "?" was cut on its right, at the normal font size too
        helpButton.setMinHeight(0);
        helpButton.setMinimumHeight(0);
        Ui.capToBox(helpButton, small ? 28 : Ui.HELP_ICON);
    }

    private void styleSegment(Button b, boolean selected) {
        Ui.button(b, pal, selected);
        b.setMinHeight(dp(touch));
        b.setMinimumHeight(dp(touch));
    }

    /** Puts the keyboard and the cursor into the typing field with {@code text} selected. */
    void startTyping(String text) {
        typed.setText(text);
        typed.requestFocus();
        typed.selectAll();
        showKeyboard();
    }

    /** The typing field as it was on the page before a turn of the phone. */
    void resumeTyping(String text, int from, int to) {
        typed.setText(text);
        typed.requestFocus();
        final int n = typed.length();
        typed.setSelection(Math.max(0, Math.min(from, n)), Math.max(0, Math.min(to, n)));
    }

    int typedFrom() { return typed.getSelectionStart(); }
    int typedTo() { return typed.getSelectionEnd(); }

    void showKeyboard() {
        if (typed.getVisibility() != VISIBLE) return;
        final InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.showSoftInput(typed, 0);
    }

    String typedText() { return typed.getText().toString(); }

    void setTypedText(String text) { typed.setText(text); typed.setSelection(text.length()); }

    boolean fineChecked() { return fine.isChecked(); }

    void hideKeyboard() {
        final InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.hideSoftInputFromWindow(typed.getWindowToken(), 0);
    }
}
