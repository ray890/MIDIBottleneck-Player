package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import org.midibottleneck.words.UiWords;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.util.Log;
import android.view.Choreographer;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.FrameLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.AdapterView;

import org.midibottleneck.core.PlayerBridge;

/**
 * The player's main screen: a thin layer over the shared PlayerController (through PlayerBridge). Every control shows a
 * value of the controller's view and sends the user's action back; nothing is decided here. Built in code from plain
 * framework views (no layout files, no fixed pixel sizes: dp/sp, weights, a ScrollView), portrait first.
 *
 * Design option F ("Pro console", chosen by project decision of 2026-10-26), with the follow-ups of an earlier change. Top to bottom: top bar (app
 * name, file and output, the one Pages button) / three tabs / the page of the selected tab / the transport. Tabs: Setup (the
 * file and the MIDI output; the processing model with its queue), Live (statistics tiles, queue pressure meter, Reset
 * statistics and Analysis; below them, for the built-in synth only, its level bar with CLIP and volume, and a summary of its
 * statistics), Sonivox (the link to Synth settings and the full synth statistics). The transport (timeline, then the tempo
 * button, back 5 s, Play or Pause, Stop, forward 5 s) is docked at the bottom where the thumb rests, on every tab; the tempo
 * button opens the tempo control. The Pages button opens {@link PagesSheet}: every page and the playback options (what the
 * old top-right menu held). On a wide screen (landscape) each tab shows its two groups side by side and the transport is one
 * line ({@link AdaptiveColumns}). See {@link TabModel} and {@link PagesModel}.
 */
public class MainActivity extends Activity {
    private static final int REQUEST_OPEN = 1, REQUEST_PICKER = 2, REQUEST_DLS_PICKER = 7102, REQUEST_BLUETOOTH = 7201;
    private static final int REQUEST_NOTIFICATIONS = 2;
    private static final int SLIDER_POSITIONS = 10000;   // thumb positions of the processing slider; the core's scale is 0..10000 too

    private PlayerHost host;
    private View homeView;                // the screen's root: takes the focus when typing in a number box ends
    private Remembered remembered;
    private boolean rememberedPosted;     // a Remembered.step() is waiting on the main thread
    private PlayerBridge b;
    private PlayerBridge.RefreshPacing pacer;   // the adaptive refresh rule (see PlayerBridge.RefreshPacing)
    private boolean frameArmed;          // a Choreographer frame callback is waiting
    private boolean inFrame;             // the update of a frame callback is running (do not arm again before it ends)
    private long runStartMs, runChanges;   // diagnostics for the log line at the end of a run
    private UsbSendDialog usbSendDialog; // the USB sending dialog last opened (its figure is refreshed with this screen's live updates)
    private boolean pacerActive;        // live updates are running (a run starts when playing or loading starts)
    private boolean statsPhase;          // which half of the statistics cells the next half-statistics update draws
    private int statsMask = 0xFF;        // statistics cells (bit per cell) that draw() sets now
    private long statisticsNs;           // time draw() spent setting the statistics cells (for the cost split)
    private boolean applying;           // true while the screen is being set from the view (ignore control callbacks)
    private boolean visible;
    private boolean decisionOpen;
    private float density;
    private Palette pal;                // colours for the system's light or dark setting (Ui.palette)

    // controls
    private Button openButton, dinButton, resetButton, companionButton, bluetoothDisconnect;
    // the Bluetooth entries at the end of the Output list (they start at outputActionStart; -1 = none), the MIDI In
    // window while it is open (it gets the Bluetooth entry too), and where the device chosen in Android's picker goes
    private int outputActionStart = -1;
    private MidiInDialog midiInDialog;
    private boolean bluetoothForOutput = true;
    private String disconnectItems = null;   // what the Disconnect button was last worked out from
    private int disconnectSelected, disconnectBtVersion;
    private TextView fileText, fileInfo, loadStatus, serviceLabel, serviceUnit;
    private TextView queueEvents, overflowLabel, overflowWhy, rateLabel;
    private ProgressBar loadProgress;
    private Spinner outputSpinner, rateSpinner, overflowSpinner;
    private ClipMeterView synthLevel;     // the built-in synth's level bar, CLIP light and volume (Live tab, below Reset statistics)
    private SynthTabView synthTab;        // the synth tab: settings and statistics of the synth that is the output
    private QueueMeterView queueMeter, queueMeterSmall;   // the desktop's queue pressure meter (Live tab) and its small copy (Setup tab)
    private SeekBar rateSlider;
    private CheckBox queueCheck;
    private NumberBox queueValue, processingValue;
    private TextView serviceHint;       // under the output, only while an Android MIDI service output is selected
    private TextView liveLine;           // under the output: "Live in: ..." while MIDI In is on (post-2.0)
    private long midiTickedAt;           // the Pages row counts the ticked inputs; reading the device list is cached for a second
    private int midiTicked;
    private LinearLayout serviceRow, queueRow, loadBox;
    private PlaybackBar transport;       // the playback bar at the bottom (the same class the other pages use)
    private final StableValueText[] statValue = new StableValueText[PlayerBridge.STAT_CELLS];
    private LinearLayout playbackStats;   // Setup tab: the PLAYBACK STATISTICS box (a few key figures of the Live tiles)
    private LinearLayout setupPlaybackBand, setupSynthBand;   // their bands; the first moves to the left column in landscape
    private final StableValueText[] playbackValue = new StableValueText[PlaybackSummary.CAPTIONS.length];
    private LinearLayout usbCell;         // "Messages per transfer", only while a direct USB device is the output
    private StableValueText usbStatValue;
    private View pagesButton;             // the one Pages button of the top bar
    private AlertDialog songsDialog;      // "Songs in this zip" or "Songs in this file"
    private PagesSheet sheet;             // the Pages sheet (pages and playback options), built on first use
    private TopTabs tabs;
    private ScrollView[] tabScrolls;      // one scrolling page per tab; only the selected tab's is visible
    private AdaptiveColumns[] columns;    // one per tab: two groups, side by side on a wide screen
    private FrameLayout tabHost;
    private TextView subtitle;            // the file name under the app name (P16: only the file)
    private TextView headerOutput;        // P16: the output, right of the app name, small secondary font, one line
    private LinearLayout header;          // the top bar's row
    private FrameLayout headerTabs;       // landscape: the tabs sit here, in the right half of the top bar
    private LinearLayout tabBoxView;      // portrait: the tabs' own band under the top bar
    private TextView noteLine;            // the opening / permission / unplug message, on its own line under the Timeline numbers
    private String outputPlaceholder;     // the red "(unplugged)" entry now drawn in the Output list, or null
    private int outputMarkColour, outputMarkBarColour;   // that entry's colour (red, or amber while connecting) in the box and in the top bar
    private android.widget.PopupWindow outputTip;        // the brief tooltip under the Output box, or null
    private int outputCoreCount;          // how many entries the core's own list has (the placeholder is the one after them)
    private TextView stateIcon;           // P16: Playing / Paused / Stopped as a tiny sign in the Timeline tile
    private LinearLayout usbRowCell;      // (the USB tile shares the last row with Lag)
    private LinearLayout synthBriefLive, synthBriefSetup;   // P16: SYNTH STATISTICS on Live and on Setup
    private final StableValueText[] briefLive = new StableValueText[SynthBrief.CAPTIONS.length];
    private final StableValueText[] briefSetup = new StableValueText[SynthBrief.CAPTIONS.length];
    private Button analysisButton;
    private boolean built;                // build() has finished
    private boolean resumedBefore;        // onResume ran before (the output list is read again on later ones)
    private boolean companionIsInstalled; // the BASSMIDI Synth companion app is installed (checked at each resume)
    private String outputItems = null, overflowItems = null, rateItems = null;
    private String listAway = null, coreShownOf = null;   // what the output list was last built from
    private OutputMark.Kind listAwayKind = null;
    private int listBtVersion;
    private String[] coreShownItems = new String[0];
    private long processingTextOf = -1;
    private String processingText = null;
    private int lastOutput = -1, lastOverflow = -1, lastRate = -1;

    private static final String[] STAT_CAPTIONS = { "Playback", "Timeline / output", "Queue now / maximum", "Events sent / dropped",
            "Output rate", "Effective speed", "Lag current / maximum", "Maximum rate" };
    private static final int[] STAT_TEXT = { PlayerBridge.T_STAT_PLAYBACK, PlayerBridge.T_STAT_TIMELINE, PlayerBridge.T_STAT_QUEUE,
            PlayerBridge.T_STAT_EVENTS, PlayerBridge.T_STAT_OUTPUT_RATE, PlayerBridge.T_STAT_SPEED, PlayerBridge.T_STAT_LAG,
            PlayerBridge.T_STAT_MAX_RATE };

    private float shownFontScale;   // the system font scale this screen was built with

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Ui.behindBars(this);
        backToken = BackHook.register(this, new Runnable() { @Override public void run() { handleBack(); } });
        if (savedInstanceState != null) bluetoothForOutput = savedInstanceState.getBoolean("btForOutput", true);   // which list asked for the Bluetooth picker survives a recreate
        density = getResources().getDisplayMetrics().density;
        shownFontScale = getResources().getConfiguration().fontScale;
        pal = Ui.palette(this);
        SynthRestore.applyOnce(this);              // remembered synth settings and sound bank, once per run
        DlsLoader.deleteStaleCopies(this);
        host = PlayerHost.get(this);
        remembered = Remembered.get(this, host);    // remembered output and menu toggles
        b = host.bridge();
        pacer = host.pacer();   // the one pacer of the process, shared with the other live screens (LiveFrames)
        org.midibottleneck.words.HalfTyped.restore(this, savedInstanceState);   // what was half typed when dark mode or the text size changed
        setContentView(build());
        if ("paced".equals(org.midibottleneck.words.HalfTyped.waiting(this))) homeView.post(new Runnable() { @Override public void run() { if (!isFinishing()) showAllowance(); } });
        Ui.systemBars(this, pal, pal.surface);
        // started by another app with a MIDI file; after the player was closed, the recent apps list starts it with that same old song
        if (savedInstanceState == null && (getIntent().getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) openFromIntent(getIntent());
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission("android.permission.POST_NOTIFICATIONS") != android.content.pm.PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] { "android.permission.POST_NOTIFICATIONS" }, REQUEST_NOTIFICATIONS);
        }
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent ev) {
        NumberBox.outsideTap(this, ev);   // a tap outside the box being typed in applies the value and leaves it
        return super.dispatchTouchEvent(ev);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("btForOutput", bluetoothForOutput);
        org.midibottleneck.words.HalfTyped.save(this, out);
    }

    // a first Back at the player screen only asks; a second within two seconds closes it as Back did before.
    private final BackModel backModel = new BackModel();
    private Object backToken;

    @Override
    public void onBackPressed() {
        handleBack();
    }

    private void handleBack() {
        if (backModel.confirmClose(android.os.SystemClock.elapsedRealtime())) super.onBackPressed();
        else android.widget.Toast.makeText(this, "Press Back again to close", android.widget.Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onDestroy() {
        BackHook.unregister(this, backToken);
        // the USB sending dialog's ticker must not outlive this screen (a recreate without dismiss)
        if (usbSendDialog != null) { usbSendDialog.close(); usbSendDialog = null; }
        if (midiInDialog != null) { midiInDialog.dismiss(); midiInDialog = null; }
        super.onDestroy();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (usbSendDialog != null) usbSendDialog.resume();
        visible = true;
        b = host.bridge();
        host.setScreen(new Runnable() { @Override public void run() { b = host.bridge(); draw(); } });
        // Android finds devices by itself (a plug or unplug reads the list again, PlayerHost), so there is no Rescan button; the
        // list is also read again each time the screen comes back (when stopped), in case an event was missed meanwhile.
        if (resumedBefore) { host.rescanOutputs(); b = host.bridge(); }
        resumedBefore = true;
        companionIsInstalled = companionInstalled();
        host.refresh();   // draws, and arms the frame callback when playing or loading
        org.midibottleneck.words.HalfTyped.resume(this);
    }

    @Override
    protected void onPause() {
        visible = false;
        dismissSheet();
        showOutputTip("", 0);  // closes the brief tooltip under the Output box
        transport.dismiss();   // closes the tempo panel
        if (usbSendDialog != null) usbSendDialog.pause();
        host.setScreen(null);
        Choreographer.getInstance().removeFrameCallback(frameCallback);
        frameArmed = false;
        stopLiveUpdates();
        if (settling) { endSettle(); settleBroken = true; }
        super.onPause();
    }

    // ------------------------------------------------------------------------------------------------ live updates

    /**
     * Live updates while playing or loading, paced by the display like the desktop's DisplayPacer (the rule is spelled out
     * in {@link PlayerBridge.RefreshPacing}): one Choreographer callback is armed at a time and armed again only when the
     * update of the previous one has finished, so a busy main thread skips display frames instead of queueing updates; the
     * adaptive tier lowers the statistics work and then the rate when the updates cost more than their budget. Other
     * states (stopped, or paused when the core needs no periodic refresh) update on events only.
     */
    private final Choreographer.FrameCallback frameCallback = new Choreographer.FrameCallback() {
        @Override public void doFrame(long frameTimeNanos) {
            frameArmed = false;
            if (!visible || b == null) { stopLiveUpdates(); endSettle(); return; }
            inFrame = true;
            try {
                if (settling) settleFrames++;
                if (pacer.onFrame(frameTimeNanos)) {
                    if (settling) settleUpdates++;
                    // cells 0-3, then cells 4-7; while settling after a run every cell is drawn, as the settle refreshes always did
                    statsMask = pacerActive && pacer.halfStatistics() ? (statsPhase ? 0xF0 : 0x0F) : 0xFF;
                    statsPhase = !statsPhase;
                    statisticsNs = 0;
                    final long start = System.nanoTime();
                    pacer.updateStarted(start);
                    parts.begin(start);
                    host.refresh();
                    if (usbSendDialog != null) usbSendDialog.frame();   // its figure follows the display with this screen, inside this update's cost
                    final long total = System.nanoTime() - start;
                    parts.add(P_SNAPSHOT, b.takeSnapshotNs());
                    parts.add(P_SYNTH_READS, org.midibottleneck.core.route.SynthMidiRoute.takeReadNs());
                    parts.end();
                    if (statsMask != 0xFF && b.n[PlayerBridge.N_NEEDS_REFRESH] == 0) {
                        statsMask = 0xFF;   // the run just ended on a half update: draw the other cells now (final values)
                        draw();
                    }
                    // the rule gets the whole cost of the update, so it is told when the frame's measure, layout and
                    // draw are over: those run after this callback inside the same main-queue message, and a message put at the
                    // front of the queue runs right after it. Asynchronous, so a pending layout pass cannot hold it back.
                    pacer.callbackDone(start + total, statisticsNs, frameTimeNanos, b.n[PlayerBridge.N_CURRENT_LAG_US]);
                    final android.os.Message marker = android.os.Message.obtain(frameEndHandler, frameEnd);
                    marker.setAsynchronous(true);
                    frameEndHandler.sendMessageAtFrontOfQueue(marker);
                }
            } finally {
                inFrame = false;
                statsMask = 0xFF;
            }
            armLiveUpdates();
        }
    };

    /** the end marker of an update's frame (see the frame callback); it also runs when the frame drew nothing. */
    private final android.os.Handler frameEndHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable frameEnd = new Runnable() {
        @Override public void run() { if (pacer != null) pacer.frameDrawn(System.nanoTime()); }
    };

    /** Arms the next frame callback when live updates are needed and none is waiting or running. */
    private void armLiveUpdates() {
        if (inFrame || frameArmed || !visible || b == null) return;
        if (b.n[PlayerBridge.N_NEEDS_REFRESH] == 0) {
            final long now = android.os.SystemClock.uptimeMillis();
            if (pacerActive) { settle.start(now, StableValueText.moves); settleBroken = false; }   // the run just ended (Stop, Pause, the end)
            stopLiveUpdates();
            if (!settle.keep(now, StableValueText.moves)) { endSettle(); return; }
            if (!settling) {   // the figures are still settling: the screen keeps following the display, through the pacer
                settling = true;
                settleFromMs = now;
                settleFrames = settleUpdates = 0;
                if (settleBroken) { settleBroken = false; pacer.restart(); }   // back after the screen was away: the frame times start afresh
            }
            frameArmed = true;
            Choreographer.getInstance().postFrameCallback(frameCallback);
            return;
        }
        endSettle();
        settle.end();
        if (!pacerActive) { pacerActive = true; pacer.restart(); pacer.resetCounters(); parts.reset(); runStartMs = android.os.SystemClock.uptimeMillis(); runChanges = StableValueText.changes; }   // counters describe the latest run
        frameArmed = true;
        Choreographer.getInstance().postFrameCallback(frameCallback);
    }

    /**
     * (the main session's G6 check): after Stop the figures still change for a moment (the notes fade out,
     * the synth reports its last figures), but the live updates ended with the run, so the Live and synth tabs kept their
     * last values (voices 51) until a tab change. So the screen is refreshed for a while after the end of a run: at least one
     * second, then until a quarter second changes no figure, at most five seconds (LiveRules.Settle). Then nothing more: no
     * redraw loop while stopped.
     * (project decision of 12-07):
     * these refreshes were four a second on a timer, outside the drawing rule and uncounted. Now the screen keeps following
     * the display through the same frame callback and pacer until the figures have settled: the pacer is not restarted (the
     * frames carry on from the run's, the tier stays) and its counters go on, so the cost is counted and held to the budget.
     */
    private final LiveRules.Settle settle = new LiveRules.Settle(1000, 5000, 250);
    private boolean settling;           // the frames after a run are being followed (from the run's end until the figures rest)
    private boolean settleBroken;       // the screen left while settling: the pacer's frames do not carry on from the run's
    private long settleFromMs, settleFrames, settleUpdates;
    private final LiveRules.LatestReading settleLoad = new LiveRules.LatestReading();   // the FM load, the latest reading at every look

    /** The settling ended (the figures rest, playing started again, or the screen left): one line of counters goes to the log. */
    private void endSettle() {
        if (!settling) return;
        settling = false;
        final long ms = Math.max(1, android.os.SystemClock.uptimeMillis() - settleFromMs);
        Log.i("MIDIBN-live", "main: followed the display for " + ms + " ms after the run, " + settleFrames + " frames, " + settleUpdates
                + " updates = " + (settleUpdates * 1000 / ms) + "/s; " + pacer.summary());
    }

    /** The run of live updates ended (stopped, or the screen left): one line of counters goes to the log. */
    private void stopLiveUpdates() {
        if (!pacerActive) return;
        pacerActive = false;
        final long ms = Math.max(1, android.os.SystemClock.uptimeMillis() - runStartMs), changed = StableValueText.changes - runChanges;
        Log.i("MIDIBN-pace", pacer.summary() + ", each statistic redrawn " + pacer.cellRate() + "/s, text changes " + changed + " in "
                + ms + " ms = " + (changed * 1000 / ms) + "/s over all statistics cells (" + StableValueText.quiet
                + " text changes since start kept their box, no layout pass); " + parts.summary());
    }

    // where the time of one update goes (the end-of-run MIDIBN-pace line prints the mean and maximum of each part)
    private static final int P_HOST = 0, P_CONTROLS = 1, P_CELLS = 2, P_QUEUE = 3, P_CLIP = 4, P_BRIEF = 5, P_SYNTH_MODEL = 6,
            P_SYNTH_VIEWS = 7, P_REST = 8, P_SNAPSHOT = 9, P_SYNTH_READS = 10;
    private final PlayerBridge.UpdateParts parts = new PlayerBridge.UpdateParts("host-before-draw", "controls", "stat-cells+usb",
            "queue-meter", "clip-meter", "synth-brief(model+views)", "synth-tab-model", "synth-tab-views", "transport+header+rest",
            "(native-snapshot)", "(native-synth-reads)");

    // ------------------------------------------------------------------------------------------------ layout

    private static final String COMPANION_PACKAGE = "org.midibottleneck.bassynth";   // the BASSMIDI Synth companion app
    private static final int PAD_X = 12;            // side padding of a band (dp)
    private static final int BAR_DP = PlaybackBar.BAR_DP;   // height of the transport buttons and the Open MIDI button

    private int dp(float v) { return Math.round(v * density); }

    private LinearLayout column() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    private LinearLayout row() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    /** Layout params with a left margin in dp. */
    private LinearLayout.LayoutParams lpLeft(int w, int h, float weight, int left) {
        return lpSide(w, h, weight, left, 0);
    }

    /** Layout params with left and right margins in dp. */
    private LinearLayout.LayoutParams lpSide(int w, int h, float weight, int left, int right) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.leftMargin = dp(left);
        p.rightMargin = dp(right);
        return p;
    }

    private LinearLayout.LayoutParams lp(int w, int h, float weight, int top) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = dp(top);
        return p;
    }

    private TextView text(String s, float sp, boolean bold) {
        return Ui.text(this, pal, s, sp, bold, pal.text);
    }

    /** Small secondary text (captions, labels). */
    private TextView muted(String s, float sp, boolean bold) {
        return Ui.text(this, pal, s, sp, bold, pal.textSecondary);
    }

    private Button button(String s) { return button(s, false); }

    /** primary: filled accent button (Open, Play); otherwise a tonal secondary button. 40 dp high, 12 dp side padding. */
    private Button button(String s, boolean primary) {
        Button bt = new Button(this);
        bt.setText(s);
        Ui.compactButton(bt, pal, primary);
        return bt;
    }

    /** One band of a tab's page: a full-width surface strip with hairlines above and below (no group header: the tab names it). */
    private LinearLayout band(LinearLayout parent) {
        LinearLayout band = column();
        band.setBackground(Ui.box(this, pal.surface, pal.outline, 1, 0));
        band.setPadding(dp(PAD_X), dp(Ui.S1), dp(PAD_X), dp(Ui.S1));
        parent.addView(band, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 6));
        return band;
    }

    /** The header of a group on a tab: small accent capitals on the page background, above the group's band. */
    private TextView sectionCaption(String s) {
        TextView t = Look.caption(this, pal, s);
        t.setPadding(dp(PAD_X), dp(Ui.S1 + 2), dp(PAD_X), dp(0));
        t.setContentDescription(s);
        return t;
    }

    /** Turns a drop-down box (and its label) on or off and redraws it, so the shown value and the label look grey while it is off. */
    private void setBoxEnabled(Spinner box, TextView label, boolean on) {
        if (box.isEnabled() != on) {
            box.setEnabled(on);
            View shown = box.getSelectedView();
            if (shown instanceof TextView) ((TextView) shown).setTextColor(pal.shownValueText(on));
            box.invalidate();
        }
        if (label != null) label.setTextColor(on ? pal.textSecondary : pal.disabledText);
    }

    /** A label of a field row: the same least width on every row, so the fields beside the labels line up. */
    private TextView fieldLabel(String s) {
        TextView t = muted(s, Ui.LABEL, true);
        t.setMinWidth(dp(82));
        return t;
    }

    /** The ripple of a borderless icon button. */
    private void ripple(View v) {
        android.content.res.TypedArray a = obtainStyledAttributes(new int[] { android.R.attr.selectableItemBackgroundBorderless });
        try {
            android.graphics.drawable.Drawable d = a.getDrawable(0);
            if (d != null) v.setBackground(d);
        } finally {
            a.recycle();
        }
    }

    /** A statistics tile: a small capital caption over a value with equal-width digits and a height that never shrinks back. */
    private LinearLayout statCell(int i) {
        LinearLayout cell = column();
        cell.setBackground(Ui.tile(this, pal));
        cell.setPadding(dp(10), dp(5), dp(10), dp(5));
        TextView caption = muted(STAT_CAPTIONS[i], Ui.CAPTION, false);
        Look.tileCaption(caption);
        if (i == 1) {   // Timeline / output: the state sign before the caption (P16)
            LinearLayout top = row();
            stateIcon = text("\u25A0", Ui.CAPTION, true);
            stateIcon.setTextColor(pal.accentText);
            stateIcon.setContentDescription("Stopped");
            stateIcon.setSingleLine(true);   // only the sign; a message never takes the heading's width
            stateIcon.setMaxLines(1);
            top.addView(stateIcon, lpSide(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 0, 6));
            top.addView(caption, lp(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1, 0));
            cell.addView(top);
        } else {
            cell.addView(caption);
        }
        // right aligned, equal-width digits, a height that never shrinks back, and a short display-only hold (StableValueText)
        statValue[i] = new StableValueText(this, Ui.VALUE, pal.text);
        cell.addView(statValue[i],lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 1));
        if (i == 1) {   // the message line (GONE when there is no text, so the box shrinks back when it ends)
            noteLine = muted("", Ui.DETAIL, false);
            noteLine.setVisibility(View.GONE);
            cell.addView(noteLine, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 2));
        }
        return cell;
    }

    /** A field row: a label on the left and a compact drop-down filling the rest (taller only when its value needs two lines). */
    private LinearLayout fieldRow(TextView label, Spinner spinner) {
        LinearLayout r = row();
        r.addView(label, lp(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 0));
        Ui.compactSpinner(spinner, pal);
        r.addView(spinner, lpLeft(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1, 6));
        return r;
    }

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        final LinearLayout root = column();
        root.setFocusable(true);                  // takes the focus when typing in a number box ends
        root.setFocusableInTouchMode(true);
        homeView = root;
        root.setBackgroundColor(pal.background);
        // The bars reach under the system bars (top bar colour under the status bar, transport colour under the navigation
        // bar); the insets become their padding, and the body gets the side insets (landscape, cut-outs).
        final LinearLayout headerBox = column();
        final LinearLayout tabBox = column();
        final ScrollView[] scrolls = new ScrollView[TabModel.LABELS.length];
        transport = new PlaybackBar(this, pal, host);
        root.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int l, t, r, bt;
                if (Build.VERSION.SDK_INT >= 30) {
                    android.graphics.Insets i = insets.getInsets(WindowInsets.Type.systemBars()
                            | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                    l = i.left; t = i.top; r = i.right; bt = i.bottom;
                } else {
                    l = insets.getSystemWindowInsetLeft(); t = insets.getSystemWindowInsetTop();
                    r = insets.getSystemWindowInsetRight(); bt = insets.getSystemWindowInsetBottom();
                }
                headerBox.setPadding(l, t, r, 0);
                tabBox.setPadding(l, 0, r, 0);
                for (ScrollView s : scrolls) if (s != null) s.setPadding(l, 0, r, 0);
                transport.setInsets(l, r, bt);
                return insets;
            }
        });

        // top bar (P16): the menu button on the left; "MIDIBottleneck Player" with the output to its right (small secondary font,
        // bottom aligned); the line below holds only the file name. In landscape the three tabs sit in the right half of this row.
        headerBox.setBackgroundColor(pal.bar);
        headerBox.setElevation(dp(4));
        header = row();
        header.setPadding(dp(Ui.HALF), 0, dp(PAD_X), 0);
        pagesButton = new PageIcon(this, PageIcon.MENU, pal.onBar);
        pagesButton.setClickable(true);
        pagesButton.setFocusable(true);
        pagesButton.setContentDescription(org.midibottleneck.words.UiWords.PAGES_AND_OPTIONS);
        pagesButton.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);
        ripple(pagesButton);
        pagesButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showPages(); }
        });
        header.addView(pagesButton, lp(dp(44), dp(44), 0, 0));
        LinearLayout titles = column();
        LinearLayout titleLine = new LinearLayout(this);
        titleLine.setOrientation(LinearLayout.HORIZONTAL);
        titleLine.setGravity(Gravity.BOTTOM);
        titleLine.setBaselineAligned(true);
        TextView title = Ui.text(this, pal, getString(R.string.app_name), Ui.TITLE, true, pal.onBar);
        title.setSingleLine(true);
        title.setEllipsize(android.text.TextUtils.TruncateAt.END);   // a title too long for the bar ends in "..." instead of being cut
        // on a narrow phone the whole name ("MIDIBottleneck Player (Android 6+)") is shown by making the name's font a little
        // smaller, one step at a time down to 15 sp, before anything is cut; the output beside it then takes what is left of the line.
        final TextView shrinkTitle = title;
        title.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() {
                android.text.Layout lay = shrinkTitle.getLayout();
                float sp = shrinkTitle.getTextSize() / getResources().getDisplayMetrics().scaledDensity;
                if (lay != null && lay.getLineCount() > 0 && lay.getEllipsisCount(0) > 0 && sp > 12.5f) {   // floor 12 sp (was 15 sp, which at font scale 1.3 still cut the name)
                    shrinkTitle.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, sp - 1f);
                    return false;   // draw again after the next layout with the smaller font
                }
                return true;
            }
        });
        // Debug read-out, shown nowhere by default: a long press on the app name shows the counters of the latest run of
        // live updates (frames, updates, skipped frames, update cost, tier). The same line goes to the log (tag MIDIBN-pace).
        title.setOnLongClickListener(new View.OnLongClickListener() {
            @Override public boolean onLongClick(View v) {
                new AlertDialog.Builder(MainActivity.this).setTitle("Live update counters")
                        .setMessage(pacer.summary()).setPositiveButton(android.R.string.ok, null).show();
                return true;
            }
        });
        HoldFill.attach(title, pal.accent, Ui.dp(this, Ui.CONTROL_RADIUS), new HoldFill.Armed() {   //
            @Override public boolean now() { return true; }
        });
        titleLine.addView(title, lp(WRAP, WRAP, 0, 0));
        headerOutput = Ui.text(this, pal, "", Ui.CAPTION, false, pal.onBarSecondary);
        headerOutput.setEllipsize(android.text.TextUtils.TruncateAt.END);
        // the whole output name (for example "FM-1 (direct USB) (unplugged)") is shown the same way as the title: the font
        // steps down one sp at a time to 10 sp; only if it still does not fit does it wrap onto a second line. A new text starts again at the normal size.
        headerOutput.setSingleLine(false);
        headerOutput.setMaxLines(1);
        headerOutput.addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void afterTextChanged(android.text.Editable e) {
                headerOutput.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, Ui.CAPTION);
                headerOutput.setMaxLines(1);
            }
        });
        headerOutput.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() {
                android.text.Layout lay = headerOutput.getLayout();
                if (lay == null || lay.getLineCount() == 0 || lay.getEllipsisCount(0) == 0) return true;
                float sp = headerOutput.getTextSize() / getResources().getDisplayMetrics().scaledDensity;
                if (sp > 10.5f) headerOutput.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, sp - 1f);
                else if (headerOutput.getMaxLines() < 2) headerOutput.setMaxLines(2);
                else return true;
                return false;
            }
        });
        // when the app name takes the whole line (landscape, large font) only a stray letter of the output was left: hide it then
        // (INVISIBLE keeps its width, so it comes back by itself when there is room; the output is also shown on the Setup page)
        headerOutput.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                int want = (r - l) < dp(56) ? View.INVISIBLE : View.VISIBLE;
                if (v.getVisibility() != want) v.setVisibility(want);
            }
        });
        titleLine.addView(headerOutput, lpLeft(0, WRAP, 1, 10));
        titles.addView(titleLine, lp(MATCH, WRAP, 0, 0));
        subtitle = Ui.text(this, pal, "", 12, false, pal.onBarSecondary);
        subtitle.setTypeface(Typeface.MONOSPACE);
        subtitle.setSingleLine(true);
        subtitle.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);   // a long file name keeps its start and its end
        titles.addView(subtitle);
        header.addView(titles, lpLeft(0, WRAP, 1, 4));
        headerTabs = new FrameLayout(this);
        headerTabs.setVisibility(View.GONE);
        header.addView(headerTabs, lpLeft(0, WRAP, 1, 8));
        header.setMinimumHeight(dp(Ui.HEADING_BAR));
        headerBox.addView(header, lp(MATCH, WRAP, 0, 0));
        root.addView(headerBox, lp(MATCH, WRAP, 0, 0));

        // the three tabs (portrait: their own band under the top bar; landscape: in the top bar, see applyWide)
        tabs = new TopTabs(this, pal, TabModel.LABELS, TabModel.selected());
        tabs.setListener(new TopTabs.Listener() {
            @Override public void tabSelected(int index) {
                if (index == TabModel.SONIVOX && fmOutputChosen()) {   // the FM synth's settings are a page of their own
                    tabs.select(TabModel.selected(), false);          // the highlight stays on the page that is shown
                    startActivity(new Intent(MainActivity.this, FmSettingsActivity.class));
                    return;
                }
                showTab(index);
            }
        });
        tabBox.addView(tabs, lp(MATCH, WRAP, 0, 0));
        tabBox.setBackgroundColor(pal.surface);
        tabBox.addView(Look.divider(this, pal));
        tabBoxView = tabBox;
        root.addView(tabBox, lp(MATCH, WRAP, 0, 0));
        tabs.giveRoom(root);

        // the pages of the tabs: one scrolling column each (two columns side by side when the screen is wide), one visible at a time
        tabHost = new FrameLayout(this);
        AdaptiveColumns[] cols = new AdaptiveColumns[TabModel.LABELS.length];
        for (int k = 0; k < cols.length; k++) {
            scrolls[k] = new ScrollView(this);
            scrolls[k].setFillViewport(false);
            cols[k] = new AdaptiveColumns(this, pal);
            cols[k].setPadding(0, 0, 0, dp(Ui.S1));
            scrolls[k].addView(cols[k], new ViewGroup.LayoutParams(MATCH, WRAP));
            tabHost.addView(scrolls[k], new FrameLayout.LayoutParams(MATCH, MATCH));
        }
        tabScrolls = scrolls;
        columns = cols;
        root.addView(tabHost, lp(MATCH, 0, 1, 0));

        // ---- Setup tab, first part: the file and the MIDI output
        final LinearLayout fileBand = band(cols[TabModel.SETUP].first());
        openButton = new Button(this);
        openButton.setText("Open MIDI...");
        OpenMidiLook.apply(openButton, pal);   // a raised, outlined button with a folder, not a full-width accent bar
        openButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { openMidiOrCancel(); }
        });
        LinearLayout.LayoutParams openLp = lp(WRAP, dp(BAR_DP), 0, 4);
        openLp.bottomMargin = dp(4);   // room for the shadow
        fileBand.addView(openButton, openLp);
        fileText = text("No file loaded", Ui.BODY, true);
        fileBand.addView(fileText, lp(MATCH, WRAP, 0, 8));
        fileInfo = muted("", Ui.DETAIL, false);
        fileBand.addView(fileInfo, lp(MATCH, WRAP, 0, 2));
        loadBox = column();
        loadProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        loadProgress.setMax(1000);
        Ui.progress(loadProgress, pal);
        loadBox.addView(loadProgress, lp(MATCH, WRAP, 0, 6));
        loadStatus = muted("", Ui.DETAIL, false);
        loadBox.addView(loadStatus, lp(MATCH, WRAP, 0, 0));
        fileBand.addView(loadBox, lp(MATCH, WRAP, 0, 0));

        outputSpinner = new ChoiceSpinner(this, "Output");   // the lists open as choice dialogs
        LinearLayout outRow = fieldRow(fieldLabel("Output:"), outputSpinner);
        // the companion synth app: a small button beside the list while "BASSMIDI Synth" is the output and the app is installed
        companionButton = button("BASSMIDI settings");
        companionButton.setMinWidth(0);
        companionButton.setMinimumWidth(0);
        companionButton.setContentDescription("Open the MIDIBottleneck Synth app");
        companionButton.setVisibility(View.GONE);
        companionButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { openCompanion(); }
        });
        // beside the list while the output is a Bluetooth device the player connected: ends the Bluetooth connection
        bluetoothDisconnect = button(BluetoothTexts.DISCONNECT);
        bluetoothDisconnect.setMinWidth(0);
        bluetoothDisconnect.setMinimumWidth(0);
        bluetoothDisconnect.setContentDescription("Disconnect the Bluetooth MIDI device");
        bluetoothDisconnect.setVisibility(View.GONE);
        bluetoothDisconnect.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { host.disconnectBluetooth(); }
        });
        outRow.addView(bluetoothDisconnect, lpLeft(WRAP, dp(Ui.COMPACT_TOUCH), 0, 6));
        fileBand.addView(outRow, lp(MATCH, WRAP, 0, 10));
        // under the list, not beside it: beside it the name "MIDIBottleneck Synth" was cut off on a phone
        LinearLayout.LayoutParams companionAt = lp(WRAP, dp(Ui.COMPACT_TOUCH), 0, 4);
        companionAt.gravity = Gravity.END;
        fileBand.addView(companionButton, companionAt);
        outputSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (applying) return;
                if (outputActionStart >= 0 && pos >= outputActionStart) {   // a Bluetooth entry is an action, not an output
                    Object shown = p.getItemAtPosition(pos);
                    outputSpinner.setSelection(lastOutput, false);   // the list keeps showing the output in use
                    bluetoothAction(shown == null ? "" : shown.toString());
                    return;
                }
                if (pos == b.n[PlayerBridge.N_OUTPUT_SELECTED]) return;
                if (OutputChoice.isPlaceholder(pos, outputCoreCount, outputPlaceholder)) { host.refresh(); return; }   // the red entry is not a choice: nothing changes, nothing is saved
                // The chosen entry is found again by its text in the core's list: a device that came or went since the list
                // was drawn would make the position another entry.
                Object shown = p.getItemAtPosition(pos);
                String text = shown == null ? "" : OutputChoice.device(shown.toString());   // P16: the list shows the player's names
                int at = host.itemPosition(pos, text);
                if (at < 0) { host.refresh(); return; }
                remembered.userChoseOutput(text);
                host.selectOutput(at);
                host.refresh();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        serviceHint = muted("Android's MIDI service hides the device's real speed. For USB, choose the \"(direct USB)\" entry.", Ui.DETAIL, false);
        serviceHint.setVisibility(View.GONE);
        fileBand.addView(serviceHint, lp(MATCH, WRAP, 0, 6));
        liveLine = muted("", Ui.DETAIL, false);
        liveLine.setVisibility(View.GONE);
        fileBand.addView(liveLine, lp(MATCH, WRAP, 0, 6));

        // ---- Setup tab, second part: the processing model
        // (the file and output band above has no header; this one is named, and so is the statistics box under it)
        cols[TabModel.SETUP].second().addView(sectionCaption("Processing model"), lp(MATCH, WRAP, 0, 0));
        final LinearLayout procBand = band(cols[TabModel.SETUP].second());
        rateLabel = fieldLabel("Rate model:");
        rateSpinner = new ChoiceSpinner(this, "Rate model");
        procBand.addView(fieldRow(rateLabel, rateSpinner), lp(MATCH, WRAP, 0, 2));
        rateSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (applying || pos == b.n[PlayerBridge.N_RATE_CHOICE]) return;
                b.selectRateChoice(pos);
                host.refresh();
                remembered.rememberToggles();   // the rate model "None" switches "Apply queue limit" off by itself
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        serviceRow = row();
        serviceLabel = text("", Ui.LABEL, false);
        serviceRow.addView(serviceLabel, lp(WRAP, WRAP, 0, 0));
        processingValue = number(0, 100000000L);
        serviceRow.addView(processingValue, lpSide(0, WRAP, 1, 4, 4));
        serviceUnit = text("", Ui.LABEL, false);
        serviceRow.addView(serviceUnit, lp(WRAP, WRAP, 0, 0));
        dinButton = button("DIN");
        dinButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { b.dinPreset(); host.refresh(); }
        });
        serviceRow.addView(dinButton, lpLeft(WRAP, WRAP, 0, 6));
        procBand.addView(serviceRow, lp(MATCH, WRAP, 0, 6));
        wireNumber(processingValue, false);
        nameNumber(processingValue, serviceLabel);
        rateSlider = new SeekBar(this);
        Ui.seekBar(rateSlider, pal);
        rateSlider.setMax(10000);
        rateSlider.setPadding(dp(8), dp(8), dp(8), dp(8));
        procBand.addView(rateSlider, lp(MATCH, WRAP, 0, 0));
        rateSlider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int value, boolean fromUser) {
                // The thumb position goes through the touch curve (SliderCurve); the core gets its own slider scale.
                if (fromUser && !applying) { b.setSlider(SliderCurve.toValue(value, SLIDER_POSITIONS, SLIDER_POSITIONS, SliderCurve.K_PROCESSING)); host.refresh(); }
            }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });

        queueRow = row();
        queueCheck = new CheckBox(this);
        Ui.checkBox(queueCheck, pal);
        queueCheck.setMinHeight(dp(Ui.COMPACT_TOUCH));
        queueCheck.setMinimumHeight(dp(Ui.COMPACT_TOUCH));
        queueCheck.setText("Queue length limit:");
        LinearLayout queueNumber = queueRow;
        if (Ui.hugeText(this)) {   // the number under its name; beside it "2000" was cut to "20"
            queueRow.setOrientation(LinearLayout.VERTICAL);
            queueRow.setGravity(android.view.Gravity.START);
            queueNumber = row();
        }
        queueRow.addView(queueCheck, lp(WRAP, WRAP, 0, 0));
        if (queueNumber != queueRow) queueRow.addView(queueNumber, lp(MATCH, WRAP, 0, 0));
        queueValue = number(1, 1000000L);
        queueNumber.addView(queueValue, lpSide(0, WRAP, 1, 4, 4));
        queueEvents = text("events", Ui.LABEL, false);
        queueNumber.addView(queueEvents, lp(WRAP, WRAP, 0, 0));
        procBand.addView(queueRow, lp(MATCH, WRAP, 0, 2));
        queueCheck.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton c, boolean on) {
                if (applying || on == (b.n[PlayerBridge.N_QUEUE_CHECKED] != 0)) return;
                b.setQueueLimitChecked(on);
                host.refresh();
            }
        });
        wireNumber(queueValue, true);
        nameNumber(queueValue, queueCheck);
        overflowLabel = fieldLabel(UiWords.OVERFLOW + ":");   // (review F3): from the shared word table
        overflowSpinner = new ChoiceSpinner(this, UiWords.OVERFLOW);
        procBand.addView(fieldRow(overflowLabel, overflowSpinner), lp(MATCH, WRAP, 0, 6));
        // why the row is greyed, on a line of its own (beside the drop-down it cut the chosen value on a 360 dp phone)
        overflowWhy = muted(org.midibottleneck.words.UiWords.USED_ONLY_WITH_QUEUE_LIMIT, Ui.LABEL, false);
        overflowWhy.setVisibility(View.GONE);
        procBand.addView(overflowWhy, lp(MATCH, WRAP, 0, 2));
        overflowSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
                if (applying || pos == b.n[PlayerBridge.N_OVERFLOW_SELECTED]) return;
                b.setOverflow(pos);
                host.refresh();
            }
            @Override public void onNothingSelected(AdapterView<?> p) {}
        });
        // the smaller copy of the queue pressure meter (the Live tab has the larger one)
        queueMeterSmall = new QueueMeterView(this, pal, true);
        queueMeterSmall.setVisibility(View.GONE);
        procBand.addView(queueMeterSmall, lp(MATCH, WRAP, 0, 8));

        // ---- Setup tab, third part: PLAYBACK STATISTICS, the few key figures of the Live tab's tiles (a tap opens Live)
        // in landscape PLAYBACK STATISTICS move to the left column (under the file) and SYNTH STATISTICS stay alone in the
        // right one, under the processing model; portrait keeps the order file, processing model, playback, synth (placeSetupStats)
        final LinearLayout statsBand = band(cols[TabModel.SETUP].second());
        setupPlaybackBand = statsBand;
        final LinearLayout synthBand = band(cols[TabModel.SETUP].second());
        setupSynthBand = synthBand;
        playbackStats = column();
        playbackStats.setBackground(Ui.tile(this, pal));
        playbackStats.setPadding(dp(10), dp(5), dp(10), dp(5));
        playbackStats.setClickable(true);
        playbackStats.setFocusable(true);
        playbackStats.setContentDescription("Playback statistics. Opens the Live tab with all of them");
        ripple(playbackStats);
        LinearLayout statsTop = row();   // like "Synth statistics" on the Live tab: a small caption and a chevron
        TextView statsCaption = Look.caption(this, pal, "Playback statistics");
        statsCaption.setTextSize(Ui.CAPTION);
        statsTop.addView(statsCaption, lp(0, WRAP, 1, 0));
        TextView statsMore = text("›", Ui.HEADING, true);
        statsMore.setTextColor(pal.accentText);
        statsTop.addView(statsMore, lp(WRAP, WRAP, 0, 0));
        playbackStats.addView(statsTop, lp(MATCH, WRAP, 0, 0));
        for (int i = 0; i < PlaybackSummary.CAPTIONS.length; i++) {
            LinearLayout r = row();
            TextView cap = muted(PlaybackSummary.CAPTIONS[i], Ui.CAPTION, false);
            Look.tileCaption(cap);
            r.addView(cap, lp(0, WRAP, 1, 0));
            playbackValue[i] = new StableValueText(this, Ui.VALUE, pal.text);
            playbackValue[i].setSingleLine(true);
            playbackValue[i].reserve(PlaybackSummary.LONGEST[i]);
            r.addView(playbackValue[i], lp(WRAP, WRAP, 0, 0));
            playbackStats.addView(r, lp(MATCH, WRAP, 0, 3));
        }
        playbackStats.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showTab(TabModel.LIVE); }
        });
        statsBand.addView(playbackStats, lp(MATCH, WRAP, 0, 2));
        synthBriefSetup = briefBox("Synth statistics", briefSetup);
        synthBand.addView(synthBriefSetup, lp(MATCH, WRAP, 0, 2));

        // ---- Live tab, first part: the statistics tiles
        final LinearLayout statBand = band(cols[TabModel.LIVE].first());
        // (The hidden layout test that a long press on the tiles used to start is not part of the normal app any more.)
        // The cells of the desktop Analysis window's Playback statistics (same captions, same cell order in the code), laid out
        // as compact tiles: Playback and Effective speed side by side, the two widest values (Timeline / output and Lag) on
        // a whole row each. Values wrap instead of scrolling sideways, and a tile never shrinks back (DD-158).
        // P16: the desktop's 2 columns x 4 rows. Playing / Paused / Stopped has no tile of its own: a tiny sign in the Timeline
        // tile's caption (the opening message of an output still shows there too). The 8th place is "Messages per transfer"
        // while a direct USB device is the output; otherwise Lag takes the whole last row.
        final int[][] cellRows = { { 1, 5 }, { 2, 3 }, { 4, 7 } };
        boolean firstRow = true;
        for (int[] cells : cellRows) {
            LinearLayout r = new LinearLayout(this);
            r.setOrientation(LinearLayout.HORIZONTAL);
            for (int k = 0; k < cells.length; k++) {
                LinearLayout.LayoutParams cp = lp(0, WRAP, 1, 0);
                if (k == 1) cp.leftMargin = dp(6);
                r.addView(statCell(cells[k]), cp);
            }
            statBand.addView(r, lp(MATCH, WRAP, 0, firstRow ? 2 : 6));
            firstRow = false;
        }
        statCell(0);   // the Playback value is kept (its text feeds the sign) but has no tile
        usbCell = column();
        usbCell.setBackground(Ui.tile(this, pal));
        usbCell.setPadding(dp(10), dp(5), dp(10), dp(5));
        TextView usbCaption = muted("Messages per transfer", Ui.CAPTION, false);
        Look.tileCaption(usbCaption);
        usbCell.addView(usbCaption);
        usbStatValue = new StableValueText(this, Ui.VALUE, pal.text);
        usbCell.addView(usbStatValue, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 1));
        usbCell.setVisibility(View.GONE);
        LinearLayout lastRow = new LinearLayout(this);
        lastRow.setOrientation(LinearLayout.HORIZONTAL);
        lastRow.addView(statCell(6), lp(0, WRAP, 1, 0));
        LinearLayout.LayoutParams up = lp(0, WRAP, 1, 0);
        up.leftMargin = dp(6);
        lastRow.addView(usbCell, up);
        statBand.addView(lastRow, lp(MATCH, WRAP, 0, 6));

        // ---- Live tab, second part: queue pressure, Reset statistics and Analysis, then (built-in synth only) level and summary
        final LinearLayout liveBand = band(cols[TabModel.LIVE].second());
        queueMeter = new QueueMeterView(this, pal, false);
        queueMeter.setVisibility(View.GONE);
        liveBand.addView(queueMeter, lp(MATCH, WRAP, 0, 2));
        LinearLayout actions = row();
        resetButton = button(UiWords.RESET_STATISTICS);
        resetButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { b.resetStatistics(); SynthTabView.resetStatistics(); ClipMeterView.resetPeaks(); host.refresh(); }   // P16: the synth figures too; and the Peak level
        });
        actions.addView(resetButton, lpSide(0, WRAP, 1, 0, 3));
        analysisButton = button("Analysis ›");
        analysisButton.setContentDescription("Analysis page");
        analysisButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (b.n[PlayerBridge.N_SEEK_ENABLED] != 0) startActivity(new Intent(MainActivity.this, AnalysisActivity.class));
                else android.widget.Toast.makeText(MainActivity.this, "Load a file first.", android.widget.Toast.LENGTH_SHORT).show();
            }
        });
        actions.addView(analysisButton, lpSide(0, WRAP, 1, 3, 0));
        liveBand.addView(actions, lp(MATCH, WRAP, 0, 8));
        // The built-in synth's level (colourful bar, CLIP light, compact volume control), shown only while it is the output.
        synthLevel = new ClipMeterView(this, pal, true);
        synthLevel.setVisibility(View.GONE);
        liveBand.addView(synthLevel, lp(MATCH, WRAP, 0, 12));
        // Below it (P16): SYNTH STATISTICS in the style of Setup's PLAYBACK STATISTICS, for both synths; a tap opens the synth tab
        // with all of them (the BASSMIDI companion's figures were tiles here before; they are all on the synth tab).
        synthBriefLive = briefBox("Synth statistics", briefLive);
        liveBand.addView(synthBriefLive, lp(MATCH, WRAP, 0, 6));

        // ---- synth tab: the settings and the statistics of the synth that is the output, one view
        synthTab = new SynthTabView(this, pal, new SynthTabView.Host() {
            @Override public void pickBank() {   // P16: the player's own picker, DLS variant; its "Open any other way..." is Android's
                try { startActivityForResult(DlsPicker.intent(MainActivity.this), REQUEST_DLS_PICKER); }
                catch (RuntimeException e) { pickBankOther(); }
            }
            @Override public void openCompanion() { MainActivity.this.openCompanion(); }
            @Override public View home() { return homeView; }
        });
        synthTab.setBassSource(new SynthTabView.BassSource() {
            @Override public SynthTabModel model() {   // P16: the most voices at once is the largest "sounding" seen since the reset
                CompanionSynthModel c = host.companionSynthModel();
                return SynthTabText.bass(c, c != null && c.available ? SynthTabView.RESET.bassMostVoices(c.voices) : -1, c != null && c.available ? SynthTabView.RESET.bassWorstPercent(c.renderPeakPercent) : -1);
            }
        });
        cols[TabModel.SONIVOX].first().addView(synthTab, lp(MATCH, WRAP, 0, 0));

        // ---- the playback bar is docked at the bottom on every tab (its padding follows the insets, see the listener above)
        root.addView(transport, lp(MATCH, WRAP, 0, 0));

        showTab(TabModel.selected());
        applyWide();
        built = true;
        return root;
    }

    /**
     * Wide screens (landscape phones, tablets: 540 dp or more) show each tab's two groups side by side, so landscape needs hardly
     * any more scrolling than portrait (the playback bar follows the size by itself).
     */
    /** Setup's PLAYBACK STATISTICS: the left column in landscape (under the file), above SYNTH STATISTICS in portrait. */
    private void placeSetupStats(boolean wide) {
        if (setupPlaybackBand == null || setupSynthBand == null) return;
        LinearLayout left = columns[TabModel.SETUP].first(), right = columns[TabModel.SETUP].second();
        ViewGroup want = wide ? left : right;
        if (setupPlaybackBand.getParent() == want) return;
        ViewGroup.LayoutParams keep = setupPlaybackBand.getLayoutParams();
        ((ViewGroup) setupPlaybackBand.getParent()).removeView(setupPlaybackBand);
        if (wide) left.addView(setupPlaybackBand, keep);
        else right.addView(setupPlaybackBand, Math.max(0, right.indexOfChild(setupSynthBand)), keep);
    }

    private void applyWide() {
        boolean wide = PlaybackBar.isWide(getResources().getConfiguration().screenWidthDp);
        for (AdaptiveColumns c : columns) c.setLandscape(wide);   // (the playback bar follows the size by itself)
        columns[TabModel.SONIVOX].setSpanFirst(true);   // the synth tab splits its sections into two columns itself, across the full width
        synthTab.setLandscape(wide);
        placeSetupStats(wide);
        // P16: in landscape the three tabs sit in the top bar's right half (beside the title, output and file name)
        ViewGroup want = wide ? headerTabs : tabBoxView;
        if (tabs.getParent() != want) {
            ((ViewGroup) tabs.getParent()).removeView(tabs);
            if (wide) headerTabs.addView(tabs, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER_VERTICAL));
            else tabBoxView.addView(tabs, 0, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, 0));
        }
        headerTabs.setVisibility(wide ? View.VISIBLE : View.GONE);
        tabBoxView.setVisibility(wide ? View.GONE : View.VISIBLE);
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);   // (rotation and size changes are handled here, the screen is not rebuilt)
        // the text sizes were turned into pixels with the font size of the time the screen was built, and the manifest
        // keeps this activity from being rebuilt by the system when the font size changes: build it again here
        if (newConfig.fontScale != shownFontScale) { shownFontScale = newConfig.fontScale; recreate(); return; }
        if (built) applyWide();
        // the sheet takes its width when it is built; after a turn it is dismissed and discarded, so the next
        // opening is built at the new width (every option reads its state from the settings when built)
        if (sheet != null) { sheet.dismiss(); sheet = null; }
    }

    // ------------------------------------------------------------------------------------------------ the companion app

    /** True when the BASSMIDI Synth companion app is installed (needs the package to be named in the manifest's queries). */
    private boolean companionInstalled() {
        try { return getPackageManager().getLaunchIntentForPackage(COMPANION_PACKAGE) != null; }
        catch (RuntimeException e) { return false; }
    }

    // ---- Bluetooth MIDI: nothing is asked at start; Android's picker (or the Android 6-7 list) opens only on a tap

    /** A Bluetooth entry of the Output list was tapped: a device connected before is connected again, else the picker opens. */
    private void bluetoothAction(String entry) {
        if (BluetoothTexts.isOffEntry(entry) || !host.bluetoothOn()) {   // Bluetooth is off: say so, offer Android's Bluetooth settings (no permission), ask nothing of Android
            host.note(BluetoothTexts.BLUETOOTH_OFF);
            new AlertDialog.Builder(this).setTitle("Bluetooth is off").setMessage(BluetoothTexts.BLUETOOTH_OFF)
                .setPositiveButton("Bluetooth settings", new android.content.DialogInterface.OnClickListener() {
                    @Override public void onClick(android.content.DialogInterface d, int which) {
                        try { startActivity(new android.content.Intent(android.provider.Settings.ACTION_BLUETOOTH_SETTINGS)); }
                        catch (RuntimeException ignored) { }
                    }
                }).setNegativeButton(android.R.string.cancel, null).show();
            return;
        }
        BluetoothTexts.Known k = host.bluetoothKnownFor(entry);
        if (k != null) { bluetoothForOutput = true; host.connectBluetooth(k.address, k.name, true); return; }
        startBluetoothPick(true);
    }

    /** Opens Android's device picker (Android 8+) or the list of paired devices (Android 6-7). {@code forOutput}: from the Output list. */
    void startBluetoothPick(final boolean forOutput) {
        bluetoothForOutput = forOutput;
        switch (host.bluetoothWay()) {
            case PICKER:
                host.bluetoothSearchOpening();   // a device the player is still reaching does not show in the search
                boolean started = BluetoothPick.start(this, REQUEST_BLUETOOTH, new BluetoothPick.Failed() {
                    @Override public void failed(final String reason) {
                        runOnUiThread(new Runnable() {
                            @Override public void run() {
                                boolean nothing = BluetoothTexts.pickerFoundNothing(reason);   // Android 13+ search found nothing
                                showMessage(nothing ? BluetoothTexts.PICKER_NOTHING_TITLE : BluetoothTexts.PICKER_FAILED_TITLE,
                                    (nothing ? BluetoothTexts.PICKER_NOTHING : BluetoothTexts.PICKER_FAILED)
                                    + (reason == null || reason.trim().isEmpty() ? "" : "\n\nDetails: Android said \"" + reason.trim() + "\"."));
                            }
                        });
                    }
                });
                if (!started) showMessage(BluetoothTexts.NO_PICKER_TITLE, BluetoothTexts.NO_PICKER);
                break;
            case PAIRED_LIST:
                showPairedList(forOutput);
                break;
            default:
                showMessage(BluetoothTexts.NO_PICKER_TITLE, BluetoothTexts.NO_PICKER);
                break;
        }
    }

    /** Android 6-7: the devices paired in Android's Bluetooth settings (install-time permission, no box). */
    private void showPairedList(final boolean forOutput) {
        final java.util.List<String[]> paired = PairedBluetoothList.read(this);
        if (paired.isEmpty()) { showMessage(BluetoothTexts.NO_PAIRED_TITLE, BluetoothTexts.NO_PAIRED); return; }
        String[] names = new String[paired.size()];
        for (int i = 0; i < names.length; i++) names[i] = paired.get(i)[0];
        new AlertDialog.Builder(this).setTitle(BluetoothTexts.PAIRED_TITLE)
            .setItems(names, new DialogInterface.OnClickListener() {
                @Override public void onClick(DialogInterface d, int which) {
                    host.connectBluetooth(paired.get(which)[1], paired.get(which)[0], forOutput);
                }
            })
            .setNegativeButton(android.R.string.cancel, new DialogInterface.OnClickListener() {
                @Override public void onClick(DialogInterface d, int which) { host.note(BluetoothTexts.CANCELLED); }
            })
            .show();
    }

    private void showMessage(String title, String message) {
        if (isFinishing() || isDestroyed()) return;
        Ui.helpWindow(this, title, message);
    }

    private void openCompanion() {
        try {
            Intent launch = getPackageManager().getLaunchIntentForPackage(COMPANION_PACKAGE);
            if (launch == null) { companionIsInstalled = false; host.refresh(); return; }
            launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(launch);
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(this, "Could not open the MIDIBottleneck Synth app.", android.widget.Toast.LENGTH_SHORT).show();
        }
    }

    // ------------------------------------------------------------------------------------------------ tabs and the Pages sheet

    /** Shows one tab's page and hides the others; the choice is kept for the run of the app only. */
    private void showTab(int index) {
        TabModel.select(index);
        int shown = TabModel.selected();
        for (int k = 0; k < tabScrolls.length; k++) tabScrolls[k].setVisibility(k == shown ? View.VISIBLE : View.GONE);
        if (tabs != null) tabs.select(shown, false);
        if (homeView != null) homeView.requestFocus();   // a number box being typed in applies its value and lets go
        if (built && b != null) host.refresh();          // the page that is shown now is drawn up to date
    }

    /** The Setup tab's "Open MIDI..." button and the first row of the Pages sheet: cancels a running load, else shows the file picker. */
    private void openMidiOrCancel() {
        if (b == null) return;
        if (b.n[PlayerBridge.N_LOADING] != 0) { b.cancelLoad(); host.refresh(); return; }
        // The player's own picker (Recent / Latest / Faves / Browse, search); its "Open any other way..." comes back as
        // RESULT_OTHER and shows Android's app chooser (see onActivityResult).
        startActivityForResult(new Intent(MainActivity.this, PickerActivity.class), REQUEST_PICKER);
    }

    /** true while the chosen output is the built-in FM synth (the Synth page then is the FM page). */
    private boolean fmOutputChosen() {
        Object chosen = chosenOutput();
        return chosen != null && OutputChoice.FM_SHOWN.equals(chosen.toString());
    }

    /** Opens the Pages sheet (or closes it when it is open). */
    private void showPages() {
        if (b == null) return;
        if (sheet == null) {
            sheet = new PagesSheet(this, pal, new PagesSheet.Callbacks() {
                @Override public PlayerBridge bridge() { return host.bridge(); }
                @Override public String openMidiText() { return openButton.getText().toString(); }
                @Override public void openMidiClicked() { openMidiOrCancel(); }
                @Override public void songsClicked() { showSongs(); }   //
                @Override public boolean pauseHeadphones() { return host.pauseHeadphones(); }   //
                @Override public void pauseHeadphonesToggled(boolean on) { remembered.userChosePauseHeadphones(on); }
                @Override public boolean showBassPorts() { return RouteCatalog.showCompanionPorts; }   //
                @Override public boolean bassAppInstalled() { return companionIsInstalled; }
                @Override public void bassPortsToggled(boolean on) { remembered.userChoseBassPorts(on); }   //
                @Override public void openPage(int pageId) {
                    Class<?> target;
                    switch (pageId) {
                        case PagesModel.ANALYSIS: target = AnalysisActivity.class; break;
                        case PagesModel.CHANNELS: target = ChannelsActivity.class; break;
                        case PagesModel.ROUTING: target = TrackRoutingActivity.class; break;
                        case PagesModel.SYNTH: target = fmOutputChosen() ? FmSettingsActivity.class : SynthSettingsActivity.class; break;   //
                        case PagesModel.HELP: target = HelpActivity.class; break;
                        default: target = AboutActivity.class;
                    }
                    startActivity(new Intent(MainActivity.this, target));
                }
                @Override public void optionToggled(int which) { remembered.userToggled(which); }   // flips it in the core, redraws, remembers the new state
                @Override public void usbSendClicked() {   // Android-only "USB sending": a small dialog; the choice is remembered and applies live
                    usbSendDialog = new UsbSendDialog(MainActivity.this, pal, new UsbSendDialog.Listener() {
                        @Override public void onChosen(org.midibottleneck.core.route.UsbSendMode mode, boolean forMarked) {
                            remembered.userChoseUsbSend(mode, forMarked);
                            if (sheet != null) sheet.refresh();
                        }
                        @Override public void onMarked(String deviceKey, boolean marked) {
                            remembered.userMarkedUsbDevice(deviceKey, marked);
                            if (sheet != null) sheet.refresh();
                        }
                    });
                    usbSendDialog.show();
                }
                @Override public void allowanceClicked() {   // the small dialog; the value applies at once and is remembered
                    showAllowance();
                }
                @Override public String usbModeLabel() {   // the choice in force for the open device (its group), else the normal one
                    String key = org.midibottleneck.core.route.UsbMidiRoute.activeDeviceKey();
                    return (key.isEmpty() ? org.midibottleneck.core.route.UsbSendChoice.NORMAL.get() : org.midibottleneck.core.route.UsbSendChoice.modeFor(key)).label()
                        + (org.midibottleneck.core.route.UsbSendChoice.isMarked(key) ? " (marked device)" : "");
                }
                @Override public void midiInClicked() {   // MIDI In: choose inputs, switch on (off at every start); the ticked names are remembered
                    midiInDialog = new MidiInDialog(MainActivity.this, host, new MidiInDialog.Listener() {
                        @Override public void onDeviceChosen(String name, boolean ticked) { host.rememberMidiInDevice(name, ticked); midiTickedAt = 0; }
                        @Override public void onChanged() { midiTickedAt = 0; if (sheet != null) sheet.refresh(); host.refresh(); }
                        @Override public void showAndroidEntriesToggled(boolean on) { remembered.userChoseShowAndroidEntries(on); midiTickedAt = 0; host.refresh(); }   // P16: in the MIDI In dialog now
                        @Override public void connectBluetooth() { startBluetoothPick(false); }   // a Bluetooth keyboard
                    });
                    midiInDialog.show();
                }
                @Override public String midiInText() {
                    PlayerBridge br = host.bridge();
                    if (br == null || !br.liveAvailable()) return null;
                    if (host.midiInOpening()) return MidiInModel.ROW_OPENING;   // the real state while the inputs open in the background
                    long now = android.os.SystemClock.elapsedRealtime();
                    if (midiTickedAt == 0 || now - midiTickedAt > 1000) {
                        int n = 0;
                        for (String e : br.liveItems()) if (MidiInModel.ticked(e)) n++;
                        midiTicked = n;
                        midiTickedAt = now;
                    }
                    return MidiInModel.rowText(br.liveOn(), midiTicked);
                }
            });
        }
        if (sheet.isShowing()) { sheet.dismiss(); return; }
        b = host.bridge();
        sheet.show();
    }

    private void dismissSheet() {
        if (songsDialog != null) { songsDialog.dismiss(); songsDialog = null; }
        if (sheet != null) sheet.dismiss();
    }

    /** a screen reader says the caption beside the box with its number (the caption changes with the processing model). */
    private void showAllowance() {
        final PlayerBridge pb = host.bridge();
        if (pb == null) return;
        OutputPacedDialog.show(this, pal, pb.n[PlayerBridge.N_PACED_ALLOWANCE_US], new OutputPacedDialog.Listener() {
            @Override public void onChosen(int microseconds) {
                remembered.userChoseOutputPacedAllowance(microseconds);
                if (sheet != null) sheet.refresh();
            }
        });
    }

    private static void nameNumber(NumberBox box, View caption) {
        if (box.getId() == View.NO_ID) box.setId(View.generateViewId());
        caption.setLabelFor(box.getId());
    }

    /** A number box: tap to type, drag sideways to change the value (see {@link NumberBox}). */
    private NumberBox number(long min, long max) {
        NumberBox e = new NumberBox(this, pal);
        e.setGravity(Gravity.END);
        e.setCompact();
        e.setMinWidth(dp(72));
        e.setRange(min, max);
        e.setHome(homeView);
        return e;
    }

    /**
     * A numeric field applies its value when the user presses Done, closes the keyboard, taps outside the box or leaves the
     * field in any other way (all of them end typing, and ending typing is losing the focus); a sideways drag changes the
     * value at once.
     */
    private void wireNumber(final NumberBox e, final boolean queue) {
        e.setScrub(new NumberBox.Scrub() {
            @Override public long current() { return b.n[queue ? PlayerBridge.N_QUEUE_VALUE : PlayerBridge.N_PROC_VALUE]; }
            @Override public void changed(long value) {
                if (queue) b.dragQueueValue(value); else b.setProcessingValue(value);   // a drag step
                host.refresh();
            }
        });
        // a drag that would restart playback does it once, when the finger lifts
        if (queue) e.setOnScrubEnd(new Runnable() {
            @Override public void run() {
                if (b == null) return;
                b.endQueueDrag();
                host.refresh();
            }
        });
        // touch and hold opens a list of common values for what the box means now; a pick is applied as
        // typed text is (commit)
        e.setOnHold(new Runnable() {
            @Override public void run() {
                if (b == null || !e.isEnabled()) return;
                final int kind = (int) b.n[queue ? PlayerBridge.N_QUEUE_COMMON : PlayerBridge.N_PROC_COMMON];
                if (!CommonValues.hasKind(kind)) return;
                final TextView caption = queue ? queueCheck : serviceLabel;
                String title = caption.getText().toString().trim();
                if (title.endsWith(":")) title = title.substring(0, title.length() - 1);
                CommonPicker.show(MainActivity.this, title, kind,
                        b.n[queue ? PlayerBridge.N_QUEUE_MIN : PlayerBridge.N_PROC_MIN], b.n[queue ? PlayerBridge.N_QUEUE_MAX : PlayerBridge.N_PROC_MAX],
                        b.n[queue ? PlayerBridge.N_QUEUE_COMMON_DEFAULT : PlayerBridge.N_PROC_COMMON_DEFAULT],
                        b.n[queue ? PlayerBridge.N_QUEUE_VALUE : PlayerBridge.N_PROC_VALUE], e, new CommonPicker.Apply() {
                            @Override public void apply(long value) {
                                if (queue) b.setQueueValue(value); else b.setProcessingValue(value);
                                host.refresh();
                            }
                        });
            }
        });
        // the hold's fill, shown only when a hold would open the list
        HoldFill.attach(e, pal.accent, Ui.dp(this, Ui.CONTROL_RADIUS), new HoldFill.Armed() {
            @Override public boolean now() {
                return b != null && e.isEnabled() && !e.hasFocus()
                        && CommonValues.hasKind((int) b.n[queue ? PlayerBridge.N_QUEUE_COMMON : PlayerBridge.N_PROC_COMMON]);
            }
        });
        e.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int action, android.view.KeyEvent ev) {
                if (action == EditorInfo.IME_ACTION_DONE) { e.finishTyping(); return true; }
                return false;
            }
        });
        e.setOnFocusChangeListener(new View.OnFocusChangeListener() {
            @Override public void onFocusChange(View v, boolean hasFocus) { if (!hasFocus) commit(e, queue); }
        });
    }

    private void commit(EditText e, boolean queue) {
        if (applying) return;
        long value;
        if (org.midibottleneck.words.SpokenNumber.tooLong(e.getText())) value = b.n[queue ? PlayerBridge.N_QUEUE_MAX : PlayerBridge.N_PROC_MAX];   // more digits than a number holds: the highest one, as for any other too large number
        else try { value = (!queue && b.n[PlayerBridge.N_PROC_DECIMALS] == 3) ? msTextToUs(e.getText().toString()) : Long.parseLong(e.getText().toString().trim()); }
        catch (NumberFormatException ex) { host.refresh(); return; }
        long current = b.n[queue ? PlayerBridge.N_QUEUE_VALUE : PlayerBridge.N_PROC_VALUE];
        if (value == current) return;
        if (queue) b.setQueueValue(value); else b.setProcessingValue(value);
        host.refresh();
    }

    // ------------------------------------------------------------------------------------------------ drawing

    private void setItems(Spinner spinner, String joined, int selected) {
        setItems(spinner, joined.isEmpty() ? new String[0] : joined.split("\n", -1), selected, null, 0);
    }

    /**
     * The list with one entry in a colour of its own (the Output list's placeholder: red "(unplugged)", "(disconnected)",
     * "(not connected)", or amber while a Bluetooth device connects); {@code marked} null = no such entry.
     */
    private void setItems(Spinner spinner, String[] items, int selected, final String marked, int colour) {
        final ArrayAdapter<String> base = Ui.compactAdapter(this, items, pal);
        base.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        android.widget.SpinnerAdapter adapter = marked == null ? base : new MarkedEntryAdapter(base, marked, colour);
        // a thin line where the MIDI output devices meet the built-in synth (laid over a row, no height added)
        if (spinner == outputSpinner) {
            int[] above = OutputChoice.dividersAbove(items, outputCoreCount);
            if (above.length > 0) adapter = new DividerRowsAdapter(adapter, above, pal);
        }
        // the Output list's Bluetooth entries (actions) set apart: a line above them, accent colour, italic
        if (spinner == outputSpinner && outputActionStart >= 0) adapter = new ActionRowsAdapter(adapter, outputActionStart, pal);
        if (spinner instanceof ChoiceSpinner) ((ChoiceSpinner) spinner).setFirstAction(spinner == outputSpinner ? outputActionStart : -1);   // actions get no radio mark
        spinner.setAdapter(adapter);
        if (selected >= 0 && selected < items.length) spinner.setSelection(selected, false);
    }

    /** The selected Output entry, or null while the red "(unplugged)" placeholder is the one shown (it is not an output). */
    private Object chosenOutput() {
        return outputPlaceholder != null && outputSpinner.getSelectedItemPosition() == outputCoreCount ? null : outputSpinner.getSelectedItem();
    }

    /**
     * Draws one entry of a list in a given colour, in the closed box and in the open list (the rest comes from the wrapped
     * adapter). every row of the open list is painted, the other rows back in the colour the list gave them
     * first (a recycled row view never keeps the mark's colour, and the mark never depends on which view Android hands back).
     */
    private static final class MarkedEntryAdapter extends android.widget.BaseAdapter implements android.widget.SpinnerAdapter {
        private final ArrayAdapter<String> base;
        private final String marked;
        private final int color;

        MarkedEntryAdapter(ArrayAdapter<String> base, String marked, int color) { this.base = base; this.marked = marked; this.color = color; }

        @Override public int getCount() { return base.getCount(); }
        @Override public Object getItem(int position) { return base.getItem(position); }
        @Override public long getItemId(int position) { return position; }
        private android.content.res.ColorStateList rowColours;   // the open list's own row colours (from a fresh row, before any paint)

        @Override public View getView(int position, View convertView, ViewGroup parent) {
            View v = base.getView(position, convertView, parent);   // the box sets its own colour on every call (enabled or greyed)
            if (v instanceof TextView && isMarked(position)) ((TextView) v).setTextColor(color);
            return v;
        }

        /**
         * The open list's rows are plain text rows of this adapter, made like the list's own first row (size, font, side padding,
         * least height, colours) but wrapping: a long entry ("NAME (Bluetooth) (disconnected)") takes a second line instead of
         * being cut off (Android 9's own row stays one line even when told to wrap). The marked row is in the mark's colour.
         */
        @Override public View getDropDownView(int position, View convertView, ViewGroup parent) {
            TextView row = convertView instanceof TextView && convertView.getTag() == WRAP_ROW ? (TextView) convertView : null;
            if (row == null) {
                View v = base.getDropDownView(position, null, parent);   // a fresh row of the list's own look, used as the model
                if (!(v instanceof TextView)) return v;
                TextView model = (TextView) v;
                if (rowColours == null) rowColours = model.getTextColors();
                int gap = Math.round(6 * parent.getResources().getDisplayMetrics().density);
                row = new WrapRow(parent.getContext());
                row.setTag(WRAP_ROW);
                row.setLayoutParams(new android.widget.AbsListView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                row.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, model.getTextSize());
                row.setTypeface(model.getTypeface());
                row.setPadding(model.getPaddingLeft(), model.getPaddingTop() + gap, model.getPaddingRight(), model.getPaddingBottom() + gap);
                ViewGroup.LayoutParams lp = model.getLayoutParams();
                row.setMinHeight(Math.max(model.getMinHeight(), lp != null && lp.height > 0 ? lp.height : 0));
                row.setGravity(model.getGravity());
                row.setMaxLines(3);
                row.setEllipsize(android.text.TextUtils.TruncateAt.END);
            }
            row.setText(String.valueOf(base.getItem(position)));
            if (isMarked(position)) row.setTextColor(color);
            else if (rowColours != null) row.setTextColor(rowColours);
            return row;
        }

        private static final Object WRAP_ROW = new Object();

        /** A text row that never scrolls sideways (on the G6's Android 9 a list row is set to one endless line after it is made). */
        private static final class WrapRow extends TextView {
            WrapRow(android.content.Context c) { super(c); }
            @Override public void setHorizontallyScrolling(boolean whether) { super.setHorizontallyScrolling(false); }
        }

        private boolean isMarked(int position) { return marked.equals(base.getItem(position)); }
    }

    /** the Processing time per event box shows milliseconds with three decimals ("0.100"); the value stays microseconds. */
    private void setProcessingNumber(long us, boolean ms) {
        int wanted = ms ? (InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL) : InputType.TYPE_CLASS_NUMBER;
        if (processingValue.getInputType() != wanted && !processingValue.hasFocus()) processingValue.setInputType(wanted);
        if (!ms) { setNumber(processingValue, us); return; }
        if (processingValue.hasFocus()) return;
        if (processingText == null || us != processingTextOf) { processingTextOf = us; processingText = CommonValues.usAsMs3(us); }
        final String s = processingText;
        if (!processingValue.getText().toString().equals(s)) processingValue.setText(s);
    }

    /** Typed milliseconds (decimals allowed) to whole microseconds, rounded; NumberFormatException when it is not a number. */
    private static long msTextToUs(String text) {
        String t = text.trim().replace(",", "");
        if (t.endsWith("ms")) t = t.substring(0, t.length() - 2).trim();
        double ms = Double.parseDouble(t);
        if (Double.isNaN(ms) || ms < 0 || ms > 4000000) throw new NumberFormatException(text);
        return Math.round(ms * 1000.0);
    }

    private void setNumber(EditText e, long value) {
        if (e.hasFocus()) return;             // never overwrite what the user is typing
        String s = Long.toString(value);
        if (!e.getText().toString().equals(s)) e.setText(s);
    }

    private void draw() {
        if (b == null) return;
        applying = true;
        final long[] n = b.n;
        final String[] t = b.t;
        parts.mark(P_HOST, System.nanoTime());
        setIfChanged(openButton, n[PlayerBridge.N_LOADING] != 0 ? "Cancel loading" : t[PlayerBridge.T_OPEN]);
        OpenMidiLook.setLoading(openButton, pal, n[PlayerBridge.N_LOADING] != 0);
        setIfChanged(fileText, t[PlayerBridge.T_FILE]);
        setIfChanged(fileInfo, t[PlayerBridge.T_FILE_INFO]);
        fileInfo.setVisibility(t[PlayerBridge.T_FILE_INFO].isEmpty() ? View.GONE : View.VISIBLE);
        loadBox.setVisibility(n[PlayerBridge.N_LOADING] != 0 ? View.VISIBLE : View.GONE);
        loadProgress.setProgress((int) n[PlayerBridge.N_LOAD_OVERALL]);
        setIfChanged(loadStatus, t[PlayerBridge.T_LOAD_STATUS]);

        // output
        String oi = t[PlayerBridge.T_OUTPUT_ITEMS];
        int os = (int) n[PlayerBridge.N_OUTPUT_SELECTED];
        // while the unplugged output is waited for (the core plays as None) a red last entry names it and is selected
        // this runs on every live update; the list and the keys below are worked out again only when something changed
        if (!oi.equals(coreShownOf)) { coreShownOf = oi; coreShownItems = OutputChoice.shownAll(OutputChoice.items(oi)); }
        final String[] coreShown = coreShownItems;
        final int btVersion = host.bluetoothVersion();
        // the entry may also be a Bluetooth device being connected (amber) or not connected (red), see OutputMark
        OutputMark mark = os == 0 ? host.outputMark() : null;
        String away = mark == null ? null : mark.text;
        outputPlaceholder = away;
        outputMarkColour = mark == null ? 0 : mark.colour(pal);
        outputMarkBarColour = mark == null ? 0 : mark.barColour(pal);
        outputCoreCount = coreShown.length;
        final OutputMark.Kind awayKind = away == null ? null : mark.kind;
        int shownSel = away == null ? os : coreShown.length;
        if (btVersion != listBtVersion || !oi.equals(outputItems) || awayKind != listAwayKind || !java.util.Objects.equals(away, listAway)) {
            outputItems = oi;
            listAway = away;
            listAwayKind = awayKind;
            listBtVersion = btVersion;
            String[] shownList = OutputChoice.withPlaceholder(coreShown, away);
            // the Bluetooth entries come last ("Connect NAME (Bluetooth)" for devices connected before, then
            // "Connect a Bluetooth MIDI device..."); they are actions, never the selected output
            java.util.List<String> actions = host.bluetoothActions();
            outputActionStart = actions.isEmpty() ? -1 : shownList.length;
            String[] all = new String[shownList.length + actions.size()];
            System.arraycopy(shownList, 0, all, 0, shownList.length);
            for (int k = 0; k < actions.size(); k++) all[shownList.length + k] = actions.get(k);
            setItems(outputSpinner, all, shownSel, away, outputMarkColour);
            lastOutput = shownSel;
        }
        else if (shownSel != lastOutput) { outputSpinner.setSelection(shownSel, false); lastOutput = shownSel; }
        setBoxEnabled(outputSpinner, null, n[PlayerBridge.N_OUTPUT_ENABLED] != 0);
        if (btVersion != disconnectBtVersion || os != disconnectSelected || !oi.equals(disconnectItems)) {   // the Disconnect button: read again only when something changed
            disconnectBtVersion = btVersion;
            disconnectSelected = os;
            disconnectItems = oi;
            bluetoothDisconnect.setVisibility(host.bluetoothSelectedAddress().isEmpty() ? View.GONE : View.VISIBLE);
        }
        if (midiInDialog != null) midiInDialog.refreshIfChanged();
        serviceHint.setVisibility(host.serviceRouteSelected() ? View.VISIBLE : View.GONE);
        if (b.liveOn()) { setIfChanged(liveLine, b.liveText()[0]); liveLine.setVisibility(View.VISIBLE); }   // MIDI In figures, their own line
        else liveLine.setVisibility(View.GONE);
        Object outputNow = chosenOutput();   // the companion app's button, beside the list, while its entry is the output
        companionButton.setVisibility(companionIsInstalled && outputNow != null && (outputNow.toString().contains("BASSMIDI") || outputNow.toString().equals(OutputChoice.BASS_SHOWN)) ? View.VISIBLE : View.GONE);

        // processing model
        setIfChanged(rateLabel, t[PlayerBridge.T_RATE_LABEL].equals("Rate:") ? "Rate model:" : t[PlayerBridge.T_RATE_LABEL]);   // the whole name, not the compact "Rate:"
        String ri = t[PlayerBridge.T_RATE_ITEMS];
        int rc = (int) n[PlayerBridge.N_RATE_CHOICE];
        if (!ri.equals(rateItems)) { rateItems = ri; setItems(rateSpinner, ri, rc); lastRate = rc; }
        else if (rc != lastRate) { rateSpinner.setSelection(rc, false); lastRate = rc; }
        boolean serviceVisible = n[PlayerBridge.N_PROC_VISIBLE] != 0 && !t[PlayerBridge.T_SERVICE_LABEL].isEmpty();
        serviceRow.setVisibility(serviceVisible ? View.VISIBLE : View.GONE);
        setIfChanged(serviceLabel, t[PlayerBridge.T_SERVICE_LABEL] + " ");
        setProcessingNumber(n[PlayerBridge.N_PROC_VALUE], n[PlayerBridge.N_PROC_DECIMALS] == 3);
        processingValue.setEnabled(n[PlayerBridge.N_PROC_ENABLED] != 0);
        setIfChanged(serviceUnit, " " + t[PlayerBridge.T_SERVICE_UNIT]);
        serviceUnit.setVisibility(n[PlayerBridge.N_UNIT_VISIBLE] != 0 ? View.VISIBLE : View.GONE);
        dinButton.setVisibility(n[PlayerBridge.N_DIN_VISIBLE] != 0 ? View.VISIBLE : View.GONE);
        dinButton.setEnabled(n[PlayerBridge.N_DIN_ENABLED] != 0);
        rateSlider.setVisibility(serviceVisible ? View.VISIBLE : View.GONE);
        // (the thumb moves only when its own position no longer gives the core's value: no jitter under the finger)
        if (SliderCurve.toValue(rateSlider.getProgress(), SLIDER_POSITIONS, SLIDER_POSITIONS, SliderCurve.K_PROCESSING) != n[PlayerBridge.N_SLIDER_VALUE])
            rateSlider.setProgress(SliderCurve.toPosition((int) n[PlayerBridge.N_SLIDER_VALUE], SLIDER_POSITIONS, SLIDER_POSITIONS, SliderCurve.K_PROCESSING));
        rateSlider.setEnabled(n[PlayerBridge.N_SLIDER_ENABLED] != 0);

        setIfChanged(queueCheck, t[PlayerBridge.T_QUEUE_CHECK]);
        queueCheck.setChecked(n[PlayerBridge.N_QUEUE_CHECKED] != 0);
        queueCheck.setEnabled(n[PlayerBridge.N_QUEUE_ENABLED] != 0);
        setNumber(queueValue, n[PlayerBridge.N_QUEUE_VALUE]);
        queueValue.setEnabled(n[PlayerBridge.N_QUEUE_VALUE_ENABLED] != 0);
        setIfChanged(queueEvents, " " + t[PlayerBridge.T_EVENTS_LABEL]);
        // greyed with words: Overflow is used only with Queue limit (the label says so while the limit is off)
        setIfChanged(overflowLabel, t[PlayerBridge.T_OVERFLOW_LABEL]);
        overflowWhy.setVisibility(n[PlayerBridge.N_OVERFLOW_ENABLED] == 0 && n[PlayerBridge.N_QUEUE_CHECKED] == 0 ? View.VISIBLE : View.GONE);
        String ov = t[PlayerBridge.T_OVERFLOW_ITEMS];
        int osel = (int) n[PlayerBridge.N_OVERFLOW_SELECTED];
        if (!ov.equals(overflowItems)) { overflowItems = ov; setItems(overflowSpinner, ov, osel); lastOverflow = osel; }
        else if (osel != lastOverflow) { overflowSpinner.setSelection(osel, false); lastOverflow = osel; }
        setBoxEnabled(overflowSpinner, overflowLabel, n[PlayerBridge.N_OVERFLOW_ENABLED] != 0);

        parts.mark(P_CONTROLS, System.nanoTime());   // "controls" was never marked, so its time showed under stat-cells+usb
        // statistics
        // (the cost of this block is measured apart: the adaptive tier draws half of the cells on one update, half on the next)
        final long statisticsStart = System.nanoTime();
        final boolean liveShown = tabs.selected() == TabModel.LIVE;   // the tiles are on the Live tab; a hidden tab is drawn when it is shown (showTab refreshes)
        for (int i = 0; i < PlayerBridge.STAT_CELLS; i++)
            if ((statsMask & (1 << i)) != 0 && (liveShown || i == 0)) statValue[i].showWrapped(t[STAT_TEXT[i]], true);   // the one unit spelling: events/s; a wrap only between two values (P16)
        if (tabs.selected() == TabModel.SETUP) {   // the few key figures of the Setup tab's box (only while it is shown)
            String[] v = PlaybackSummary.of(t[PlayerBridge.T_STAT_OUTPUT_RATE], t[PlayerBridge.T_STAT_QUEUE], t[PlayerBridge.T_STAT_LAG], t[PlayerBridge.T_STAT_EVENTS]);
            for (int i = 0; i < v.length; i++) playbackValue[i].showWrapped(v[i], false);
        }
        // "Messages per transfer" of the open direct USB device: shown only while there is one
        org.midibottleneck.core.route.UsbSendStats usbStats = org.midibottleneck.core.route.UsbMidiRoute.statistics();
        int usbVisibility = usbStats != null ? View.VISIBLE : View.GONE;
        if (usbCell.getVisibility() != usbVisibility) usbCell.setVisibility(usbVisibility);
        if (usbStats != null && tabs.selected() == TabModel.LIVE) usbStatValue.show(usbStats.text());
        parts.mark(P_CELLS, System.nanoTime());
        // the queue pressure meter (bar and text, the desktop's colours): the large one on the Live tab, the small one on Setup
        int limitedVisibility = n[PlayerBridge.N_QUEUE_LIMITED] != 0 ? View.VISIBLE : View.GONE;
        if (queueMeter.getVisibility() != limitedVisibility) { queueMeter.setVisibility(limitedVisibility); queueMeterSmall.setVisibility(limitedVisibility); }
        if (limitedVisibility == View.VISIBLE) {
            boolean pulse = n[PlayerBridge.N_OVERFLOW_PULSE] != 0;
            (tabs.selected() == TabModel.LIVE ? queueMeter : queueMeterSmall).update(n[PlayerBridge.N_OCCUPIED], n[PlayerBridge.N_LIMIT], pulse, t[PlayerBridge.T_PRESSURE]);
        }
        parts.mark(P_QUEUE, System.nanoTime());
        // built-in synth: level, CLIP light, volume and the summary under Reset statistics, and the full statistics of the
        // Sonivox tab (all hidden for every other output); only the shown page is updated
        Object chosen = chosenOutput();
        boolean synthOutput = chosen != null && chosen.toString().contains("Sonivox");
        int synthVisibility = synthOutput ? View.VISIBLE : View.GONE;
        if (synthLevel.getVisibility() != synthVisibility) synthLevel.setVisibility(synthVisibility);
        analysisButton.setAlpha(n[PlayerBridge.N_SEEK_ENABLED] != 0 ? 1f : 0.6f);   // a tap on the dimmed button says why
        long[] synthStats = null;   // the native reads are made once per update and shared by the CLIP meter and the brief boxes
        int[] synthSettings = null;
        boolean synthRead = false;
        if (synthOutput && tabs.selected() == TabModel.LIVE) {
            synthStats = org.midibottleneck.core.route.SynthMidiRoute.statistics();
            synthSettings = org.midibottleneck.core.route.SynthMidiRoute.settings();
            synthRead = true;
            synthLevel.update(synthStats, org.midibottleneck.core.route.SynthMidiRoute.meter(), synthSettings);
        }
        parts.mark(P_CLIP, System.nanoTime());
        boolean companionOutput = host.companionSelected();
        final int stateNow = (int) n[PlayerBridge.N_STATE];
        // SYNTH STATISTICS on Live and Setup (only the one that is shown is drawn)
        int briefVisibility = synthOutput || companionOutput ? View.VISIBLE : View.GONE;
        // (project decision of 12-07): on Setup the box also shows for the built-in synth (FM), with the figures its engine has
        // (it has no queue-fill figure, so that line is hidden for it).
        final boolean fmOutput = chosen != null && OutputChoice.FM_SHOWN.equals(chosen.toString());
        final int briefSetupVisibility = fmOutput ? View.VISIBLE : briefVisibility;
        // project decision of 12-08 ("it's about treating the FM synth in the UI the same way"): the box shows on Live too, as for the other synths.
        if (synthBriefLive.getVisibility() != briefSetupVisibility) synthBriefLive.setVisibility(briefSetupVisibility);
        if (synthBriefSetup.getVisibility() != briefSetupVisibility) synthBriefSetup.setVisibility(briefSetupVisibility);
        final int queueRowVisibility = fmOutput ? View.GONE : View.VISIBLE;
        for (StableValueText[] box : new StableValueText[][] { briefSetup, briefLive }) {
            final View briefQueueRow = (View) box[2].getParent();
            if (briefQueueRow.getVisibility() != queueRowVisibility) briefQueueRow.setVisibility(queueRowVisibility);
        }
        if (fmOutput && (tabs.selected() == TabModel.SETUP || tabs.selected() == TabModel.LIVE)) {
            final StableValueText[] box = tabs.selected() == TabModel.LIVE ? briefLive : briefSetup;
            final boolean[] problems = new boolean[box.length];
            final int[] fmLoad = org.midibottleneck.core.route.FmMidiRoute.load();
            // the load is the latest reading at every look (the engine's peak since the last look),
            // not the highest of a quarter second; a look with no new block keeps the last figure. (had gathered it while settling.)
            if (fmLoad.length > 6) {   // closed: nothing kept; running: playing or settling alike
                if (fmLoad[0] == 0) settleLoad.reset(); else fmLoad[1] = settleLoad.take(fmLoad[1], fmLoad[6] != 0);
            }
            final String[] v = SynthBrief.fmValues(fmLoad, org.midibottleneck.core.route.FmMidiRoute.counts(), problems);
            briefCaption(box, false);
            for (int i = 0; i < box.length; i++) {
                box[i].showWrapped(v[i], false);
                final int color = problems[i] ? pal.warn : pal.text;
                if (box[i].getCurrentTextColor() != color) box[i].setTextColor(color);
            }
        }
        if (briefVisibility == View.VISIBLE && (tabs.selected() == TabModel.LIVE || tabs.selected() == TabModel.SETUP)) {
            SynthTabModel bm = briefModel(synthOutput, companionOutput, synthRead, synthStats, synthSettings);
            if (bm != null) showBrief(tabs.selected() == TabModel.LIVE ? briefLive : briefSetup, bm);
        }
        parts.mark(P_BRIEF, System.nanoTime());
        // the tiny state sign in the Timeline tile (the opening message of an output takes its place while it shows)
        String sign = stateNow == PlayerBridge.STATE_PLAYING ? "\u25B6" : (stateNow == PlayerBridge.STATE_PAUSED ? "\u2759\u2009\u2759" : "\u25A0");
        String signText = stateNow == PlayerBridge.STATE_PLAYING ? "Playing" : (stateNow == PlayerBridge.STATE_PAUSED ? "Paused" : "Stopped");
        final String openingNow = host.openingText();
        setIfChanged(stateIcon, sign);
        setIfChanged(noteLine, openingNow == null ? "" : openingNow);
        int noteVisibility = openingNow == null ? View.GONE : View.VISIBLE;
        if (noteLine.getVisibility() != noteVisibility) noteLine.setVisibility(noteVisibility);
        if (!signText.contentEquals(stateIcon.getContentDescription())) stateIcon.setContentDescription(signText);
        // the synth tab names the synth that is the output: SONIVOX or BASSMIDI, and a greyed SYNTH while none is
        if (fmOutputChosen()) tabs.setLabel(TabModel.SONIVOX, "FM", false);   // opens the FM page
        else tabs.setLabel(TabModel.SONIVOX, TabModel.synthTitle(synthOutput, companionOutput), TabModel.synthGreyed(synthOutput, companionOutput));
        // the synth tab: settings and statistics of the synth that is the output; only the shown tab is updated
        if (tabs.selected() == TabModel.SONIVOX) {
            synthTab.setKind(synthOutput ? SynthTab.SONIVOX : (companionOutput ? SynthTab.BASSMIDI : SynthTab.NONE));
            parts.mark(P_REST, System.nanoTime());
            synthTab.setPlaying(stateNow == PlayerBridge.STATE_PLAYING);   // the status line shows while the song plays
            synthTab.update();
            final long whole = System.nanoTime();
            final long modelNs = Math.min(synthTab.takeModelNs(), whole - parts.markNs());   // the model build, apart from the views
            parts.mark(P_SYNTH_VIEWS, whole);
            parts.add(P_SYNTH_MODEL, modelNs);
            parts.add(P_SYNTH_VIEWS, -modelNs);
        }
        statisticsNs += System.nanoTime() - statisticsStart;

        // the playback bar (shared with the other pages)
        transport.update();
        final String opening = host.openingText();   // the output is still opening: Play starts when it is ready
        if (opening != null) statValue[0].showNow(opening);
        // the top bar's second line: the file and the output (what the Setup tab says in full)
        Object shownOutput = chosenOutput();
        String missing = host.missingOutput();
        int headerColor = outputPlaceholder != null ? outputMarkBarColour : pal.onBarSecondary;   // red while the output is unplugged (amber while connecting)
        if (headerOutput.getCurrentTextColor() != headerColor) headerOutput.setTextColor(headerColor);
        setIfChanged(headerOutput, outputPlaceholder != null ? outputPlaceholder : missing != null && !missing.isEmpty() ? OutputChoice.missingLine(OutputChoice.shown(missing))
                : (n[PlayerBridge.N_OUTPUT_SELECTED] != 0 && shownOutput != null ? shownOutput.toString() : "No output"));
        setIfChanged(subtitle, n[PlayerBridge.N_HAS_SONG] != 0 ? t[PlayerBridge.T_FILE] : "No file loaded");
        applying = false;
        if (sheet != null && sheet.isShowing()) sheet.refresh();   // the Pages sheet follows the player's state
        showPending();
        if (remembered.pending() && !rememberedPosted && n[PlayerBridge.N_STATE] == PlayerBridge.STATE_STOPPED) {
            rememberedPosted = true;   // remembered output / toggles still waiting (a device can appear a moment after the start)
            getWindow().getDecorView().post(new Runnable() {
                @Override public void run() { rememberedPosted = false; if (visible) remembered.step(); }
            });
        }
        parts.mark(P_REST, System.nanoTime());
        armLiveUpdates();   // playing or loading: the display-paced updates run (a no-op while one is armed or running)
    }

    /** Sets a text only when it differs (a repeated setText still costs a layout pass). */
    private static void setIfChanged(TextView view, String text) {
        if (text == null) text = "";
        if (!text.contentEquals(view.getText())) view.setText(text);
    }

    /**
     * a brief tooltip (one or two short lines) just under the Output box, or under the top bar's
     * output name when the Setup tab is not shown; "" closes the one shown. It wraps within the screen width (never cut off, unlike
     * a toast), lets every touch through to the screen, closes when tapped and by itself after {@code ms}. Colours: the inverse of
     * the page (text colour as the fill, surface colour as the text), like Android's own tooltips.
     */
    private void showOutputTip(String text, long ms) {
        if (outputTip != null) {
            try { outputTip.dismiss(); } catch (RuntimeException ignored) { }
            outputTip = null;
        }
        if (text == null || text.isEmpty() || !visible) return;
        View anchor = outputSpinner != null && outputSpinner.isShown() ? outputSpinner : headerOutput;
        if (anchor == null || anchor.getWindowToken() == null) return;
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(Ui.LABEL);
        t.setTextColor(pal.surface);
        t.setPadding(dp(12), dp(8), dp(12), dp(8));
        t.setMaxWidth(getResources().getDisplayMetrics().widthPixels - dp(32));
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(pal.text);
        bg.setCornerRadius(dp(8));
        t.setBackground(bg);
        final android.widget.PopupWindow pw = new android.widget.PopupWindow(t, ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, false);
        pw.setOutsideTouchable(false);
        pw.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(0));
        pw.setElevation(dp(4));
        t.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { if (outputTip == pw) showOutputTip("", 0); }
        });
        try {
            pw.showAsDropDown(anchor, 0, dp(4));
        } catch (RuntimeException e) {
            return;   // the window is going away: no tooltip, the status line still says it
        }
        outputTip = pw;
        anchor.postDelayed(new Runnable() {
            @Override public void run() { if (outputTip == pw) showOutputTip("", 0); }
        }, Math.max(1000, ms));
    }

    /** Messages and the large-file decision the controller has queued. */
    private void showPending() {
        if (!visible) return;
        String[] messages = b.takeMessages();
        for (int i = 0; messages != null && i + 2 < messages.length; i += 3) {
            AlertDialog.Builder d = new AlertDialog.Builder(this);
            d.setTitle(messages[i + 1]);
            d.setMessage(messages[i + 2]);
            d.setPositiveButton(android.R.string.ok, null);
            d.show();
        }
        String[] notice = host.takeNotice();   // a failed open or a refused USB permission: plain sentence, then Details
        if (notice != null) {
            new AlertDialog.Builder(this).setTitle(notice[0]).setMessage(notice[1])
                    .setPositiveButton(android.R.string.ok, null).show();
        }
        String[] tip = host.takeTip();   // Bluetooth connecting / not connected, an output that went away
        if (tip != null) showOutputTip(tip[0], Long.parseLong(tip[1]));
        if (!decisionOpen) {
            String[] decision = b.largeFileDecision();
            if (decision != null) {
                decisionOpen = true;
                AlertDialog.Builder d = new AlertDialog.Builder(this);
                d.setTitle(decision[0]);
                d.setMessage(decision[1] + "\n\n" + decision[2]);
                d.setCancelable(false);
                d.setPositiveButton("Continue", new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface di, int w) { decisionOpen = false; b.answerLargeFile(true); host.refresh(); }
                });
                d.setNegativeButton(android.R.string.cancel, new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface di, int w) { decisionOpen = false; b.answerLargeFile(false); host.refresh(); }
                });
                d.show();
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == SynthTabView.REQUEST_DLS && resultCode == RESULT_OK && data != null && data.getData() != null) synthTab.bankPicked(data.getData());   // a DLS sound bank for the synth tab
        if (requestCode == REQUEST_DLS_PICKER) {   // P16: the player's own picker, DLS variant (its own last folder)
            if (resultCode == RESULT_OK) { Uri u = DlsPicker.result(data); if (u != null) synthTab.bankPicked(u); }
            else if (resultCode == PickerActivity.RESULT_OTHER) pickBankOther();
        }
        if (requestCode == REQUEST_BLUETOOTH) {   // the device chosen in Android's picker (or Cancel)
            BluetoothPick.Chosen c = BluetoothPick.result(resultCode, data);
            DialogGuards.deliverPick(c == null ? null : c.address, c == null ? null : c.name, bluetoothForOutput, new DialogGuards.PickSink() {
                @Override public void nothingChosen() { host.note(BluetoothTexts.NOTHING_CHOSEN); }   // with the hint (the search may have shown nothing)
                @Override public void connect(String address, String name, boolean forOutput) { host.connectBluetooth(address, name, forOutput); }
            });
        }
        if (requestCode == REQUEST_OPEN && resultCode == RESULT_OK && data != null && data.getData() != null) openChosen(data.getData());
        if (requestCode == REQUEST_PICKER) {
            if (resultCode == RESULT_OK && data != null && data.getStringExtra(PickerActivity.EXTRA_PATH) != null) {
                openChosen(Uri.fromFile(new java.io.File(data.getStringExtra(PickerActivity.EXTRA_PATH))));   // a path: read like any file, nothing copied
            } else if (resultCode == PickerActivity.RESULT_OTHER) {
                pick(FilePicker.midi());   // "Open any other way...": Android's app chooser, as before the picker existed
            }
        }
    }

    /** Android's own document picker for a DLS bank ("Open any other way..." of the DLS picker). */
    private void pickBankOther() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");   // every file selectable (some phones grey files out when a type list is given)
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try { startActivityForResult(intent, SynthTabView.REQUEST_DLS); }
        catch (RuntimeException e) { android.widget.Toast.makeText(this, "This phone has no file picker to choose a file with.", android.widget.Toast.LENGTH_LONG).show(); }
    }

    /** SYNTH STATISTICS: the Setup style (caption left, value right), four key figures of the synth tab; a tap opens it. */
    private LinearLayout briefBox(final String captionText, final StableValueText[] values) {
        LinearLayout box = column();
        box.setBackground(Ui.tile(this, pal));
        box.setPadding(dp(10), dp(5), dp(10), dp(5));
        box.setClickable(true);
        box.setFocusable(true);
        box.setContentDescription(captionText + ". Opens the synth tab with all of them");
        ripple(box);
        LinearLayout top = row();
        TextView cap = Look.caption(this, pal, captionText);
        cap.setTextSize(Ui.CAPTION);
        top.addView(cap, lp(0, WRAP_, 1, 0));
        TextView more = text("\u203A", Ui.HEADING, true);
        more.setTextColor(pal.accentText);
        top.addView(more, lp(WRAP_, WRAP_, 0, 0));
        box.addView(top, lp(MATCH_, WRAP_, 0, 0));
        for (int i = 0; i < SynthBrief.CAPTIONS.length; i++) {
            LinearLayout r = row();
            TextView c = muted(SynthBrief.CAPTIONS[i], Ui.CAPTION, false);
            Look.tileCaption(c);
            r.addView(c, lp(0, WRAP_, 1, 0));
            values[i] = new StableValueText(this, Ui.VALUE, pal.text);
            values[i].setMaxLines(2);   // a pair (Queue fill: Events and Synth; "x, worst y") may use a second line
            values[i].setGravity(android.view.Gravity.END);
            values[i].setTag(c);
            values[i].reserve(SynthBrief.LONGEST[i]);
            // the render time (first caption) never counts as movement, and the last line (Lateness, or Late messages) only
            // when its first line (the lateness now, at rest 0 ms; or the count) changes: its second line ("worst x ms") drifts while the output renders silence
            // after a run (see StableValueText.moves)
            if (i == 0) values[i].movesFromLines(0);
            else if (i == SynthBrief.CAPTIONS.length - 1) values[i].movesFromLines(1);
            r.addView(values[i], lp(WRAP_, WRAP_, 0, 0));
            box.addView(r, lp(MATCH_, WRAP_, 0, 3));
        }
        box.setAccessibilityDelegate(new View.AccessibilityDelegate() {   // a screen reader heard the box's name, never its figures
            @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                final StringBuilder s = new StringBuilder(captionText);
                for (int i = 0; i < values.length; i++) s.append(". ").append(org.midibottleneck.words.SpokenNumber.figure(((TextView) values[i].getTag()).getText().toString(), values[i].getText()));
                info.setContentDescription(s + ". Opens the synth tab with all of them");
            }
        });
        box.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showTab(TabModel.SONIVOX); }
        });
        box.setVisibility(View.GONE);
        return box;
    }

    private static final int MATCH_ = ViewGroup.LayoutParams.MATCH_PARENT, WRAP_ = ViewGroup.LayoutParams.WRAP_CONTENT;

    /** The synth tab's model now (both synths), for SYNTH STATISTICS; null when no synth is the output. */
    private SynthTabModel briefModel(boolean sonivox, boolean bass, boolean haveReads, long[] stats, int[] settings) {
        if (bass) { CompanionSynthModel c = host.companionSynthModel(); return SynthTabText.bass(c, c != null && c.available ? SynthTabView.RESET.bassMostVoices(c.voices) : -1, c != null && c.available ? SynthTabView.RESET.bassWorstPercent(c.renderPeakPercent) : -1); }
        if (!sonivox) return null;
        if (!haveReads) { stats = org.midibottleneck.core.route.SynthMidiRoute.statistics(); settings = org.midibottleneck.core.route.SynthMidiRoute.settings(); }
        long[] st = SynthTabView.RESET.apply(stats);
        // the model (about sixty texts) is built again only when a number it is made from changed
        final long render = SynthTabView.RESET.liveRenderUs(), permille = SynthTabView.RESET.livePermille();
        if (briefCache != null && briefRender == render && briefPermille == permille && briefSonivox == SynthTabText.outputIsSonivox && briefRam == SynthTabText.ramBytes
                && java.util.Arrays.equals(briefStats, st) && java.util.Arrays.equals(briefSettings, settings)) return briefCache;
        briefCache = SynthTabText.sonivox(st, settings, null, -1, Build.VERSION.SDK_INT, render, permille, null, 0);
        briefStats = st == null ? null : st.clone();
        briefSettings = settings == null ? null : settings.clone();
        briefRender = render; briefPermille = permille;
        briefSonivox = SynthTabText.outputIsSonivox;
        briefRam = SynthTabText.ramBytes;
        return briefCache;
    }
    private SynthTabModel briefCache;
    private long[] briefStats;
    private int[] briefSettings;
    private long briefRender, briefPermille;
    private boolean briefSonivox;
    private long briefRam;

    /** the last line is Lateness for Sonivox, Late messages for the others (a value's tag is its caption's view). */
    private static void briefCaption(StableValueText[] values, boolean lateness) {
        final int last = values.length - 1;
        final TextView c = (TextView) values[last].getTag();
        final String s = SynthBrief.caption(last, lateness);
        if (!s.contentEquals(c.getText())) c.setText(s);
    }

    private void showBrief(StableValueText[] values, SynthTabModel m) {
        boolean[] problems = new boolean[values.length];
        String[] v = SynthBrief.values(m, problems);
        briefCaption(values, !m.bass);
        for (int i = 0; i < values.length; i++) {
            values[i].showWrapped(v[i], false);
            int color = problems[i] ? pal.warn : pal.text;
            if (values[i].getCurrentTextColor() != color) values[i].setTextColor(color);
        }
    }

    /** the songs of the loaded file; a tap on one loads it. */
    private void showSongs() {
        PlayerBridge br = host.bridge();
        String[] names = br == null ? new String[0] : br.listedSongs();
        if (names.length == 0) return;
        songsDialog = SongListDialog.show(this, br.listedSongsTitle(), names, br.listedSongIndex(), new SongListDialog.Listener() {
            @Override public void onChosen(int index, String name) { showOpenError(host.openListedSong(index, name)); }
        });
    }

    /** Opens a chosen or shared file; a failure gets the plain message. */
    private void openChosen(Uri uri) { showOpenError(host.openUri(uri)); }

    private void showOpenError(String error) {
        if (error != null) {
            new AlertDialog.Builder(this).setTitle("Unable to open the file").setMessage(error)
                    .setPositiveButton(android.R.string.ok, null).show();
        }
    }

    /** Starts a picker; a phone without one gets a plain message. */
    private void pick(Intent picker) {
        try {
            startActivityForResult(picker, REQUEST_OPEN);
        } catch (RuntimeException e) {
            new AlertDialog.Builder(this).setTitle("No file picker").setMessage("This phone has no app that can choose a file.")
                    .setPositiveButton(android.R.string.ok, null).show();
        }
    }

    /**
     * A MIDI file handed over by another app (open or share), passed on by {@link OpenSongActivity}. Opens it like a chosen
     * file. Returns true when the intent carried a file.
     */
    private boolean openFromIntent(Intent intent) {
        final Uri uri = OpenSongActivity.song(intent);
        if (uri == null) return false;
        intent.removeExtra(OpenSongActivity.SONG);
        intent.setAction(Intent.ACTION_MAIN);   // handled: a rotation or a return to the app does not open it again
        openChosen(uri);
        startPlain();
        return true;
    }

    /**
     * Starts the player once more as its icon does, so that the recent apps list keeps a start without a song: see
     * {@link OpenSongActivity}. It arrives in onNewIntent, which finds no song in it.
     */
    private void startPlain() {
        startActivity(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClass(this, MainActivity.class)
                .setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NO_ANIMATION));
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        openFromIntent(intent);
    }
}
