package org.midibottleneck.player;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.LinearLayout;
import android.widget.ScrollView;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * The synth page as a page of its own: the same content as the main screen's
 * synth tab, {@link SynthTabView}, in a scroll view under a top bar with the Back arrow, and the playback bar at the bottom.
 * Since P15 the settings and the statistics are one view: everything the old page and the old Sonivox tab had is in
 * {@link SynthTabView} (see its description), and "Reset" moved into its Advanced page.
 *
 * The page asks for the synth it shows through {@link #kindNow()}, the numbers through {@link #feed()} and the BASSMIDI figures
 * through {@link #bassSource()}; the picture build overrides those three to show sample numbers (it never touches a real synth).
 * Every control applies at once through the static setters of {@link SynthMidiRoute} and is remembered ({@link SynthRestore}).
 */
public class SynthSettingsActivity extends Activity implements SynthTabView.Host {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean visible;
    private SynthTabView tab;
    private PlaybackBar playbar;     // the playback bar at the bottom (shared with the other pages)
    private PlayerHost playerHost;
    private Palette pal;
    private View root;

    /** Which synth the page shows: Sonivox when it is open, BASSMIDI when its companion is the output, else "none" (the Sonivox settings). */
    int kindNow() {
        if (SynthMidiRoute.liveStatus() != null) return SynthTab.SONIVOX;
        return playerHost != null && playerHost.companionSelected() ? SynthTab.BASSMIDI : SynthTab.NONE;
    }

    /** Where the Sonivox numbers come from (the picture build overrides this). */
    SynthTabView.Feed feed() { return SynthTabView.LIVE; }

    /** Where the BASSMIDI figures come from; null = nothing yet. */
    SynthTabView.BassSource bassSource() { return null; }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        pal = Ui.palette(this);
        org.midibottleneck.words.HalfTyped.restore(this, savedInstanceState);   // what was half typed when the phone was turned
        setContentView(build());
        Ui.systemBars(this, pal, pal.surface);
        SynthRestore.applyOnce(this);
        DlsLoader.deleteStaleCopies(this);
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
        // The page has no refresh of the player of its own: the bar follows the player through the host's screen hook and
        // asks the host to refresh while a song plays.
        playerHost = PlayerHost.get(this);
        playerHost.setScreen(new Runnable() { @Override public void run() { playbar.update(); } });
        playbar.update();
        tab.setFeed(feed());
        tab.setBassSource(bassSource());
        tab.setKind(kindNow());
        moved.reset();
        kindLook.reset();
        playbar.drive(true, figures);
        org.midibottleneck.words.HalfTyped.resume(this);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        org.midibottleneck.words.HalfTyped.save(this, out);
    }

    @Override
    protected void onPause() {
        visible = false;
        playbar.dismiss();
        if (playerHost != null) playerHost.setScreen(null);
        super.onPause();
    }

    /**
     * The level meter and the figures, paced by the display (P16 step 1.2: every statistic follows the screen's refresh, no
     * fixed timer); only texts that changed are set (StableValueText, EditableValueBox).
     *
     * (project decision of 12-07,
     * "We are always supposed to use a shared adaptive drawing mechanism for UI elements throughout MIDIBottleneck."): the
     * page had a frame callback of its own that ran on every frame for as long as the page was shown, outside the drawing
     * rule. It now goes through the playback bar's LiveFrames (the process's one pacer, one cost with the bar): once per
     * display frame, less often when that costs too much, while the player needs live updates or a figure or the level bar
     * changed within the last second; at rest it is looked at ten times a second (the bar's slow look). The look at which
     * synth is in use, every 30th frame before (half a second on a 60 Hz screen), is every half second by the clock.
     */
    private final LiveRules.Recent moved = new LiveRules.Recent();
    private final LiveRules.Every kindLook = new LiveRules.Every(500);
    private final LiveFrames.Screen figures = new LiveFrames.Screen() {
        @Override public boolean update() {
            if (!visible) return false;
            final long now = android.os.SystemClock.uptimeMillis();
            if (kindLook.due(now)) tab.setKind(kindNow());
            tab.setPlaying(playerHost != null && playerHost.bridge().n[org.midibottleneck.core.PlayerBridge.N_STATE] == org.midibottleneck.core.PlayerBridge.STATE_PLAYING);   //
            final long texts = StableValueText.changes, bars = ClipMeterView.moves;
            tab.update();
            return moved.recent(StableValueText.changes != texts || ClipMeterView.moves != bars, now);
        }
    };

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        LinearLayout rootLayout = new LinearLayout(this);
        root = rootLayout;
        rootLayout.setFocusable(true);                  // takes the focus when typing in a number box ends
        rootLayout.setFocusableInTouchMode(true);
        rootLayout.setOrientation(LinearLayout.VERTICAL);
        rootLayout.setBackgroundColor(pal.background);
        final LinearLayout bar = PageBar.create(this, pal, "Synth");
        playbar = new PlaybackBar(this, pal, PlayerHost.get(this));
        final ScrollView scroll = new ScrollView(this);
        scroll.setId(Ui.SCROLL_ID);   // the place in the page stays when the phone turns
        tab = new SynthTabView(this, pal, this);
        // The top bar reaches under the status bar and the end of the page under the navigation bar (same look as the main
        // screen); the insets become their padding.
        rootLayout.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int l, t, r, b;
                if (Build.VERSION.SDK_INT >= 30) {
                    android.graphics.Insets i = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout()
                            | WindowInsets.Type.ime()   /* Android 15 and later draw the page under the keyboard: it covered the number boxes */);
                    l = i.left; t = i.top; r = i.right; b = i.bottom;
                } else {
                    l = insets.getSystemWindowInsetLeft(); t = insets.getSystemWindowInsetTop();
                    r = insets.getSystemWindowInsetRight(); b = insets.getSystemWindowInsetBottom();
                }
                bar.setPadding(l + Ui.dp(SynthSettingsActivity.this, Ui.HALF), t, r + Ui.dp(SynthSettingsActivity.this, Ui.S1), 0);
                scroll.setPadding(l, 0, r, 0);
                playbar.setInsets(l, r, b);          // the playback bar carries the bottom inset
                return insets;
            }
        });
        rootLayout.addView(bar, new LinearLayout.LayoutParams(MATCH, WRAP));
        scroll.addView(tab, new ViewGroup.LayoutParams(MATCH, WRAP));
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(MATCH, 0, 1);
        rootLayout.addView(scroll, sp);
        rootLayout.addView(playbar, new LinearLayout.LayoutParams(MATCH, WRAP));   // the same playback bar as on the main screen
        return rootLayout;
    }

    // ---- SynthTabView.Host

    @Override public void pickBank() {
        if (DlsLoader.isLoading()) return;
        // Every file is selectable: no MIME type list (type */* only), because some phones grey out files when a list is given.
        // The grant is asked to be persistable so the bank can be opened again after a restart.
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try {
            startActivityForResult(intent, SynthTabView.REQUEST_DLS);
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(this, "This phone has no file picker to choose a file with.", android.widget.Toast.LENGTH_LONG).show();
        }
    }

    @Override public void openCompanion() {
        try {
            Intent launch = getPackageManager().getLaunchIntentForPackage("org.midibottleneck.bassynth");
            if (launch != null) startActivity(launch);
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(this, "Could not open the MIDIBottleneck Synth app.", android.widget.Toast.LENGTH_SHORT).show();
        }
    }

    @Override public View home() { return root; }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent ev) {
        NumberBox.outsideTap(this, ev);   // a tap outside the box being typed in applies the value and leaves it
        return super.dispatchTouchEvent(ev);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != SynthTabView.REQUEST_DLS || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        tab.bankPicked(data.getData());
    }
}
