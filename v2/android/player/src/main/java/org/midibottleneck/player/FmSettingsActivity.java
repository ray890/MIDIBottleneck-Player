package org.midibottleneck.player;

import android.app.Activity;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

import org.midibottleneck.core.route.FmMidiRoute;
import org.midibottleneck.core.route.FmMidiRoute.Row;
import org.midibottleneck.core.route.FmMidiRoute.SoundChoice;
import org.midibottleneck.words.UiWords;

/**
 * the settings page of the built-in FM synth ("Built-in synth (FM)"): five tabs (Sound, Effects, Performance, Advanced,
 * Statistics) as on the Windows and Linux windows. Every control is made from the rows of the native table
 * ({@link FmMidiRoute#rows()}: label, range, default, list options), so labels, ranges and defaults live in one place. Every change
 * applies at once and is remembered ({@link SynthRestore#saveFm}). The Sound tab is one list: the General MIDI sets, a divider,
 * then the other sets; picking one sets the mode too.
 */
public class FmSettingsActivity extends Activity {
    private static final int[] TAB_ROWS_PERF = { FmMidiRoute.ID_VOICES };
    private static int lastTab;

    private Palette pal;
    private PlaybackBar playbar;
    private LinearLayout content;
    private int tab;
    private boolean filling, visible;
    private TextView loadText, voicesText, warnText;
    private FmStatsView stats;
    private ProgressBar meter;
    private ClipMeterView level;      // the Sound tab's level meter, and the lines that explain it
    private TextView levelNote;
    private int limiterSeen = -1;     // -1: not read yet
    private ChoiceSpinner soundSet;
    private FmSoundList sounds;       // the lines soundSet shows
    private TextView fileLine;        // what the user's file is, or why it does not play
    private int bankSeen;
    private Spinner rateSpinner;
    private View drums, gmReset;
    private View root;
    private PlayerHost playerHost;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        pal = Ui.palette(this);
        SynthRestore.applyOnce(this);
        if (b == null && !FmBankLoader.isBusy()) FmBankLoader.clearError();
        tab = lastTab;
        org.midibottleneck.words.HalfTyped.restore(this, b);   // what was half typed when the phone was turned
        setContentView(build());
        Ui.systemBars(this, pal, pal.surface);
    }

    @Override protected void onResume() {
        super.onResume();
        visible = true;
        playerHost = PlayerHost.get(this);
        playerHost.setScreen(new Runnable() { @Override public void run() { playbar.update(); } });
        playbar.update();
        FmMidiRoute.meterWatch(true);
        statChanges = 0;
        shownSinceMs = android.os.SystemClock.uptimeMillis();
        moved.reset();
        loadFollowMs = android.os.SystemClock.uptimeMillis();   // the load is shown afresh for a second on return
        playbar.drive(true, figures);
        org.midibottleneck.words.HalfTyped.resume(this);
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        org.midibottleneck.words.HalfTyped.save(this, out);
    }

    @Override protected void onPause() {
        visible = false;
        if (statChanges > 0) android.util.Log.i("MIDIBN-live", "fm-page: the statistics changed " + statChanges + " times in "
                + (android.os.SystemClock.uptimeMillis() - shownSinceMs) + " ms");   // the device test reads it
        if (!isChangingConfigurations()) FmMidiRoute.meterWatch(false);   // (turning the phone keeps the highest level and the count)
        playbar.dismiss();
        if (playerHost != null) playerHost.setScreen(null);
        if (bufferValue >= 0) bufferApply.run();   // a dragged Sound buffer still waiting is applied before leaving
        SynthRestore.saveFm(this);
        super.onPause();
    }

    /**
     * (project decision of 12-07):
     * the load meter, the load and the voices lines are refreshed once per display frame under the shared drawing rule while
     * they change (through the playback bar's LiveFrames: the process's one pacer, one cost with the bar), where a frame
     * callback that never stopped looked every half second. The page follows the display while a figure that can change on
     * any frame (the voices line, the statistics, the memory warning) changed within the last second, or while playing (the bar); at rest it
     * is looked at ten times a second (the bar's slow look). the figures that change only every half second (the
     * load) no longer count as movement: with playback stopped they kept the page following the
     * display at 60 looks a second to draw one or two frames (measured on the LG G6, 12-10); the slow look shows them.
     * The load figure is "the highest since the last reading" (FmCore::load_reading), so the readings of a half second are
     * gathered and the figure changes every 500 ms by the clock, as before (the Windows page does the same,
     * fm_settings_page.inc refresh_meter). The rate list and the saving keep their half second too.
     */
    private final LiveRules.Recent moved = new LiveRules.Recent();
    private final LiveRules.LatestReading busy = new LiveRules.LatestReading();   // the load at the screen rate
    private final LiveRules.Every halfSecondTick = new LiveRules.Every(500);   // the slower parts of the page (rate list, saving)
    private static final long LOAD_FOLLOW_MS = 1000;   // how long the load follows after a run while stopped
    private boolean wasRunning;
    private int statChanges;                          // looks since the page came that changed a statistic, for the log
    private long shownSinceMs;
    private long loadFollowMs;                        // the last look while playing, or when the page showed
    private final LiveFrames.Screen figures = new LiveFrames.Screen() {
        @Override public boolean update() {
            if (!visible) return false;
            return moved.recent(refreshFigures(false), android.os.SystemClock.uptimeMillis());
        }
    };

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        LinearLayout rootLayout = new LinearLayout(this);
        root = rootLayout;
        rootLayout.setFocusable(true);
        rootLayout.setFocusableInTouchMode(true);
        rootLayout.setOrientation(LinearLayout.VERTICAL);
        rootLayout.setBackgroundColor(pal.background);
        final LinearLayout bar = PageBar.create(this, pal, UiWords.FM_PAGE_TITLE);
        playbar = new PlaybackBar(this, pal, PlayerHost.get(this));
        final ScrollView scroll = new ScrollView(this);
        scroll.setId(Ui.SCROLL_ID);   // the place in the page stays when the phone turns
        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        int pad = Ui.dp(this, Ui.S2);
        content.setPadding(pad, 0, pad, pad);   // the first heading brings its own room
        rootLayout.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int l, t, r, b;
                if (Build.VERSION.SDK_INT >= 30) {
                    android.graphics.Insets i = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout()
                            | WindowInsets.Type.ime());   // Android 15 and later draw the page under the keyboard: it covered the number boxes
                    l = i.left; t = i.top; r = i.right; b = i.bottom;
                } else {
                    l = insets.getSystemWindowInsetLeft(); t = insets.getSystemWindowInsetTop();
                    r = insets.getSystemWindowInsetRight(); b = insets.getSystemWindowInsetBottom();
                }
                bar.setPadding(l + Ui.dp(FmSettingsActivity.this, Ui.HALF), t, r + Ui.dp(FmSettingsActivity.this, Ui.S1), 0);
                scroll.setPadding(l, 0, r, 0);
                playbar.setInsets(l, r, b);
                return insets;
            }
        });
        rootLayout.addView(bar, new LinearLayout.LayoutParams(MATCH, WRAP));
        rootLayout.addView(tabStrip(), new LinearLayout.LayoutParams(MATCH, WRAP));
        scroll.addView(content, new ViewGroup.LayoutParams(MATCH, WRAP));
        rootLayout.addView(scroll, new LinearLayout.LayoutParams(MATCH, 0, 1));
        rootLayout.addView(playbar, new LinearLayout.LayoutParams(MATCH, WRAP));
        showTab(tab);
        return rootLayout;
    }

    private static final String[] TABS = { UiWords.FM_TAB_SOUND, UiWords.FM_TAB_EFFECTS, UiWords.FM_TAB_PERFORMANCE,
        UiWords.FM_TAB_ADVANCED, UiWords.FM_TAB_STATISTICS };
    private final Button[] tabButtons = new Button[TABS.length];

    private View tabStrip() {
        final HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        LinearLayout row = new LinearLayout(this);
        // (page review): upright, "Statistics" lay past the right edge and nothing said so. The tabs move closer
        // together to fit; with a large text size, where they cannot, an arrow at the end shows that there are more.
        float words = 0;
        final android.text.TextPaint measure = new android.text.TextPaint();
        measure.setTextSize(android.util.TypedValue.applyDimension(android.util.TypedValue.COMPLEX_UNIT_SP, Ui.LABEL, getResources().getDisplayMetrics()));
        measure.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);   // the open tab is bold
        for (String s : TABS) words += measure.measureText(s) + 1;
        final int room = Ui.dp(this, getResources().getConfiguration().screenWidthDp), least = Ui.dp(this, 5);
        final int side = Math.max(least, Math.min(Ui.dp(this, 12), (int) ((room - words) / (2 * TABS.length))));
        for (int i = 0; i < TABS.length; i++) {
            final int index = i;
            Button bt = new Button(this);
            bt.setAllCaps(false);
            bt.setText(TABS[i]);
            bt.setBackground(null);
            bt.setTextSize(Ui.LABEL);
            bt.setMinWidth(0);
            bt.setMinimumWidth(0);
            bt.setPadding(side, 0, side, 0);
            bt.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) {
                final boolean other = index != tab;
                showTab(index);
                if (other) findViewById(Ui.SCROLL_ID).scrollTo(0, 0);   // another tab opens at its top, not as far down as the last one was
            } });
            tabButtons[i] = bt;
            row.addView(bt, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(this, Ui.COMPACT_TOUCH)));
        }
        hs.addView(row);
        final LinearLayout strip = new LinearLayout(this);
        strip.setBackgroundColor(pal.surface);
        strip.addView(hs, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        if (words + 2 * side * TABS.length <= room) return strip;
        final Button more = new Button(this);
        more.setBackground(null);
        more.setTextSize(Ui.HEADING);
        more.setTextColor(pal.accent);
        more.setMinWidth(0);
        more.setMinimumWidth(0);
        more.setPadding(0, 0, 0, 0);
        final Runnable arrow = new Runnable() {
            @Override public void run() {
                final boolean right = hs.canScrollHorizontally(1);
                more.setText(right ? "\u203a" : "\u2039");
                more.setContentDescription(right ? "More tabs to the right" : "More tabs to the left");
            }
        };
        more.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { hs.smoothScrollBy(hs.canScrollHorizontally(1) ? hs.getWidth() : -hs.getWidth(), 0); }
        });
        hs.setOnScrollChangeListener(new View.OnScrollChangeListener() {
            @Override public void onScrollChange(View v, int x, int y, int oldX, int oldY) { arrow.run(); }
        });
        hs.post(new Runnable() {
            @Override public void run() {   // the tab that was open last may be the hidden one
                final View open = tabButtons[tab];
                if (open.getRight() > hs.getWidth()) hs.scrollTo(open.getRight() - hs.getWidth(), 0);
                arrow.run();
            }
        });
        strip.addView(more, new LinearLayout.LayoutParams(Ui.dp(this, 40), Ui.dp(this, Ui.COMPACT_TOUCH)));
        return strip;
    }

    private void showTab(int index) {
        tab = index;
        lastTab = index;
        for (int i = 0; i < tabButtons.length; i++) {
            tabButtons[i].setTextColor(i == index ? pal.accent : pal.textSecondary);
            tabButtons[i].setTypeface(null, i == index ? android.graphics.Typeface.BOLD : android.graphics.Typeface.NORMAL);
        }
        filling = true;
        content.removeAllViews();
        loadText = voicesText = warnText = null;
        stats = null;
        meter = null;
        level = null;
        levelNote = null;
        soundSet = null;
        rateSpinner = null;
        bufferBox = null;
        fileLine = null;
        drums = gmReset = null;
        switch (index) {
            case 0: buildSound(); break;
            case 1: buildEffects(); break;
            case 2: buildPerformance(); break;
            case 3: buildAdvanced(); break;
            default: buildStatistics(); break;
        }
        if (index != 4) addRestore();
        filling = false;
        refreshFigures(true);
    }

    // ---- controls from rows ----

    private TextView heading(String s) {
        TextView t = Ui.text(this, pal, s, Ui.HEADING, true, pal.text);
        t.setPadding(0, Ui.dp(this, Ui.S2), 0, Ui.dp(this, Ui.HALF));
        content.addView(t);
        return t;
    }

    private TextView note(String s) {
        TextView t = Ui.text(this, pal, s, Ui.DETAIL, false, pal.textSecondary);
        t.setPadding(0, Ui.dp(this, Ui.HALF), 0, Ui.dp(this, Ui.HALF));
        content.addView(t);
        return t;
    }

    private void apply(Row r, int v) {
        if (filling) return;
        // a list calls back once when the tab is laid out, with the value it shows; that is no change, so nothing is sent
        if (FmMidiRoute.get(r.id) == v) return;
        FmMidiRoute.set(r.id, v);
        SynthRestore.saveFm(this);
    }

    /** A control for one row: a tick box, a number box with its range, or a list. {@code label} null = the row's own. */
    private View control(final int id, String label) {
        final Row r = FmMidiRoute.row(id);
        if (r == null) return new View(this);
        String text = label != null ? label : r.label;
        if (r.kind == FmMidiRoute.KIND_TICK) {
            CheckBox cb = new CheckBox(this);
            Ui.checkBox(cb, pal);
            cb.setText(text);
            cb.setChecked(FmMidiRoute.get(id) != 0);
            cb.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                @Override public void onCheckedChanged(CompoundButton b, boolean on) { apply(r, on ? 1 : 0); }
            });
            content.addView(cb);
            return cb;
        }
        LinearLayout line = new LinearLayout(this);
        line.setOrientation(LinearLayout.HORIZONTAL);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.setPadding(0, Ui.dp(this, Ui.HALF), 0, Ui.dp(this, Ui.HALF));   // the boxes no longer touch
        TextView name = Ui.text(this, pal, text, Ui.LABEL, false, pal.text);
        line.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        View box;
        if (r.kind == FmMidiRoute.KIND_NUMBER) {
            final NumberBox nb = new NumberBox(this, pal);
            nb.setRange(r.lo, r.hi);
            nb.setHome(root);
            nb.setInputType(android.text.InputType.TYPE_CLASS_NUMBER | (r.lo < 0 ? android.text.InputType.TYPE_NUMBER_FLAG_SIGNED : 0));
            nb.setText(Integer.toString(FmMidiRoute.get(id)));
            nb.setScrub(new org.midibottleneck.words.NumberField.Scrub() {
                @Override public long current() { return r.id == FmMidiRoute.ID_BUFFER_MS && bufferValue >= 0 ? bufferValue : FmMidiRoute.get(id); }   // a drag within the 300 ms apply delay starts from the dragged value
                @Override public void changed(long value) {
                    final int v = clamp(r, (int) value);
                    nb.setText(Integer.toString(v));
                    // (project decision of 12-07): the Sound buffer restarts
                    // the sound output; as the Windows slider (applied when let go), a drag applies its last value once it has stopped moving
                    if (r.id == FmMidiRoute.ID_BUFFER_MS) {
                        nb.removeCallbacks(bufferApply);
                        bufferValue = v;
                        nb.postDelayed(bufferApply, 300);
                        return;
                    }
                    apply(r, v);
                }
            });
            nb.setContentDescription(org.midibottleneck.words.SpokenNumber.help(text, r.lo, r.hi));   // the boxes had no name for a screen reader
            if (r.id == FmMidiRoute.ID_BUFFER_MS) holdList(nb, r);
            nb.setOnFocusChangeListener(new View.OnFocusChangeListener() {
                @Override public void onFocusChange(View v, boolean has) {
                    if (has) return;
                    int v2;
                    try { v2 = org.midibottleneck.words.SpokenNumber.tooLong(nb.getText()) ? r.hi : clamp(r, (int) Math.max(Integer.MIN_VALUE, Math.min(Integer.MAX_VALUE, Long.parseLong(nb.getText().toString().trim())))); } catch (NumberFormatException e) { v2 = FmMidiRoute.get(id); }
                    nb.setText(Integer.toString(v2));
                    apply(r, v2);
                }
            });
            nb.setMinWidth(Ui.dp(this, 96));
            nb.setGravity(Gravity.END);
            box = nb;
            line.addView(box, new LinearLayout.LayoutParams(Ui.dp(this, 120), ViewGroup.LayoutParams.WRAP_CONTENT));
            TextView range = Ui.text(this, pal, "  " + r.lo + " to " + r.hi, Ui.CAPTION, false, pal.textSecondary);
            line.addView(range);
        } else {
            final Spinner sp = new ChoiceSpinner(this, text);   // the list opens as a choice dialog
            Ui.spinner(sp, pal);
            String[] items = new String[r.optionTexts.length];
            for (int i = 0; i < items.length; i++) items[i] = r.optionTexts[i] + (r.optionValues[i] == r.def ? UiWords.DEFAULT_MARK : "");
            sp.setAdapter(Ui.adapter(this, items, pal));
            sp.setSelection(Math.max(0, r.optionIndex(FmMidiRoute.get(id))), false);
            sp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
                @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long l) { if (!filling && pos < r.optionValues.length) apply(r, r.optionValues[pos]); }
                @Override public void onNothingSelected(AdapterView<?> p) { }
            });
            if (id == FmMidiRoute.ID_RATE_HZ) rateSpinner = sp;
            box = sp;
            line.addView(box, new LinearLayout.LayoutParams(Ui.dp(this, 190), ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        content.addView(line);
        return box;
    }

    /** touch and hold on the Sound buffer box opens its list of common values, with the hold's fill as on the other boxes. */
    private void holdList(final NumberBox nb, final Row r) {
        nb.setContentDescription("Sound buffer in milliseconds: tap to type a number from " + r.lo + " to " + r.hi
                + ", drag sideways on the box to change it, or touch and hold for a list of common values");
        nb.setOnHold(new Runnable() {
            @Override public void run() {
                final int current = bufferValue >= 0 ? bufferValue : FmMidiRoute.get(r.id);
                CommonPicker.show(FmSettingsActivity.this, "Sound buffer (ms)",
                        org.midibottleneck.words.CommonValues.list("fm.buffer", r.lo, r.hi, r.def, current), r.lo, r.hi, r.def, current, nb,
                        new CommonPicker.Apply() {
                            @Override public void apply(long value) {   // a pick applies at once, like a typed value
                                nb.removeCallbacks(bufferApply);
                                bufferValue = -1;
                                nb.setText(Integer.toString(clamp(r, (int) value)));
                                FmSettingsActivity.this.apply(r, clamp(r, (int) value));
                            }
                        });
            }
        });
        HoldFill.attach(nb, pal.accent, Ui.dp(this, Ui.CONTROL_RADIUS), new HoldFill.Armed() {   // the hold's fill
            @Override public boolean now() { return nb.isEnabled() && !nb.hasFocus(); }
        });
    }

    private NumberBox bufferBox;   // the Performance tab's Sound buffer: follows a raise of "Automatic"
    private int bufferValue = -1;   // the Sound buffer value a drag stopped on, applied 300 ms later
    private final Runnable bufferApply = new Runnable() {
        @Override public void run() { Row br = FmMidiRoute.row(FmMidiRoute.ID_BUFFER_MS); int v = bufferValue; bufferValue = -1; if (br != null && v >= 0) apply(br, v); }
    };

    private static int clamp(Row r, int v) { return Math.max(r.lo, Math.min(r.hi, v)); }

    // ---- the tabs ----

    private void buildSound() {
        heading(UiWords.FM_SOUND_SET);
        soundSet = new ChoiceSpinner(this, UiWords.FM_SOUND_SET);   // a choice dialog (the divider stays a caption)
        Ui.spinner(soundSet, pal);
        soundSet.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long l) {
                if (filling || sounds == null || sounds.kind(pos) == FmSoundList.IS_DIVIDER || !sounds.isPick(pos)) return;
                final int kind = sounds.kind(pos);
                if (kind == FmSoundList.IS_OPEN) { sounds.back(); soundSet.setSelection(Math.max(0, sounds.selected), false); pickBankFile(); return; }
                // (project decision of 12-06: entering the Sound tab sent a GM Reset): the list calls back once when the tab is laid out,
                // with the set already in force. Only what changes is sent: General MIDI mode "on" again is the engine's GM reset, which
                // turned every instrument into a piano. As on Windows and Linux: the mode only when it changes, then the bank.
                boolean gmNow = FmMidiRoute.get(FmMidiRoute.ID_GM_MODE) != 0;
                if (kind == FmSoundList.IS_FILE) {
                    if (!FmSoundList.fileInForce(gmNow, FmMidiRoute.fileChoice())) FmBankLoader.open(FmSettingsActivity.this, null);
                    return;
                }
                SoundChoice c = FmMidiRoute.soundChoices()[kind];
                FmBankLoader.letGo();   // also when the set in force is picked again while a file is still being opened
                if (gmNow == c.generalMidi && FmMidiRoute.get(c.row) == c.value) return;
                if (gmNow != c.generalMidi) FmMidiRoute.set(FmMidiRoute.ID_GM_MODE, c.generalMidi ? 1 : 0);   // the mode first, then the bank
                if (FmMidiRoute.get(c.row) != c.value) FmMidiRoute.set(c.row, c.value);
                SynthRestore.saveFm(FmSettingsActivity.this);
                fillSoundSet();
            }
            @Override public void onNothingSelected(AdapterView<?> p) { }
        });
        content.addView(soundSet, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        fileLine = note("");
        fileLine.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);   // the result of opening a file is read aloud
        note("In this list, the sets above the line are General MIDI sounds, as MIDI files expect (channel 10 is drums). \"" + FmSoundList.OPEN + "\" plays a bank of FM sounds that was made for the Sound Blaster's FM chip (WOPL, OPLI, OP2, TMB, IBK, SBI, BNK, AD or OPL), or a file of DX7 voices (SYX). DX7 voices, from a file or the FM-1 factory's, are below the line: each channel plays one of these voices and there is no drum channel.");
        drums = control(0x0C05, null);
        control(FmMidiRoute.ID_VOLUME, null);
        buildLevel();
        heading("Reverb and chorus");
        control(0x0550, "Reverb");
        control(0x0C03, "Reverb send for new songs");
        control(0x0530, "Chorus");
        gmReset = new Button(this);
        Ui.button((Button) gmReset, pal, false);
        ((Button) gmReset).setText(UiWords.FM_GM_RESET);
        ((Button) gmReset).setAllCaps(false);
        gmReset.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { FmMidiRoute.gmReset(); } });
        content.addView(gmReset);
        note("Sends General MIDI System On: all 16 channels back to their starting values. Every change applies at once, also while a song plays.");
        fillSoundSet();
    }

    /** The sound list, the line about the user's file, and what goes with General MIDI only, as they are now. */
    private void fillSoundSet() {
        bankSeen = FmBankLoader.changes();
        final FmSoundList list = new FmSoundList();
        final boolean gm = FmMidiRoute.get(FmMidiRoute.ID_GM_MODE) != 0;
        final FmMidiRoute.BankFile file = FmMidiRoute.bankFile();
        final boolean fromFile = FmSoundList.fileInForce(gm, FmMidiRoute.fileChoice());
        final SoundChoice[] all = FmMidiRoute.soundChoices();
        final Row mode = FmMidiRoute.row(FmMidiRoute.ID_GM_MODE);
        boolean divided = false;
        for (int i = 0; i < all.length; i++) {
            if (!all[i].generalMidi && !divided) { list.addFile(file.name, file.dx7, fromFile); divided = true; }
            Row r = FmMidiRoute.row(all[i].row);
            list.add(all[i].label + (r != null && mode != null && FmSoundList.isDefault(all[i].generalMidi, all[i].value, mode.def, r.def) ? UiWords.DEFAULT_MARK : ""), i,
                    all[i].generalMidi == gm && FmMidiRoute.get(all[i].row) == all[i].value);
        }
        list.addDx7File(file.name, file.dx7, fromFile);
        final String[] shown = list.lines.toArray(new String[0]);
        final ArrayAdapter<String> base = Ui.adapter(this, shown, pal);
        final boolean was = filling;
        filling = true;
        sounds = list;
        soundSet.setAction(list.kinds.indexOf(FmSoundList.IS_OPEN));
        soundSet.setAdapter(new ArrayAdapter<String>(this, android.R.layout.simple_spinner_item, shown) {
            @Override public View getView(int p, View c, ViewGroup parent) { return base.getView(p, c, parent); }
            @Override public View getDropDownView(int p, View c, ViewGroup parent) {
                // the divider row is its own view and is never handed on for reuse (a recycled divider view kept its
                // dim colour and showed as a faint ghost row at the top of the list)
                boolean divider = list.kind(p) == FmSoundList.IS_DIVIDER;
                if (c != null && (c.getTag() == FmSoundList.DIVIDER) != divider) c = null;
                View v = base.getDropDownView(p, c, parent);
                v.setTag(divider ? FmSoundList.DIVIDER : null);
                v.setEnabled(!divider);
                if (divider && v instanceof TextView) ((TextView) v).setTextColor(pal.textSecondary);
                return v;
            }
            @Override public boolean areAllItemsEnabled() { return false; }
            @Override public boolean isEnabled(int p) { return list.kind(p) != FmSoundList.IS_DIVIDER; }
        });
        if (list.selected >= 0) soundSet.setSelection(list.selected, false);
        filling = was;
        final String refused = FmBankLoader.error();
        final boolean bad = !refused.isEmpty() || (fromFile && !file.error.isEmpty());
        final String about = FmBankLoader.isBusy() ? "Opening the file..." : !refused.isEmpty() ? refused
                : fromFile ? FmSoundList.about(file.format, file.notes, file.error) : "";
        fileLine.setTextColor(bad && !FmBankLoader.isBusy() ? pal.warn : pal.textSecondary);
        fileLine.setVisibility(about.isEmpty() ? View.GONE : View.VISIBLE);
        setIf(fileLine, about);
        updateModeControls();
    }

    private static final int REQUEST_BANK_FILE = 21;

    /** (project decision of 12-23): Android's file picker with every file selectable: it knows no type for these files. */
    private void pickBankFile() {
        try { startActivityForResult(FilePicker.any(), REQUEST_BANK_FILE); }
        catch (RuntimeException e) { android.widget.Toast.makeText(this, "This phone has no file picker to choose a file with.", android.widget.Toast.LENGTH_LONG).show(); }
    }

    @Override protected void onActivityResult(int request, int result, android.content.Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQUEST_BANK_FILE && result == RESULT_OK && data != null && data.getData() != null) FmBankLoader.open(this, data.getData());
    }

    /** (project decision of 12-23). */
    private void buildLevel() {
        level = new ClipMeterView(this, pal);
        level.showOnly();
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Ui.dp(this, Ui.S1);
        content.addView(level, lp);
        levelNote = note(FmMeter.note(FmMidiRoute.get(0x0804) != 0));
        Button reset = new Button(this);
        Ui.button(reset, pal, false);
        reset.setAllCaps(false);
        reset.setText(UiWords.RESET_COUNTERS);
        reset.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { FmMidiRoute.resetCounters(); refreshLevel(); } });
        content.addView(reset);
    }

    /** One look at the level meter, on every tab: FM gain and the Limiter are on the Advanced tab. True when the bar or the light changed. */
    private boolean refreshLevel() {
        FmMeter m = new FmMeter(FmMidiRoute.meter());
        final int limiter = m.limiter ? 1 : 0;
        if (limiter != limiterSeen) {
            if (limiterSeen >= 0) { FmMidiRoute.meterReset(); m = new FmMeter(FmMidiRoute.meter()); }   // the count changes its meaning: it starts again
            limiterSeen = limiter;
            if (levelNote != null) setIf(levelNote, FmMeter.note(m.limiter));
        }
        return level != null && level.updateFm(m);
    }

    private void updateModeControls() {
        boolean gm = FmMidiRoute.get(FmMidiRoute.ID_GM_MODE) != 0;
        if (drums != null) drums.setEnabled(gm);
        if (gmReset != null) gmReset.setEnabled(gm);
    }

    private void effect(int onId, String title, int... params) {
        heading(title);
        control(onId, title);
        for (int p : params) control(p, null);
    }

    private void buildEffects() {
        effect(0x0550, "Reverb", 0x0551, 0x0552, 0x0553);
        effect(0x0540, "Delay", 0x0541, 0x0542, 0x0543, 0x0544);
        effect(0x0530, "Chorus", 0x0531, 0x0532, 0x0533);
        effect(0x0520, "Phaser", 0x0521, 0x0522, 0x0523, 0x0524);
        effect(0x0500, "Distortion", 0x0501, 0x0502, 0x0503);
        effect(0x0510, "Filter", 0x0511, 0x0512, 0x0513);
        heading("All effects");
        control(0x0571, null);
    }

    private void buildPerformance() {
        heading("Voices");
        control(TAB_ROWS_PERF[0], "Maximum notes at once");
        // the lead's recommended wording (the user's wording question is open): change it here and in the Windows and Linux pages together
        control(0x0401, "Automatic voice limit");
        warnText = note("");
        heading("Timing");
        bufferBox = (NumberBox) control(FmMidiRoute.ID_BUFFER_MS, null);
        final CheckBox automatic = new CheckBox(this);   // words as on Windows and Linux
        Ui.checkBox(automatic, pal);
        automatic.setText("Automatic");
        automatic.setContentDescription("Automatic sound buffer");
        automatic.setChecked(SynthRestore.fmAutoBuffer(this));
        automatic.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { SynthRestore.setFmAutoBuffer(FmSettingsActivity.this, on); }
        });
        content.addView(automatic);
        note("Raises the Sound buffer by itself when the sound keeps breaking up, one step at a time up to 300 ms. Each step stops the sound for a moment. It never lowers the value; you can always set it yourself.");
        control(FmMidiRoute.ID_DELAY_MS, null);
        control(FmMidiRoute.ID_EXACT_TIMING, null);
        heading("Output");
        control(FmMidiRoute.ID_RATE_HZ, null);
        TextView l = Ui.text(this, pal, UiWords.FM_ENGINE_LOAD, Ui.LABEL, false, pal.text);
        content.addView(l);
        meter = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        meter.setMax(100);
        Ui.progress(meter, pal);
        content.addView(meter, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(this, 14)));
        loadText = note("");
        voicesText = note("");
    }

    private void buildAdvanced() {
        heading("Songs");
        control(0x0C01, "Songs may switch the mode (General MIDI System On and Off messages)");
        control(0x0204, null);
        heading("Output level");
        control(0x0803, null);
        note(FmMeter.GAIN_HELP);
        control(0x0804, "Limiter (prevents clipping)");
        note(FmMeter.LIMITER_HELP);
        // (project decision of 12-15): the name is provisional (the user approves it); change it here and in the Windows and Linux pages together
        heading("Processor use");
        control(0x0809, "Operator limit");
        control(0x0808, "Drop quiet operators sooner");   // (project decision of 12-15); name provisional
    }

    private void buildStatistics() {
        heading("Synth statistics");
        stats = new FmStatsView(this, pal, getResources().getConfiguration().screenWidthDp >= 600);   // sideways: two columns
        content.addView(stats, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        Button reset = new Button(this);
        Ui.button(reset, pal, false);
        reset.setAllCaps(false);
        reset.setText("Reset statistics");
        reset.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { FmMidiRoute.resetCounters(); } });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Ui.dp(this, Ui.S2);
        content.addView(reset, lp);
    }

    private void addRestore() {
        Button b = new Button(this);
        Ui.button(b, pal, false);
        b.setAllCaps(false);
        b.setText(UiWords.FM_RESTORE_DEFAULTS);
        b.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bufferValue = -1;
                FmBankLoader.letGo();
                FmMidiRoute.resetSettings();
                SynthRestore.setFmAutoBuffer(FmSettingsActivity.this, false);
                SynthRestore.saveFm(FmSettingsActivity.this);
                showTab(tab);
            }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Ui.dp(this, Ui.S2);
        content.addView(b, lp);
    }

    // ---- live figures ----

    /**
     * Shows the figures; true when a figure that can change on any frame changed (see {@link #figures}). {@code all}: the half-second part (the rate
     * list, the saving) runs now (a tab was just built); otherwise it runs when the load figure's half second has passed.
     */
    private boolean refreshFigures(boolean all) {
        boolean changed = false;   // of the figures read on every look; the half-second ones below are shown without counting
        int[] load = FmMidiRoute.load();
        if (load.length > 6) { if (load[0] == 0) busy.reset(); else load[1] = busy.take(load[1], load[6] != 0); }   // the latest reading at every look (no half-second hold)
        final boolean halfSecond = halfSecondTick.due(android.os.SystemClock.uptimeMillis()) || all;
        boolean running = load[0] != 0;
        if (running != wasRunning) { wasRunning = running; loadFollowMs = android.os.SystemClock.uptimeMillis(); }   // the output closed or restarted: show the new load afresh for a second
        // the output stays open across Stop (the project decisions), so the engine keeps rendering silence and its load moves
        // between readings (7 % and 8 % on the Sony): the page drew 1.6 frames a second while stopped after a run, none before
        // any run. While stopped the load (figure and meter) follows for a second after the run or after the page shows, then
        // keeps its last value, as the main screen's figures do once they settle; while playing it follows as before.
        final long nowMs = android.os.SystemClock.uptimeMillis();
        if (running && playerHost != null && playerHost.bridge().n[org.midibottleneck.core.PlayerBridge.N_STATE]
                == org.midibottleneck.core.PlayerBridge.STATE_PLAYING) loadFollowMs = nowMs;
        final boolean loadRests = !all && nowMs - loadFollowMs >= LOAD_FOLLOW_MS && nowMs >= loadFollowMs;
        final int pos = running ? Math.min(100, load[1]) : 0;
        if (!loadRests && meter != null && meter.getProgress() != pos) meter.setProgress(pos);
        if (!loadRests && loadText != null) setIf(loadText, SynthStatsText.fmLoadText(load));
        if (voicesText != null) changed |= setIf(voicesText, SynthStatsText.fmVoicesText(load, FmMidiRoute.get(FmMidiRoute.ID_VOICES)));
        if (warnText != null) changed |= setIf(warnText, SynthStatsText.fmMemoryWarning(load));
        changed |= refreshLevel();
        if (soundSet != null && bankSeen != FmBankLoader.changes()) { fillSoundSet(); changed = true; }
        // (project decision of 12-23): at every look, as the voices line. The reading takes no lock the sound thread
        // waits for: the engine's counts are a copy it leaves after each block, the output is only asked when nobody holds it.
        if (stats != null && stats.show(FmMidiRoute.statistics(), FmMidiRoute.get(0x0401) != 0)) { changed = true; statChanges++; }
        if (!halfSecond) return changed;
        if (rateSpinner != null) {
            Row r = FmMidiRoute.row(FmMidiRoute.ID_RATE_HZ);
            int at = r == null ? -1 : r.optionIndex(FmMidiRoute.sampleRate());
            if (at >= 0 && rateSpinner.getSelectedItemPosition() != at) { filling = true; rateSpinner.setSelection(at, false); filling = false; }
        }
        if (bufferBox != null && bufferBox.isAttachedToWindow() && bufferValue < 0 && !bufferBox.hasFocus()) setIf(bufferBox, Integer.toString(FmMidiRoute.get(FmMidiRoute.ID_BUFFER_MS)));   //
        SynthRestore.saveFm(this);
        return changed;
    }

    private static boolean setIf(TextView t, String s) {
        if (s.contentEquals(t.getText())) return false;
        t.setText(s);
        return true;
    }

    @Override public boolean dispatchTouchEvent(MotionEvent ev) {
        NumberBox.outsideTap(this, ev);
        return super.dispatchTouchEvent(ev);
    }
}
