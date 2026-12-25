package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.res.TypedArray;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.view.Gravity;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.midibottleneck.core.PlayerBridge;

import java.util.Arrays;
import java.util.Locale;

/**
 * The Analysis page: the Android counterpart of the desktop Analysis window. What it shows and every number in it come from
 * the same shared code as the desktop window (the core's AnalysisWindowModel, through {@link PlayerBridge}): the projection
 * of the song against the rate settings of the main page, the report, the inspection of a time, the resolution choice, the
 * follow mode, the Playback statistics overlay, the event-count and forced-override switches, and Seek to pin. The graph is
 * drawn by {@link AnalysisGraphView}; this class is the touch layout and the hand-over.
 *
 * The calculation runs on a native worker thread, one job at a time; a result for older settings is dropped and a changed
 * value cancels the running calculation (the shared model does both). The page asks the model for finished work when the
 * worker wakes it, when the player refreshed, and when a timer of the model is due.
 *
 * Layout (the desktop window's order, on one scrolling page, nothing behind tabs), top to bottom: bar (Back, title, menu) /
 * in a scroll view: the file line, a row of slim chips (Follow, Resolution, Stats, Channels...), the calculation
 * status, the graph edge to edge with a small bar (zoom in, zoom out, reset zoom, full screen) on its right edge, the
 * inspection box with Seek to pin at its right, the Report. The full-screen view shows the graph alone, turned sideways,
 * with the system bars hidden; the bar's last button and Back both return.
 */
public class AnalysisActivity extends Activity {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private PlayerBridge bridge;
    private PlayerHost host;
    private Palette pal;
    private float density;
    private String[] fixed;
    private boolean visible, syncing, tickPosted, closing, bound;
    private final java.util.concurrent.atomic.AtomicBoolean wakePosted = new java.util.concurrent.atomic.AtomicBoolean();

    private AnalysisGraphView graph;
    private TextView subtitle, hint, inspection, report, statusText;
    private String cancelledAdvice = "";   // the report's advice after a cancelled first calculation, else empty
    private LinearLayout inspectTable, inspectNotes;
    private ProgressBar progress;
    private Button cancel, seek;
    private View menuButton;
    private AnalysisChips.Chip followChip, stepChip, statsChip, channelsChip;
    private AnalysisZoomBar zoomBar;
    private View busyRow;
    private LinearLayout root;
    private PlaybackBar playbar;       // the playback bar at the bottom (shared with the other pages)
    private FrameLayout graphFrame, graphHolder, fullHolder;
    private int graphHeight;
    private boolean fullScreen;
    private Runnable noInsets;   // takes the room of the system bars out of the page again
    private Object backCallback;   // an OnBackInvokedCallback while the graph is full screen (Android 13 and later)
    private String[] resolutionItems = new String[0];
    private long attachRev = -1, titleRev = -1, summaryRev = -1, inspectionRev = -1, resolutionRev = -1;
    private AlertDialog customDialog;
    private boolean showingError;

    private int dp(float v) { return Math.round(v * density); }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        density = getResources().getDisplayMetrics().density;
        pal = Ui.palette(this);
        host = PlayerHost.get(this);
        bridge = host.bridge();
        fixed = PlayerBridge.analysisTexts();
        if (fixed == null || fixed.length < PlayerBridge.YF_COUNT) {
            Toast.makeText(this, "The analysis is not available on this phone.", Toast.LENGTH_SHORT).show();
            closing = true;
            finish();
            return;
        }
        // A new visit starts a new analysis; a rotation keeps the running session (and the choices made on the page).
        if (savedInstanceState == null && bridge.analysisActive()) bridge.analysisClose();
        fullScreen = savedInstanceState != null && savedInstanceState.getBoolean(AnalysisText.STATE_FULL_SCREEN, false);
        org.midibottleneck.words.HalfTyped.restore(this, savedInstanceState);   // the prompt opened again by the session gets its typed text back
        setContentView(build());
        Ui.systemBars(this, pal, pal.background);
        if (fullScreen) {
            // a page that was recreated while the graph was full screen (a theme change, a rotation): show it alone again
            setRequestedOrientation(AnalysisText.fullScreenOrientation(true));
            applyFullScreen();
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        outState.putBoolean(AnalysisText.STATE_FULL_SCREEN, fullScreen);
        org.midibottleneck.words.HalfTyped.save(this, outState);
    }

    /** The screen turned (the manifest keeps the page alive for it): the graph's height on the page follows the new screen height. */
    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (graphHolder != null) {
            density = getResources().getDisplayMetrics().density;
            arrangeTop();
            graphHeight = dp(AnalysisText.graphHeightDp(getResources().getDisplayMetrics().heightPixels / density));
            ViewGroup.LayoutParams p = graphHolder.getLayoutParams();
            p.height = graphHeight;
            graphHolder.setLayoutParams(p);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && fullScreen) hideSystemBars(true);   // the system may bring the bars back (a dialog, a swipe); they hide again
    }

    @Override
    public void onBackPressed() {
        if (fullScreen) setFullScreen(false);
        else super.onBackPressed();
    }

    // ------------------------------------------------------------------------------------------------ full screen

    /** Shows the graph alone (sideways, no system bars) or the page again. Back and the graph's corner button both end it. */
    private void setFullScreen(boolean on) {
        if (on == fullScreen) return;
        if (on) wasPortraitBeforeFull = getResources().getConfiguration().orientation != android.content.res.Configuration.ORIENTATION_LANDSCAPE;
        fullScreen = on;
        applyFullScreen();
        setRequestedOrientation(AnalysisText.fullScreenOrientation(on));
        if (!on && wasPortraitBeforeFull) {
            // "the user's own choice" (unspecified) keeps the last direction while the phone lies flat and the sensor has nothing new
            // (the LG G6 stayed sideways after Back): turn the page upright as it was, then hand the choice back to the sensor
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
            handler.postDelayed(new Runnable() {
                @Override public void run() {
                    if (!fullScreen && !isFinishing()) setRequestedOrientation(AnalysisText.fullScreenOrientation(false));
                }
            }, 1000);
        }
    }

    private boolean wasPortraitBeforeFull = true;   // the page's own direction before the graph went full screen

    /** Puts the graph on the page or on the full-screen layer and sets everything around it to match the {@link #fullScreen} state. */
    private void applyFullScreen() {
        final FrameLayout to = fullScreen ? fullHolder : graphHolder;
        if (graphFrame.getParent() != to) {
            if (graphFrame.getParent() instanceof ViewGroup) ((ViewGroup) graphFrame.getParent()).removeView(graphFrame);
            to.addView(graphFrame, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
        root.setVisibility(fullScreen ? View.GONE : View.VISIBLE);
        fullHolder.setVisibility(fullScreen ? View.VISIBLE : View.GONE);
        zoomBar.setFull(fullScreen);
        hideSystemBars(fullScreen);
        registerBack(fullScreen);
        // the graph gets another size from its new place; it tells the model itself (AnalysisGraphView.onSizeChanged)
    }

    /** The system bars away (a swipe from the edge brings them back for a moment) or back. */
    private void hideSystemBars(boolean hide) {
        try {
            final Window w = getWindow();
            if (Build.VERSION.SDK_INT >= 30) {
                final android.view.WindowInsetsController c = w.getInsetsController();
                if (c == null) return;
                if (hide) {
                    c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    c.hide(WindowInsets.Type.systemBars());
                } else {
                    c.show(WindowInsets.Type.systemBars());
                }
            } else {
                final View d = w.getDecorView();
                final int flags = View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN;
                d.setSystemUiVisibility(hide ? (d.getSystemUiVisibility() | flags) : (d.getSystemUiVisibility() & ~flags));
                // from here the window keeps the page clear of the bars itself, and Android then tells the page nothing more: the
                // room given while the bars were away stayed as a second, empty edge above and beside the page
                if (!hide && noInsets != null) noInsets.run();
            }
        } catch (RuntimeException ignored) { }
        root.requestApplyInsets();
    }

    /** From Android 13 Back reaches the page only through a registered callback (Android 16 apps no longer get onBackPressed). */
    private void registerBack(boolean on) {
        if (Build.VERSION.SDK_INT < 33) return;
        try {
            final android.window.OnBackInvokedDispatcher dispatcher = getOnBackInvokedDispatcher();
            if (on && backCallback == null) {
                final android.window.OnBackInvokedCallback cb = new android.window.OnBackInvokedCallback() {
                    @Override public void onBackInvoked() { setFullScreen(false); }
                };
                dispatcher.registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
                backCallback = cb;
            } else if (!on && backCallback != null) {
                dispatcher.unregisterOnBackInvokedCallback((android.window.OnBackInvokedCallback) backCallback);
                backCallback = null;
            }
        } catch (RuntimeException ignored) { }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (closing) return;
        visible = true;
        bridge.analysisSetWake(new PlayerBridge.AnalysisWake() {
            @Override public void onAnalysisWake() {
                // The model's worker thread: one posted poll at a time.
                if (wakePosted.compareAndSet(false, true)) handler.post(wakeWork);
            }
        });
        host.setScreen(new Runnable() {
            @Override public void run() { refreshAll(); }
        });
        if (live == null) live = new LiveFrames(host, "analysis", 0, liveScreen);
        live.start();
        playbar.update();
        if (ensureSession()) {
            refreshAll();
        }
    }

    @Override
    protected void onPause() {
        visible = false;
        host.setScreen(null);
        if (playbar != null) playbar.dismiss();
        if (live != null) live.stop();
        handler.removeCallbacks(tick);
        handler.removeCallbacks(wakeWork);
        tickPosted = false;
        wakePosted.set(false);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        // the dismiss message arrives after this screen is gone; its answer (changed()) opened the prompt again from here,
        // a second one over the new screen's own (dark mode or the text size switched while the prompt was open)
        closing = true;
        if (customDialog != null && customDialog.isShowing()) customDialog.dismiss();
        // Leaving the page for good ends the session (the calculation is cancelled); a rotation keeps it.
        if (isFinishing() && bridge != null) bridge.analysisClose();
        super.onDestroy();
    }

    // ------------------------------------------------------------------------------------------------ session and timers

    private final Runnable wakeWork = new Runnable() {
        @Override public void run() {
            wakePosted.set(false);
            if (!visible) return;
            refreshAll();
        }
    };

    /** The graph's first size opens the session (the first calculation needs the plot width); a new page object takes it over. */
    private boolean ensureSession() {
        if (closing || graph == null || graph.getWidth() <= 0 || graph.getHeight() <= 0) return false;
        if (!bridge.analysisActive()) {
            bridge.analysisOpen(new PlayerBridge.AnalysisWake() {
                @Override public void onAnalysisWake() {
                    if (wakePosted.compareAndSet(false, true)) handler.post(wakeWork);
                }
            }, graph, graph.scale(), graph.textHeight(), graph.getWidth(), graph.getHeight());
            graph.forgetStatic();
            bound = true;
        } else if (!bound) {
            bridge.analysisBindView(graph, graph.scale(), graph.textHeight());
            bridge.analysisSetSize(graph.getWidth(), graph.getHeight());
            graph.forgetStatic();
            bound = true;
        }
        return bridge.analysisActive();
    }

    /** The player refreshed (or the worker woke the page): follow the player, take finished work, show the model. */
    private void refreshAll() {
        if (closing || !visible) return;
        playbar.update();
        if (!ensureSession()) return;
        bridge.analysisRefresh();
        sync();
        schedule();
    }

    /**
     * (project decision of 12-07):
     * while a song plays (the markers move) or the graph has a moving part, the page is refreshed once per display frame under
     * the shared drawing rule (LiveFrames: the process's one pacer; its cost is counted by the shared adapter), where a timer
     * refreshed it every 50 ms (16 ms for the graph's moving part; that step goes by the clock, so more steps change nothing).
     * At rest nothing runs but the model's own timer when one is due (the tick below), and the page's events.
     */
    private LiveFrames live;
    private final LiveFrames.Screen liveScreen = new LiveFrames.Screen() {
        @Override public boolean update() {
            if (!visible) return false;
            if (bridge.analysisN[PlayerBridge.Y_NEEDS_DYNAMIC] != 0 && bridge.analysisDynamicStep()) graph.invalidate();
            if (isPlaying()) host.refresh();   // refreshes the player, which calls refreshAll() through the screen hook
            else refreshAll();
            return wantsLive();
        }
    };

    private boolean wantsLive() {
        return !closing && (isPlaying() || bridge.analysisN[PlayerBridge.Y_NEEDS_DYNAMIC] != 0);
    }

    /** The model's timer came due (see schedule()). */
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            tickPosted = false;
            if (!visible) return;
            if (bridge.analysisN[PlayerBridge.Y_NEEDS_DYNAMIC] != 0 && bridge.analysisDynamicStep()) graph.invalidate();
            if (isPlaying()) host.refresh();   // refreshes the player, which calls refreshAll() through the screen hook
            else refreshAll();
            schedule();
        }
    };

    private boolean isPlaying() {
        final long state = host.bridge().n[PlayerBridge.N_STATE];
        return state == PlayerBridge.STATE_PLAYING;
    }

    /**
     * The next time the page must look at the model: it follows the display while playing (the markers move) and while the
     * graph has a moving part; the model's own timer, when one is due sooner than the 50 ms the page used to wait while
     * playing (or at any time while resting), is kept as it was.
     */
    private void schedule() {
        if (!visible || closing) return;
        final boolean following = live != null && wantsLive();
        if (following) live.follow();
        if (tickPosted) return;
        final long wake = bridge.analysisN[PlayerBridge.Y_NEXT_WAKE];
        if (wake < 0 || (following && wake >= 50)) return;
        tickPosted = true;
        handler.postDelayed(tick, Math.max(1, wake));
    }

    /** A control or the graph was touched: the model has it; show the new state. */
    private void changed() {
        if (!ensureSession()) return;
        sync();
        schedule();
    }

    // ------------------------------------------------------------------------------------------------ showing the model

    private void sync() {
        if (closing) return;
        bridge.analysisState();
        final long[] n = bridge.analysisN;
        final String[] t = bridge.analysisT;
        if (n[PlayerBridge.Y_STALE] != 0) return;
        syncing = true;
        graph.setStaticRevision(n[PlayerBridge.Y_STATIC_REV]);
        graph.invalidate();
        final boolean attached = n[PlayerBridge.Y_ATTACHED] != 0;
        if (n[PlayerBridge.Y_ATTACH_REV] != attachRev) {
            attachRev = n[PlayerBridge.Y_ATTACH_REV];
            for (View v : new View[] { followChip, stepChip, statsChip, menuButton }) v.setEnabled(attached);
            zoomBar.setZoomEnabled(attached);
        }
        if (n[PlayerBridge.Y_TITLE_REV] != titleRev) {
            titleRev = n[PlayerBridge.Y_TITLE_REV];
            subtitle.setText(ChannelText.pageTitle(t[PlayerBridge.YT_TITLE]));   // no "MIDIBottleneck Player — " prefix
        }
        if (n[PlayerBridge.Y_SUMMARY_REV] != summaryRev) {
            summaryRev = n[PlayerBridge.Y_SUMMARY_REV];
            showReport();
        }
        if (n[PlayerBridge.Y_INSPECTION_REV] != inspectionRev) {
            inspectionRev = n[PlayerBridge.Y_INSPECTION_REV];
            final String plain = AnalysisText.inspection(t[PlayerBridge.YT_INSPECTION]);
            inspection.setText(plain);
            showInspectionTable(AnalysisInspectionTable.parse(t[PlayerBridge.YT_INSPECTION_TABLE]), plain);
        }
        if (n[PlayerBridge.Y_RESOLUTION_REV] != resolutionRev) {
            resolutionRev = n[PlayerBridge.Y_RESOLUTION_REV];
            showResolutionItems();
        }
        final int selected = (int) n[PlayerBridge.Y_RES_SELECTED];
        final String step = selected >= 0 && selected < resolutionItems.length ? resolutionItems[selected] : "";
        stepChip.setLabel(AnalysisText.stepChip(step));
        stepChip.setContentDescription("Resolution: " + step + ". " + t[PlayerBridge.YT_RES_TIP]);
        followChip.setLabel(AnalysisText.followChip((int) n[PlayerBridge.Y_FOLLOW]));
        followChip.setContentDescription(AnalysisText.followDescription((int) n[PlayerBridge.Y_FOLLOW]));
        statsChip.setChecked(n[PlayerBridge.Y_STATS_VISIBLE] != 0);
        // the calculation status beside the controls
        final boolean status = n[PlayerBridge.Y_STATUS_VISIBLE] != 0, bar = n[PlayerBridge.Y_PROGRESS_VISIBLE] != 0, stop = n[PlayerBridge.Y_CANCEL_VISIBLE] != 0;
        final boolean advice = !status && !bar && !stop && !cancelledAdvice.isEmpty();   // after a cancelled first calculation: how to go on
        busyRow.setVisibility(status || bar || stop || advice ? View.VISIBLE : View.GONE);
        statusText.setVisibility(status || advice ? View.VISIBLE : View.GONE);
        statusText.setText(advice ? cancelledAdvice : t[PlayerBridge.YT_STATUS]);
        progress.setVisibility(bar ? View.VISIBLE : View.GONE);
        progress.setProgress((int) n[PlayerBridge.Y_PROGRESS_PERMILLE]);
        cancel.setVisibility(stop ? View.VISIBLE : View.GONE);
        seek.setEnabled(n[PlayerBridge.Y_SEEK_ENABLED] != 0);
        syncing = false;
        if (n[PlayerBridge.Y_CUSTOM_PENDING] != 0 && customDialog == null && !showingError) showCustomPrompt(n[PlayerBridge.Y_CUSTOM_US]);
    }

    private void showReport() {
        final AnalysisText parts = new AnalysisText(bridge.analysisRawSummary(), bridge.analysisHeadings());
        SpannableString s = new SpannableString(parts.text);
        for (int i = 0; i + 1 < parts.headings.length; i += 2) {
            final int start = parts.headings[i], end = start + parts.headings[i + 1];
            if (end <= s.length()) {
                s.setSpan(new StyleSpan(Typeface.BOLD), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                s.setSpan(new ForegroundColorSpan(pal.accentText), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
        }
        report.setText(s);
        cancelledAdvice = AnalysisText.cancelledAdvice(parts.text);
    }

    private void showResolutionItems() {
        final String[] items = bridge.analysisResolutionItems();
        if (Arrays.equals(items, resolutionItems)) return;
        resolutionItems = items;   // the Resolution chip and its list read it
    }

    /** The drop-down list of a chip: one choice marked, a tap takes it. */
    private interface Choice { void chosen(int index); }

    private void showChoices(View anchor, String[] items, int selected, final Choice choice) {
        if (items == null || items.length == 0) return;
        PopupMenu popup = new PopupMenu(this, anchor);
        Menu m = popup.getMenu();
        for (int i = 0; i < items.length; i++) {
            MenuItem item = m.add(1, i, i, items[i]);
            item.setCheckable(true);
            item.setChecked(i == selected);
        }
        m.setGroupCheckable(1, true, true);
        popup.setOnMenuItemClickListener(new PopupMenu.OnMenuItemClickListener() {
            @Override public boolean onMenuItemClick(MenuItem item) {
                choice.chosen(item.getItemId());
                return true;
            }
        });
        popup.show();
    }

    // ------------------------------------------------------------------------------------------------ actions

    /** The "Custom..." prompt (the desktop dialog's wording): the interval in milliseconds, checked by the shared code. */
    private void showCustomPrompt(long initialMicros) {
        final EditText input = new EditText(this);
        input.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_DECIMAL);
        input.setSingleLine(true);
        input.setText(String.format(Locale.US, "%.3f", initialMicros / 1000.0));
        input.setSelectAllOnFocus(true);
        input.setContentDescription(AnalysisText.unitLabel(fixed[PlayerBridge.YF_CUSTOM_LABEL], "milliseconds"));
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(Ui.S3), dp(Ui.S1), dp(Ui.S3), 0);
        box.addView(Ui.text(this, pal, AnalysisText.unitLabel(fixed[PlayerBridge.YF_CUSTOM_LABEL], "ms"), Ui.LABEL, false, pal.text));
        box.addView(input, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        box.addView(Ui.text(this, pal, fixed[PlayerBridge.YF_CUSTOM_NOTE], Ui.DETAIL, false, pal.textSecondary));
        final AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle(fixed[PlayerBridge.YF_CUSTOM_TITLE])
                .setView(box)
                .setPositiveButton("OK", null)
                .setNegativeButton("Cancel", null)
                .create();
        customDialog = dialog;
        dialog.setOnShowListener(new DialogInterface.OnShowListener() {
            @Override public void onShow(DialogInterface d) {
                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(new View.OnClickListener() {
                    @Override public void onClick(View v) {
                        final String error = bridge.analysisApplyCustom(AnalysisText.decimalText(input.getText().toString()));
                        if (error == null) {
                            dialog.dismiss();
                            return;
                        }
                        // Invalid: the plain sentence in its own box; the prompt stays for another try.
                        showingError = true;
                        new AlertDialog.Builder(AnalysisActivity.this)
                                .setTitle(fixed[PlayerBridge.YF_INVALID_TITLE])
                                .setMessage(error)
                                .setPositiveButton("OK", null)
                                .setOnDismissListener(new DialogInterface.OnDismissListener() {
                                    @Override public void onDismiss(DialogInterface d2) { showingError = false; }
                                })
                                .show();
                    }
                });
            }
        });
        dialog.setOnCancelListener(new DialogInterface.OnCancelListener() {
            @Override public void onCancel(DialogInterface d) { bridge.analysisCancelCustom(); }
        });
        dialog.setOnDismissListener(new DialogInterface.OnDismissListener() {
            @Override public void onDismiss(DialogInterface d) {
                customDialog = null;
                if (!closing && bridge.analysisActive()) changed();
            }
        });
        dialog.show();
        org.midibottleneck.words.HalfTyped.dialog(this, "analysis.custom", dialog, input);
        dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bridge.analysisCancelCustom();
                dialog.dismiss();
            }
        });
    }

    private void showMenu() {
        PopupMenu popup = new PopupMenu(this, menuButton);
        Menu m = popup.getMenu();
        final MenuItem counts = m.add(0, 1, 0, "Show event counts");
        counts.setCheckable(true);
        counts.setChecked(bridge.analysisN[PlayerBridge.Y_EVENT_COUNTS] != 0);
        final MenuItem overrides = m.add(0, 2, 1, "Include values set in Channels");
        overrides.setCheckable(true);
        overrides.setChecked(bridge.analysisN[PlayerBridge.Y_OVERRIDES] != 0);
        popup.setOnMenuItemClickListener(new PopupMenu.OnMenuItemClickListener() {
            @Override public boolean onMenuItemClick(MenuItem item) {
                if (item.getItemId() == 1) bridge.analysisSetEventCounts(!item.isChecked());
                else if (item.getItemId() == 2) bridge.analysisSetOverrides(!item.isChecked());
                changed();
                return true;
            }
        });
        popup.show();
    }

    /**
     * Fills the inspection box: one label/value pair per row (label left, normal; value right, bold; every second row shaded),
     * the notes as small full-width lines below. The label takes what is left and wraps; the value keeps its own width, so it is
     * never clipped. The plain text is the screen-reader text of the whole table; with no facts the placeholder text shows.
     */
    private void showInspectionTable(AnalysisInspectionTable table, String plain) {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        inspectTable.removeAllViews();
        inspectNotes.removeAllViews();
        final boolean any = !table.isEmpty();
        inspection.setVisibility(any ? View.GONE : View.VISIBLE);
        inspectTable.setVisibility(any ? View.VISIBLE : View.GONE);
        inspectNotes.setVisibility(any && !table.notes.isEmpty() ? View.VISIBLE : View.GONE);
        if (!any) return;
        for (int i = 0; i < table.rows.size(); i++) {
            final AnalysisInspectionTable.Row r = table.rows.get(i);
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(Ui.S1), dp(Ui.HALF + 1), dp(Ui.S1), dp(Ui.HALF + 1));
            if (AnalysisInspectionTable.shaded(i)) row.setBackgroundColor(pal.tile);
            TextView label = Ui.text(this, pal, r.label, Ui.DETAIL, false, pal.text);
            TextView value = Ui.text(this, pal, r.value, Ui.DETAIL, true, pal.text);
            value.setGravity(Gravity.END);
            LinearLayout.LayoutParams labelParams = new LinearLayout.LayoutParams(0, WRAP, 1f);
            LinearLayout.LayoutParams valueParams = new LinearLayout.LayoutParams(WRAP, WRAP, 0f);
            valueParams.leftMargin = dp(Ui.S1);
            row.addView(label, labelParams);
            row.addView(value, valueParams);
            row.setContentDescription(AnalysisInspectionTable.rowDescription(r));
            inspectTable.addView(row, new LinearLayout.LayoutParams(MATCH, WRAP));
        }
        for (String note : table.notes) {
            inspectNotes.addView(Ui.text(this, pal, note, Ui.CAPTION, false, pal.textSecondary), new LinearLayout.LayoutParams(MATCH, WRAP));
        }
        inspectTable.setContentDescription(plain);
    }

    // ------------------------------------------------------------------------------------------------ layout

    private LinearLayout.LayoutParams lp(int w, int h, float weight, int topDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = dp(topDp);
        return p;
    }

    private TextView text(String s, float sp, boolean bold) { return Ui.text(this, pal, s, sp, bold, pal.text); }

    private TextView hintText(String s) { return Ui.text(this, pal, s, Ui.DETAIL, false, pal.textSecondary); }

    private TextView heading(String s) { return Ui.text(this, pal, s, Ui.HEADING, true, pal.accentText); }

    private Button button(String label, boolean primary) {
        Button b = new Button(this);
        b.setText(label);
        Ui.button(b, pal, primary);
        return b;
    }


    /** Side margins (dp) added to a layout's parameters. */
    private LinearLayout.LayoutParams sides(LinearLayout.LayoutParams p, int dpv) {
        p.leftMargin = dp(dpv);
        p.rightMargin = dp(dpv);
        return p;
    }

    private Section card(LinearLayout body, String id, String title) {
        Section c = new Section(this, pal, id);
        body.addView(c, sides(lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, Ui.S2), Ui.S2));
        c.setHeading(heading(title));
        return c;
    }

    private AnalysisChips.Chip chip(int kind, String label, String description) {
        AnalysisChips.Chip c = new AnalysisChips.Chip(this, pal, kind, label);
        if (description != null) c.setContentDescription(description);
        return c;
    }

    private LinearLayout topBar, titles, titleRow;
    private TextView pageTitle;
    private AnalysisChips.Flow chips;
    private boolean sideways;

    /**
     * (the user's): sideways the song's line stands under the title and "Channels..." beside the other chips, so that the graph
     * gets the height of a line and a half more; upright both keep their own line.
     */
    private void arrangeTop() {
        final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT, MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
        sideways = getResources().getConfiguration().orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE;
        topBar.setMinimumHeight(dp(Ui.HEADING_BAR));
        pageTitle.setTextSize(sideways ? Ui.TITLE - 2 : Ui.TITLE);
        subtitle.setTextSize(sideways ? Ui.CAPTION : Ui.DETAIL);
        subtitle.setTextColor(sideways ? pal.onBar : pal.textSecondary);
        subtitle.setMaxLines(sideways ? 1 : 2);
        subtitle.setEllipsize(sideways ? android.text.TextUtils.TruncateAt.END : null);
        subtitle.setPadding(dp(sideways ? Ui.HALF : 0), 0, 0, 0);
        ((ViewGroup) subtitle.getParent()).removeView(subtitle);
        ((ViewGroup) channelsChip.getParent()).removeView(channelsChip);
        if (sideways) {
            titles.addView(subtitle, lp(MATCH, WRAP, 0, 0));
            chips.addView(channelsChip, new ViewGroup.LayoutParams(WRAP, WRAP));
        } else {
            titleRow.addView(subtitle, lp(0, WRAP, 1, 0));
            final LinearLayout.LayoutParams p = lp(WRAP, WRAP, 0, 0);
            p.leftMargin = dp(Ui.S1);   // the title no longer touches the button at a large system font
            titleRow.addView(channelsChip, p);
        }
        titleRow.setVisibility(sideways ? View.GONE : View.VISIBLE);
    }

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        final FrameLayout outer = new FrameLayout(this);
        outer.setBackgroundColor(pal.background);
        playbar = new PlaybackBar(this, pal, host);
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        outer.addView(root, new FrameLayout.LayoutParams(MATCH, MATCH));
        // The full-screen layer: the graph alone on the graph's own dark panel (hidden until the corner button is used).
        fullHolder = new FrameLayout(this);
        fullHolder.setBackgroundColor(GraphColors.colors()[GraphOps.C_BACKGROUND]);
        fullHolder.setVisibility(View.GONE);
        outer.addView(fullHolder, new FrameLayout.LayoutParams(MATCH, MATCH));
        final LinearLayout bar = new LinearLayout(this);
        final ScrollView scroll = new ScrollView(this);
        final int[] own = { -1, 0 };   // the heading's edges as built, before the first message about the bars
        noInsets = new Runnable() {
            @Override public void run() {
                if (own[0] >= 0) bar.setPadding(own[0], 0, own[1], 0);
                scroll.setPadding(0, 0, 0, 0);
                playbar.setInsets(0, 0, 0);
                fullHolder.setPadding(0, 0, 0, 0);
            }
        };
        outer.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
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
                if (own[0] < 0) { own[0] = bar.getPaddingLeft(); own[1] = bar.getPaddingRight(); }
                bar.setPadding(l + dp(Ui.HALF), t, r + dp(Ui.HALF), 0);
                scroll.setPadding(l, 0, r, 0);
                playbar.setInsets(l, r, b);          // the playback bar carries the bottom inset
                fullHolder.setPadding(l, t, r, b);   // with the bars hidden only a camera cut-out is left
                return insets;
            }
        });

        // top bar
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(pal.bar);
        bar.setElevation(dp(4));
        topBar = bar;
        bar.addView(PageBar.backButton(this, pal), lp(dp(Ui.TOUCH), dp(Ui.HEADING_BAR), 0, 0));   // design option F: Back arrow, as on the other pages
        TextView title = Ui.text(this, pal, "Analysis", Ui.TITLE, true, pal.onBar);
        title.setPadding(dp(Ui.HALF), 0, 0, 0);
        pageTitle = title;
        titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        titles.addView(title, lp(MATCH, WRAP, 0, 0));
        bar.addView(titles, lp(0, WRAP, 1, 0));
        PageIcon menuIcon = new PageIcon(this, PageIcon.MENU, pal.onBar);   // the same icon and size as the main pages' menu button
        menuIcon.setClickable(true);
        menuIcon.setFocusable(true);
        menuIcon.setContentDescription("Menu: show event counts, include values set in Channels");
        menuIcon.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);
        TypedArray a = obtainStyledAttributes(new int[] { android.R.attr.selectableItemBackgroundBorderless });
        try {
            menuIcon.setBackground(a.getDrawable(0));
        } finally {
            a.recycle();
        }
        menuIcon.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { showMenu(); }
        });
        menuButton = menuIcon;
        bar.addView(menuButton, lp(dp(44), dp(44), 0, 0));
        root.addView(bar, lp(MATCH, WRAP, 0, 0));

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, 0, dp(Ui.S2));
        scroll.addView(body, new ViewGroup.LayoutParams(MATCH, WRAP));
        root.addView(scroll, lp(MATCH, 0, 1, 0));
        root.addView(playbar, lp(MATCH, WRAP, 0, 0));   // the same playback bar as on the main screen

        subtitle = hintText("");
        subtitle.setMaxLines(2);
        // the title line on the left, the Channels... button on the right
        titleRow = new LinearLayout(this);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        titleRow.addView(subtitle, lp(0, WRAP, 1, 0));
        body.addView(titleRow, sides(lp(MATCH, WRAP, 0, 2), Ui.S2));

        // ---- the chips of design C above the graph: Follow, Resolution (the Resolution list), Stats, Channels... (the zoom buttons are on the graph)
        chips = new AnalysisChips.Flow(this, 6);
        chips.setPadding(dp(Ui.S1 + Ui.HALF), 0, dp(Ui.S1 + Ui.HALF), 0);
        body.addView(chips, lp(MATCH, WRAP, 0, 0));
        followChip = chip(AnalysisChips.DROPDOWN, AnalysisText.followChip(0), AnalysisText.followDescription(0));
        stepChip = chip(AnalysisChips.DROPDOWN, AnalysisText.stepChip(""), "Resolution");
        statsChip = chip(AnalysisChips.TOGGLE, AnalysisText.STATS_CHIP, "Playback statistics: show the live numbers on the graph");
        // The desktop window's "Channels..." button: the Channels page, where values are forced ("Include values set in Channels" shows them here).
        channelsChip = chip(AnalysisChips.ACTION, "Channels...", "Channels: look at the 16 MIDI channels and force their values");
        for (View v : new View[] { followChip, stepChip, statsChip }) chips.addView(v);
        final LinearLayout.LayoutParams channelsLp = lp(WRAP, WRAP, 0, 0);
        channelsLp.leftMargin = dp(Ui.S1);   // the title no longer touches the button at a large system font
        titleRow.addView(channelsChip, channelsLp);
        arrangeTop();
        followChip.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (!bridge.analysisActive()) return;
                showChoices(followChip, AnalysisText.FOLLOW_ITEMS, (int) bridge.analysisN[PlayerBridge.Y_FOLLOW], new Choice() {
                    @Override public void chosen(int index) {
                        if (!bridge.analysisActive() || index == bridge.analysisN[PlayerBridge.Y_FOLLOW]) return;
                        bridge.analysisSetFollow(index);
                        changed();
                    }
                });
            }
        });
        stepChip.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (!bridge.analysisActive()) return;
                showChoices(stepChip, resolutionItems, (int) bridge.analysisN[PlayerBridge.Y_RES_SELECTED], new Choice() {
                    @Override public void chosen(int index) {
                        if (!bridge.analysisActive()) return;
                        // The line already chosen goes on too: after a cancelled first calculation it starts it again (a finished graph stays as it is).
                        bridge.analysisSelectResolution(index);   // "Custom..." asks for the interval (the prompt opens from sync)
                        changed();
                    }
                });
            }
        });
        statsChip.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (syncing || !bridge.analysisActive()) return;
                bridge.analysisSetStatsVisible(!statsChip.isChecked());
                changed();
            }
        });
        channelsChip.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                startActivity(new android.content.Intent(AnalysisActivity.this, ChannelsActivity.class));
            }
        });

        // ---- the calculation status
        busyRow = new LinearLayout(this);
        LinearLayout busy = (LinearLayout) busyRow;
        busy.setOrientation(LinearLayout.HORIZONTAL);
        busy.setGravity(Gravity.CENTER_VERTICAL);
        statusText = text("Recalculating analysis…", Ui.LABEL, false);
        busy.addView(statusText, lp(0, WRAP, 1, 0));
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(1000);
        Ui.progress(progress, pal);
        busy.addView(progress, lp(dp(96), WRAP, 0, 0));
        cancel = button("Cancel", false);
        busy.addView(cancel, lp(WRAP, dp(Ui.TOUCH), 0, 0));
        busyRow.setVisibility(View.GONE);
        body.addView(busyRow, sides(lp(MATCH, WRAP, 0, Ui.HALF), Ui.S2));
        cancel.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge.analysisCancel(); changed(); }
        });

        // ---- the graph, edge to edge, with the small zoom / full-screen bar of design C on its right edge, under the heading rows
        graph = new AnalysisGraphView(this, bridge, pal);
        graphFrame = new FrameLayout(this);
        graphFrame.setBackgroundColor(GraphColors.colors()[GraphOps.C_BACKGROUND]);
        graphFrame.addView(graph, new FrameLayout.LayoutParams(MATCH, MATCH));
        zoomBar = new AnalysisZoomBar(this);
        zoomBar.setAlpha(0.85f);   // unobtrusive: the plot shows a little through it
        graphFrame.addView(zoomBar, AnalysisZoomBar.cornerParams(this));
        zoomBar.onZoomIn(new View.OnClickListener() {
            @Override public void onClick(View v) { graph.zoom(1); }
        });
        zoomBar.onZoomOut(new View.OnClickListener() {
            @Override public void onClick(View v) { graph.zoom(-1); }
        });
        zoomBar.onReset(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge.analysisResetZoom(); changed(); }
        });
        zoomBar.onFull(new View.OnClickListener() {
            @Override public void onClick(View v) { setFullScreen(!fullScreen); }
        });
        graphHeight = dp(AnalysisText.graphHeightDp(getResources().getDisplayMetrics().heightPixels / density));
        graphHolder = new FrameLayout(this);
        graphHolder.addView(graphFrame, new FrameLayout.LayoutParams(MATCH, MATCH));
        body.addView(graphHolder, lp(MATCH, graphHeight, 0, Ui.HALF));
        graphFrame.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (b - t != ob - ot) v.post(new Runnable() { @Override public void run() { zoomBar.setGraphHeight(graphFrame.getHeight()); } });
            }
        });
        scroll.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (!sideways || busyRow.getVisibility() == View.VISIBLE) return;   // the calculation's line comes and goes: the graph does not jump for it
                final int want = AnalysisText.graphHeightSideways(b - t, graphHolder.getTop(), dp(180), dp(AnalysisText.graphHeightDp(getResources().getDisplayMetrics().heightPixels / density)));
                if (want == graphHeight) return;
                graphHeight = want;
                scroll.post(new Runnable() { @Override public void run() {
                    final ViewGroup.LayoutParams p = graphHolder.getLayoutParams();
                    if (p.height == ViewGroup.LayoutParams.MATCH_PARENT) return;   // full screen: used when it ends
                    p.height = graphHeight;
                    graphHolder.setLayoutParams(p);
                } });
            }
        });
        graph.setListener(new AnalysisGraphView.Listener() {
            @Override public void graphTouched() {
                if (closing || !ensureSession()) return;
                sync();
                schedule();
            }
            @Override public void graphSeeked() {
                if (!closing) host.refresh();   // the player moved: show its new state and position
            }
            @Override public void graphTapped(int x, int y) {
                // The desktop shows the full Playback statistics as a tooltip over the overlay; on a phone a tap on it shows them.
                if (closing || !bridge.analysisActive()) return;
                String tip = bridge.analysisTooltip(x, y);
                if (tip != null && !tip.isEmpty() && !tip.equals(bridge.analysisT[PlayerBridge.YT_HINT]))
                    Toast.makeText(AnalysisActivity.this, tip, Toast.LENGTH_LONG).show();
            }
        });
        hint = hintText("Drag to move along the song. Pinch, or the + and − buttons, to zoom. Tap to pin a time. Double-tap to seek there. "
                + "Tap the Playback statistics box to read it in full. The button on the graph's corner shows the graph alone, full screen.");
        body.addView(hint, sides(lp(MATCH, WRAP, 0, Ui.HALF), Ui.S2));

        // ---- the inspection box with Seek to pin at its right (the desktop window's arrangement)
        LinearLayout inspectBox = new LinearLayout(this);
        inspectBox.setOrientation(LinearLayout.VERTICAL);
        inspectBox.setBackground(Ui.card(this, pal));
        inspectBox.setPadding(dp(Ui.S2), dp(Ui.S1), dp(Ui.S2), dp(Ui.S2));
        body.addView(inspectBox, sides(lp(MATCH, WRAP, 0, Ui.S1), Ui.S2));
        inspectBox.addView(heading("Inspection"), lp(MATCH, WRAP, 0, 0));
        LinearLayout inspectRow = new LinearLayout(this);
        inspectRow.setOrientation(LinearLayout.HORIZONTAL);
        inspectBox.addView(inspectRow, lp(MATCH, WRAP, 0, Ui.HALF));
        // the table (one label/value pair per row) and its notes; the placeholder text shows while there is no table
        LinearLayout inspectBody = new LinearLayout(this);
        inspectBody.setOrientation(LinearLayout.VERTICAL);
        inspectRow.addView(inspectBody, lp(0, WRAP, 1, 0));
        inspection = text(AnalysisText.inspection(fixed[PlayerBridge.YF_PLACEHOLDER]), Ui.DETAIL, false);
        inspection.setTextIsSelectable(true);
        inspectBody.addView(inspection, lp(MATCH, WRAP, 0, 0));
        inspectTable = new LinearLayout(this);
        inspectTable.setOrientation(LinearLayout.VERTICAL);
        inspectTable.setBackground(Ui.box(this, pal.surface, pal.outline, 1, 4));
        inspectTable.setVisibility(View.GONE);
        inspectBody.addView(inspectTable, lp(MATCH, WRAP, 0, 0));
        inspectNotes = new LinearLayout(this);
        inspectNotes.setOrientation(LinearLayout.VERTICAL);
        inspectNotes.setVisibility(View.GONE);
        inspectBody.addView(inspectNotes, lp(MATCH, WRAP, 0, Ui.HALF));
        seek = button("Seek to pin", true);
        seek.setPadding(dp(14), 0, dp(14), 0);
        LinearLayout.LayoutParams seekParams = lp(WRAP, dp(Ui.TOUCH), 0, 0);
        seekParams.leftMargin = dp(Ui.S1);
        inspectRow.addView(seek, seekParams);
        seek.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bridge.analysisSeekToPin();
                host.refresh();
                changed();
            }
        });

        // ---- the report
        Section reportCard = card(body, "analysis.report", "Report");
        report = text("", Ui.DETAIL, false);
        report.setTypeface(Typeface.MONOSPACE);
        report.setTextIsSelectable(true);
        reportCard.addView(report, lp(MATCH, WRAP, 0, 0));
        return outer;
    }
}
