package org.midibottleneck.player;

import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.CheckBox;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import org.midibottleneck.core.route.SynthMidiRoute;
import org.midibottleneck.words.UiWords;

/**
 * The content of the one synth tab (P15, Step 3): the settings and the statistics of the synth that is the output, merged.
 * One class for both synths; {@link #setKind} picks the layout (Sonivox, or BASSMIDI, or "no synth" which shows the Sonivox
 * settings, kept for when it is chosen). Plain framework views built in code, like the rest of the app; it is a column that
 * the host puts in its scroll view (the main screen's synth tab, or {@link SynthSettingsActivity} as a page of its own).
 *
 * Top to bottom (Sonivox): the two sound bank buttons and the bank in use; the level meter ({@link ClipMeterView}, with CLIP and
 * the volume under it); the Limiter switch; the rendering time (the most important figure, in big boxes); the groups QUEUE,
 * VOICES, LOAD and SOUND; an alert strip (rare counters that went wrong, so a closed fold never hides them); and at the
 * bottom "Show details" with "Advanced..." beside it. Boxes you can change are in the colours of the bottom buttons
 * ({@link EditableValueBox}); statistics-only boxes keep the quiet tile look. Every change applies at once through the static
 * setters of {@link SynthMidiRoute} and is remembered ({@link SynthRestore}).
 *
 * Values that change length never push a neighbour: the boxes are weighted columns, values have equal-width digits and keep
 * the height they once needed ({@link SteadyText}). The page redraws from {@link #update()}, which the host calls once per
 * screen refresh while the tab is shown (about five times a second is plenty; the level meter wants ten).
 */
final class SynthTabView extends LinearLayout {
    /** The request code the host uses for the sound bank picker; its result goes to {@link #bankPicked}. */
    static final int REQUEST_DLS = 41;

    /** What the host does for the tab. */
    interface Host {
        /** Starts the system file picker with {@link #REQUEST_DLS} (ACTION_OPEN_DOCUMENT, every file selectable, persistable). */
        void pickBank();
        /** Opens the BASSMIDI Synth app; null/ignored when it is not installed. */
        void openCompanion();
        /** The page's focusable root: takes the focus when typing in a box ends. */
        View home();
    }

    /** Where the Sonivox numbers come from: the real synth in the app, sample numbers in the picture build. */
    interface Feed {
        long[] stats();
        int[] meter();
        int[] settings();
        String dlsName();
    }

    /** Where the BASSMIDI figures come from: {@code SynthTabText.bass(companion.synthModel())} of the companion link. */
    interface BassSource {
        SynthTabModel model();
    }

    static final Feed LIVE = new Feed() {
        @Override public long[] stats() { return SynthMidiRoute.statistics(); }
        @Override public int[] meter() { return SynthMidiRoute.meter(); }
        @Override public int[] settings() { return SynthMidiRoute.settings(); }
        @Override public String dlsName() { return SynthMidiRoute.dlsName(); }
    };

    private static boolean detailsOpen;   // kept for the run of the app only

    /**
     * P16: the synth's statistics start afresh on Reset statistics (Live), on a new playback and on a seek, like Live's; one
     * baseline for every view of them (this tab, the Live summary, the Setup copy). See {@link SynthStatsReset}.
     */
    static final SynthStatsReset RESET = new SynthStatsReset();

    /** Starts the synth figures afresh (both synths). */
    static void resetStatistics() {
        // (review P2-2): the built-in synth restarts its own worst-call figures too, so Slowest block is the worst since now
        RESET.reset(SynthMidiRoute.restartWorstRender());
        RESET.resetBass(); CompanionSynthModel.resetStatistics();
    }

    private final Palette pal;
    private final Host host;
    private Feed feed = LIVE;
    private BassSource bassSource;
    private int kind = SynthTab.NONE;
    private int builtKind = -1;
    private String builtSignature = "";

    // fixed parts
    private final LinearLayout bankRow, body;
    private final Button loadButton, builtInButton, companionButton;
    private final TextView soundLine, soundError, message, startNote, bassNote, alerts;
    private final ClipMeterView meter;
    private final LinearLayout limiterRow;
    // the top part in one order: meter, Volume, Limiter (leftTop), then the sound bank (rightTop); landscape puts them side by side
    private final LinearLayout topRow, leftTop, rightTop;
    private final TextView volumeLine;   // BASSMIDI: volume and Limiter, read-only, under the meter
    private final CheckBox limiterSwitch;   // P16: every toggle is a checkbox
    private final Button detailsButton, advancedButton;
    private final LinearLayout detailsBox;
    private boolean applying, lastBusy, kindApplied;
    // (decision 12): the status line, what decides it, what it shows now (its outlines), and whether the song plays
    private final StatusLineView statusView;
    private final TextView outputLine;   // why nothing can be heard after a failed restart of the Sonivox output; gone while the sound works
    private String outputLineText = "";
    private final SynthStatusLine status = new SynthStatusLine();
    private SynthStatusLine.Shown statusShown;
    private static final SynthStatusLine.Reading STOPPED_READING = new SynthStatusLine.Reading();   // a synth is chosen but not running (stopped or paused): the line says "Stopped"
    static { STOPPED_READING.known = true; }
    private static final SynthStatusLine.Reading ENDED_READING = new SynthStatusLine.Reading();   // the synth ended in a failed restart: no figures, no sound
    static { ENDED_READING.known = true; ENDED_READING.outputLost = true; }
    private boolean playing;
    private final Map<String, Integer> outlineShown = new HashMap<String, Integer>();

    // parts built from a model
    private final Map<String, View[]> cellViews = new HashMap<String, View[]>();   // id -> { root, caption, value } (statistics) or { box } (editable)
    private final Map<String, Boolean> problemShown = new HashMap<String, Boolean>();
    private final Map<String, Boolean> heldShown = new HashMap<String, Boolean>();   // the tint of a box while the player is held
    /** the details' parts: title -> { heading, list of lines }; a part the user opened or closed keeps that for the app's run. */
    private final Map<String, View[]> partViews = new HashMap<String, View[]>();
    private static final Map<String, Boolean> partChoice = new HashMap<String, Boolean>();
    /** the page's rows in build order (a row whose boxes are all hidden for now is hidden too). */
    private final List<LinearLayout> pageRows = new ArrayList<LinearLayout>();
    private final List<EditableValueBox> editors = new ArrayList<EditableValueBox>();
    private SynthTabModel lastModel;
    private int tick;

    SynthTabView(Context c, Palette p, Host h) {
        super(c);
        pal = p;
        host = h;
        setOrientation(VERTICAL);
        setPadding(Ui.dp(c, Ui.S2), Ui.dp(c, Ui.S1), Ui.dp(c, Ui.S2), Ui.dp(c, Ui.S2));

        // ---- (decision 12): the one-line status at the very top (see SynthStatusLine); its space is kept while a synth is
        // the output, so Play, Pause and a change of state never move the page
        statusView = new StatusLineView(c, p);
        statusView.setVisibility(GONE);
        LayoutParams slp = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        slp.bottomMargin = Ui.dp(c, Ui.S1);
        addView(statusView, slp);
        outputLine = Ui.text(c, p, "", Ui.DETAIL, true, p.warn);
        outputLine.setVisibility(GONE);
        outputLine.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE);
        addView(outputLine, top(c, 2));

        topRow = new LinearLayout(c);
        topRow.setOrientation(VERTICAL);
        leftTop = new LinearLayout(c);
        leftTop.setOrientation(VERTICAL);
        rightTop = new LinearLayout(c);
        rightTop.setOrientation(VERTICAL);
        topRow.addView(leftTop, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        topRow.addView(rightTop, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // ---- the sound bank buttons (Sonivox) or the button to the MIDIBottleneck Synth app; below the Limiter
        bankRow = new LinearLayout(c);
        bankRow.setOrientation(HORIZONTAL);
        bankRow.setBaselineAligned(false);   // at a larger text size one label takes two lines: both buttons get that height, neither is cut off
        loadButton = button(c, "Open soundfont...");   // "Open soundfont..." on all platforms)
        loadButton.setContentDescription("Open a soundfont (DLS or SF2): choose one of the recent ones or open a file");
        loadButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { showBankDialog(); } });
        builtInButton = button(c, "Built-in sounds");
        builtInButton.setContentDescription("Use the built-in sounds");
        builtInButton.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) {
                SynthMidiRoute.useBuiltInSounds();
                DlsLoader.forgetCurrent(getContext());
                WAITING.clear();
                showProblem("");
                showBank();
            }
        });
        companionButton = button(c, "BASSMIDI settings / Open app");
        companionButton.setContentDescription("BASSMIDI settings: opens the MIDIBottleneck Synth app");
        companionButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { host.openCompanion(); } });
        bankRow.addView(loadButton, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        LayoutParams second = new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
        second.leftMargin = Ui.dp(c, Ui.S1);
        bankRow.addView(builtInButton, second);
        bankRow.addView(companionButton, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        rightTop.addView(bankRow, top(c, Ui.S2));
        soundLine = Ui.text(c, p, "", Ui.DETAIL, false, p.textSecondary);
        soundLine.setSingleLine(true);
        soundLine.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        rightTop.addView(soundLine, top(c, 4));
        soundError = Ui.text(c, p, "", Ui.DETAIL, true, p.warn);
        soundError.setVisibility(GONE);
        rightTop.addView(soundError, top(c, 2));

        // ---- level meter, with CLIP and the volume under it
        meter = new ClipMeterView(c, p, true);
        meter.setOnVolumeChanged(new ClipMeterView.OnVolumeChanged() {
            @Override public void volumeChanged(int percent) { /* the meter shows and saves the volume itself */ }
        });
        leftTop.addView(meter, top(c, Ui.S2));
        bassNote = Ui.text(c, p, "The MIDIBottleneck Synth app does not report its level yet.", Ui.DETAIL, false, p.textSecondary);   // slot: level.*
        leftTop.addView(bassNote, top(c, 2));
        volumeLine = Ui.text(c, p, "", Ui.DETAIL, false, p.textSecondary);
        leftTop.addView(volumeLine, top(c, 2));

        // ---- Limiter
        limiterRow = new LinearLayout(c);
        limiterRow.setOrientation(HORIZONTAL);
        limiterRow.setGravity(Gravity.CENTER_VERTICAL);
        limiterSwitch = new CheckBox(c);
        limiterSwitch.setText("Limiter");
        limiterSwitch.setTextSize(Ui.LABEL);
        Ui.checkBox(limiterSwitch, p);
        limiterSwitch.setMinHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        limiterSwitch.setMinimumHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        limiterSwitch.setContentDescription("Limiter: turns loud passages down smoothly instead of clipping them");
        limiterSwitch.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) {
                if (applying) return;
                SynthMidiRoute.setLimiterOn(on);
                SynthRestore.save(getContext());
            }
        });
        limiterRow.addView(limiterSwitch, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        leftTop.addView(limiterRow, top(c, 2));
        addView(topRow, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        message = Ui.text(c, p, "", Ui.DETAIL, false, p.textSecondary);
        addView(message, top(c, Ui.S1));

        // ---- the groups (built from the first model)
        body = new LinearLayout(c);
        body.setOrientation(VERTICAL);
        addView(body, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        alerts = Ui.text(c, p, "", Ui.DETAIL, true, p.warn);
        alerts.setBackground(Ui.box(c, p.tile, p.warn, 2, Ui.CONTROL_RADIUS));
        alerts.setPadding(Ui.dp(c, 12), Ui.dp(c, Ui.S1), Ui.dp(c, 12), Ui.dp(c, Ui.S1));
        alerts.setVisibility(GONE);
        addView(alerts, top(c, Ui.S2));

        // ---- bottom: Show details and Advanced...
        LinearLayout bottom = new LinearLayout(c);
        bottom.setOrientation(HORIZONTAL);
        detailsButton = button(c, "");
        detailsButton.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) { detailsOpen = !detailsOpen; showDetailsState(); appliedModel = null; if (lastModel != null) applyModel(lastModel);
                if (detailsOpen) reveal(detailsButton, detailsBox); }
        });
        advancedButton = button(c, "Advanced...");
        advancedButton.setContentDescription("Advanced settings of the synth: event timing (Even or Bursts), keep up under heavy load, reset");
        advancedButton.setOnClickListener(new OnClickListener() { @Override public void onClick(View v) { showAdvanced(); } });
        // "Show details (2 to check)" may need two lines on a narrow phone: both buttons as tall as the taller one,
        // the two lines inside it (it was baseline-aligned, so it sat lower than "Advanced..." and its second line was cut)
        bottom.setBaselineAligned(false);
        detailsButton.setPadding(detailsButton.getPaddingLeft(), Ui.dp(c, 4), detailsButton.getPaddingRight(), Ui.dp(c, 4));
        bottom.addView(detailsButton, new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        LayoutParams adv = new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
        adv.leftMargin = Ui.dp(c, Ui.S1);
        bottom.addView(advancedButton, adv);
        addView(bottom, top(c, Ui.S2));
        detailsBox = new LinearLayout(c);
        detailsBox.setOrientation(VERTICAL);
        addView(detailsBox, top(c, Ui.S1));
        // "Press Play to start it" goes away at the first Play: it is the last line of the tab, so nothing on the page moves then
        startNote = Ui.text(c, p, "", Ui.DETAIL, false, p.textSecondary);
        addView(startNote, top(c, Ui.S1));
        showDetailsState();
        try { compact = SynthHooks.compactView(c); } catch (RuntimeException e) { compact = false; }   // remembered choice, default off
        setKind(SynthTab.NONE);
    }

    // ------------------------------------------------------------------------------------------------ small helpers

    private static LayoutParams top(Context c, int dp) {
        LayoutParams p = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.topMargin = Ui.dp(c, dp);
        return p;
    }

    private Button button(Context c, String s) {
        Button b = new Button(c);
        b.setText(s);
        Ui.compactButton(b, pal, false);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        return b;
    }

    /**
     * after a tap that opened `body` below `from`, the page scrolls until the opened part is in view. At the end of the page
     * "Show details" changed only its own word: what it had opened lay below the edge of the screen. (An open part has its place only
     * after the next layout, so this runs after it.)
     */
    private void reveal(final View from, final View body) {
        post(new Runnable() {
            @Override public void run() {
                android.view.ViewParent up = getParent();
                while (up != null && !(up instanceof ScrollView)) up = up.getParent();
                if (up == null || body.getVisibility() != VISIBLE) return;
                final ScrollView page = (ScrollView) up;
                final android.graphics.Rect a = new android.graphics.Rect(0, 0, from.getWidth(), from.getHeight()), b = new android.graphics.Rect(0, 0, body.getWidth(), body.getHeight());
                page.offsetDescendantRectToMyCoords(from, a);
                page.offsetDescendantRectToMyCoords(body, b);
                final int by = Reveal.by(a.top, b.bottom, page.getScrollY(), page.getHeight(), Ui.dp(ctx(), Ui.S1));
                if (by > 0) page.smoothScrollBy(0, by);
            }
        });
    }

    private int detailsProblems;

    private void showDetailsState() {
        String label = detailsOpen ? "Hide details" : (detailsProblems > 0 ? "Show details (" + detailsProblems + " to check)" : "Show details");
        if (!label.contentEquals(detailsButton.getText())) detailsButton.setText(label);
        detailsButton.setTextColor(!detailsOpen && detailsProblems > 0 ? pal.warn : pal.accentText);
        detailsButton.setContentDescription(detailsOpen ? "Hide the details of the synth statistics" : "Show the details of the synth statistics");
        detailsBox.setVisibility(detailsOpen ? VISIBLE : GONE);
    }

    private Context ctx() { return getContext(); }

    // ------------------------------------------------------------------------------------------------ what the host sets

    /** Chooses the layout: {@link SynthTab#SONIVOX}, {@link SynthTab#BASSMIDI}, or {@link SynthTab#NONE} (no synth is the output). */
    void setKind(int k) {
        if (k == kind && kindApplied) return;
        kindApplied = true;
        kind = k;
        boolean bass = k == SynthTab.BASSMIDI;
        bankRow.setVisibility(VISIBLE);
        loadButton.setVisibility(bass ? GONE : VISIBLE);
        builtInButton.setVisibility(bass ? GONE : VISIBLE);
        companionButton.setVisibility(bass ? VISIBLE : GONE);
        bassNote.setVisibility(bass ? VISIBLE : GONE);
        volumeLine.setVisibility(bass && !volumeLine.getText().toString().isEmpty() ? VISIBLE : GONE);
        meter.setExternal(bass);   // BASSMIDI: the volume lives in the other app, CLIP only reports
        limiterRow.setVisibility(bass ? GONE : VISIBLE);
        statusView.setVisibility(k == SynthTab.NONE ? GONE : VISIBLE);   // no synth, no line
        showBank();
    }

    /** the song is playing now (the status line shows only then; paused or stopped it is empty, its space kept). */
    void setPlaying(boolean on) { playing = on; }

    int kind() { return kind; }

    private boolean landscape;
    /** the Compact view (a tick box on the Advanced page, remembered; default off): settings first, then the figures as a table. */
    private boolean compact, builtCompact;
    private final java.util.ArrayList<Object[]> tableGroups = new java.util.ArrayList<Object[]>();   // { group view, SynthCompactPlan.Figures }

    /** The Compact view on or off (the host reads the stored choice when the tab is made; the Advanced page changes it). */
    void setCompact(boolean on) {
        if (on == compact) return;
        compact = on;
        appliedModel = null;
        if (lastModel != null) applyModel(lastModel);
    }

    /** Wide screens (landscape): the groups interleave into two columns (P16). */
    void setLandscape(boolean wide) {
        if (wide == landscape) return;
        landscape = wide;
        // landscape: meter, volume and Limiter left, the sound bank right (the top part takes half the height)
        topRow.setOrientation(wide ? HORIZONTAL : VERTICAL);
        final LayoutParams lt = wide ? new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1) : new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        final LayoutParams rt = wide ? new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1) : new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        if (wide) rt.leftMargin = Ui.dp(ctx(), Ui.S2);
        leftTop.setLayoutParams(lt);
        rightTop.setLayoutParams(rt);
        builtSignature = ""; appliedModel = null;   // rebuilt from the next model
        if (lastModel != null) applyModel(lastModel);
    }

    /** The Sonivox numbers come from here (default: the real synth). The picture build gives it sample numbers. */
    void setFeed(Feed f) { feed = f == null ? LIVE : f; }

    /** The BASSMIDI model comes from here (the companion link of the host). */
    void setBassSource(BassSource s) { bassSource = s; }

    /** The host's {@code onActivityResult} for {@link #REQUEST_DLS}. */
    void bankPicked(Uri uri) {
        DlsLoader.persist(ctx(), uri);
        startLoad(uri, null);
    }

    // ------------------------------------------------------------------------------------------------ refresh

    private SynthTabModel cachedModel, appliedModel;   // the last Sonivox model and the inputs it was made from; the last model put into the views
    private long[] cacheStats; private int[] cacheSettings, cacheEvents; private String cacheDls;
    private int cacheKind, cacheDelays, cacheLate; private long cacheRam, cacheRender, cachePermille, cacheQueue;
    private final java.util.ArrayList<String> builtIds = new java.util.ArrayList<String>();
    private boolean builtBass;
    private long modelNs;   // diagnostics: time the model build (reads and texts) took since takeModelNs()
    /** The time {@link #update} spent building the model since the last call, then cleared. */
    long takeModelNs() { long v = modelNs; modelNs = 0; return v; }

    /** Reads the numbers and redraws; once per screen refresh while the tab is shown. */
    void update() {
        final SynthTabModel model;
        if (kind == SynthTab.BASSMIDI) {
            final long modelStart = System.nanoTime();
            CompanionStatusReader.ageWanted = detailsOpen;   // the status age is counted exactly only while its box is shown
            model = bassSource != null ? bassSource.model() : SynthTabText.bass(null);
            modelNs += System.nanoTime() - modelStart;
            meter.updateExternal(model.levelAvailable, model.outLevel, model.preLimiter, model.clippedBlocks, model.limiterOn, model.limiterDb);
            set(bassNote, model.levelAvailable || model.message.length() > 0 ? "The volume, the reverb and the soundfonts are set in the MIDIBottleneck Synth app."
                    : "This version of the MIDIBottleneck Synth app does not report its level. The volume, the reverb and the soundfonts are set in the app.");
        } else {
            CompanionStatusReader.ageWanted = true;
            long[] raw = feed.stats();
            long[] st = feed == LIVE ? RESET.apply(raw) : raw;   // (the picture build's sample numbers are shown as they are)
            int[] m = feed.meter();
            int[] s = feed.settings();
            SynthTabText.outputIsSonivox = kind == SynthTab.SONIVOX;
            SynthTabText.ramBytes = ramBytes();
            meter.update(st, m, s);
            final long modelStart = System.nanoTime();
            final String dls = feed.dlsName();
            final long queueSet = SynthHooks.queueSize(ctx());
            final long render = feed == LIVE ? RESET.liveRenderUs() : sampleLiveRenderUs(st);
            final long permille = feed == LIVE ? RESET.livePermille() : -1;   // the latest buffers as a share of the sound they made
            final int[] eb = SynthMidiRoute.eventBuffer();
            final int delays = SynthMidiRoute.eventDelayBuffers();
            final boolean autoBuffer = SynthHooks.autoBuffer(ctx());   //
            final int late = SynthHooks.lateDropMs(ctx());   // the Lateness limit (0 = off)
            // the model (about sixty texts) is built again only when a number it is made from changed
            if (cachedModel != null && cacheKind == kind && cacheRam == SynthTabText.ramBytes && cacheRender == render && cachePermille == permille && cacheQueue == queueSet
                    && cacheDelays == delays && cacheLate == late && SynthTabText.autoBuffer == autoBuffer && (dls == null ? cacheDls == null : dls.equals(cacheDls))
                    && java.util.Arrays.equals(cacheStats, st) && java.util.Arrays.equals(cacheSettings, s) && java.util.Arrays.equals(cacheEvents, eb)) {
                model = cachedModel;
            } else {
                SynthTabText.lateDropMs = late;
                SynthTabText.autoBuffer = autoBuffer;
                model = SynthTabText.sonivox(st, s, dls, queueSet, Build.VERSION.SDK_INT, render, permille, eb, delays);
                cacheLate = late;
                cachedModel = model; cacheKind = kind; cacheRam = SynthTabText.ramBytes; cacheRender = render; cachePermille = permille; cacheQueue = queueSet;
                cacheDelays = delays; cacheDls = dls;
                cacheStats = st == null ? null : st.clone(); cacheSettings = s == null ? null : s.clone(); cacheEvents = eb == null ? null : eb.clone();
            }
            modelNs += System.nanoTime() - modelStart;
            if (st != null) {
                applying = true;
                limiterSwitch.setChecked(s[8] != 0);
                applying = false;
            } else {
                applying = true;
                limiterSwitch.setChecked(s[8] != 0);
                applying = false;
            }
            if (kind == SynthTab.NONE && model.message.length() > 0) model.message = "No synth is the output. Choose \"Sonivox (Built-in)\" or \"MIDIBottleneck Synth\" on the Setup tab to see live figures here. The Sonivox settings below are kept for when you do.";
        }
        final boolean ended = kind != SynthTab.NONE && !model.bass && SynthMidiRoute.outputEnded();
        final String noSound = kind == SynthTab.NONE || model.bass ? "" : SynthTabText.outputProblem(SynthMidiRoute.outputProblem(), ended);
        if (ended && playing) model.message = "";   // (it says "Press Play", but the song is playing: the line says what to do)
        // (decision 12): the status line; a change of the boxes it outlines pushes the model again (only then)
        final SynthStatusLine.Shown line = status.update(kind == SynthTab.NONE ? null : (ended ? ENDED_READING : !playing && !model.status.known ? STOPPED_READING : model.status), playing, android.os.SystemClock.uptimeMillis());   // no synth: no line; a synth not playing: "Stopped"
        if (line != statusShown) {
            final boolean outlinesChanged = line == null || statusShown == null ? (line == null ? hasOutline(statusShown) : hasOutline(line))
                    : !(line.warn.equals(statusShown.warn) && line.danger.equals(statusShown.danger));
            statusShown = line;
            statusView.show(line);
            if (outlinesChanged) appliedModel = null;
        }
        if (!noSound.equals(outputLineText)) {
            outputLineText = noSound;
            outputLine.setText(noSound);
            outputLine.setVisibility(noSound.isEmpty() ? GONE : VISIBLE);
        }
        applyModel(model);
        if (DlsLoader.isLoading() != lastBusy) { lastBusy = DlsLoader.isLoading(); showBank(); }   // a load started elsewhere (app start)
        if (!DlsLoader.note().isEmpty()) { showProblem(DlsLoader.note()); DlsLoader.clearNote(); }
        takeWaiting();
    }

    private static boolean hasOutline(SynthStatusLine.Shown s) { return !s.warn.isEmpty() || !s.danger.isEmpty(); }

    private void showProblem(String text) {
        soundError.setText(text);
        soundError.setVisibility(text.isEmpty() ? GONE : VISIBLE);
    }

    private static void showNote(TextView v, String text) {
        if (!text.contentEquals(v.getText())) v.setText(text);
        v.setVisibility(text.isEmpty() ? GONE : VISIBLE);
    }

    private void applyModel(SynthTabModel m) {
        if (m == appliedModel && m == lastModel) return;   // the very same model, already shown: nothing to push
        lastModel = m;
        if (builtSignature.isEmpty() || !sameShape(m) || builtCompact != compact) {
            build(m);
            builtSignature = m.bass ? "B" : "S";
            builtBass = m.bass;
            builtIds.clear();
            for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) for (SynthTabModel.Cell c : r) builtIds.add(c.id);
            for (SynthTabModel.Cell c : m.details) builtIds.add(c.id);
        }
        appliedModel = m;
        final boolean last = kind == SynthTab.SONIVOX;
        showNote(message, last ? "" : m.message);
        showNote(startNote, last ? m.message : "");
        if (kind == SynthTab.BASSMIDI) {
            set(soundLine, m.soundLine);
            set(volumeLine, m.volumeLine);
            final int vv = m.volumeLine.isEmpty() ? GONE : VISIBLE;
            if (volumeLine.getVisibility() != vv) volumeLine.setVisibility(vv);
        }
        if (compact) { applyCompact(m); return; }
        int ri = 0;
        for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) {
            for (int i = 0; i < r.size(); i++) applyCell(r.get(i));
            if (ri < pageRows.size()) showRow(pageRows.get(ri++), r);
        }
        // a closed fold is not pushed (opening it applies the model at once); nor a closed part
        for (SynthTabModel.Part p : m.parts) {
            final boolean open = showPart(p);
            if (detailsOpen && open) for (int i = 0; i < p.cells.size(); i++) applyCell(p.cells.get(i));
        }
        if (m.parts.isEmpty() && detailsOpen) for (int i = 0; i < m.details.size(); i++) applyCell(m.details.get(i));
        // P16: no "Needs attention" box; a problem in the closed details is counted on the button (never hidden)
        alerts.setVisibility(GONE);
        detailsProblems = m.alerts.size();
        showDetailsState();
        detailsButton.setVisibility(VISIBLE);
    }

    /** the model has the same boxes, in the same order, as the views were built from (no strings built). */
    private boolean sameShape(SynthTabModel m) {
        if (builtIds.isEmpty() || m.bass != builtBass) return false;
        int k = 0;
        for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) for (int i = 0; i < r.size(); i++) {
            if (k >= builtIds.size() || !builtIds.get(k++).equals(r.get(i).id)) return false;
        }
        for (int i = 0; i < m.details.size(); i++) if (k >= builtIds.size() || !builtIds.get(k++).equals(m.details.get(i).id)) return false;
        return k == builtIds.size();
    }

    private void applyCell(SynthTabModel.Cell c) {
        {
            View[] v = cellViews.get(c.id);
            if (v == null) return;
            if (v[0] instanceof EditableValueBox) { ((EditableValueBox) v[0]).bind(c); return; }
            final Object tag = v[0].getTag();
            if (TABLE.equals(tag) || TABLE_DETAIL.equals(tag)) { applyTable(c, v, TABLE_DETAIL.equals(tag)); return; }
            final int shown = c.hidden ? GONE : VISIBLE;   // a page box shown only when it matters
            if (v[0].getVisibility() != shown) v[0].setVisibility(shown);
            if (c.hidden) return;
            TextView caption = (TextView) v[1], value = (TextView) v[2];
            final boolean line = LINE.equals(v[0].getTag());
            set(caption, c.caption);   // no soft hyphen any more ("No vari-ation", "Sound-ing"); captions break only between words (Look.balancedCaption), a word wider than its box is drawn smaller (Look.fitWords)
            ((StableValueText) value).showWrapped(c.value, false);   // a wrap only between two values (P16)
            boolean problem = c.problem;
            Boolean was = problemShown.get(c.id);
            boolean slot = c.slot;
            final boolean held = c.held && !problem;   // tinted while the player is being held (a problem frame wins)
            Boolean wasHeld = heldShown.get(c.id);
            // (decision 12): the box the status line's state is about gets the state's outline (page boxes only); the
            // box keeps its own fill (held: tinted), the outline's colour wins over the problem frame's
            final int outline = statusShown == null || line ? SynthStatusLine.OUTLINE_NONE : statusShown.outline(c.id);
            Integer wasOutline = outlineShown.get(c.id);
            if (was == null || was != problem || wasHeld == null || wasHeld != held || wasOutline == null || wasOutline != outline) {
                problemShown.put(c.id, problem);
                heldShown.put(c.id, held);
                outlineShown.put(c.id, outline);
                if (line) {   // a details line has no box of its own; a problem gets the warning frame
                    v[0].setBackground(problem ? Ui.box(ctx(), pal.tile, pal.warn, 1, Ui.CONTROL_RADIUS) : null);
                    caption.setTextColor(problem ? pal.warn : pal.textSecondary);
                } else if (outline != SynthStatusLine.OUTLINE_NONE) {
                    v[0].setBackground(Ui.box(ctx(), held ? pal.tonal : pal.tile, SynthStatusLine.outlineColor(pal.dark, outline), 2, Ui.CONTROL_RADIUS));
                } else {
                    v[0].setBackground(problem ? Ui.box(ctx(), pal.tile, pal.warn, 2, Ui.CONTROL_RADIUS)
                            : (held ? Ui.box(ctx(), pal.tonal, pal.accent, 2, Ui.CONTROL_RADIUS) : Ui.tile(ctx(), pal)));
                }
            }
            if (v.length > 3) {   // the box with a second line (Queue fill: "Send limit used 73 %")
                final TextView line2 = (TextView) v[3];
                set(line2, c.line2);
                final int vis = c.line2.isEmpty() ? GONE : VISIBLE;
                if (line2.getVisibility() != vis) line2.setVisibility(vis);
            }
            final int valueColor = problem ? pal.warn : (slot ? pal.textSecondary : pal.text);
            if (value.getCurrentTextColor() != valueColor) value.setTextColor(valueColor);
        }
    }

    private static void set(TextView t, String s) { if (!s.contentEquals(t.getText())) t.setText(s); }

    // ------------------------------------------------------------------------------------------------ building

    private void build(SynthTabModel m) {
        Context c = ctx();
        body.removeAllViews();
        detailsBox.removeAllViews();
        cellViews.clear();
        problemShown.clear();
        heldShown.clear();
        outlineShown.clear();
        editors.clear();
        pageRows.clear();
        partViews.clear();
        builtKind = kind;
        builtCompact = compact;
        if (compact) { buildCompact(m); return; }
        EditableValueBox.Owner owner = owner();
        boolean first = true;
        // P16 landscape: the groups fill two columns side by side (the first groups left, the later ones right, split where about
        // half of the rows are in the left column); the page itself spans the whole width (MainActivity.applyWide). Portrait: one column.
        LinearLayout leftCol = null, rightCol = null;
        int split = m.groups.size();
        if (landscape) {
            leftCol = new LinearLayout(c);
            leftCol.setOrientation(VERTICAL);
            rightCol = new LinearLayout(c);
            rightCol.setOrientation(VERTICAL);
            LinearLayout both = new LinearLayout(c);
            both.setOrientation(HORIZONTAL);
            both.addView(leftCol, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            LayoutParams rp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            rp.leftMargin = Ui.dp(c, Ui.S2);
            both.addView(rightCol, rp);
            body.addView(both, top(c, 0));
            split = splitIndex(m.groups);
        }
        int gi = 0;
        for (SynthTabModel.Group g : m.groups) {
            LinearLayout target = landscape ? (gi < split ? leftCol : rightCol) : body;
            gi++;
            TextView title = Look.caption(c, pal, g.title);
            target.addView(title, top(c, Ui.S2));
            for (List<SynthTabModel.Cell> r : g.rows) {
                FairRow row = new FairRow(c);
                row.setOrientation(HORIZONTAL);
                int weighted = 0;
                for (int k = 0; k < r.size(); k++) {
                    SynthTabModel.Cell cell = r.get(k);
                    View v;
                    LayoutParams lp;
                    if (cell.kind == SynthTabModel.STAT) {
                        v = statBox(cell, false);
                        lp = new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
                        weighted++;
                    } else {
                        EditableValueBox e = new EditableValueBox(c, pal, cell, owner);
                        editors.add(e);
                        cellViews.put(cell.id, new View[] { e });
                        v = e;
                        lp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT);
                    }
                    if (k > 0) lp.leftMargin = Ui.dp(c, Ui.S1);
                    row.addView(v, lp);
                }
                // P16 box widths: statistics share the row equally (rows are composed so their contents are alike); an editable box
                // is only as wide as its longest value; a lone statistic takes the whole row (no half-empty rows)
                target.addView(row, top(c, Ui.S1));
                pageRows.add(row);
            }
            first = false;
        }
        if (m.parts.isEmpty()) {
            // (a model without parts) the details: compact boxes, three to a row; the wide ones take a row each
            List<SynthTabModel.Cell> pending = new ArrayList<SynthTabModel.Cell>();
            for (SynthTabModel.Cell cell : m.details) {
                if (cell.wide) { flush(pending); detailsRow(java.util.Collections.singletonList(cell)); }
                else { pending.add(cell); if (pending.size() == 3) flush(pending); }
            }
            flush(pending);
            return;
        }
        // (decision 11): the details in parts that follow the page's groups; each part is a heading that opens and closes,
        // over one figure per line (caption left, value right). Landscape: the parts in two columns, like the page's groups.
        LinearLayout dLeft = detailsBox, dRight = detailsBox;
        int dSplit = m.parts.size();
        if (landscape) {
            dLeft = new LinearLayout(c);
            dLeft.setOrientation(VERTICAL);
            dRight = new LinearLayout(c);
            dRight.setOrientation(VERTICAL);
            LinearLayout both = new LinearLayout(c);
            both.setOrientation(HORIZONTAL);
            both.addView(dLeft, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            LayoutParams rp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            rp.leftMargin = Ui.dp(c, Ui.S2);
            both.addView(dRight, rp);
            detailsBox.addView(both, top(c, 0));
            dSplit = partSplitIndex(m.parts);
        }
        for (int pi = 0; pi < m.parts.size(); pi++) {
            final SynthTabModel.Part p = m.parts.get(pi);
            final LinearLayout target = pi < dSplit ? dLeft : dRight;
            final TextView heading = Ui.text(c, pal, SynthTabModel.partShown(p.title), 13, true, pal.accentText);
            heading.setLetterSpacing(0.06f);
            heading.setMinHeight(Ui.dp(c, 40));   // a comfortable touch target
            heading.setGravity(android.view.Gravity.CENTER_VERTICAL);
            heading.setPadding(Ui.dp(c, 4), 0, Ui.dp(c, 4), 0);
            heading.setClickable(true);
            Ui.keys(heading, pal);
            final String key = partKey(p.title);
            heading.setOnClickListener(new OnClickListener() {
                @Override public void onClick(View v) {
                    final View[] pv = partViews.get(key);
                    final boolean openNow = pv != null && pv[1].getVisibility() == VISIBLE;
                    partChoice.put(key, !openNow);
                    appliedModel = null;
                    if (lastModel != null) applyModel(lastModel);
                    if (!openNow && pv != null) reveal(pv[0], pv[1]);
                }
            });
            target.addView(heading, top(c, pi == 0 ? 0 : 2));
            final LinearLayout list = new LinearLayout(c);
            list.setOrientation(VERTICAL);
            list.setBackground(Ui.tile(c, pal));
            list.setPadding(Ui.dp(c, 4), Ui.dp(c, 4), Ui.dp(c, 4), Ui.dp(c, 4));
            for (SynthTabModel.Cell cell : p.cells) list.addView(lineView(cell), new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            target.addView(list, top(c, 0));
            partViews.put(key, new View[] { heading, list });
        }
    }

    // ------------------------------------------------------------------------------------------------ the Compact view

    private static final String TABLE = "table", TABLE_DETAIL = "tabledetail";

    /** The Compact view (design.md section 3): the settings first (groups side by side where both need half the width), then the figures as the Windows table. */
    private void buildCompact(SynthTabModel m) {
        final Context c = ctx();
        final SynthCompactPlan plan = SynthCompactPlan.of(m);
        final EditableValueBox.Owner owner = owner();
        tableGroups.clear();
        // ---- the settings
        LinearLayout leftCol = body, rightCol = body;
        int split = plan.settings.size();
        if (landscape) {
            leftCol = new LinearLayout(c);
            leftCol.setOrientation(VERTICAL);
            rightCol = new LinearLayout(c);
            rightCol.setOrientation(VERTICAL);
            body.addView(twoColumns(c, leftCol, rightCol), top(c, 0));
            split = splitIndex(plan.settings);
        }
        final boolean[] pair = landscape ? new boolean[plan.settings.size()] : SynthCompactPlan.pairedWithNext(plan.settings);   // (a landscape column is half a screen already)
        for (int gi = 0; gi < plan.settings.size(); gi++) {
            final LinearLayout target = landscape ? (gi < split ? leftCol : rightCol) : body;
            if (pair[gi]) {
                final LinearLayout both = new LinearLayout(c);
                both.setOrientation(HORIZONTAL);
                both.addView(settingsGroup(c, plan.settings.get(gi), owner), new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
                final LayoutParams rp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
                rp.leftMargin = Ui.dp(c, Ui.S2);
                both.addView(settingsGroup(c, plan.settings.get(gi + 1), owner), rp);
                target.addView(both, top(c, 0));
                gi++;
            } else {
                target.addView(settingsGroup(c, plan.settings.get(gi), owner), top(c, 0));
            }
        }
        // ---- the figures: the Windows table (a heading, a line per figure: name left, number right, unit grey; details lines grey inside the group)
        LinearLayout tLeft = body, tRight = body;
        int tSplit = plan.figures.size();
        if (landscape) {
            tLeft = new LinearLayout(c);
            tLeft.setOrientation(VERTICAL);
            tRight = new LinearLayout(c);
            tRight.setOrientation(VERTICAL);
            body.addView(twoColumns(c, tLeft, tRight), top(c, Ui.S1));
            tSplit = SynthCompactPlan.tableSplit(plan.figures, true);   // (the split does not move when Show details is toggled)
        }
        for (int fi = 0; fi < plan.figures.size(); fi++) {
            final SynthCompactPlan.Figures f = plan.figures.get(fi);
            final LinearLayout group = new LinearLayout(c);
            group.setOrientation(VERTICAL);
            group.addView(Look.caption(c, pal, f.title), top(c, Ui.S1));
            for (SynthTabModel.Cell cell : f.lines) group.addView(tableLine(cell, false), new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            for (SynthTabModel.Cell cell : f.details) group.addView(tableLine(cell, true), new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            (landscape ? (fi < tSplit ? tLeft : tRight) : body).addView(group, top(c, Ui.S1));
            tableGroups.add(new Object[] { group, f });
        }
    }

    private LinearLayout twoColumns(Context c, LinearLayout left, LinearLayout right) {
        final LinearLayout both = new LinearLayout(c);
        both.setOrientation(HORIZONTAL);
        both.addView(left, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        final LayoutParams rp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        rp.leftMargin = Ui.dp(c, Ui.S2);
        both.addView(right, rp);
        return both;
    }

    /** A group of settings: its heading, then a row for each line of boxes (the same rows as the normal view's, without the figures). */
    private LinearLayout settingsGroup(Context c, SynthTabModel.Group g, EditableValueBox.Owner owner) {
        final LinearLayout col = new LinearLayout(c);
        col.setOrientation(VERTICAL);
        col.addView(Look.caption(c, pal, g.title), top(c, Ui.S2));
        for (List<SynthTabModel.Cell> r : g.rows) {
            final LinearLayout row = new FairRow(c);
            for (int k = 0; k < r.size(); k++) {
                final SynthTabModel.Cell cell = r.get(k);
                final EditableValueBox e = new EditableValueBox(c, pal, cell, owner);
                editors.add(e);
                cellViews.put(cell.id, new View[] { e });
                final LayoutParams lp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT);
                if (k > 0) lp.leftMargin = Ui.dp(c, Ui.S1);
                row.addView(e, lp);
            }
            col.addView(row, top(c, Ui.S1));
        }
        return col;
    }

    /** One line of the table: name left, number right-aligned in its own column, unit grey beside it. A details line is grey, indented and smaller. */
    private View tableLine(final SynthTabModel.Cell cell, boolean detail) {
        final Context c = ctx();
        final LinearLayout row = new TableRow(c);
        row.setOrientation(HORIZONTAL);
        row.setTag(detail ? TABLE_DETAIL : TABLE);
        row.setPadding(Ui.dp(c, detail ? 18 : 6), Ui.dp(c, 3), Ui.dp(c, 6), Ui.dp(c, 3));
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        final int size = detail ? 12 : 14;
        final TextView caption = Ui.text(c, pal, cell.caption, size, false, detail ? pal.textSecondary : pal.text);
        final TextView number = Ui.text(c, pal, "", size, false, detail ? pal.textSecondary : pal.text);
        number.setGravity(Gravity.END);
        number.setMinWidth(Ui.dp(c, detail ? 0 : 56));
        final TextView unit = Ui.text(c, pal, "", size - 1, false, pal.textSecondary);
        row.addView(caption, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        final LayoutParams np = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        np.leftMargin = Ui.dp(c, 8);
        row.addView(number, np);
        final LayoutParams up = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        up.leftMargin = Ui.dp(c, 4);
        row.addView(unit, up);
        if (detail) row.setVisibility(GONE);
        if (!cell.help.isEmpty()) {
            final String title = cell.caption, text = cell.help;
            row.setClickable(true);
            Ui.keys(row, pal);
            speakFigure(row, cell.caption, number, unit);
            row.setOnClickListener(new OnClickListener() {
                @Override public void onClick(View v) { Ui.helpWindow(ctx(), title, text); }
            });
        }
        cellViews.put(cell.id, new View[] { row, caption, number, unit });
        return row;
    }

    /** The Compact view's refresh: every box and line gets its model; details lines only while Show details is on. */
    private void applyCompact(SynthTabModel m) {
        for (SynthTabModel.Group g : m.groups) for (List<SynthTabModel.Cell> r : g.rows) for (int i = 0; i < r.size(); i++) applyCell(r.get(i));
        for (SynthTabModel.Cell d : m.details) {
            if (detailsOpen) { applyCell(d); continue; }
            final View[] v = cellViews.get(d.id);
            if (v != null && v[0].getVisibility() != GONE) v[0].setVisibility(GONE);
        }
        for (Object[] tg : tableGroups) {
            final SynthCompactPlan.Figures f = (SynthCompactPlan.Figures) tg[1];
            boolean any = detailsOpen && !f.details.isEmpty();
            for (SynthTabModel.Cell cell : f.lines) if (!cell.hidden) any = true;
            final int vis = any ? VISIBLE : GONE;
            if (((View) tg[0]).getVisibility() != vis) ((View) tg[0]).setVisibility(vis);
        }
        alerts.setVisibility(GONE);
        detailsProblems = m.alerts.size();
        showDetailsState();
        detailsBox.setVisibility(GONE);   // (the details are inside their groups)
        detailsButton.setVisibility(VISIBLE);
    }

    /** A line of the table (name, number, unit): a value too wide for the line wraps instead of pushing its name out ({@link SynthCompactPlan#valueWidth}). */
    private static final class TableRow extends LinearLayout {
        TableRow(Context c) { super(c); }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            if (MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED) {
                final View name = getChildAt(0), number = getChildAt(1), unit = getChildAt(2);
                final int any = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
                final LayoutParams np = (LayoutParams) number.getLayoutParams(), up = (LayoutParams) unit.getLayoutParams();
                int room = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight() - np.leftMargin;
                if (unit.getVisibility() != GONE) { unit.measure(any, any); room -= unit.getMeasuredWidth() + up.leftMargin; }
                name.measure(any, any);
                number.measure(any, any);
                final int natural = number.getMeasuredWidth(), fit = SynthCompactPlan.valueWidth(room, name.getMeasuredWidth(), natural);
                np.width = fit < natural ? fit : ViewGroup.LayoutParams.WRAP_CONTENT;   // set directly: this is the measuring itself, no new layout is asked for
            }
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    private void applyTable(SynthTabModel.Cell c, View[] v, boolean detail) {
        final int shown = c.hidden ? GONE : VISIBLE;
        if (v[0].getVisibility() != shown) v[0].setVisibility(shown);
        if (c.hidden) return;
        set((TextView) v[1], c.caption);
        final TextView number = (TextView) v[2], unit = (TextView) v[3];
        set(number, detail ? c.value : SynthCompactPlan.number(c.value));
        final String u = detail ? "" : SynthCompactPlan.unit(c.value);
        set(unit, u);
        final int uv = u.isEmpty() ? GONE : VISIBLE;
        if (unit.getVisibility() != uv) unit.setVisibility(uv);
        final int outline = statusShown == null || detail ? SynthStatusLine.OUTLINE_NONE : statusShown.outline(c.id);
        final int code = outline + (c.problem ? 100 : 0) + (c.slot ? 1000 : 0);
        final Integer was = outlineShown.get(c.id);
        if (was == null || was != code) {
            outlineShown.put(c.id, code);
            v[0].setBackground(outline != SynthStatusLine.OUTLINE_NONE ? Ui.box(ctx(), pal.tile, SynthStatusLine.outlineColor(pal.dark, outline), 2, Ui.CONTROL_RADIUS)
                    : (c.problem ? Ui.box(ctx(), pal.tile, pal.warn, 1, Ui.CONTROL_RADIUS) : null));
            number.setTextColor(c.problem ? pal.warn : (c.slot || detail ? pal.textSecondary : pal.text));
            ((TextView) v[1]).setTextColor(c.problem ? pal.warn : (detail ? pal.textSecondary : pal.text));
        }
    }

    /**
     * a row of the page. A row of boxes you can change (each as wide as its longest value) that does not fit the
     * width shares it with {@link FairShare}, so the last box is never squeezed to a sliver (the Output box beside the Sound
     * buffer on the LG G6). A row with a statistic, or one that fits, is measured as before.
     */
    static final class FairRow extends LinearLayout {
        FairRow(Context c) { super(c); setOrientation(HORIZONTAL); setBaselineAligned(false); }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            final int n = getChildCount();
            if (MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED && steady(MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight())) {
                super.onMeasure(widthSpec, heightSpec);
                return;
            }
            if (MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED && grid(MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight())) {
                super.onMeasure(widthSpec, heightSpec);
                return;
            }
            for (int i = 0; i < n; i++) {   // (the grid did not fit: figures share the row again, as before)
                final View v = getChildAt(i);
                final LayoutParams lp = (LayoutParams) v.getLayoutParams();
                if (v instanceof EditableValueBox) { lp.width = ViewGroup.LayoutParams.WRAP_CONTENT; lp.weight = 0; }
                else { lp.width = 0; lp.weight = 1; }
            }
            boolean editorsOnly = n > 1 && MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED;
            for (int i = 0; i < n && editorsOnly; i++) editorsOnly = getChildAt(i) instanceof EditableValueBox;
            if (editorsOnly) {
                int gaps = 0, shown = 0;
                for (int i = 0; i < n; i++) {
                    final View v = getChildAt(i);
                    if (v.getVisibility() == GONE) continue;
                    final LayoutParams lp = (LayoutParams) v.getLayoutParams();
                    gaps += lp.leftMargin + lp.rightMargin;
                    lp.width = ViewGroup.LayoutParams.WRAP_CONTENT;
                    shown++;
                }
                final int space = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight() - gaps;
                final int[] want = new int[shown], least = new int[shown];
                for (int i = 0, k = 0; i < n; i++) {
                    final View v = getChildAt(i);
                    if (v.getVisibility() == GONE) continue;
                    // (worked out from the texts, not by measuring the box at another width: that would change its text size
                    // back and forth and lay the page out again on every frame)
                    want[k] = Math.min(Math.max(0, space), ((EditableValueBox) v).wantWidth());
                    least[k] = ((EditableValueBox) v).leastWidth();
                    k++;
                }
                // (project decision of 12-14: Steady step's caption squeezed to three lines beside a wide Take events):
                // when the room allows, no box is squeezed below its caption on two lines
                // (as far as the room allows: between the widest word and two lines, the same share for every box)
                final int[] two = new int[shown];
                long sumTwo = 0, sumLeast = 0;
                for (int i = 0, k = 0; i < n; i++) {
                    final View v = getChildAt(i);
                    if (v.getVisibility() == GONE) continue;
                    two[k] = Math.max(least[k], Math.min(want[k], ((EditableValueBox) v).captionTwoLines()));
                    sumTwo += two[k];
                    sumLeast += least[k++];
                }
                if (sumTwo > sumLeast && space > sumLeast) {
                    final double t = Math.min(1.0, (space - sumLeast) / (double) (sumTwo - sumLeast));
                    for (int k = 0; k < shown; k++) least[k] += (int) Math.floor((two[k] - least[k]) * t);
                }
                int[] give = FairShare.widths(want, least, space);
                // (a row that fits whole still ends at the page's edge, so rows of settings do not end at ragged places)
                if (give == null && shown > 1) give = want.clone();
                if (give != null && shown > 1) {
                    // "fix inconsistent card sizing"; content needs more than the grid allows): the space
                    // left over is shared out equally, so the row still ends at the page's edge
                    int used = 0;
                    for (int g : give) used += Math.max(0, g);
                    final int spare = Math.max(0, space) - used;
                    if (spare > 0) for (int k = 0; k < shown; k++) give[k] = Math.max(0, give[k]) + spare / shown + (k < spare % shown ? 1 : 0);
                }
                if (give != null) {
                    for (int i = 0, k = 0; i < n; i++) {
                        final View v = getChildAt(i);
                        if (v.getVisibility() == GONE) continue;
                        ((LayoutParams) v.getLayoutParams()).width = Math.max(0, give[k++]);
                    }
                }
            }
            super.onMeasure(widthSpec, heightSpec);
        }

        /**
         * a row whose boxes all say every value they can show (Output and Mode): on one line when all of
         * those fit, else under each other ({@link FairShare#steady}). It depends only on the width and the text size, so the page
         * never goes from one to the other while a song plays. False: another kind of row.
         */
        private boolean steady(int avail) {
            final int n = getChildCount();
            if (n < 2 || avail <= 0) return false;
            final int[] need = new int[n];
            for (int i = 0; i < n; i++) {
                final View v = getChildAt(i);
                need[i] = v instanceof EditableValueBox && v.getVisibility() != GONE ? ((EditableValueBox) v).steadyWidth() : -1;
                if (need[i] < 0) return false;
            }
            final int gap = Ui.dp(getContext(), Ui.S1);
            final int[] give = FairShare.steady(need, avail, gap);
            final int way = give == null ? VERTICAL : HORIZONTAL;
            if (getOrientation() != way) setOrientation(way);
            for (int i = 0; i < n; i++) {
                final LayoutParams lp = (LayoutParams) getChildAt(i).getLayoutParams();
                lp.weight = 0;
                lp.width = give == null ? avail : give[i];
                lp.height = give == null ? ViewGroup.LayoutParams.WRAP_CONTENT : ViewGroup.LayoutParams.MATCH_PARENT;
                lp.leftMargin = give != null && i > 0 ? gap : 0;
                lp.topMargin = give == null && i > 0 ? gap : 0;
            }
            return true;
        }

        /**
         * "fix inconsistent card sizing"; project decision of 12-14, keep "the original grid layout intention",
         * no card alone on a row because of the change): a row holding a setting is laid on equal columns, max(2, cards) of them;
         * a figure takes one column, a setting the fewest columns its caption or longest value needs, so a lone setting takes half
         * the width (not all of it) and pairs line up from row to row. Returns false (old content-based widths) when the spans do
         * not fit or the row holds figures only.
         */
        private boolean grid(int avail) {
            final int n = getChildCount();
            int shown = 0, editors = 0;
            for (int i = 0; i < n; i++) {
                final View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                shown++;
                if (v instanceof EditableValueBox) editors++;
            }
            if (editors == 0 || avail <= 0) return false;
            final int gap = Ui.dp(getContext(), Ui.S1), cols = Math.max(2, shown);
            final int col = (avail - (cols - 1) * gap) / cols;
            if (col <= 0) return false;
            final int[] span = new int[n];
            int sum = 0;
            for (int i = 0; i < n; i++) {
                final View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                int k = 1;
                if (v instanceof EditableValueBox) {
                    final int want = ((EditableValueBox) v).gridWidth();
                    while (k < cols && k * col + (k - 1) * gap < want) k++;
                    if (k * col + (k - 1) * gap < Math.min(want, ((EditableValueBox) v).leastWidth() + 1)) return false;
                }
                span[i] = k;
                sum += k;
            }
            if (sum > cols) return false;
            for (int i = 0; i < n; i++) {
                final View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                final LayoutParams lp = (LayoutParams) v.getLayoutParams();
                lp.width = span[i] * col + (span[i] - 1) * gap;
                lp.weight = 0;
            }
            return true;
        }
    }

    private static final String LINE = "line";

    private String partKey(String title) { return (builtKind == SynthTab.BASSMIDI ? "B:" : "S:") + title; }

    /**
     * shows a part open or closed. A part opens by itself while it holds a figure to check, unless the user closed it;
     * a closed part with figures to check says how many on its heading (so a fold never hides a problem). Returns true when open.
     */
    private boolean showPart(SynthTabModel.Part p) {
        final View[] pv = partViews.get(partKey(p.title));
        if (pv == null) return false;
        final Boolean chosen = partChoice.get(partKey(p.title));
        final boolean open = chosen != null ? chosen : p.hasProblem();
        final int vis = open ? VISIBLE : GONE;
        if (pv[1].getVisibility() != vis) pv[1].setVisibility(vis);
        final int n = p.problems();
        final String label = (open ? "▾  " : "▸  ") + SynthTabModel.partShown(p.title) + (!open && n > 0 ? "  (" + n + " to check)" : "");
        final TextView heading = (TextView) pv[0];
        set(heading, label);
        final int color = !open && n > 0 ? pal.warn : pal.accentText;
        if (heading.getCurrentTextColor() != color) heading.setTextColor(color);
        heading.setContentDescription((open ? "Close " : "Open ") + SynthTabModel.partShown(p.title).toLowerCase(java.util.Locale.ROOT) + " details");
        return open;
    }

    /** a page row is hidden while every box in it is hidden; the first box shown has no left gap. */
    private void showRow(LinearLayout row, List<SynthTabModel.Cell> cells) {
        boolean any = false, firstShown = true;
        for (int k = 0; k < cells.size() && k < row.getChildCount(); k++) {
            if (cells.get(k).hidden) continue;
            any = true;
            final View child = row.getChildAt(k);
            final LayoutParams lp = (LayoutParams) child.getLayoutParams();
            final int left = firstShown ? 0 : Ui.dp(ctx(), Ui.S1);
            if (lp.leftMargin != left) { lp.leftMargin = left; child.setLayoutParams(lp); }
            firstShown = false;
        }
        final int vis = any ? VISIBLE : GONE;
        if (row.getVisibility() != vis) row.setVisibility(vis);
    }

    /** Landscape details: the number of parts in the left column, so both columns hold about as many lines. */
    static int partSplitIndex(List<SynthTabModel.Part> parts) {
        int total = 0;
        for (SynthTabModel.Part p : parts) total += p.cells.size() + 1;
        int sum = 0;
        for (int i = 0; i < parts.size(); i++) {
            int h = parts.get(i).cells.size() + 1;
            if (sum + h / 2.0 > total / 2.0) return Math.max(1, i);
            sum += h;
        }
        return parts.size();
    }

    /**
     * one details figure on one line: the caption left, the value right (a long value wraps under itself, right-aligned).
     * A figure with a description opens it with a tap on the line.
     */
    private View lineView(SynthTabModel.Cell cell) {
        final Context c = ctx();
        final LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        row.setTag(LINE);
        row.setPadding(Ui.dp(c, 6), Ui.dp(c, 4), Ui.dp(c, 6), Ui.dp(c, 4));
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        final TextView caption = Ui.text(c, pal, cell.caption, 13, false, pal.textSecondary);
        final StableValueText value = new StableValueText(c, 13, pal.text);
        // a long value wraps only between words (no hyphen in "call-back", no break inside "11.6")
        value.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);
        value.setBreakStrategy(android.text.Layout.BREAK_STRATEGY_SIMPLE);
        value.showNow(cell.value);
        // the caption takes what it needs, at most about half of the column; the value gets the rest, right-aligned
        final int column = c.getResources().getDisplayMetrics().widthPixels / (landscape ? 2 : 1);
        caption.setMaxWidth(column * 9 / 20);
        row.addView(caption, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final LayoutParams vp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        vp.leftMargin = Ui.dp(c, 8);
        row.addView(value, vp);
        if (!cell.help.isEmpty()) {
            final String title = cell.caption, text = cell.help;
            row.setClickable(true);
            Ui.keys(row, pal);
            row.setBackground(null);
            speakFigure(row, cell.caption, value);
            row.setOnClickListener(new OnClickListener() {
                @Override public void onClick(View v) { Ui.helpWindow(ctx(), title, text); }
            });
        }
        cellViews.put(cell.id, new View[] { row, caption, value });
        return row;
    }

    /** Landscape: the number of groups that go in the left column, so that the two columns are about equally tall (rows + a title each). */
    static int splitIndex(List<SynthTabModel.Group> groups) {
        int total = 0;
        for (SynthTabModel.Group g : groups) total += g.rows.size() + 1;
        int sum = 0;
        for (int i = 0; i < groups.size(); i++) {
            int h = groups.get(i).rows.size() + 1;
            if (sum + h / 2.0 > total / 2.0) return Math.max(1, i);   // this group is mostly past the middle: it starts the right column
            sum += h;
        }
        return groups.size();
    }

    private void flush(List<SynthTabModel.Cell> pending) {
        if (pending.isEmpty()) return;
        detailsRow(new ArrayList<SynthTabModel.Cell>(pending));
        pending.clear();
    }

    private void detailsRow(List<SynthTabModel.Cell> cells) {
        Context c = ctx();
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(HORIZONTAL);
        for (int k = 0; k < 3 && (k < cells.size() || (cells.size() < 3 && !cells.get(0).wide)); k++) {
            LayoutParams lp = new LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
            if (k > 0) lp.leftMargin = Ui.dp(c, 6);
            if (k < cells.size()) row.addView(statBox(cells.get(k), true), lp);
            else row.addView(new View(c), lp);
        }
        detailsBox.addView(row, top(c, 6));
    }

    /** A statistics-only box: a caption over a value (the Live look), or its compact version for the details. */
    private View statBox(SynthTabModel.Cell cell, boolean compact) {
        Context c = ctx();
        final LinearLayout box = new LinearLayout(c);
        box.setOrientation(VERTICAL);
        box.setBackground(Ui.tile(c, pal));
        box.setTag(compact);
        if (compact) box.setPadding(Ui.dp(c, 8), Ui.dp(c, 5), Ui.dp(c, 8), Ui.dp(c, 5));
        else box.setPadding(Ui.dp(c, 10), Ui.dp(c, 5), Ui.dp(c, 10), Ui.dp(c, 5));   // was 12 and 8 dp, a little tighter
        TextView caption = Ui.text(c, pal, cell.caption, compact ? 10 : Ui.CAPTION, false, pal.textSecondary);
        Look.tileCaption(caption);
        Look.balancedCaption(caption);
        if (compact) caption.setTextSize(10);
        // right aligned, equal-width digits, a height that never shrinks back, a short display-only hold (StableValueText)
        StableValueText value = new StableValueText(c, cell.big ? 22 : (compact ? 12 : Ui.VALUE - 2), pal.text);
        // (project decision of 12-14): no extra font padding, as in the setting boxes;
        // with it the LG G6 measured 11.8 dp from caption to value in a figure box against 9.0 in a setting box
        if (!compact) value.setIncludeFontPadding(false);
        value.showNow(cell.value);
        // the caption takes the spare height of the box, so the values of a row sit on one line whatever the captions' lines
        final LayoutParams captionLp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, 0, 1);
        if (cell.help.isEmpty()) {
            box.addView(caption, captionLp);
        } else {
            // P16: a statistic with a description: a tap focuses the box and shows its help button; a tap elsewhere hides it
            // R1: the help button is an overlay on the box's top-right corner (no room taken inside the box)
            box.addView(caption, captionLp);
            final String title = cell.caption, text = cell.help;
            final TextView q = EditableValueBox.mini(c, pal, "?", "Help: " + cell.caption, new OnClickListener() {
                @Override public void onClick(View v) { Ui.helpWindow(ctx(), title, text); }
            });
            final EditableValueBox.CornerTools tools = new EditableValueBox.CornerTools(box, value);   // the value's top edge limits how low the icons sit
            tools.add(q);
            box.setClickable(true);
            Ui.keys(box, pal);
            box.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                @Override public void onViewAttachedToWindow(View v) { }
                @Override public void onViewDetachedFromWindow(View v) { tools.hideLater(); }
            });
            box.setOnClickListener(new OnClickListener() {
                @Override public void onClick(View v) { focusHelp(tools); }
            });
        }
        LayoutParams vp = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        vp.topMargin = Ui.dp(c, compact ? 2 : EditableValueBox.CAPTION_GAP);   // the same caption gap as the setting boxes
        box.addView(value, vp);
        if (cell.id.equals("queue.fill")) {
            // a second line inside the Queue fill box ("Send limit used 73 %"), right aligned like the value; hidden when empty
            final TextView line2 = Ui.text(c, pal, cell.line2, compact ? 10 : Ui.CAPTION, false, pal.textSecondary);
            line2.setGravity(android.view.Gravity.END);
            line2.setVisibility(cell.line2.isEmpty() ? GONE : VISIBLE);
            box.addView(line2, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            if (!cell.help.isEmpty()) speakFigure(box, cell.caption, value, line2);
            cellViews.put(cell.id, new View[] { box, caption, value, line2 });
            return box;
        }
        if (!cell.help.isEmpty()) speakFigure(box, cell.caption, value);
        cellViews.put(cell.id, new View[] { box, caption, value });
        return box;
    }

    /**
     * a figure that opens its description had only its name for a screen reader, never its number. The number is put in
     * when it is asked for, so nothing is sent or made while the figures change.
     */
    static void speakFigure(View box, final String caption, final TextView... values) {
        final String end = "Tap for the description";
        box.setContentDescription(caption + ". " + end);
        box.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                final CharSequence[] now = new CharSequence[values.length];
                for (int i = 0; i < now.length; i++) now[i] = values[i].getVisibility() == GONE ? "" : values[i].getText();
                info.setContentDescription(org.midibottleneck.words.SpokenNumber.figure(caption, now) + ". " + end);
            }
        });
    }

    private EditableValueBox.CornerTools shownHelp;   // the help overlay of the statistic box that has the focus (one at a time)

    /** Shows one statistic's help button (and hides the one shown before); a second tap on the same box hides it. */
    private void focusHelp(EditableValueBox.CornerTools q) {
        if (shownHelp != null && shownHelp != q) shownHelp.hide();
        if (q.isShowing()) q.hide(); else q.show();
        shownHelp = q.isShowing() ? q : null;
    }

    /** The picture build's sample numbers have no "latest buffers": their average stands in. */
    private static long sampleLiveRenderUs(long[] st) {
        return st != null && st.length > SynthMidiRoute.STAT_BUFFERS && st[SynthMidiRoute.STAT_BUFFERS] > 0 ? st[SynthMidiRoute.STAT_RENDER_US] / st[SynthMidiRoute.STAT_BUFFERS] : -1;
    }

    // ------------------------------------------------------------------------------------------------ changing the settings

    /** Changes one of the event buffer's choices (position in {@link SynthMidiRoute#eventBuffer()}: 4 when full, 5 wait limit, 6 intake, 7 step, 8 timing) and keeps the others. */
    private void setEventChoice(int at, int value) {
        int[] e = SynthMidiRoute.eventBuffer();
        e[at] = value;
        SynthMidiRoute.setEventBufferChoices(e[4], e[5], e[6], e[7], e[8]);
        SynthHooks.saveEventBuffer(AppPrefs.get(ctx()));
    }

    /** The phone's memory in bytes (0 = unknown), for the event buffer's memory warning. */
    private long ramBytesCached = -1;   // the phone's memory size never changes: asked once (the call is an inter-process call)
    private long ramBytes() {
        if (ramBytesCached >= 0) return ramBytesCached;
        return ramBytesCached = ramBytesAsk();
    }
    private long ramBytesAsk() {
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) ctx().getSystemService(Context.ACTIVITY_SERVICE);
            android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
            am.getMemoryInfo(mi);
            return mi.totalMem;
        } catch (RuntimeException ex) { return 0; }
    }

    private EditableValueBox.Owner owner() {
        return new EditableValueBox.Owner() {
            @Override public long current(String id) {
                int[] s = feed.settings();
                if ("voices.limit".equals(id)) return s[1];
                if ("reverb.amount".equals(id)) return s[4];
                if ("queue.size".equals(id)) return SynthHooks.queueSize(ctx());   // the size set, in messages (the box shows the size in force)
                if ("fixed.delay".equals(id)) return SynthMidiRoute.eventDelayBuffers();
                if ("evbuf.size".equals(id)) return SynthMidiRoute.eventBuffer()[0];
                if ("evbuf.step".equals(id)) return SynthMidiRoute.eventBuffer()[7];
                return 0;
            }
            @Override public void number(String id, long value) {
                if ("voices.limit".equals(id)) SynthMidiRoute.setVoiceLimit((int) value);
                else if ("reverb.amount".equals(id)) SynthMidiRoute.setReverbAmount((int) value);
                else if ("queue.size".equals(id)) { SynthHooks.setQueueSize(ctx(), value); return; }
                else if ("fixed.delay".equals(id)) { SynthMidiRoute.setEventDelayBuffers((int) value); SynthRestore.lowLatency().userChanged(LowLatencyLive.DELAY, (int) value); }
                else if ("evbuf.size".equals(id)) SynthMidiRoute.setEventBufferSize((int) value);   //
                else if ("evbuf.step".equals(id)) setEventChoice(7, (int) value);
                SynthRestore.save(ctx());
                update();   // redraw at once (while stopped the tab is redrawn only on events)
            }
            @Override public void choice(String id, int index) {
                if ("reverb.type".equals(id)) {
                    if (index == 0) {
                        SynthMidiRoute.setReverbOn(false);
                    } else {
                        SynthMidiRoute.setReverbPreset(index - 1);
                        SynthMidiRoute.setReverbOn(true);
                    }
                } else if ("evbuf.full".equals(id)) {
                    setEventChoice(4, SynthTabText.FULL_ORDER[Math.max(0, Math.min(index, SynthTabText.FULL_ORDER.length - 1))]);
                } else if ("evbuf.waitlimit".equals(id)) {
                    if (index >= SynthMidiRoute.WAIT_LIMITS_MS.length) { askCustomWaitLimit(); return; }   // "Custom...": a typed number, applied when it is confirmed
                    rememberedWaitMs = SynthMidiRoute.WAIT_LIMITS_MS[Math.max(0, index)];
                    setEventChoice(5, rememberedWaitMs);
                } else if (SynthTabText.LATE_LIMIT_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    if (index >= SynthTabText.LATE_LIMITS_MS.length) { askCustomLateLimit(); return; }
                    rememberedLateMs = SynthTabText.LATE_LIMITS_MS[Math.max(0, index)];
                    SynthHooks.setLateDropMs(ctx(), rememberedLateMs);
                } else if ("fixed.delay".equals(id)) {
                    final int blocks = Math.max(0, Math.min(index, SynthMidiRoute.DELAY_BUFFERS_MAX));
                    SynthMidiRoute.setEventDelayBuffers(blocks);
                    SynthRestore.lowLatency().userChanged(LowLatencyLive.DELAY, blocks);
                } else if ("evbuf.intake".equals(id)) {
                    setEventChoice(6, index);
                } else if ("evbuf.timing".equals(id)) {
                    setEventChoice(8, index);
                } else if (SynthTabText.STOP_FADE_ID.equals(id)) {
                    SynthHooks.setStopCut(ctx(), index != 1);   // stored and handed to the synth (in force at its next block)
                } else if (SynthTabText.SAME_KEY_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    if (index == SynthTabText.SAME_KEY_CUSTOM_INDEX) { askCustomSameKey(); return; }
                    SynthHooks.setSameKeyLimit(ctx(), index == SynthTabText.SAME_KEY_NONE_INDEX ? 0 : SynthTabText.SAME_KEY_VALUES[Math.max(0, Math.min(index, SynthTabText.SAME_KEY_VALUES.length - 1))]);
                } else if ("sound.buffer".equals(id)) {
                    SynthMidiRoute.setBufferScale(SynthMidiRoute.BUFFER_SCALES[index]);
                    SynthRestore.lowLatency().userChanged(LowLatencyLive.BUFFER, SynthMidiRoute.BUFFER_SCALES[index]);
                } else if ("sound.mode".equals(id)) {
                    int modeValue = SynthTab.MODE_VALUES[Math.max(0, Math.min(index, SynthTab.MODE_VALUES.length - 1))];
                    SynthMidiRoute.setOutputMode(modeValue);
                    SynthRestore.lowLatency().userChanged(LowLatencyLive.MODE, modeValue);   // a chosen Mode is the user's own, also while live playing is active
                } else if ("sound.output".equals(id)) {
                    SynthMidiRoute.setSoundOutput(SynthTab.outputChoices(Build.VERSION.SDK_INT)[index]);
                    SynthRestore.lowLatency().userChanged(LowLatencyLive.OUTPUT, SynthTab.outputChoices(Build.VERSION.SDK_INT)[index]);
                }
                SynthRestore.save(ctx());
                update();   // Mode, Wait limit and Amount follow a change at once, also while stopped
            }
            @Override public void tick(String id, boolean on) {
                if (SynthTabText.KEEP_BLOCK_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    SynthHooks.setKeepBlockOnTime(ctx(), on);
                    update();
                    return;
                }
                if (SynthTabText.MONO_ID.equals(id) || SynthTabText.RATE16K_ID.equals(id)) {   // stored; another build restarts the synth
                    final String problem = SynthHooks.setSpeed(ctx(), SynthTabText.MONO_ID.equals(id), on);
                    if (problem != null && SynthMidiRoute.outputProblem() == null) showProblem(problem);   // (else the line under the status says it)
                    update();
                    return;
                }
                if (SynthTabText.EVEN_CATCHUP_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    SynthHooks.setEvenCatchUp(ctx(), on);
                    update();
                    return;
                }
                if (SynthTabText.FAST_RELEASE_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    SynthHooks.setFastRelease(ctx(), on);
                    update();
                    return;
                }
                if (SynthTabText.AUTO_VOICES_ID.equals(id)) {   // stored and handed to the synth (in force at its next block)
                    SynthHooks.setAutoVoices(ctx(), on);
                    update();
                    return;
                }
                if (SynthTabText.AUTO_BUFFER_ID.equals(id)) {   // stored and handed to the synth
                    SynthHooks.setAutoBuffer(ctx(), on);
                    update();
                    return;
                }
                if (SynthTabText.LATE_LIMIT_ID.equals(id)) {   // unticked = no lateness limit; ticking again restores the time
                    final int now = SynthHooks.lateDropMs(ctx());
                    if (now > 0) rememberedLateMs = now;
                    SynthHooks.setLateDropMs(ctx(), on ? rememberedLateMs : 0);
                    update();
                    return;
                }
                if (!"evbuf.waitlimit".equals(id)) return;
                final int now = SynthMidiRoute.eventBuffer()[5];
                if (now > 0) rememberedWaitMs = now;   // unticking keeps the limit that was set, for the next tick
                setEventChoice(5, on ? rememberedWaitMs : 0);
                SynthRestore.save(ctx());
                update();
            }
            @Override public View home() { return host.home(); }
        };
    }

    /** The Wait limit the box had before it was unticked (ticking again restores it); starts at the default, 2 s. */
    private static int rememberedWaitMs = SynthMidiRoute.WAIT_LIMIT_DEFAULT_MS;

    /** "Custom..." in the Wait limit list: a number box with the valid range; a number outside it is brought to the nearest end. */
    /** "Custom..." of Voices per key: a typed whole number from 1 to 65535, applied when it is confirmed. */
    private void askCustomSameKey() {
        final Context c = ctx();
        final android.widget.EditText input = new android.widget.EditText(c);
        input.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        final int now = SynthHooks.sameKeyLimit(c);
        input.setText(String.valueOf(now > 0 ? now : 3));
        new AlertDialog.Builder(c)
                .setTitle(UiWords.VOICES_PER_KEY)
                .setMessage("A whole number from 1 to 65535. A number outside it is brought to the nearest end.")
                .setView(input)
                .setNegativeButton("Cancel", null)
                .setPositiveButton(android.R.string.ok, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int which) {
                        long v;
                        try { v = Long.parseLong(input.getText().toString().trim()); } catch (NumberFormatException ex) { return; }
                        SynthHooks.setSameKeyLimit(ctx(), (int) Math.max(1, Math.min(65535, v)));
                        SynthRestore.save(ctx());
                        update();
                    }
                })
                .show();
    }

    /** the Lateness limit before it was unticked (ticking again restores it); starts at 200 ms. */
    private static int rememberedLateMs = SynthTabText.LATE_TICK_MS;

    /** "Custom..." of the Lateness limit: a typed time from 10 ms to 10 s, brought to the nearest end. */
    private void askCustomLateLimit() {
        final Context c = ctx();
        final android.widget.EditText input = new android.widget.EditText(c);
        input.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        final int now = SynthHooks.lateDropMs(c);
        input.setText(String.valueOf(now > 0 ? now : rememberedLateMs));
        new AlertDialog.Builder(c)
                .setTitle(UiWords.LATENESS_LIMIT + " (ms)")
                .setMessage(SynthTabText.LATE_MIN_MS + " to " + SynthTabText.LATE_MAX_MS + " milliseconds. A number outside it is brought to the nearest end.")
                .setView(input)
                .setNegativeButton("Cancel", null)
                .setPositiveButton(android.R.string.ok, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int which) {
                        long v;
                        try { v = Long.parseLong(input.getText().toString().trim()); } catch (NumberFormatException ex) { return; }
                        rememberedLateMs = (int) Math.max(SynthTabText.LATE_MIN_MS, Math.min(SynthTabText.LATE_MAX_MS, v));
                        SynthHooks.setLateDropMs(ctx(), rememberedLateMs);
                        update();
                    }
                })
                .show();
    }

    private void askCustomWaitLimit() {
        final Context c = ctx();
        final android.widget.EditText input = new android.widget.EditText(c);
        input.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        final int now = SynthMidiRoute.eventBuffer()[5];
        input.setText(String.valueOf(now > 0 ? now : rememberedWaitMs));
        new AlertDialog.Builder(c)
                .setTitle(UiWords.WAIT_LIMIT + " (ms)")
                .setMessage(SynthMidiRoute.WAIT_LIMIT_MIN_MS + " to " + SynthMidiRoute.WAIT_LIMIT_MAX_MS + " milliseconds. A number outside it is brought to the nearest end.")
                .setView(input)
                .setNegativeButton("Cancel", null)
                .setPositiveButton(android.R.string.ok, new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int which) {
                        long v;
                        try { v = Long.parseLong(input.getText().toString().trim()); } catch (NumberFormatException ex) { return; }
                        rememberedWaitMs = (int) Math.max(SynthMidiRoute.WAIT_LIMIT_MIN_MS, Math.min(SynthMidiRoute.WAIT_LIMIT_MAX_MS, v));
                        setEventChoice(5, rememberedWaitMs);
                        SynthRestore.save(ctx());
                        update();
                    }
                })
                .show();
    }

    // ------------------------------------------------------------------------------------------------ the Advanced page

    private void showAdvanced() {
        final Context c = ctx();
        final int sdk = Build.VERSION.SDK_INT;
        final int[] s = SynthMidiRoute.settings();
        ScrollView scroll = new ScrollView(c);
        LinearLayout col = new LinearLayout(c);
        col.setOrientation(VERTICAL);
        col.setPadding(Ui.dp(c, Ui.S2), Ui.dp(c, Ui.S1), Ui.dp(c, Ui.S2), Ui.dp(c, Ui.S1));
        scroll.addView(col, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final EditableValueBox.Owner owner = owner();

        // (design Q1 A, Q2): the "Compact view" tick box at the top of this page (remembered; default off)
        final CheckBox compactBox = new CheckBox(c);
        compactBox.setText(SynthTabText.COMPACT_VIEW);
        compactBox.setTextSize(Ui.BODY);
        Ui.checkBox(compactBox, pal);
        compactBox.setChecked(compact);
        compactBox.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { SynthHooks.setCompactView(c, on); setCompact(on); }
        });
        col.addView(compactBox, top(c, 0));
        col.addView(hint(c, SynthTabText.COMPACT_VIEW_HINT));

        // P16: sound output, sound buffer, fixed delay and the event buffer's size, mode and thread are editable boxes on the tab now
        // (a setting is no longer shown read-only on the tab with its control hidden here). What stays: two rarely changed options.
        final CheckBox keep = new CheckBox(c);
        keep.setText("Keep up under heavy load");
        keep.setTextSize(Ui.BODY);
        Ui.checkBox(keep, pal);
        keep.setChecked(SynthHooks.keepUp(c));
        keep.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { SynthHooks.setKeepUp(c, on); }
        });
        col.addView(keep, top(c, Ui.S2));
        col.addView(hint(c, "When the phone cannot keep up with real time, the synth cuts short a few notes that are already fading out (never a held note) so the rest keeps playing in time. The statistics count every one."));

        // project decision) and project decision): two tick boxes, stored and handed to the synth at once (in force at its next audio block); provisional names.
        final CheckBox waitBlock = new CheckBox(c);
        waitBlock.setText(UiWords.WAIT_BLOCK_LIMIT);
        waitBlock.setTextSize(Ui.BODY);
        Ui.checkBox(waitBlock, pal);
        waitBlock.setChecked(SynthHooks.waitBlockLimit(c));
        waitBlock.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { SynthHooks.setWaitBlockLimit(c, on); }
        });
        col.addView(waitBlock, top(c, Ui.S2));
        col.addView(hint(c, UiWords.WAIT_BLOCK_LIMIT_HELP));
        final CheckBox cheapSteal = new CheckBox(c);
        cheapSteal.setText(UiWords.CHEAP_STEAL_WHEN_BEHIND);
        cheapSteal.setTextSize(Ui.BODY);
        Ui.checkBox(cheapSteal, pal);
        cheapSteal.setChecked(SynthHooks.cheapSteal(c));
        cheapSteal.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton b, boolean on) { SynthHooks.setCheapSteal(c, on); }
        });
        col.addView(cheapSteal, top(c, Ui.S2));
        col.addView(hint(c, UiWords.CHEAP_STEAL_WHEN_BEHIND_HELP));

        // project decision): "Voice cutting", one choice of four (a list of radio buttons, so each is read and tapped at once), stored and handed to the
        // synth at once (in force at its next audio block); "Reset" puts back Least audible.
        TextView stealTitle = new TextView(c);
        stealTitle.setText(UiWords.STEAL_RULE);
        stealTitle.setTextSize(Ui.BODY);
        stealTitle.setTextColor(pal.text);
        col.addView(stealTitle, top(c, Ui.S2));
        final String[] stealNames = { UiWords.STEAL_RULE_LEAST + UiWords.DEFAULT_MARK, UiWords.STEAL_RULE_SONIVOX, UiWords.STEAL_RULE_OLDEST, UiWords.STEAL_RULE_QUIETEST };
        final RadioGroup stealGroup = new RadioGroup(c);
        stealGroup.setOrientation(VERTICAL);
        final RadioButton[] stealButtons = new RadioButton[stealNames.length];
        for (int i = 0; i < stealNames.length; i++) {
            final int rule = i;
            stealButtons[i] = new RadioButton(c);
            stealButtons[i].setId(View.generateViewId());
            stealButtons[i].setText(stealNames[i]);
            stealButtons[i].setTextSize(Ui.BODY);
            Ui.radioButton(stealButtons[i], pal);
            stealGroup.addView(stealButtons[i], new RadioGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            stealButtons[i].setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                @Override public void onCheckedChanged(CompoundButton b, boolean on) { if (on) SynthHooks.setStealRule(c, rule); }
            });
        }
        stealButtons[SynthHooks.stealRule(c)].setChecked(true);
        col.addView(stealGroup, top(c, 0));
        col.addView(hint(c, UiWords.STEAL_RULE_HELP));
        Button stealReset = button(c, "Reset Voice cutting");
        stealReset.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) { stealButtons[SynthHooks.STEAL_RULE_DEFAULT].setChecked(true); }   // its listener stores it
        });
        col.addView(stealReset, top(c, Ui.S1));

        Button reset = button(c, "Reset the synth settings to the starting values");
        reset.setOnClickListener(new OnClickListener() {
            @Override public void onClick(View v) {
                SynthMidiRoute.resetSettings();
                SynthMidiRoute.setSoundOutput(SynthTab.defaultOutput(sdk));
                SynthHooks.reset(c);
                SynthRestore.lowLatency().afterReset();
                SynthRestore.save(c);
                keep.setChecked(true);
                waitBlock.setChecked(SynthHooks.WAIT_BLOCK_LIMIT_DEFAULT);   //
                cheapSteal.setChecked(SynthHooks.CHEAP_STEAL_DEFAULT);   //
                stealButtons[SynthHooks.STEAL_RULE_DEFAULT].setChecked(true);   //
            }
        });
        col.addView(reset, top(c, Ui.S2 + Ui.S1));
        new AlertDialog.Builder(c).setTitle("Advanced").setView(scroll).setPositiveButton("Close", null).show();
    }

    private LinearLayout row(Context c, String title, View box) {
        LinearLayout r = new LinearLayout(c);
        r.setOrientation(HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        TextView t = Ui.text(c, pal, title, Ui.BODY, false, pal.text);
        r.addView(t, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        r.addView(box, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return r;
    }

    private TextView hint(Context c, String s) {
        TextView t = Ui.text(c, pal, s, Ui.DETAIL, false, pal.textSecondary);
        t.setPadding(0, Ui.dp(c, 2), 0, 0);
        return t;
    }

    /** The audio queued ahead of the speaker for a sound buffer choice: 3 buffers of 256 frames at 22,050 Hz for Normal (about 35 ms). */
    static int bufferDelayMs(int scale) { return SynthTabText.bufferDelayMs(scale); }

    // ------------------------------------------------------------------------------------------------ DLS sound bank

    private void showBank() {
        boolean busy = DlsLoader.isLoading();
        String name = SynthMidiRoute.dlsName();
        if (kind != SynthTab.BASSMIDI) {
            String line = SynthTabText.bankLine(kind, busy, name);
            soundLine.setText(line);
            soundLine.setVisibility(line.isEmpty() ? GONE : VISIBLE);
            loadButton.setEnabled(!busy);
            builtInButton.setEnabled(!busy && name != null);
        } else if (lastModel != null) {
            soundLine.setVisibility(VISIBLE);
            soundLine.setText(lastModel.soundLine);
        } else {
            soundLine.setVisibility(VISIBLE);
            soundLine.setText("Soundfonts: set in the MIDIBottleneck Synth app");
        }
    }

    private final java.util.Set<String> unavailable = new java.util.HashSet<String>();

    /** The pop-up of the first button: the recently loaded banks (a tap loads one) and an Open button for any other file. */
    private void showBankDialog() {
        if (DlsLoader.isLoading()) return;
        final Context c = ctx();
        final LinearLayout col = new LinearLayout(c);
        col.setOrientation(VERTICAL);
        col.setPadding(Ui.dp(c, Ui.S2), Ui.dp(c, Ui.S1), Ui.dp(c, Ui.S2), 0);
        final AlertDialog dialog = new AlertDialog.Builder(c).setTitle("Open a soundfont (DLS or SF2)").setView(col)
                .setPositiveButton("Open file...", new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int which) { host.pickBank(); }
                })
                .setNegativeButton("Cancel", null).create();
        final List<Prefs.Recent> list = AppPrefs.get(c).recent();
        fillRecent(col, list, dialog);
        dialog.show();
        if (!list.isEmpty()) {
            new Thread(new Runnable() {
                @Override public void run() {
                    final java.util.Set<String> gone = new java.util.HashSet<String>();
                    for (Prefs.Recent r : list) if (!DlsLoader.canOpen(c, Uri.parse(r.uri))) gone.add(r.uri);
                    post(new Runnable() {
                        @Override public void run() {
                            unavailable.clear();
                            unavailable.addAll(gone);
                            if (dialog.isShowing()) fillRecent(col, list, dialog);
                        }
                    });
                }
            }, "dls-recent-check").start();
        }
    }

    private void fillRecent(LinearLayout col, List<Prefs.Recent> list, final AlertDialog dialog) {
        Context c = ctx();
        col.removeAllViews();
        TextView head = Ui.text(c, pal, list.isEmpty() ? "No sound bank was loaded before." : "Recently loaded sound banks", Ui.LABEL, true, pal.textSecondary);
        col.addView(head, top(c, 0));
        for (final Prefs.Recent r : list) {
            final boolean gone = unavailable.contains(r.uri);
            LinearLayout row = new LinearLayout(c);
            row.setOrientation(HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setMinimumHeight(Ui.dp(c, Ui.TOUCH));
            row.setClickable(true);
            Ui.keys(row, pal);
            row.setContentDescription("Use sound bank " + r.name);
            TextView name = Ui.text(c, pal, gone ? r.name + " (not available)" : r.name, Ui.LABEL, false, gone ? pal.disabledText : pal.text);
            name.setTypeface(Typeface.MONOSPACE);
            name.setSingleLine(true);
            name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            row.addView(name, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            TextView use = Ui.text(c, pal, "Use", Ui.BODY, true, gone ? pal.disabledText : pal.accentText);
            use.setPadding(Ui.dp(c, Ui.S1), 0, 0, 0);
            row.addView(use, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            row.setOnClickListener(new OnClickListener() {
                @Override public void onClick(View v) { dialog.dismiss(); startLoad(Uri.parse(r.uri), r); }
            });
            col.addView(Look.divider(c, pal));
            col.addView(row, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    /** the choice made while another bank was loading (static: it outlives a screen that is built again). */
    private static final WaitingBank<Object[]> WAITING = new WaitingBank<Object[]>();
    private final Runnable waitTurn = new Runnable() { @Override public void run() { takeWaiting(); } };

    private void takeWaiting() {
        removeCallbacks(waitTurn);
        if (!WAITING.waits()) return;
        final Object[] w = WAITING.take(DlsLoader.isLoading());
        if (w == null) postDelayed(waitTurn, 200);
        else startLoad((Uri) w[0], (Prefs.Recent) w[1]);
    }

    /** Loads a bank in the background; a recent entry that cannot be opened is taken out of the list with a one-line note
     *  (one that did not load for want of memory stays: {@link LoadFailure}). */
    private void startLoad(final Uri uri, final Prefs.Recent fromRecent) {
        if (DlsLoader.isLoading()) {   // its turn comes after that load; it was dropped without a word
            WAITING.put(new Object[] { uri, fromRecent });
            takeWaiting();
            return;
        }
        showProblem("");
        DlsLoader.load(ctx(), uri, new DlsLoader.Done() {
            @Override public void done(String problem) {
                if (problem == null) {
                    unavailable.remove(uri.toString());
                } else if (fromRecent != null && LoadFailure.leavesList(problem)) {
                    DlsLoader.forgetRecent(ctx(), fromRecent.uri);
                    unavailable.remove(fromRecent.uri);
                    problem = LoadFailure.removedNotice(fromRecent.name, problem);
                }
                // a soundfont too large for the memory free loads in part; the notice names what was left out
                String notice = SynthMidiRoute.dlsNotice();
                if (isAttachedToWindow()) showProblem(LoadFailure.shown(problem, notice));
                else DlsLoader.setNote(LoadFailure.shown(problem, notice));   // this screen was built again meanwhile: the new one shows it
                showBank();
            }
        });
        showBank();
    }
}
