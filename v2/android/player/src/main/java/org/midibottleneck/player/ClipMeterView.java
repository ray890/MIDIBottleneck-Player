package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import org.midibottleneck.core.route.SynthMidiRoute;
import org.midibottleneck.words.UiWords;

/**
 * The synth's level meter (P15, Step 3.8 and 3.9). Used on the synth tab and, with {@link #ClipMeterView(Context, Palette,
 * boolean) main = true}, also with the compact volume control under the bar (the Live tab and the synth tab). Call
 * {@link #update()} once per screen refresh.
 *
 * Top to bottom:
 * <ol>
 * <li>A line of text above the bar. Left: "LEVEL -16 dB", the level right now, the number red above 0 dB. Right: "PEAK -4.7 dB",
 *     the highest level reached since the meter was cleared, and "CLIPPED BUFFERS 0". Every value has equal-width digits,
 *     is right aligned and keeps the room of its longest form, so nothing beside it moves ({@link LevelText}).</li>
 * <li>The bar and the CLIP box, both only as high as the CLIP text (24 dp). The bar is a colour gradient (green, amber from
 *     65 %, red from 92 %, {@link MeterColors#levelStops}) that is revealed up to the level.</li>
 * <li>With {@code main}: a slim volume slider with its read-out under the CLIP box, close under the bar.</li>
 * </ol>
 *
 * CLIP: bright red on a refresh in which clipping really happened since the refresh before, a lighter red for the rest of its
 * hold time ({@link ClipLight}); its outline stays red for as long as the clipped-buffers count is above 0. A tap lowers the
 * synth volume so the highest clipped level just fits (any volume change resets every meter statistic) ({@link SynthMidiRoute#fixClipping()}).
 * Holding it for over a second, when nothing has clipped, raises a volume that is too low so that the highest level reached
 * sits just under 0 dB ({@link LevelText#normalizedVolume}); when something has clipped the hold does what a tap does. A
 * short line says what happened (nothing is said when a tap finds nothing to fix).
 */
final class ClipMeterView extends LinearLayout {
    interface OnVolumeChanged { void volumeChanged(int percent); }

    /** Height of the bar and of the CLIP box (dp): the height of the CLIP text. */
    static final int ROW_DP = 24;
    /** Width of the CLIP box and of the volume read-out under it (dp), so the two columns line up. */
    private static final int SIDE_DP = 64;
    /** How long CLIP must be held to normalize (ms). */
    static final long HOLD_MS = 1000;

    private final Palette pal;
    private final boolean main;
    private final LevelBar bar;
    private final TextView lamp, noteView;
    private final StableValueText levelValue, peakValue, clipCount;
    // P16: with the limiter on, the meter shows the limiter: Level and Peak give the amount of limiting as a positive dB figure
    // (otherwise the normal level), the counter is "Limited blocks" (the synths count 128-frame blocks, so the caption says
    // blocks), and CLIP becomes LIMIT; a tap and a hold then work on the limiter's figures.
    private TextView clippedCaption;
    private boolean limiterMode;
    private double limitPeakDb;   // the most limiting seen (dB), for Peak
    private final Drawable lampOff, lampHold, lampBright, lampOffRed, lampHoldRed;
    private final ClipLight light = new ClipLight();
    private final LevelText.PeakHold peak = new LevelText.PeakHold();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private SeekBar volume;
    private LinearLayout volumeRow;
    private boolean external;
    private FmMeter fm;   // the FM page's meter, which only shows (null: the other synths' meter)
    private TextView volumeText;
    private boolean volumeTracking, holdFired;
    private int shown = -1;
    private boolean shownOutline;
    private boolean levelRed;
    private String note = "";
    private OnVolumeChanged listener;
    private int lastVolume = 100;
    private int seenVolume = -1;   // the synth volume at the previous refresh (-1: none yet)



    ClipMeterView(Context c, Palette p) { this(c, p, false); }

    /** @param main true = the compact volume control sits right under the bar */
    ClipMeterView(Context c, Palette p, boolean main) {
        super(c);
        pal = p;
        this.main = main;
        meters.put(this, Boolean.TRUE);   // Reset statistics reaches it
        peakResetsSeen = peakResets;
        setOrientation(VERTICAL);

        // ---- the text above the bar: LEVEL on the left, PEAK and CLIPPED BUFFERS on the right
        // two parts, Level and Peak, then Clipped blocks; when both do not fit one line (the Live tab's narrow
        // column in landscape on the LG G6: "dB" touched "Peak", "3,775" showed as "3,77"), Clipped blocks goes on a line of its own
        final LinearLayout levelPart = new LinearLayout(c);
        levelPart.setOrientation(HORIZONTAL);
        levelPart.setGravity(Gravity.CENTER_VERTICAL);
        levelValue = value(c, p, LevelText.LEVEL_LONGEST, Gravity.END);
        levelPart.addView(caption(c, p, "Level"), wrap());
        levelPart.addView(levelValue, gap(c, 4));
        View spacer = new View(c);
        LayoutParams sp = new LayoutParams(0, 1, 1);
        sp.leftMargin = Ui.dp(c, 12);
        levelPart.addView(spacer, sp);
        peakValue = value(c, p, LevelText.PEAK_LONGEST, Gravity.END);
        levelPart.addView(caption(c, p, "Peak"), wrap());
        levelPart.addView(peakValue, gap(c, 4));
        final LinearLayout clipPart = new LinearLayout(c);
        clipPart.setOrientation(HORIZONTAL);
        clipPart.setGravity(Gravity.CENTER_VERTICAL);
        clipCount = value(c, p, "99,999", Gravity.END);
        clippedCaption = caption(c, p, UiWords.CLIPPED_BLOCKS);
        clipPart.addView(clippedCaption, wrap());
        clipPart.addView(clipCount, gap(c, 4));
        final int clipGap = Ui.dp(c, 12), lineGap = Ui.dp(c, 2);
        LinearLayout head = new LinearLayout(c) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                if (MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED) {
                    final int free = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight();
                    final int any = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
                    levelPart.measure(any, any);
                    clipPart.measure(any, any);
                    final boolean oneLine = levelPart.getMeasuredWidth() + clipGap + clipPart.getMeasuredWidth() <= free;
                    final LayoutParams lp = (LayoutParams) levelPart.getLayoutParams(), cp = (LayoutParams) clipPart.getLayoutParams();
                    setOrientation(oneLine ? HORIZONTAL : VERTICAL);
                    lp.width = oneLine ? 0 : ViewGroup.LayoutParams.MATCH_PARENT;
                    lp.weight = oneLine ? 1 : 0;
                    cp.leftMargin = oneLine ? clipGap : 0;
                    cp.topMargin = oneLine ? 0 : lineGap;
                    cp.gravity = oneLine ? Gravity.CENTER_VERTICAL : Gravity.END;
                }
                super.onMeasure(widthSpec, heightSpec);
            }
        };
        head.setOrientation(HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(levelPart, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        head.addView(clipPart, wrap());
        addView(head, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // ---- the bar and the CLIP box
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        bar = new LevelBar(c, p);
        LayoutParams bp = new LayoutParams(0, Ui.dp(c, ROW_DP), 1);
        bp.rightMargin = Ui.dp(c, Ui.S1);
        row.addView(bar, bp);
        lampOff = Ui.box(c, p.tile, p.outline, 1, Ui.CONTROL_RADIUS);
        lampHold = Ui.box(c, blend(p.warn, p.surface, 0.30f), p.warn, 1, Ui.CONTROL_RADIUS);   // the lighter red
        lampBright = Ui.box(c, p.warn, p.warn, 0, Ui.CONTROL_RADIUS);
        lampOffRed = Ui.box(c, p.tile, p.warn, 2, Ui.CONTROL_RADIUS);                           // clipped buffers counted: red outline stays
        lampHoldRed = Ui.box(c, blend(p.warn, p.surface, 0.30f), p.warn, 2, Ui.CONTROL_RADIUS);
        lamp = Ui.text(c, p, "CLIP", 13, true, p.textSecondary);
        lamp.setGravity(Gravity.CENTER);
        lamp.setIncludeFontPadding(false);
        Ui.capToBox(lamp, ROW_DP);
        lamp.setBackground(lampOff);
        lamp.setClickable(true);
        Ui.keys(lamp, p);
        speakLight();
        lamp.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { tapped(); } });
        // the hold's fill, over this light's own hold time
        final View.OnTouchListener fill = HoldFill.watcher(lamp, p.accent, Ui.dp(c, Ui.CONTROL_RADIUS), HOLD_MS,
                HoldFill.whole(lamp, new HoldFill.Armed() { @Override public boolean now() { return lamp.isEnabled(); } }));
        lamp.setOnTouchListener(new View.OnTouchListener() {
            private final Runnable fire = new Runnable() { @Override public void run() { holdFired = true; lamp.setPressed(false); held(); } };
            @Override public boolean onTouch(View v, MotionEvent e) {
                fill.onTouch(v, e);
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN: holdFired = false; handler.postDelayed(fire, HOLD_MS); return false;
                    case MotionEvent.ACTION_UP: handler.removeCallbacks(fire); return holdFired;   // a hold that fired swallows the tap
                    case MotionEvent.ACTION_CANCEL: handler.removeCallbacks(fire); return false;
                    default: return false;
                }
            }
        });
        row.addView(lamp, new LayoutParams(Ui.dp(c, SIDE_DP), Ui.dp(c, ROW_DP)));
        LayoutParams rp = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rp.topMargin = Ui.dp(c, 3);
        addView(row, rp);

        if (main) buildVolume(c, p);

        noteView = Ui.text(c, p, "", Ui.DETAIL, false, p.textSecondary);
        noteView.setVisibility(GONE);
        LayoutParams np = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        np.topMargin = Ui.dp(c, 2);
        addView(noteView, np);
        showLevel(0, false);
        showPeak();
        clipCount.showNow("0");
    }

    private static LayoutParams wrap() { return new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT); }

    private static LayoutParams gap(Context c, int dp) {
        LayoutParams p = wrap();
        p.leftMargin = Ui.dp(c, dp);
        return p;
    }

    private static TextView caption(Context c, Palette p, String s) {
        TextView t = Ui.text(c, p, s, Ui.CAPTION, false, p.textSecondary);
        Look.tileCaption(t);
        t.setSingleLine(true);
        return t;
    }

    /** A value of the text line: equal-width digits, bold, right aligned, with the room of its longest form. */
    private static StableValueText value(Context c, Palette p, String longest, int gravity) {
        StableValueText t = new StableValueText(c, 12, p.text);
        SteadyText.steady(t);
        t.setSingleLine(true);
        t.setGravity(gravity);
        SteadyText.reserveWidth(t, longest);
        return t;
    }

    /** The compact volume control: a slim slider under the bar and its read-out under the CLIP box, same columns as above. */
    private void buildVolume(Context c, Palette p) {
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        volume = new SeekBar(c);
        Ui.seekBar(volume, p);
        volume.setMax(SynthMidiRoute.VOLUME_MAX);
        volume.setPadding(Ui.dp(c, 8), 0, Ui.dp(c, 8), 0);
        volume.setContentDescription("Synth volume");
        LayoutParams vp = new LayoutParams(0, Ui.dp(c, 32), 1);
        vp.rightMargin = Ui.dp(c, Ui.S1);
        vp.leftMargin = -Ui.dp(c, 8);   // the track starts under the bar's left end (the thumb's own padding sits outside)
        row.addView(volume, vp);
        volumeText = Ui.text(c, p, "", Ui.CAPTION, true, p.textSecondary);
        SteadyText.steady(volumeText);
        volumeText.setSingleLine(true);
        volumeText.setGravity(Gravity.CENTER);
        SteadyText.reserveWidth(volumeText, "Vol 200 %");
        if (volumeText.getMinWidth() < Ui.dp(c, SIDE_DP)) volumeText.setMinWidth(Ui.dp(c, SIDE_DP));   // wider at a larger text size, so the % sign stays
        row.addView(volumeText, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        addView(row, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        volumeRow = row;
        showVolume(100);
        volume.setProgress(100);
        volume.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int value, boolean fromUser) {
                showVolume(value);
                if (fromUser) { lastVolume = value; SynthMidiRoute.setVolume(value); cleared(); limitPeakDb = 0; }   // the slider changes the volume: every meter statistic restarts
                if (fromUser && !volumeTracking) kept();   // moved by keys or a screen reader: no touch ends it
            }
            private void kept() {   // remembered, like the slider of the Synth settings page
                SynthRestore.save(getContext());
                if (listener != null) listener.volumeChanged(lastVolume);
            }
            @Override public void onStartTrackingTouch(SeekBar s) { volumeTracking = true; }
            @Override public void onStopTrackingTouch(SeekBar s) {
                volumeTracking = false;
                kept();
            }
        });
    }

    private void showVolume(int percent) {
        String s = "Vol " + percent + " %";
        if (!s.contentEquals(volumeText.getText())) volumeText.setText(s);
    }

    void setOnVolumeChanged(OnVolumeChanged l) { listener = l; }

    /** Mixes {@code over} into {@code base} by {@code amount} (0 to 1), opaque. */
    static int blend(int over, int base, float amount) {
        int r = Math.round(((over >> 16) & 255) * amount + ((base >> 16) & 255) * (1 - amount));
        int g = Math.round(((over >> 8) & 255) * amount + ((base >> 8) & 255) * (1 - amount));
        int b = Math.round((over & 255) * amount + (base & 255) * (1 - amount));
        return 0xFF000000 | (r << 16) | (g << 8) | b;
    }

    private void cleared() {
        light.cleared();
        peak.clear();
    }

    /** A tap: lowers the volume so the highest clipped level fits. */
    private void tapped() {
        if (external) { note = "The volume is set in the MIDIBottleneck Synth app."; return; }   // (shown at the next refresh)
        int v = SynthMidiRoute.fixClipping();
        // the tap changes the volume, and a volume change resets every meter statistic (the synth restarted its counters; Level, Peak, the light and the limit peak restart here).
        if (v >= 0) { cleared(); limitPeakDb = 0; }
        if (v >= 0) {
            note = "Volume lowered to " + v + " % (estimate). Tap again if it still clips.";
            SynthRestore.save(getContext());
            if (listener != null) listener.volumeChanged(v);
        } else if (v == -1) {
            note = "";   // nothing had clipped: the volume stays, the counter is cleared, and nothing needs saying
        } else {
            note = "The synth is not running.";
        }
        update();
    }

    /** Holding CLIP for over a second: raises a too-quiet volume when nothing has clipped (else it does what a tap does). */
    private void held() {
        if (external) { tapped(); return; }
        int[] m = SynthMidiRoute.meter();
        if (m == null) { note = "The synth is not running."; update(); return; }
        int[] now = SynthMidiRoute.settings();
        int volumeNow = now[0];
        // Limiter on: the level and the peak are the height before the limiter, so "nothing limited" replaces "nothing clipped".
        boolean limiterOn = now.length > 8 && now[8] != 0;
        long[] st = SynthMidiRoute.statistics();
        long limitedBlocks = st != null && st.length > SynthMidiRoute.STAT_LIMITED_BLOCKS ? st[SynthMidiRoute.STAT_LIMITED_BLOCKS] : 0;
        if (limiterOn ? limitedBlocks > 0 : m[1] > 0) { tapped(); return; }
        int v = LevelText.normalizedVolume(volumeNow, peak.max(), SynthMidiRoute.VOLUME_MAX);
        if (v < 0) {
            note = "Play something first: the volume is raised to fit the loudest level heard.";
        } else if (v <= volumeNow) {
            note = "The loudest level is already near 0 dB; the volume stays.";
        } else {
            SynthMidiRoute.setVolume(v);
            SynthRestore.save(getContext());
            cleared(); limitPeakDb = 0;   // a volume change resets every meter statistic
            note = "Volume raised to " + v + " % (estimate): the loudest level so far would now just reach 0 dB.";
            if (listener != null) listener.volumeChanged(v);
        }
        update();
    }

    /** Reads the meter and redraws; once per screen refresh. */
    void update() { update(SynthMidiRoute.statistics(), SynthMidiRoute.meter(), SynthMidiRoute.settings()); }

    /**
     * Redraws from numbers already read (the synth tab reads them once for everything it shows).
     * @param st {@link SynthMidiRoute#statistics()}, or null when the synth is not open
     * @param m {@link SynthMidiRoute#meter()}, or null when the synth is not open
     * @param settings {@link SynthMidiRoute#settings()}
     */
    void update(long[] st, int[] m, int[] settings) {
        double now = 0, clipEstimate = 0;
        boolean limiter = settings != null && settings.length > 8 && settings[8] != 0;
        if (settings != null && settings.length > 0) {   // the volume changed in any way (number box, reset, restore): every meter statistic restarts
            if (seenVolume >= 0 && settings[0] != seenVolume) { cleared(); limitPeakDb = 0; }
            seenVolume = settings[0];
        }
        if (m != null) {
            now = st != null && st.length > SynthMidiRoute.STAT_CLIP_LEVEL_MILLI ? st[SynthMidiRoute.STAT_PEAK] / 32768.0 : m[0] / 100.0;
            clipEstimate = st != null && st.length > SynthMidiRoute.STAT_CLIP_LEVEL_MILLI ? st[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] / 1000.0 : 0;
        }
        long limited = st != null && st.length > SynthMidiRoute.STAT_LIMITED_BLOCKS ? st[SynthMidiRoute.STAT_LIMITED_BLOCKS] : 0;
        setLimiterMode(limiter);
        // with the limiter on, the pre-limiter level above full scale is what the limiter takes away
        render(m != null, now, clipEstimate, limiter ? limited : (m == null ? 0 : m[1]), settings, limiter && clipEstimate > 1.0 ? 20.0 * Math.log10(clipEstimate) : 0);
    }

    /** Switches the captions between the clip and the limiter readings. */
    private void setLimiterMode(boolean on) {
        if (on == limiterMode) return;
        limiterMode = on;
        limitPeakDb = 0;
        light.step(-1, System.currentTimeMillis());
        lamp.setText(on ? "LIMIT" : "CLIP");
        speakLight();
        clippedCaption.setText(external && fm == null ? UiWords.CLIPPED_BLOCKS : (on ? UiWords.LIMITED_BLOCKS : UiWords.CLIPPED_BLOCKS));   // (the companion counts clipped blocks only)
    }

    /** True for the BASSMIDI tab: the volume, the limiter and the clipping live in the other app, so CLIP only reports and the volume slider is hidden. */
    void setExternal(boolean on) {
        if (on != external) { cleared(); limitPeakDb = 0; }   // another synth: its Peak and light must not begin with those of the one before
        external = on;
        speakLight();
        if (volumeRow != null) volumeRow.setVisibility(on ? GONE : VISIBLE);
    }

    /**
     * the meter of the FM page. Its light cannot be tapped: the FM Volume comes after the limiter, so lowering it
     * would not end what the light shows. A screen reader meets the whole meter as one item and hears its figures when it asks
     * for them; they are not announced while they change.
     */
    void showOnly() {
        external = true;
        fm = new FmMeter(null);
        lamp.setOnClickListener(null);
        lamp.setOnTouchListener(null);
        lamp.setClickable(false);
        lamp.setFocusable(false);
        for (int i = 0; i < getChildCount(); i++) getChildAt(i).setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setContentDescription(fm.spoken(shown > ClipLight.OFF));
            }
        });
    }

    /** Shows one reading of the FM synth; true when the bar or the light changed. */
    boolean updateFm(FmMeter m) {
        fm = m;
        final long movesBefore = moves;
        final int lightBefore = shown;
        setLimiterMode(m.limiter);
        peakResetsSeen = peakResets;
        peak.clear();
        peak.add(m.peak);             // the synth keeps the highest level itself
        if (m.over == 0) light.cleared();   // after a reset the light goes out at once
        render(m.running, m.level, 0, m.over, null, 0);
        return moves != movesBefore || shown != lightBefore;
    }

    /**
     * The meter for a synth that reports its level in another app (the BASSMIDI companion). Nothing is estimated here:
     * {@code outLevel} is the highest sample of its final output in this interval (share of full scale, 1.0 = 0 dB), {@code preLimiter}
     * the highest sample before its limiter (above 1.0 = it would have clipped), {@code clippedBlocks} its own count.
     * {@code available} false (no fresh status) shows "--".
     */
    void updateExternal(boolean available, double outLevel, double preLimiter, long clippedBlocks) {
        updateExternal(available, outLevel, preLimiter, clippedBlocks, false, 0);
    }

    /** The same, with the companion's limiter (P16): on, and how much it turns down now (dB). */
    void updateExternal(boolean available, double outLevel, double preLimiter, long clippedBlocks, boolean limiterOn, double limiterDb) {
        setLimiterMode(limiterOn);
        double amount = !limiterOn ? 0 : (limiterDb > 0 ? limiterDb : (preLimiter > 1.0 ? 20.0 * Math.log10(preLimiter) : 0));
        render(available, outLevel, preLimiter > 1.0 ? preLimiter : 0, clippedBlocks, null, amount);
    }

    /** (decided "A."): how many times "Reset statistics" was pressed; every meter clears its Peak when this changed. Main thread only. */
    private static int peakResets;
    /** how many times a level bar moved (a page that rests while nothing changes reads it; main thread only). */
    static long moves;
    private int peakResetsSeen;
    private double lastClip, clipAtReset;   // Sonivox's highest clipped level: the last one seen, and the one at Reset statistics

    /** The meters that exist now (main thread only; a meter that is gone drops out by itself). */
    private static final java.util.Map<ClipMeterView, Boolean> meters = new java.util.WeakHashMap<ClipMeterView, Boolean>();

    /**
     * "Reset statistics" also clears the Peak level of every level meter (Sonivox and the MIDIBottleneck Synth app's): at once on the
     * meters that exist (also when nothing plays and the meters are not refreshed), and on any other at its next refresh.
     */
    static void resetPeaks() {
        peakResets++;
        for (ClipMeterView m : new java.util.ArrayList<ClipMeterView>(meters.keySet())) {
            m.peakResetsSeen = peakResets;
            m.peak.clear();
            m.limitPeakDb = 0;
            m.clipAtReset = m.lastClip;
            m.showPeak();
        }
    }

    private void render(boolean running, double now, double clipEstimate, long clippedCount, int[] settings, double limitDb) {
        if (peakResetsSeen != peakResets) { peakResetsSeen = peakResets; peak.clear(); limitPeakDb = 0; clipAtReset = lastClip; }
        int state = light.step(!running ? -1 : clippedCount, System.currentTimeMillis());
        boolean peakCounts = true;   // false = the clip figures are older than the last Reset statistics (Level still shows them)
        if (running) {
            if (clipEstimate <= 1.0) clipEstimate = 0;
            if (!external) {
                // Sonivox reports the highest clipped level since its own figures started; after Reset statistics only a
                // higher one counts for Peak (it would otherwise bring the old Peak straight back)
                lastClip = clipEstimate;
                if (clipEstimate < clipAtReset) clipAtReset = 0;            // the synth started its figures again
                else if (clipEstimate > 0 && clipEstimate <= clipAtReset) peakCounts = false;
            }
            if (state == ClipLight.BRIGHT && clipEstimate > 0) now = clipEstimate;   // the level the clipped buffer would have reached
            peak.add(peakCounts ? Math.max(now, clipEstimate) : now);   // after a reset: the highest Level shown since then
        } else {
            peak.clear();
        }
        final double limitNow = external ? limitDb : ClipLight.limitNow(state, now, limitDb);   // Sonivox gives the highest since its figures started, not the present one
        bar.set(!running ? 0 : Math.min(100, (int) Math.round(Math.min(1.0, now) * 100)));
        if (limiterMode && running && limitDb > 0.05 && peakCounts) limitPeakDb = Math.max(limitPeakDb, limitDb);
        if (limiterMode && running && limitNow > 0.05) {   // the limiter works: Level and Peak show how much (positive dB)
            levelValue.show(String.format(java.util.Locale.US, "+%.1f dB", limitNow));
            if (!levelRed) { levelRed = true; levelValue.setTextColor(pal.warn); }
        } else {
            showLevel(now, !running);
        }
        if (limiterMode && limitPeakDb > 0.05) {
            peakValue.show(String.format(java.util.Locale.US, "+%.1f dB", limitPeakDb));
            peakValue.setTextColor(pal.warn);
        } else {
            showPeak();
        }
        String clipped = !running ? "--" : String.format(java.util.Locale.US, "%,d", clippedCount);
        clipCount.show(clipped);
        if (!note.contentEquals(noteView.getText())) { noteView.setText(note); noteView.setVisibility(note.isEmpty() ? GONE : VISIBLE); }
        if (volume != null && !volumeTracking) {
            if (settings != null && settings.length > 0) {
                lastVolume = settings[0];
                if (volume.getProgress() != settings[0]) volume.setProgress(Math.max(0, Math.min(SynthMidiRoute.VOLUME_MAX, settings[0])));
            }
        }
        boolean outline = running && clippedCount > 0;
        if (state == shown && outline == shownOutline) return;
        shown = state;
        shownOutline = outline;
        speakLight();
        Drawable d = state == ClipLight.BRIGHT ? lampBright : (state == ClipLight.HOLD ? (outline ? lampHoldRed : lampHold) : (outline ? lampOffRed : lampOff));
        lamp.setBackground(d);
        lamp.setTextColor(state == ClipLight.BRIGHT ? (pal.dark ? pal.background : 0xFFFFFFFF) : (state == ClipLight.HOLD ? pal.text : (outline ? pal.warn : pal.textSecondary)));
    }

    private void speakLight() {
        final String s = ClipLight.spoken(limiterMode, external, Math.max(ClipLight.OFF, shown), shownOutline);
        if (!s.contentEquals(lamp.getContentDescription() == null ? "" : lamp.getContentDescription())) lamp.setContentDescription(s);
    }

    private void showLevel(double fraction, boolean off) {
        String s = off ? "-- dB" : LevelText.level(fraction);
        levelValue.show(s);
        boolean red = !off && LevelText.over(fraction);
        if (red != levelRed) { levelRed = red; levelValue.setTextColor(red ? pal.warn : pal.text); }
    }

    private void showPeak() {
        String s = LevelText.peak(peak.max());
        peakValue.show(s);
        peakValue.setTextColor(LevelText.over(peak.max()) ? pal.warn : pal.text);
    }

    /** The level bar: a rounded track and, up to the level, a green to amber to red fill whose colours stay where they are. */
    private static final class LevelBar extends View {
        private final Paint track = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF(), part = new RectF();
        private final boolean dark;
        private final float density;
        private int peak, shaderWidth = -1;

        LevelBar(Context c, Palette p) {
            super(c);
            dark = p.dark;
            density = c.getResources().getDisplayMetrics().density;
            track.setColor(p.track);
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeWidth(Math.max(1f, density));
            line.setColor(p.outline);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        void set(int percent) {
            percent = Math.max(0, Math.min(100, percent));
            if (percent == peak) return;
            peak = percent;
            moves++;
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float half = line.getStrokeWidth() / 2f, radius = Ui.CONTROL_RADIUS * density;
            box.set(half, half, getWidth() - half, getHeight() - half);
            canvas.drawRoundRect(box, radius, radius, track);
            if (shaderWidth != getWidth()) {
                shaderWidth = getWidth();
                fill.setShader(new LinearGradient(box.left, 0, box.right, 0, MeterColors.levelColors(dark), MeterColors.levelStops(), Shader.TileMode.CLAMP));
            }
            float w = box.width() * peak / 100f;
            if (w > 0.5f) {
                part.set(box.left, box.top, box.left + w, box.bottom);
                canvas.save();
                canvas.clipRect(part);
                canvas.drawRoundRect(box, radius, radius, fill);
                canvas.restore();
            }
            canvas.drawRoundRect(box, radius, radius, line);
        }
    }
}
