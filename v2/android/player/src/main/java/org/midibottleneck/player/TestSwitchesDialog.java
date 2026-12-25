package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * the "Test switches (experimental)" screen (debug builds only; reached from the Pages sheet). One block per switch of
 * {@link TestSwitches}: its name, the choice, one plain line, and whether the value was set here. A change is sent to the synth and
 * remembered at once; "Back to defaults" clears every value set here. Built from plain framework views in a dialog.
 */
final class TestSwitchesDialog {
    private final Activity activity;
    private final Palette pal;
    private final TestSwitches model = new TestSwitches();
    private final AlertDialog dialog;
    private final RadioGroup[] groups = new RadioGroup[TestSwitches.COUNT];
    private final int[][] groupValues = new int[TestSwitches.COUNT][];   // the switch value of each radio button, in order
    private final TextView[] sources = new TextView[TestSwitches.COUNT];
    private final LinearLayout[] blocks = new LinearLayout[TestSwitches.COUNT];   // each switch's views, greyed out together
    private SeekBar targetBar;
    private TextView targetText;
    private boolean loading;

    /** Sends the values to the synth (the app's start and this dialog use it). */
    static void applyToSynth(TestSwitches m) {
        int[] v = m.forSynth();
        SynthMidiRoute.setTestSwitches(v[0], v[1], v[2], v[3], v[4], v[5]);
    }

    TestSwitchesDialog(Activity a, Palette p) {
        activity = a;
        pal = p;
        model.load(AppPrefs.get(a));
        model.keepBlockOnTime = SynthHooks.keepBlockOnTime(a);   // greys the switches that do not apply now
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(Ui.dp(a, Ui.S3), Ui.dp(a, Ui.S1), Ui.dp(a, Ui.S3), 0);
        box.addView(Ui.text(a, p, TestSwitches.INTRO, Ui.DETAIL, false, p.textSecondary), new LinearLayout.LayoutParams(MATCH, WRAP));

        // the third choice of an earlier change ("On, counting mixing time") is retired: it is the setting "Keep each audio block on time"
        // of the Synth tab now (inside Wait). This switch keeps the older variant for measurements; while the setting is on, the setting wins.
        addGroup(box, TestSwitches.WAIT_LIMIT, new int[] { TestSwitches.LIMIT_ON, TestSwitches.LIMIT_OFF }, new String[] { "On", "Off (default)" }, false);
        // the messages every block always lets through under that setting
        addGroup(box, TestSwitches.WAIT_FLOOR, new int[] { 8, 4, 2, 1 }, new String[] { "8 (default)", "4", "2", "1" }, false);
        addGroup(box, TestSwitches.RENDER_WAIT, new int[] { 1, 0 }, new String[] { "On", "Off (default)" }, false);
        addGroup(box, TestSwitches.OFFS, new int[] { 1, 0 }, new String[] { "On (default)", "Off" }, false);
        addGroup(box, TestSwitches.STUCK, new int[] { TestSwitches.STUCK_WHILE_HELPS, TestSwitches.STUCK_KEEP_WAITING, TestSwitches.STUCK_LET_CONTINUE },
                new String[] { "Wait while it helps (default)", "Keep waiting", "Let the song continue" }, true);

        // the target: a slider, 30 to 95 percent
        LinearLayout tb = block(box, TestSwitches.TARGET);
        tb.addView(heading(TestSwitches.TARGET));
        targetText = Ui.text(a, p, "", Ui.LABEL, false, p.text);
        tb.addView(targetText, new LinearLayout.LayoutParams(MATCH, WRAP));
        targetBar = new SeekBar(a);
        Ui.seekBar(targetBar, p);
        targetBar.setMax(TestSwitches.TARGET_MAX - TestSwitches.TARGET_MIN);
        targetBar.setContentDescription(TestSwitches.NAMES[TestSwitches.TARGET]);
        targetBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int progress, boolean fromUser) {
                if (loading) return;
                if (fromUser) changed(TestSwitches.TARGET, progress + TestSwitches.TARGET_MIN);
                else showTarget();
            }
            @Override public void onStartTrackingTouch(SeekBar b) { }
            @Override public void onStopTrackingTouch(SeekBar b) { }
        });
        tb.addView(targetBar, new LinearLayout.LayoutParams(MATCH, WRAP));
        tb.addView(Ui.text(a, p, TestSwitches.LINES[TestSwitches.TARGET], Ui.DETAIL, false, p.textSecondary), new LinearLayout.LayoutParams(MATCH, WRAP));
        sources[TestSwitches.TARGET] = Ui.text(a, p, "", Ui.DETAIL, false, p.textSecondary);
        sources[TestSwitches.TARGET].setPadding(0, 0, 0, Ui.dp(a, Ui.S1));
        tb.addView(sources[TestSwitches.TARGET], new LinearLayout.LayoutParams(MATCH, WRAP));

        // the Drop modes' switch of an earlier change is retired (its rule is "Keep each audio block on time" in every choice now)

        Button reset = new Button(a);
        reset.setText(TestSwitches.BACK_TO_DEFAULTS);
        Ui.compactButton(reset, p, false);
        reset.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                model.clear();
                save();
                refresh();
            }
        });
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(WRAP, WRAP);
        rp.topMargin = Ui.dp(a, Ui.S1);
        box.addView(reset, rp);
        box.addView(Ui.text(a, p, TestSwitches.CLEARED_NOTE, Ui.DETAIL, false, p.textSecondary), new LinearLayout.LayoutParams(MATCH, WRAP));

        ScrollView scroll = new ScrollView(a);
        scroll.addView(box, new ViewGroup.LayoutParams(MATCH, WRAP));
        dialog = new AlertDialog.Builder(a)
                .setTitle(TestSwitches.TITLE)
                .setView(scroll)
                .setNegativeButton("Close", null)
                .create();
        refresh();
    }

    void show() { dialog.show(); }

    private TextView heading(int which) {
        TextView t = Ui.text(activity, pal, TestSwitches.NAMES[which], Ui.LABEL, true, pal.text);
        t.setPadding(0, Ui.dp(activity, Ui.S2), 0, 0);
        return t;
    }

    /** A switch's own column inside {@code box}, so it can be greyed out as a whole. */
    private LinearLayout block(LinearLayout box, int which) {
        LinearLayout b = new LinearLayout(activity);
        b.setOrientation(LinearLayout.VERTICAL);
        box.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        blocks[which] = b;
        return b;
    }

    /** the sub-toggles and the target are greyed out (and cannot be changed) while the render-time switch is off. */
    private void showEnabled() {
        for (int w = 0; w < TestSwitches.COUNT; w++) {
            if (blocks[w] == null) continue;
            boolean on = model.enabled(w);
            blocks[w].setAlpha(on ? 1f : 0.4f);
            setEnabledAll(blocks[w], on);
        }
    }

    private static void setEnabledAll(View v, boolean on) {
        v.setEnabled(on);
        if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) setEnabledAll(g.getChildAt(i), on);
        }
    }

    private void addGroup(LinearLayout parent, final int which, final int[] values, String[] labels, final boolean vertical) {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        LinearLayout box = block(parent, which);
        box.addView(heading(which));
        RadioGroup g = new RadioGroup(activity) {   // choices that do not fit side by side (large texts) stand under each other
            @Override protected void onMeasure(int w, int h) {
                if (!vertical && MeasureSpec.getMode(w) != MeasureSpec.UNSPECIFIED) {
                    int need = getPaddingLeft() + getPaddingRight();
                    for (int i = 0; i < getChildCount(); i++) {
                        final View c = getChildAt(i);
                        c.measure(MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                        need += c.getMeasuredWidth();
                    }
                    final int want = need > MeasureSpec.getSize(w) ? VERTICAL : HORIZONTAL;
                    if (getOrientation() != want) setOrientation(want);
                }
                super.onMeasure(w, h);
            }
        };
        g.setOrientation(vertical ? RadioGroup.VERTICAL : RadioGroup.HORIZONTAL);
        for (int i = 0; i < values.length; i++) {
            RadioButton r = new RadioButton(activity);
            r.setId(View.generateViewId());
            r.setText(labels[i]);
            r.setTextColor(pal.text);
            r.setTextSize(Ui.BODY);
            r.setButtonTintList(Ui.colors(pal.accent, pal.disabledText));
            if (!vertical) r.setPadding(r.getPaddingLeft(), r.getPaddingTop(), Ui.dp(activity, Ui.S3), r.getPaddingBottom());
            g.addView(r, new RadioGroup.LayoutParams(vertical ? MATCH : WRAP, WRAP));
        }
        g.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(RadioGroup group, int checkedId) {
                if (loading) return;
                for (int i = 0; i < group.getChildCount(); i++) {
                    if (group.getChildAt(i).getId() == checkedId) { changed(which, values[i]); return; }
                }
            }
        });
        groups[which] = g;
        groupValues[which] = values;
        box.addView(g, new LinearLayout.LayoutParams(MATCH, WRAP));
        box.addView(Ui.text(activity, pal, TestSwitches.LINES[which], Ui.DETAIL, false, pal.textSecondary), new LinearLayout.LayoutParams(MATCH, WRAP));
        TextView source = Ui.text(activity, pal, "", Ui.DETAIL, false, pal.textSecondary);
        source.setPadding(0, 0, 0, Ui.dp(activity, Ui.S1));
        sources[which] = source;
        box.addView(source, new LinearLayout.LayoutParams(MATCH, WRAP));
    }

    /** The user changed switch {@code which}: send it to the synth and remember it, at once. */
    private void changed(int which, int value) {
        model.set(which, value);
        save();
        sources[which].setText(model.sourceText(which));
        if (which == TestSwitches.TARGET) showTarget();
        if (which == TestSwitches.RENDER_WAIT) showEnabled();
    }

    private void save() {
        model.save(AppPrefs.get(activity));
        applyToSynth(model);
    }

    private void showTarget() {
        targetText.setText(TestSwitches.NAMES[TestSwitches.TARGET] + ": " + TestSwitches.valueText(TestSwitches.TARGET, model.shown(TestSwitches.TARGET)));
    }

    /** Shows the model in the controls (no change is reported). */
    private void refresh() {
        loading = true;
        for (int w = 0; w < TestSwitches.COUNT; w++) {
            if (w == TestSwitches.TARGET) continue;
            for (int i = 0; i < groupValues[w].length; i++) {
                if (groupValues[w][i] == model.shown(w)) ((RadioButton) groups[w].getChildAt(i)).setChecked(true);
            }
        }
        targetBar.setProgress(model.shown(TestSwitches.TARGET) - TestSwitches.TARGET_MIN);
        showTarget();
        for (int w = 0; w < TestSwitches.COUNT; w++) sources[w].setText(model.sourceText(w));
        showEnabled();
        loading = false;
    }
}
