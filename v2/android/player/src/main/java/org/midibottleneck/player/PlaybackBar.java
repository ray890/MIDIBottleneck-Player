package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import org.midibottleneck.core.PlayerBridge;

import java.util.Locale;

/**
 * The playback bar docked at the bottom of the main screen, Analysis, Channels, Track routing and Synth settings: the
 * timeline with the two time read-outs, then the tempo button, back 5 s, Play or Pause, Stop and forward 5 s. One class for all
 * five pages, and every page's bar works on the same player ({@link PlayerHost}, one {@link PlayerBridge}); nothing here
 * owns a second player.
 *
 * The page calls {@link #update()} each time the player was refreshed (from its screen hook) and {@link #setInsets} from its
 * window-insets listener (the bar's background reaches under the navigation bar). A page that has no periodic refresh of its
 * own (Track routing, Synth settings) calls {@link #drive(boolean)} so the position moves while a song plays. The tempo
 * control is a small panel above the bar; {@link #dismiss()} closes it when the page leaves the screen.
 *
 * On a wide screen (landscape phones, tablets: 540 dp or more) the timeline and the buttons share one line. The bar follows a
 * size change by itself.
 */
final class PlaybackBar extends LinearLayout {
    /** Height of the bar's buttons (dp). */
    static final int BAR_DP = 40;
    private static final int PAD_X = 12;      // side padding (dp)

    private final PlayerHost host;
    private final Palette pal;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final LinearLayout content, timeRow, buttonsRow;
    private final SeekBar timeline;
    private final QuietReadout timeText, durText;   // a new time that fits the reserved box asks for no layout pass
    private final Button playButton, stopButton, backButton, forwardButton;
    private final TempoButton tempoButton;
    private Dialog tempoDialog;               // the tempo control, open while the button's panel is shown
    private NumberBox tempoValue;             // its number (null while the panel is closed)
    private TextView tempoReadout;
    private boolean dragging, applying, longTimes, driving, wide;
    private int insetLeft, insetRight, insetBottom;

    PlaybackBar(Context c, Palette p, PlayerHost host) {
        super(c);
        this.host = host;
        this.pal = p;
        setOrientation(VERTICAL);
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        addView(Look.divider(c, p));
        content = new LinearLayout(c);
        content.setOrientation(VERTICAL);
        content.setBackgroundColor(p.surface);
        content.setElevation(Ui.dp(c, 8));
        addView(content, new LayoutParams(MATCH, WRAP));

        timeline = new SeekBar(c);
        Ui.seekBar(timeline, p);
        timeline.setPadding(Ui.dp(c, 8), Ui.dp(c, 3), Ui.dp(c, 8), Ui.dp(c, 3));   // was 6; TouchRoom keeps the finger's height
        timeRow = new LinearLayout(c);
        timeRow.setOrientation(HORIZONTAL);
        timeRow.setGravity(Gravity.CENTER_VERTICAL);
        timeText = readout(c, p.text);
        timeText.setTypeface(Typeface.MONOSPACE);
        timeRow.addView(timeText, new LayoutParams(WRAP, WRAP));
        timeRow.addView(timeline, new LayoutParams(0, WRAP, 1));
        durText = readout(c, p.textSecondary);
        durText.setTypeface(Typeface.MONOSPACE);
        timeRow.addView(durText, new LayoutParams(WRAP, WRAP));
        timeline.setAccessibilityDelegate(new View.AccessibilityDelegate() {   // it had no name for a screen reader; made when asked, so nothing is drawn or sent while playing
            @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setContentDescription("Position in the song: " + timeText.getText() + " of " + durText.getText());
            }
        });
        reserveTimes(false);
        content.addView(timeRow);
        timeline.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int value, boolean fromUser) {
                if (fromUser) timeText.setText(time(value * 1000L));
                if (fromUser && !dragging) moved(value);   // moved by keys or a screen reader: no touch ends it
            }
            @Override public void onStartTrackingTouch(SeekBar s) { dragging = true; bridge().setTimelineDragging(true); }
            @Override public void onStopTrackingTouch(SeekBar s) {
                dragging = false;
                bridge().setTimelineDragging(false);
                moved(s.getProgress());
            }
            private void moved(int ms) {
                bridge().seekToMicros(ms * 1000L);
                PlaybackBar.this.host.refresh();
            }
        });

        buttonsRow = new LinearLayout(c);
        buttonsRow.setOrientation(HORIZONTAL);
        buttonsRow.setGravity(Gravity.CENTER_VERTICAL);
        tempoButton = new TempoButton(c, p);
        tempoButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showTempo(); }
        });
        backButton = button("-5 s", false);
        playButton = button("Play", true);
        playButton.setTextSize(Ui.TITLE - 2);
        playButton.setSingleLine(true);   // "Resume" stays on one line, never split inside the word
        playButton.setPadding(Ui.dp(c, 4), 0, Ui.dp(c, 4), 0);
        stopButton = button("Stop", false);
        forwardButton = button("+5 s", false);
        final int h = Ui.dp(c, BAR_DP);
        // the desktop's order (P16): Play / Pause / Resume, Stop, -5 s, +5 s; the tempo button stays first
        buttonsRow.addView(tempoButton, sides(WRAP, h, 0, 0, 3));
        buttonsRow.addView(playButton, sides(0, h, 1.5f, 3, 3));
        buttonsRow.addView(stopButton, sides(0, h, 1, 3, 3));
        buttonsRow.addView(backButton, sides(0, h, 1, 3, 3));
        buttonsRow.addView(forwardButton, sides(0, h, 1, 3, 0));
        content.addView(buttonsRow);
        TouchRoom.give(content, timeline);
        backButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge().seekByMicros(-5000000L); PlaybackBar.this.host.refresh(); }
        });
        forwardButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge().seekByMicros(5000000L); PlaybackBar.this.host.refresh(); }
        });
        playButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { PlaybackBar.this.host.play(); }   // never waits for the output to open
        });
        stopButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { PlaybackBar.this.host.stop(); }
        });
        applyWide();
    }

    /** lower buttons and smaller texts, for a page that needs the height ("Fit to screen" on the Channels page). */
    void setSmall() {
        final Context c = getContext();
        final int h = Ui.dp(c, 34);
        for (int i = 0; i < buttonsRow.getChildCount(); i++) {
            final TextView b = (TextView) buttonsRow.getChildAt(i);
            b.setMinHeight(h);
            b.setMinimumHeight(h);
            b.getLayoutParams().height = h;
            b.setTextSize(b == playButton ? Ui.LABEL : Ui.CAPTION);
        }
        timeline.setPadding(Ui.dp(c, 8), 0, Ui.dp(c, 8), 0);
        requestLayout();
    }

    private PlayerBridge bridge() { return host.bridge(); }

    private Button button(String s, boolean primary) {
        Button bt = new FitButton(getContext());   // one line, shrinks at a large system font
        bt.setText(s);
        Ui.compactButton(bt, pal, primary);
        return bt;
    }

    private LinearLayout.LayoutParams sides(int w, int h, float weight, int left, int right) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.leftMargin = Ui.dp(getContext(), left);
        p.rightMargin = Ui.dp(getContext(), right);
        return p;
    }

    // ------------------------------------------------------------------------------------------------ layout

    /** The window insets of the page: the bar's own colour reaches under the navigation bar and the side bars. */
    void setInsets(int left, int right, int bottom) {
        insetLeft = left; insetRight = right; insetBottom = bottom;
        padContent();
    }

    /** Landscape (P16): minimal vertical padding around the one line of timeline and buttons; portrait keeps the half step. */
    private void padContent() {
        final Context c = getContext();
        final int v = Ui.dp(c, wide ? 1 : 3);
        content.setPadding(insetLeft + Ui.dp(c, PAD_X), v, insetRight + Ui.dp(c, PAD_X), v + insetBottom);
    }

    @Override protected void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyWide();
    }

    /** True when the timeline and the buttons share one line (540 dp or more). */
    static boolean isWide(int screenWidthDp) { return screenWidthDp >= 540; }

    private void applyWide() {
        wide = isWide(getResources().getConfiguration().screenWidthDp);
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        content.setOrientation(wide ? HORIZONTAL : VERTICAL);
        content.setGravity(Gravity.CENTER_VERTICAL);
        padContent();
        if (timeRow.getParent() != content) return;
        content.updateViewLayout(timeRow, wide ? sides(0, WRAP, 1, 0, 12) : sides(MATCH, WRAP, 0, 0, 0));
        final LinearLayout.LayoutParams bp = wide ? sides(0, WRAP, 1.2f, 0, 0) : sides(MATCH, WRAP, 0, 0, 0);
        if (!wide) bp.topMargin = Ui.dp(getContext(), 2);
        content.updateViewLayout(buttonsRow, bp);
    }

    /** The two time read-outs next to the timeline keep their width: room for h:mm:ss.mmm once a song is an hour or longer. */
    private void reserveTimes(boolean hours) {
        final String longest = hours ? "0:00:00.000" : "00:00.000";
        SteadyText.reserveWidth(timeText, longest);
        SteadyText.reserveWidth(durText, longest);
    }

    /** A time read-out as Ui.text made it (12 sp, not bold, no hyphens), as a {@link QuietReadout}. */
    private static QuietReadout readout(Context c, int color) {
        final QuietReadout t = new QuietReadout(c);
        t.setText("00:00.000");
        t.setTextSize(12);
        t.setTextColor(color);
        Ui.noHyphens(t);
        return t;
    }

    /**
     * "mm:ss.mmm", or "h:mm:ss.mmm" from an hour on (what String.format "%02d:%02d.%03d" and "%d:%02d:%02d.%03d" gave).
     * built by hand, because it runs on every live update and Formatter was about 4 % of the main thread on the G6.
     */
    static String time(long us) {
        final long ms = Math.max(0, us) / 1000;
        final long total = ms / 1000;
        final long h = total / 3600, m = (total / 60) % 60, s = total % 60;
        final StringBuilder b = new StringBuilder(12);
        if (h > 0) { b.append(h).append(':'); }
        two(b, m).append(':');
        two(b, s).append('.');
        final long f = ms % 1000;
        if (f < 100) b.append('0');
        if (f < 10) b.append('0');
        return b.append(f).toString();
    }

    private static StringBuilder two(StringBuilder b, long v) {
        if (v < 10) b.append('0');
        return b.append(v);
    }

    // ------------------------------------------------------------------------------------------------ showing the player

    private static void setIfChanged(TextView view, String text) {
        if (text == null) text = "";
        if (!text.contentEquals(view.getText())) view.setText(text);
    }

    private long shownDurationUs = -1;   // the length durText shows (-1: not set yet)

    /** Shows the player's state: buttons, tempo, timeline and the two times. Cheap; texts are only set when they changed. */
    void update() {
        final PlayerBridge b = bridge();
        if (b == null) return;
        applying = true;
        final long[] n = b.n;
        final String[] t = b.t;
        tempoButton.setPercent((int) n[PlayerBridge.N_TEMPO_VALUE]);
        if (tempoValue != null) {   // the tempo panel is open
            if (!tempoValue.hasFocus()) {   // never overwrite what the user is typing
                final String s = Long.toString(n[PlayerBridge.N_TEMPO_VALUE]);
                if (!tempoValue.getText().toString().equals(s)) tempoValue.setText(s);
            }
            setIfChanged(tempoReadout, t[PlayerBridge.T_TEMPO_READOUT]);
        }
        setIfChanged(playButton, t[PlayerBridge.T_PLAY]);
        playButton.setEnabled(n[PlayerBridge.N_PLAY_ENABLED] != 0);
        stopButton.setEnabled(host.openingText() != null || n[PlayerBridge.N_STOP_ENABLED] != 0);
        final boolean seek = n[PlayerBridge.N_SEEK_ENABLED] != 0;
        backButton.setEnabled(seek);
        forwardButton.setEnabled(seek);
        timeline.setEnabled(seek);
        if (!dragging) {
            final long durMs = Math.max(1, n[PlayerBridge.N_DURATION_US] / 1000);
            timeline.setMax((int) Math.min(Integer.MAX_VALUE, durMs));
            timeline.setProgress((int) Math.min(Integer.MAX_VALUE, n[PlayerBridge.N_POSITION_US] / 1000));
            final boolean hours = n[PlayerBridge.N_DURATION_US] >= 3600L * 1000000L;
            if (hours != longTimes) { longTimes = hours; reserveTimes(hours); }   // changes only when another song is loaded
            timeText.put(time(n[PlayerBridge.N_POSITION_US]));
            if (n[PlayerBridge.N_DURATION_US] != shownDurationUs) {   // the length changes with the song only
                shownDurationUs = n[PlayerBridge.N_DURATION_US];
                durText.put(time(shownDurationUs));
            }
        }
        applying = false;
    }

    /**
     * For a page without a refresh of the player of its own: while on, the player is refreshed as long as it needs live
     * updates (playing, loading), which moves the timeline. The page must call it with false when it leaves the screen.
     *
     * (project decision of 12-07):
     * the refreshes come once per display frame under the shared drawing rule (LiveFrames: the process's one pacer; the cost
     * is counted by the shared adapter), where a timer gave ten a second. {@code page}, when given, is the page's own live
     * figures: they are refreshed in the same update, so a page and its bar are one screen to the rule, and the page follows
     * the display while the player needs live updates or the page says its figures moved. At rest the bar looks every 100 ms
     * whether live updates are needed again, as its timer did (nothing is drawn by that look unless something changed).
     */
    void drive(boolean on) { drive(on, null); }

    void drive(boolean on, LiveFrames.Screen page) {
        if (driving == on) return;
        driving = on;
        drivenPage = on ? page : null;
        if (live == null) live = new LiveFrames(host, "bar", REST_LOOK_MS, driver);
        if (on) live.start(); else live.stop();
    }

    private static final long REST_LOOK_MS = 100;   // the old driver's interval
    private LiveFrames live;
    private LiveFrames.Screen drivenPage;
    private final LiveFrames.Screen driver = new LiveFrames.Screen() {
        @Override public boolean update() {
            if (!driving) return false;
            boolean keep = false;
            final PlayerBridge b = bridge();
            if (b != null && b.n[PlayerBridge.N_NEEDS_REFRESH] != 0) { host.refresh(); keep = true; }
            final LiveFrames.Screen page = drivenPage;
            if (page != null && page.update()) keep = true;
            return keep;
        }
    };

    /** The page leaves the screen: the tempo panel closes (a typed value is applied first) and the driver stops. */
    void dismiss() {
        drive(false);
        if (tempoDialog == null) return;
        if (getContext() instanceof android.app.Activity && ((android.app.Activity) getContext()).isChangingConfigurations()) {
            // the phone was turned: what is half typed was applied by the dismiss; the new page opens the panel with it again
            org.midibottleneck.words.HalfTyped.capture((android.app.Activity) getContext());
            if (tempoValue != null && tempoValue.hasFocus()) tempoDialog.setOnDismissListener(null);
        }
        tempoDialog.dismiss();
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (!(getContext() instanceof android.app.Activity) || !"tempo".equals(org.midibottleneck.words.HalfTyped.waiting((android.app.Activity) getContext()))) return;
        post(new Runnable() { @Override public void run() { if (isAttachedToWindow() && !((android.app.Activity) getContext()).isFinishing()) showTempo(); } });
    }

    // ------------------------------------------------------------------------------------------------ the tempo control

    private TextView label(String s, float sp, boolean bold, boolean muted) {
        return Ui.text(getContext(), pal, s, sp, bold, muted ? pal.textSecondary : pal.text);
    }

    private LinearLayout.LayoutParams top(int w, int h, float weight, int topDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = Ui.dp(getContext(), topDp);
        return p;
    }

    /** The tempo control: the number (drag it sideways or tap and type, 10 to 400 %) in a small panel above the bar. */
    private void showTempo() {
        final PlayerBridge b = bridge();
        if (b == null || (tempoDialog != null && tempoDialog.isShowing())) return;
        final Context c = getContext();
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        final LinearLayout panel = new LinearLayout(c);
        panel.setOrientation(VERTICAL);
        panel.setFocusable(true);                 // takes the focus when typing ends
        panel.setFocusableInTouchMode(true);
        panel.setClickable(true);
        panel.setPadding(Ui.dp(c, 16), Ui.dp(c, 10), Ui.dp(c, 16), Ui.dp(c, 12));
        panel.setBackground(Ui.box(c, pal.surface, pal.outline, 1, Ui.CARD_RADIUS));
        final LinearLayout topRow = new LinearLayout(c);
        topRow.setOrientation(HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        topRow.addView(label("Tempo", Ui.HEADING, true, false), top(0, WRAP, 1, 0));
        final Button reset = button("100 %", false);
        reset.setContentDescription("Back to 100 percent");
        topRow.addView(reset, top(WRAP, WRAP, 0, 0));
        panel.addView(topRow, top(MATCH, WRAP, 0, 0));
        final LinearLayout valueRow = new LinearLayout(c);
        valueRow.setOrientation(HORIZONTAL);
        valueRow.setGravity(Gravity.CENTER_VERTICAL);
        final NumberBox value = new NumberBox(c, pal);
        value.setGravity(Gravity.END);
        value.setCompact();
        value.setRange(PlayerBridge.TEMPO_MIN, PlayerBridge.TEMPO_MAX);
        value.setHome(panel);
        value.setContentDescription(org.midibottleneck.words.SpokenNumber.help("Tempo in percent", PlayerBridge.TEMPO_MIN, PlayerBridge.TEMPO_MAX));   //
        value.setMinWidth(Ui.dp(c, 96));
        tempoValue = value;
        valueRow.addView(value, top(WRAP, WRAP, 0, 0));
        valueRow.addView(label(" %", Ui.BODY, false, false), top(WRAP, WRAP, 0, 0));
        tempoReadout = label("", Ui.LABEL, false, true);
        final LinearLayout.LayoutParams rp = top(0, WRAP, 1, 0);
        rp.leftMargin = Ui.dp(c, 12);
        valueRow.addView(tempoReadout, rp);
        panel.addView(valueRow, top(MATCH, WRAP, 0, 6));
        panel.addView(label("Drag the number sideways, or tap it and type.", Ui.DETAIL, false, true), top(MATCH, WRAP, 0, 6));
        reset.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge().setTempoPercent(100); host.refresh(); }
        });
        value.setScrub(new NumberBox.Scrub() {
            @Override public long current() { return bridge().n[PlayerBridge.N_TEMPO_VALUE]; }
            @Override public void changed(long v) { bridge().setTempoPercent((int) v); host.refresh(); }
        });
        // touch and hold opens a list of common tempos; a pick is applied as typed text is (commitTempo)
        value.setOnHold(new Runnable() {
            @Override public void run() {
                if (!value.isEnabled()) return;
                CommonPicker.show(c, "Tempo", CommonValues.KIND_TEMPO, PlayerBridge.TEMPO_MIN, PlayerBridge.TEMPO_MAX, 100,
                        bridge().n[PlayerBridge.N_TEMPO_VALUE], value, new CommonPicker.Apply() {
                            @Override public void apply(long v) { bridge().setTempoPercent((int) v); host.refresh(); }
                        });
            }
        });
        // the hold's fill
        HoldFill.attach(value, pal.accent, Ui.dp(c, Ui.CONTROL_RADIUS), new HoldFill.Armed() {
            @Override public boolean now() { return value.isEnabled() && !value.hasFocus(); }
        });
        value.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int action, KeyEvent ev) {
                if (action == EditorInfo.IME_ACTION_DONE) { value.finishTyping(); return true; }
                return false;
            }
        });
        value.setOnFocusChangeListener(new View.OnFocusChangeListener() {
            @Override public void onFocusChange(View v, boolean hasFocus) { if (!hasFocus) commitTempo(); }
        });
        final Dialog d = new Dialog(c);
        d.requestWindowFeature(android.view.Window.FEATURE_NO_TITLE);
        d.setContentView(panel);
        d.setCanceledOnTouchOutside(true);
        final android.view.Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(0x00000000));
            w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            final WindowManager.LayoutParams wlp = w.getAttributes();
            wlp.gravity = Gravity.BOTTOM;
            wlp.y = getHeight();   // sits right above the bar
            wlp.width = MATCH;
            wlp.dimAmount = 0.25f;
            w.setAttributes(wlp);
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        }
        d.setOnDismissListener(new DialogInterface.OnDismissListener() {
            @Override public void onDismiss(DialogInterface di) {
                commitTempo();            // a typed value that was not yet applied
                tempoDialog = null; tempoValue = null; tempoReadout = null;
            }
        });
        tempoDialog = d;
        applying = true;
        value.setText(Long.toString(b.n[PlayerBridge.N_TEMPO_VALUE]));
        applying = false;
        setIfChanged(tempoReadout, b.t[PlayerBridge.T_TEMPO_READOUT]);
        d.show();
        if (c instanceof android.app.Activity) org.midibottleneck.words.HalfTyped.dialog((android.app.Activity) c, "tempo", d, value);
    }

    /** Applies the typed tempo (when it differs from the current one) and shows the real value again. */
    private void commitTempo() {
        final PlayerBridge b = bridge();
        if (applying || tempoValue == null || b == null) return;
        final long value;
        try { value = Long.parseLong(tempoValue.getText().toString().trim()); } catch (NumberFormatException ex) { host.refresh(); return; }
        if (value != b.n[PlayerBridge.N_TEMPO_VALUE]) b.setTempoPercent((int) value);
        host.refresh();
    }
}
