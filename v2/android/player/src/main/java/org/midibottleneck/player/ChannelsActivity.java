package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.midibottleneck.core.PlayerBridge;

/**
 * The Channels page: the Android counterpart of the desktop Channels window (the 16-channel MIDI monitor), laid out for a finger.
 * Every decision (what the cells say and how they look, how the page follows the player, enabling and disabling a channel, forcing
 * a value, handing it back to Auto, restoring a value from the song, the error and tooltip texts) comes from the same shared code
 * as the desktop windows (the core's ChannelSession, ChannelGridModel and ChannelEditor, through {@link PlayerBridge}); this class,
 * {@link ChannelGridView} and {@link ChannelSheet} are the touch layout.
 * <p>
 * Touch layout: a table with visible lines and 48 dp rows; chips pick which columns show (Mix, Sound, Activity, All); a tap on a
 * value opens the sheet (under the table; in landscape a low strip) with the big value, a slider with - and + buttons,
 * Type a value, Auto and the arrows to the neighbouring channels; a tap on a Ch cell opens the channel face (on/off switch and the
 * reset of that channel's forced values); a tap on a heading or a read-only value says what it means; a long press on a value is
 * the desktop's right-click. "Reset all" in the top bar undoes every change (forced values and "Adjust channels") after a question. The bottom edge of
 * the page holds the playback bar ({@link PlaybackBar}), the same one as on the main screen.
 * <p>
 * The values refresh at the pace of the player's own statistics (every 50 ms while playing); after a request the page looks
 * again every 25 ms for a second, because the engine may apply it a little later. A rotation keeps the session; Back closes the
 * sheet first and then the page, which turns the monitoring off, as closing the desktop window does.
 */
public class ChannelsActivity extends Activity {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private PlayerBridge bridge;
    private PlayerHost host;
    private Palette pal;
    private float density;
    private boolean landscape;
    private boolean fit;      // "Fit to screen": the whole table at once, everything around it smaller; remembered
    private View infoLines;   // portrait: the song's name and the legend under the chips
    private boolean visible, closing, hostRefreshPosted, pendingFollowUp;
    private final java.util.concurrent.atomic.AtomicBoolean wakePosted = new java.util.concurrent.atomic.AtomicBoolean();
    private long viewRev = -1;
    private int shownEditorRow = -1, shownEditorColumn = -1;
    private int group = -1;   // -1: chosen by the orientation

    // what the sheet shows besides the core's editor
    private int channelRow = -1;
    private String infoCaption, infoBody;
    private AlertDialog howDialog;   // "How to read the table" in the fit mode
    private long lastSend = -1000;
    private int lastSent = Integer.MIN_VALUE;
    private boolean sliderDown;
    private String keptText;          // what was being typed when the phone was turned; shown again by the new page
    private int keptFrom, keptTo;
    private boolean keyboardAgain;

    private final ChannelAdjustModel adjust = new ChannelAdjustModel();   // "Adjust channels"
    private ChannelAdjustFace adjustFace;
    private Button adjustButton;
    private ChannelGridView grid;
    private ChannelSheet sheet;
    private TextView subtitle, legend;
    private Button resetAll, clearSelection, presetsButton, routingButton;
    private CheckBox songBox;
    private TextView selectionHint;
    private boolean syncingSongBox;
    private ChannelPresetDialogs presetDialogs;
    private final Button[] chips = new Button[ChannelGroups.COUNT];
    private PlaybackBar playbar;      // the playback bar at the bottom (shared with the other pages)
    private String[] columns;
    private String explanationText = "";

    private int dp(float v) { return Math.round(v * density); }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Ui.behindBars(this);
        density = getResources().getDisplayMetrics().density;
        landscape = getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
        pal = Ui.palette(this);
        fit = "1".equals(AppPrefs.get(this).getString(Prefs.CHANNELS_FIT, "0"));
        host = PlayerHost.get(this);
        bridge = host.bridge();
        columns = PlayerBridge.channelsColumns();
        if (savedInstanceState != null) {
            group = savedInstanceState.getInt("group", -1);
            adjust.restore(savedInstanceState.getString("adjust"));
        }
        // A new visit starts a new monitor; a rotation keeps the running session (and the editor that is open).
        boolean open = savedInstanceState != null && bridge.channelsActive();
        if (!open) {
            if (bridge.channelsActive()) bridge.channelsClose();
            open = bridge.channelsOpen(null);
            if (open) bridge.channelsSongValues(true);   // on at the start of each visit, not remembered
        }
        else bridge.channelsMarkAllChanged();   // the page is new, the session kept: the cells were handed to the old page
        if (!open || columns == null || columns.length < 16 * PlayerBridge.COLUMN_FIELDS) {
            Toast.makeText(this, "Load a file first.", Toast.LENGTH_SHORT).show();
            closing = true;
            finish();
            return;
        }
        getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        setContentView(build());
        Ui.systemBars(this, pal, pal.surface);
        presetDialogs.restoreState(savedInstanceState);
        org.midibottleneck.words.HalfTyped.restore(this, savedInstanceState);
        handler.post(new Runnable() { @Override public void run() { if (closing || isFinishing()) return; final String waiting = org.midibottleneck.words.HalfTyped.waiting(ChannelsActivity.this); presetDialogs.openAgain(waiting); if (adjust.open) adjustFace.openAgain(waiting); } });
        if (savedInstanceState != null) {
            channelRow = savedInstanceState.getInt("channelRow", -1);
            infoCaption = savedInstanceState.getString("infoCaption");
            infoBody = savedInstanceState.getString("infoBody");
            keptText = savedInstanceState.getString("typed");
            keptFrom = savedInstanceState.getInt("typedFrom");
            keptTo = savedInstanceState.getInt("typedTo");
        }
        selectGroup(group >= 0 ? group : ChannelGroups.auto(landscape));
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("group", group);
        out.putInt("channelRow", channelRow);
        out.putString("adjust", adjust.save());
        final boolean how = howDialog != null && howDialog.isShowing();   // a turn, or the other mode: it is shown again
        out.putString("infoCaption", how ? HOW_TO_READ : infoCaption);
        out.putString("infoBody", how ? explanationText : infoBody);
        // onPause left the editor open only for a turn
        if (!closing && bridge.channelsActive()) {
            bridge.channelsState();
            if (bridge.channelsN[PlayerBridge.CN_ED_OPEN] != 0 && bridge.channelsN[PlayerBridge.CN_ED_TYPING] != 0) {
                out.putString("typed", sheet.typedText());
                out.putInt("typedFrom", sheet.typedFrom());
                out.putInt("typedTo", sheet.typedTo());
            }
        }
        org.midibottleneck.words.HalfTyped.save(this, out);
        if (presetDialogs != null) presetDialogs.saveState(out);   // an export waiting for the file picker survives a rotation
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (closing) return;
        visible = true;
        bridge.channelsSetWake(new PlayerBridge.ChannelsWake() {
            @Override public void onChannelsWake() {
                // The engine's thread: one posted refresh at a time.
                if (wakePosted.compareAndSet(false, true)) handler.post(wakeWork);
            }
        });
        host.setScreen(new Runnable() {
            @Override public void run() { refreshAll(); }
        });
        if (live == null) live = new LiveFrames(host, "channels", 0, liveScreen);
        followUpStep.reset();
        live.start();
        refreshAll();
        if (keptText != null) {
            bridge.channelsState();
            if (bridge.channelsN[PlayerBridge.CN_ED_OPEN] != 0 && bridge.channelsN[PlayerBridge.CN_ED_TYPING] != 0) {
                sheet.resumeTyping(keptText, keptFrom, keptTo);
                keyboardAgain = true;
            }
            keptText = null;
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus || !keyboardAgain) return;   // the keyboard only comes to a window that has the focus
        keyboardAgain = false;
        handler.postDelayed(new Runnable() {   // not at once: the field is not connected to the keyboard yet
            @Override public void run() { if (visible && !closing) sheet.showKeyboard(); }
        }, 150);
    }

    @Override
    protected void onPause() {
        visible = false;
        if (!closing && bridge.channelsActive() && !isChangingConfigurations()) {
            // The desktop window hides its editor (and applies what is typed) when it is deactivated.
            // not for a turn of the phone, which applied a half typed value; the new page shows the same editor.
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
        }
        host.setScreen(null);
        if (playbar != null) playbar.dismiss();
        if (live != null) live.stop();
        handler.removeCallbacks(wakeWork);
        handler.removeCallbacks(hostRefresh);
        hostRefreshPosted = false;
        wakePosted.set(false);
        if (sheet != null) sheet.hideKeyboard();
        super.onPause();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, android.content.Intent data) {
        if (presetDialogs != null && presetDialogs.onActivityResult(requestCode, resultCode, data)) return;
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onDestroy() {
        // Leaving the page for good turns the monitoring off; a rotation keeps the session.
        if (isFinishing() && bridge != null) bridge.channelsClose();
        if (howDialog != null) howDialog.dismiss();
        if (adjustFace != null) adjustFace.closeDialog();
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        // The desktop's Escape: the sheet first, then the window.
        if (!closing && bridge.channelsActive()) {
            bridge.channelsState();
            if (bridge.channelsN[PlayerBridge.CN_ED_OPEN] != 0) {
                bridge.channelsEditor(PlayerBridge.ED_CLOSE, 0, 0, "");
                showModel();
                return;
            }
            if (channelRow >= 0 || infoBody != null) {
                channelRow = -1;
                infoBody = null;
                showModel();
                return;
            }
            if (adjust.open) {
                closeAdjust();
                return;
            }
        }
        super.onBackPressed();
    }

    // ------------------------------------------------------------------------------------------------ following the player

    private final Runnable wakeWork = new Runnable() {
        @Override public void run() {
            wakePosted.set(false);
            if (!visible) return;
            refreshAll();
        }
    };

    /**
     * (project decision of 12-07):
     * while a song plays or a request is settling, the page is refreshed once per display frame under the shared drawing rule
     * (LiveFrames: the process's one pacer; its cost is counted by the shared adapter), where a timer refreshed it every 50 ms
     * (25 ms while settling). At rest nothing runs: the page is refreshed by its events as before (the player's refresh, the
     * engine's wake). The settling counts steps (ChannelSession::follow_up_tick), so a step is still taken every 25 ms by the
     * clock, not on every frame: the settling lasts as long as it did.
     */
    private static final long FOLLOW_UP_STEP_MS = 25;
    private final LiveRules.Every followUpStep = new LiveRules.Every(FOLLOW_UP_STEP_MS);
    private LiveFrames live;
    private final LiveFrames.Screen liveScreen = new LiveFrames.Screen() {
        @Override public boolean update() {
            if (!visible) return false;
            pendingFollowUp = bridge.channelsN[PlayerBridge.CN_FOLLOW_UP] != 0 && followUpStep.due(SystemClock.uptimeMillis());
            if (isPlaying()) host.refresh();   // refreshes the player, which calls refreshAll() through the screen hook
            else refreshAll();
            return wantsLive();
        }
    };

    private boolean wantsLive() {
        return !closing && (isPlaying() || bridge.channelsN[PlayerBridge.CN_FOLLOW_UP] != 0);
    }

    /** Asks the player to refresh once soon (after a request): the Analysis page shows the forced values, the main page the state. */
    private final Runnable hostRefresh = new Runnable() {
        @Override public void run() {
            hostRefreshPosted = false;
            if (visible) host.refresh();
        }
    };

    private void requestHostRefresh() {
        if (hostRefreshPosted) return;
        hostRefreshPosted = true;
        handler.post(hostRefresh);
    }

    private boolean isPlaying() {
        return host.bridge().n[PlayerBridge.N_STATE] == PlayerBridge.STATE_PLAYING;
    }

    /** The page follows the display while playing (the values move) and while a request is settling; else it rests. */
    private void schedule() {
        if (!visible || closing || live == null) return;
        if (wantsLive()) live.follow();
    }

    /** The player refreshed (or the engine woke the page): follow the player, then show the model. */
    private void refreshAll() {
        if (closing || !visible) return;
        playbar.update();
        if (!bridge.channelsActive()) return;
        final boolean followUp = pendingFollowUp;
        pendingFollowUp = false;
        bridge.channelsRefresh(followUp);
        showModel();
        schedule();
    }

    // ------------------------------------------------------------------------------------------------ showing the model

    private final int[] styles = new int[PlayerBridge.CELL_STYLES];

    private void showModel() {
        if (closing || !bridge.channelsActive()) return;
        bridge.channelsState();
        final long[] n = bridge.channelsN;
        final String[] t = bridge.channelsT;
        // the table
        if (n[PlayerBridge.CN_VIEW_REV] != viewRev) {
            viewRev = n[PlayerBridge.CN_VIEW_REV];
            subtitle.setText(ChannelText.pageTitle(t[PlayerBridge.CT_TITLE]));
            updateIdleText();
        }
        grid.setDetached(n[PlayerBridge.CN_DETACHED] != 0 ? t[PlayerBridge.CT_DETACHED] : null);
        final String[] changed = bridge.channelsCells(styles);
        grid.setCells(changed, styles);
        updateResetAll();
        updateTools(n);
        // tips and the status line
        final String[] feedback = bridge.channelsFeedback();
        for (int i = 0; i + 4 < feedback.length; i += 5) {
            int ms = 2500;
            try { ms = Integer.parseInt(feedback[i + 4]); } catch (NumberFormatException ignored) { }
            if ("0".equals(feedback[i])) {
                int row = -1, col = -1;
                try { row = Integer.parseInt(feedback[i + 1]); col = Integer.parseInt(feedback[i + 2]); } catch (NumberFormatException ignored) { }
                grid.showTip(row, col, feedback[i + 3], ms);
                grid.announceForAccessibility(ChannelText.touch(feedback[i + 3]));
            } else {
                grid.showStatus(feedback[i + 3], ms);
            }
        }
        showSheet(n, t);
    }

    private void showSheet(long[] n, String[] t) {
        final boolean editing = n[PlayerBridge.CN_ED_OPEN] != 0;
        // at a large text size the keyboard leaves less room than the typing field needs; these lines make way meanwhile
        if (infoLines != null) infoLines.setVisibility(editing && n[PlayerBridge.CN_ED_TYPING] != 0 && getResources().getConfiguration().fontScale >= 1.15f ? View.GONE : View.VISIBLE);
        if (editing) {
            channelRow = -1;
            infoBody = null;
            showEditor(n, t);
            return;
        }
        shownEditorRow = -1;
        shownEditorColumn = -1;
        sheet.hideKeyboard();
        if (channelRow >= 0) {
            grid.setEditCell(channelRow, 0);
            final String tip = ChannelText.touch(bridge.channelsCellTooltip(channelRow, 0)).trim();
            sheet.showChannel(channelRow, grid.channelEnabled(channelRow), tip,
                    bridge.channelsChanges(channelRow),
                    ChannelSheetModel.neighbourChannel(channelRow, -1) >= 0, ChannelSheetModel.neighbourChannel(channelRow, 1) >= 0);
            return;
        }
        if (infoBody == null && adjust.open) {
            grid.setEditCell(-1, -1);
            if (sheet.mode() != ChannelSheet.ADJUST) sheet.show(ChannelSheet.ADJUST);
            adjustFace.refresh();
            return;
        }
        grid.setEditCell(-1, -1);
        if (infoBody != null && fit && HOW_TO_READ.equals(infoCaption)) {   // fitted: over the page, because a sheet with this much text would leave the table no room
            infoBody = null;
            howDialog = new AlertDialog.Builder(this).setTitle(HOW_TO_READ).setView(sheet.helpView(this, ChannelText.pageTitle(bridge.channelsT[PlayerBridge.CT_TITLE]) + "\n\n" + explanationText))
                    .setPositiveButton("Done", null).show();
        }
        if (infoBody != null && landscape && HOW_TO_READ.equals(infoCaption)) sheet.showLegend();
        else if (infoBody != null) sheet.showInfo(infoCaption, infoBody);
        else sheet.show(ChannelSheet.NONE);
    }

    private static final String HOW_TO_READ = "How to read the table";

    private void showHowToRead() {
        bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
        channelRow = -1;
        infoCaption = HOW_TO_READ;
        infoBody = explanationText;
        showModel();
    }

    private final ChannelSheet.ValueFace face = new ChannelSheet.ValueFace();

    private void showEditor(long[] n, String[] t) {
        final int row = (int) n[PlayerBridge.CN_ED_CHANNEL], col = (int) n[PlayerBridge.CN_ED_COLUMN];
        if (row != shownEditorRow || col != shownEditorColumn) {
            shownEditorRow = row;
            shownEditorColumn = col;
            sheet.setTypedText("");
        }
        grid.setEditCell(row, col);
        final boolean toggle = n[PlayerBridge.CN_ED_TOGGLE] != 0;
        final ChannelSheet.ValueFace f = face;
        f.title = ChannelText.editorName(row, grid.columnCaption(col));
        f.valueText = t[PlayerBridge.CT_ED_FLAT];
        f.min = (int) n[PlayerBridge.CN_ED_MIN];
        f.max = (int) n[PlayerBridge.CN_ED_MAX];
        f.value = (int) n[PlayerBridge.CN_ED_VALUE];
        f.offset = (int) n[PlayerBridge.CN_ED_OFFSET];
        f.toggle = toggle;
        f.typing = n[PlayerBridge.CN_ED_TYPING] != 0;
        f.bold = n[PlayerBridge.CN_ED_BOLD] != 0;   // the desktop shows a value being edited in bold blue once one was requested
        f.forced = n[PlayerBridge.CN_ED_FORCED] != 0;
        f.historical = n[PlayerBridge.CN_ED_HISTORICAL] != 0;
        f.canFine = !toggle && ChannelSheetModel.showFine(f.min, f.max);
        f.prevChannel = ChannelSheetModel.neighbourChannel(row, -1) >= 0;
        f.nextChannel = ChannelSheetModel.neighbourChannel(row, 1) >= 0;
        f.autoLabel = ChannelText.autoLabel(f.forced, f.historical);
        f.autoEnabled = f.forced || f.historical;
        final String error = t[PlayerBridge.CT_ED_ERROR];
        f.error = ChannelText.touch(error);
        f.help = ChannelText.touch(t[PlayerBridge.CT_ED_TOOLTIP].equals(error) ? "" : t[PlayerBridge.CT_ED_TOOLTIP]);
        f.cellTip = ChannelText.touch(t[PlayerBridge.CT_ED_CELL_TIP]).trim();
        if (!sliderDown) {
            lastSent = f.value;
            grid.keepEditedRowInSight();
        }
        sheet.showValue(f);
    }

    // ------------------------------------------------------------------------------------------------ the column groups and the reset

    private void selectGroup(int g) {
        group = g;
        grid.setColumns(ChannelGroups.columns(g));
        for (int i = 0; i < chips.length; i++) {
            if (landscape) styleBarChip(chips[i], i == g);   // in the top bar the accent fill would vanish (the bar is the accent colour in light mode)
            else Ui.button(chips[i], pal, i == g);
            chips[i].setSelected(i == g);
        }
        if (bridge.channelsActive()) showModel();
    }

    /** A column chip on the top bar: the chosen one is filled with the bar's text colour, the others are outlined in it. */
    private void styleBarChip(Button b, boolean selected) {
        b.setBackground(Ui.box(this, selected ? pal.onBar : 0, pal.onBar, 2, Ui.CONTROL_RADIUS));
        b.setTextColor(selected ? pal.bar : pal.onBar);
    }

    /** Whether channels are selected (as of the last {@link #showModel}). */
    private boolean selecting() { return bridge.channelsN[PlayerBridge.CN_SEL_MASK] != 0; }

    private void updateTools(long[] n) {
        final int mask = (int) n[PlayerBridge.CN_SEL_MASK];
        final int count = Integer.bitCount(mask);
        grid.setSelection(mask);
        clearSelection.setVisibility(count > 0 ? View.VISIBLE : View.GONE);
        clearSelection.setText(ChannelPresetStore.clearSelectionLabel(count));
        selectionHint.setText(!fit || landscape ? ChannelPresetStore.selectionHint(count) : ChannelPresetStore.shortHint(count, resetAll.getVisibility() == View.VISIBLE));
        routingButton.setVisibility(ChannelText.routingButtonShown(host.bridge().n[PlayerBridge.N_ROUTING_AVAILABLE]) ? View.VISIBLE : View.GONE);
        final boolean on = n[PlayerBridge.CN_SONG_ON] != 0;
        if (songBox.isChecked() != on) {
            syncingSongBox = true;
            songBox.setChecked(on);
            syncingSongBox = false;
        }
    }

    private void updateResetAll() {
        final int count = bridge.channelsChanges(-1);
        final String label = ChannelSheetModel.resetAllLabel(count);
        resetAll.setText(label);
        resetAll.setVisibility(count > 0 ? View.VISIBLE : View.GONE);
    }

    /** One channel's changes, or those of all channels (-1). */
    private void undoChanges(int row) {
        bridge.channelsEditor(PlayerBridge.ED_CLOSE, 0, 0, "");
        bridge.channelsUndoChanges(row);
        showModel();
        requestHostRefresh();
        schedule();
    }

    private void confirmResetAll() {
        final int count = bridge.channelsChanges(-1);
        if (count == 0) return;
        new AlertDialog.Builder(this)
                .setTitle("Reset all")
                .setMessage(ChannelSheetModel.resetAllQuestion(count))
                .setNegativeButton("Cancel", null)
                .setPositiveButton("Reset all", new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        undoChanges(-1);
                    }
                }).show();
    }

    // ------------------------------------------------------------------------------------------------ touches on the table

    private void cellTapped(int row, int column) {
        if (closing) return;
        if (row == ChannelGridLayout.HEADER) {
            if (column == 0) {   // the Ch heading: select all channels (or clear when all are selected)
                bridge.channelsHeader(0);
                showModel();
                return;
            }
            showInfo(column, "");
            return;
        }
        if (adjust.open && infoBody == null) {   // the PC's middle click while the window is open: the sheet goes to that channel and value
            adjustFace.closeDialog();
            adjust.moveTo(row, PlayerBridge.channelsAdjustColumn(column));
            showModel();
            return;
        }
        if (column == 0 && selecting()) {   // channels are selected: a tap on a Ch cell adds or removes that channel
            bridge.channelsCell(row, 0, 2);
            showModel();
            return;
        }
        if (column == 0) {   // the Ch cell: the channel face (the switch for on/off lives there)
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
            channelRow = row;
            infoBody = null;
            showModel();
            return;
        }
        // The shared session decides: an attribute cell opens the editor.
        final boolean opened = bridge.channelsCell(row, column, 0);
        if (opened) {
            bridge.channelsEditor(PlayerBridge.ED_SCRUB_UP, 0, 0, "");   // the tap armed a drag; the page edits with the slider instead
            channelRow = -1;
            infoBody = null;
        } else {
            showInfo(column, bridge.channelsCellTooltip(row, column));   // a read-only value: say what it is
            return;
        }
        showModel();
        requestHostRefresh();
        schedule();
    }

    private void cellLongPressed(int row, int column) {
        if (closing || row < 0) return;
        if (column == 0) {   // touch and hold on a Ch cell: start (or change) the selection; then tap other Ch cells
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
            channelRow = -1;
            infoBody = null;
            bridge.channelsCell(row, 0, 2);
            showModel();
            return;
        }
        bridge.channelsCell(row, column, 1);   // the right-click: Auto, or restore the source value (nothing for the other columns)
        if (!grid.isAttribute(column)) showInfo(column, bridge.channelsCellTooltip(row, column));
        showModel();
        requestHostRefresh();
        schedule();
    }

    /** The button "Adjust channels": opens the sheet on the selected channels, else on the channel (and the value) in use; again: closes it. */
    private void toggleAdjust() {
        if (closing) return;
        if (sheet.mode() == ChannelSheet.ADJUST) {
            closeAdjust();
            return;
        }
        bridge.channelsState();
        final long[] n = bridge.channelsN;
        final boolean editing = n[PlayerBridge.CN_ED_OPEN] != 0;
        final int row = editing ? (int) n[PlayerBridge.CN_ED_CHANNEL] : channelRow;
        final int value = editing ? PlayerBridge.channelsAdjustColumn((int) n[PlayerBridge.CN_ED_COLUMN]) : -1;
        bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
        channelRow = -1;
        infoBody = null;
        adjust.openOn((int) n[PlayerBridge.CN_SEL_MASK], row, value);
        afterEdit();
    }

    private void closeAdjust() {
        adjust.open = false;
        adjustFace.closeDialog();
        showModel();
    }

    private void showInfo(int column, String cellTip) {
        bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
        channelRow = -1;
        infoCaption = grid.columnCaption(column);
        infoBody = ChannelText.info(grid.columnCaption(column), grid.columnTip(column), cellTip);
        // the caption is the title of the sheet; the text after "Caption: " is the body
        final String prefix = grid.columnCaption(column) + ": ";
        if (infoBody.startsWith(prefix)) infoBody = infoBody.substring(prefix.length());
        showModel();
    }

    // ------------------------------------------------------------------------------------------------ the sheet

    private void setExact(int value) {
        bridge.channelsState();
        final boolean toggle = bridge.channelsN[PlayerBridge.CN_ED_TOGGLE] != 0;
        final int offset = (int) bridge.channelsN[PlayerBridge.CN_ED_OFFSET];
        // The shared editor takes a typed value as an exact request: one request, no drag arithmetic.
        bridge.channelsEditor(PlayerBridge.ED_BEGIN_TYPING, 0, 0, "");
        bridge.channelsEditor(PlayerBridge.ED_COMMIT, 0, 0, ChannelSheetModel.typedText(value, offset, toggle));
        lastSent = value;
        lastSend = SystemClock.uptimeMillis();
    }

    private void afterEdit() {
        showModel();
        requestHostRefresh();
        schedule();
    }

    private void moveChannel(int direction) {
        bridge.channelsState();
        if (bridge.channelsN[PlayerBridge.CN_ED_OPEN] != 0) {
            final int row = (int) bridge.channelsN[PlayerBridge.CN_ED_CHANNEL], col = (int) bridge.channelsN[PlayerBridge.CN_ED_COLUMN];
            final int to = ChannelSheetModel.neighbourChannel(row, direction);
            if (to < 0) return;
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 0, 0, "");
            if (bridge.channelsCell(to, col, 0)) bridge.channelsEditor(PlayerBridge.ED_SCRUB_UP, 0, 0, "");
        } else if (channelRow >= 0) {
            final int to = ChannelSheetModel.neighbourChannel(channelRow, direction);
            if (to >= 0) channelRow = to;
            if (to >= 0) grid.ensureVisible(to, 0);
        }
        afterEdit();
    }

    private final ChannelSheet.Listener sheetListener = new ChannelSheet.Listener() {
        @Override public void onSlider(int value, boolean finished) {
            if (!finished) sliderDown = true;
            if (ChannelSheetModel.shouldSend(SystemClock.uptimeMillis(), lastSend, value, lastSent, finished, 40)) {
                setExact(value);
                afterEdit();
            }
            if (finished) {
                sliderDown = false;
                grid.keepEditedRowInSight();
            }
        }
        @Override public void onSliderStep(int direction) { stepBy(direction); }
        @Override public void onStep(int direction) { stepBy(direction); }
        @Override public void onToggle(boolean on) { setExact(on ? 1 : 0); afterEdit(); }
        @Override public void onType() {
            final String text = bridge.channelsEditor(PlayerBridge.ED_BEGIN_TYPING, 0, 0, "");
            showModel();
            sheet.startTyping(text);
        }
        @Override public void onApply(String text) {
            final String error = bridge.channelsEditor(PlayerBridge.ED_COMMIT, 0, 0, text);
            sheet.hideKeyboard();
            afterEdit();
        }
        @Override public void onCancelType() {
            sheet.hideKeyboard();
            bridge.channelsEditor(PlayerBridge.ED_ABANDON, 0, 0, "");
            afterEdit();
        }
        @Override public void onAuto() {
            sheet.hideKeyboard();
            bridge.channelsEditor(PlayerBridge.ED_AUTO, 0, 0, "");
            afterEdit();
        }
        @Override public void onDone() {
            sheet.hideKeyboard();
            if (channelRow >= 0 || infoBody != null) {
                channelRow = -1;
                infoBody = null;
                showModel();
                return;
            }
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
            afterEdit();
        }
        @Override public void onChannel(int direction) { moveChannel(direction); }
        @Override public void onOpenChannel() {
            bridge.channelsState();
            final int row = (int) bridge.channelsN[PlayerBridge.CN_ED_CHANNEL];
            bridge.channelsEditor(PlayerBridge.ED_CLOSE, 1, 0, sheet.typedText());
            channelRow = row;
            showModel();
        }
        @Override public void onEnabled(boolean enabled) {
            if (channelRow < 0 || grid.channelEnabled(channelRow) == enabled) return;
            bridge.channelsCell(channelRow, 0, 0);   // the shared session mutes or unmutes the channel
            afterEdit();
        }
        @Override public void onResetChannel() {
            if (channelRow >= 0) undoChanges(channelRow);
        }
        @Override public void onFineChanged(boolean fine) { }
    };

    private void stepBy(int direction) {
        bridge.channelsState();
        if (bridge.channelsN[PlayerBridge.CN_ED_TYPING] != 0) {
            // the desktop's Up and Down while typing change the text; Apply sends it
            final String text = bridge.channelsEditor(PlayerBridge.ED_ADJUST, direction, 0, sheet.typedText());
            sheet.setTypedText(text);
            return;
        }
        bridge.channelsEditor(PlayerBridge.ED_STEP, direction, sheet.fineChecked() ? 1 : 0, "");
        afterEdit();
    }

    // ------------------------------------------------------------------------------------------------ layout

    private LinearLayout.LayoutParams lp(int w, int h, float weight, int topDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = dp(topDp);
        return p;
    }

    /** The sheet may use at most 55 % of the screen height, and no more than the page has (keyboard open); when it needs more it scrolls. */
    private final class PanelScroll extends ScrollView {
        PanelScroll(android.content.Context c) { super(c); }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            final int room = MeasureSpec.getMode(heightSpec) == MeasureSpec.UNSPECIFIED ? -1 : MeasureSpec.getSize(heightSpec);
            final int limit = ChannelGridLayout.sheetLimit(getResources().getDisplayMetrics().heightPixels, room);
            super.onMeasure(widthSpec, MeasureSpec.makeMeasureSpec(limit, MeasureSpec.AT_MOST));
        }
    }

    /** The lines above the table. Away: they take no height, are not drawn, and neither a finger nor a key reaches them. */
    private static final class TableLines extends LinearLayout {
        private boolean away;
        TableLines(android.content.Context c) { super(c); }
        boolean away() { return away; }
        void setAway(boolean a) {
            if (a == away) return;
            away = a;
            setVisibility(a ? INVISIBLE : VISIBLE);   // not GONE: this runs while the page is measured, and only GONE asks for another layout
            forceLayout();
        }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            super.onMeasure(widthSpec, heightSpec);
            if (away) setMeasuredDimension(getMeasuredWidth(), 0);
        }
        /** The height they need, away or not. */
        int needed(int widthSpec) {
            super.onMeasure(widthSpec, MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
            return getMeasuredHeight();
        }
    }

    /**
     * The table and the sheet under each other. on a small screen the table had no room
     * while a value was open (in landscape less than a row at any time), so the cell being edited was out of sight. Then the lines above the
     * table go away until the sheet closes ({@link ChannelGridLayout#linesAway}); the table scrolls to the edited cell itself when its height
     * changes. While the slider is dragged nothing moves.
     */
    private final class TableAndSheet extends LinearLayout {
        TableLines lines;
        View table, sheetHolder;
        TableAndSheet(android.content.Context c) { super(c); }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            if (MeasureSpec.getMode(heightSpec) == MeasureSpec.EXACTLY && !sliderDown && !adjustFace.dragging()) {
                int width = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight() - table.getPaddingLeft() - table.getPaddingRight();
                measureChildWithMargins(sheetHolder, widthSpec, 0, heightSpec, 0);
                final int below = sheetHolder.getMeasuredHeight();
                final int body = MeasureSpec.getSize(heightSpec) - getPaddingTop() - getPaddingBottom() - table.getPaddingTop() - table.getPaddingBottom();
                final int needed = lines.needed(MeasureSpec.makeMeasureSpec(Math.max(0, width), MeasureSpec.EXACTLY));
                final boolean open = sheet.mode() != ChannelSheet.NONE;
                lines.setAway(open && fit ||   // fitted: the rows get this room at once, so the text stays as large as it was
                        ChannelGridLayout.linesAway(lines.away(), open, body, below, needed, grid.headingPixels(), grid.rowPixels()));
                lines.forceLayout();   // the measuring above was a question only
                table.forceLayout();
            }
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    private void updateIdleText() {
        sheet.setIdleText(ChannelText.pageTitle(bridge.channelsT[PlayerBridge.CT_TITLE]) + "\n\n" + explanationText);
    }

    /** The one-line legend under the chips: blue bold, gray italic and the dark row, in the colours the table uses. */
    private CharSequence legendText() {
        final String a = "Forced", b = "From the song", c = "Channel off";
        final SpannableString s = new SpannableString(a + "  ·  " + b + "  ·  " + c + "   (tap for help)");
        s.setSpan(new ForegroundColorSpan(ChannelPalette.text(pal, ChannelColors.FORCED, true)), 0, a.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new StyleSpan(android.graphics.Typeface.BOLD), 0, a.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        final int bs = a.length() + 5;
        s.setSpan(new ForegroundColorSpan(ChannelPalette.text(pal, ChannelColors.HISTORICAL, true)), bs, bs + b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new StyleSpan(android.graphics.Typeface.ITALIC), bs, bs + b.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return s;
    }

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        explanationText = ChannelText.touch(PlayerBridge.channelsExplanation());
        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(pal.background);
        final LinearLayout bar = PageBar.create(this, pal, "Channels");   // design option F: Back arrow and title
        final LinearLayout chipRow = new LinearLayout(this);
        final TableAndSheet body = new TableAndSheet(this);
        final LinearLayout gridBox = new LinearLayout(this);
        final View sheetHolder;
        playbar = new PlaybackBar(this, pal, host);
        root.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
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
                bar.setPadding(l + dp(Ui.HALF), t, r + dp(Ui.S1), 0);
                chipRow.setPadding(l + dp(Ui.S1), dp(fit ? 3 : Ui.HALF), r + dp(Ui.S1), 0);
                body.setPadding(l, 0, r, 0);
                playbar.setInsets(l, r, b);
                return insets;
            }
        });

        // the table
        grid = new ChannelGridView(this, pal, columns, landscape, fit);
        grid.setListener(new ChannelGridView.Listener() {
            @Override public void cellTapped(int row, int column) { ChannelsActivity.this.cellTapped(row, column); }
            @Override public void cellLongPressed(int row, int column) { ChannelsActivity.this.cellLongPressed(row, column); }
        });
        sheet = new ChannelSheet(this, pal, landscape, fit);
        if (fit) playbar.setSmall();
        sheet.setListener(sheetListener);
        adjustFace = new ChannelAdjustFace(this, pal, bridge, adjust, landscape, fit, new ChannelAdjustFace.Listener() {
            @Override public void onAdjusted() { afterEdit(); }
            @Override public void onDone() { closeAdjust(); }
        });
        sheet.setAdjustFace(adjustFace);
        adjustButton = new Button(this);
        adjustButton.setText(fit && !landscape ? "Adjust" : ChannelAdjustModel.TITLE);   // upright and fitted: so that the tools stand on one line
        adjustButton.setContentDescription(ChannelAdjustModel.TITLE);
        Ui.compactButton(adjustButton, pal, false);
        adjustButton.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { toggleAdjust(); } });

        // the top bar: Back, the title, "Reset all" and, in landscape, the column chips
        resetAll = new Button(this);
        Ui.button(resetAll, pal, false);
        final boolean fitUp = fit && !landscape;
        final int chipDp = fit ? 32 : Ui.COMPACT_TOUCH;
        resetAll.setMinHeight(dp(chipDp));
        resetAll.setMinimumHeight(dp(chipDp));
        if (fit || landscape) {
            resetAll.setPadding(dp(8), 0, dp(8), 0);
            resetAll.setTextSize(fit ? Ui.CAPTION : Ui.LABEL);
        }
        resetAll.setVisibility(View.GONE);
        resetAll.setContentDescription("Reset all: undo every change to the channels");
        resetAll.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { confirmResetAll(); }
        });
        chipRow.setOrientation(LinearLayout.HORIZONTAL);
        chipRow.setPadding(dp(Ui.S1), dp(fit ? 3 : Ui.HALF), dp(Ui.S1), 0);   // also when no window-inset event arrives (on the G6 the chips touched the screen's edges)
        for (int i = 0; i < ChannelGroups.COUNT; i++) {
            final int g = i;
            chips[i] = new FitButton(this);   // "Sound" / "Activity" stay on one line at a large system font
            chips[i].setText(ChannelGroups.NAMES[i]);
            Ui.button(chips[i], pal, false);
            chips[i].setPadding(dp(4), 0, dp(4), 0);
            chips[i].setMinHeight(dp(chipDp));
            chips[i].setMinimumHeight(dp(chipDp));
            if (fit) chips[i].setTextSize(Ui.CAPTION);
            chips[i].setContentDescription("Show the " + ChannelGroups.NAMES[i] + " columns");
            chips[i].setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { selectGroup(g); }
            });
            final LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(landscape ? dp(fit ? 56 : 66) : 0, dp(chipDp), landscape ? 0 : 1);
            if (i > 0) cp.leftMargin = dp(Ui.S1);
            if (landscape) bar.addView(chips[i], cp); else chipRow.addView(chips[i], cp);
        }
        final LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(WRAP, WRAP);
        rp.leftMargin = dp(Ui.S1);
        bar.addView(resetAll, rp);
        selectionHint = new FitLine(this);   // shrinks to fit its line (the table must not jump) instead of "Touch and hold a Ch..."
        selectionHint.setTextSize(fit || landscape ? Ui.CAPTION : Ui.DETAIL);
        selectionHint.setTextColor(landscape || fit ? pal.onBar : pal.textSecondary);
        Ui.noHyphens(selectionHint);
        selectionHint.setText(ChannelPresetStore.selectionHint(0));
        final TextView pageName = (TextView) bar.getChildAt(1);
        if (fit) pageName.setTextSize(Ui.HEADING);
        if (fit || landscape) {
            bar.setMinimumHeight(dp(fit ? 36 : Ui.HEADING_BAR));
            bar.getChildAt(0).getLayoutParams().height = dp(fit ? 36 : Ui.HEADING_BAR);
        }
        if (landscape || fit) {
            // the hint, or how many channels are selected, stands under the title (fitted: beside it); the table has the page's whole width and height
            bar.removeView(pageName);
            final LinearLayout names = new LinearLayout(this);
            names.setOrientation(fit ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
            names.setGravity(Gravity.CENTER_VERTICAL);
            if (!fit) pageName.setTextSize(Ui.TITLE - 2);
            names.addView(pageName, new LinearLayout.LayoutParams(fit ? WRAP : MATCH, WRAP));
            final LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(fit ? 0 : MATCH, WRAP, fit ? 1 : 0);
            hp.leftMargin = dp(fit ? 12 : Ui.HALF);
            names.addView(selectionHint, hp);
            bar.addView(names, 1, new LinearLayout.LayoutParams(0, WRAP, 1));
            if (landscape) ((LinearLayout.LayoutParams) chips[0].getLayoutParams()).leftMargin = dp(Ui.S1);
        }
        root.addView(bar, lp(MATCH, WRAP, 0, 0));

        subtitle = Ui.text(this, pal, "", Ui.DETAIL, false, pal.textSecondary);
        subtitle.setSingleLine(true);
        subtitle.setEllipsize(TextUtils.TruncateAt.END);
        legend = Ui.text(this, pal, "", Ui.DETAIL, false, pal.textSecondary);
        legend.setText(legendText());
        legend.setSingleLine(false);   // wraps into a taller line instead of being cut ("(t...") at a large system font
        legend.setMaxLines(3);
        legend.setMinHeight(dp(24));   // was 32; the line above it opens the same help (infoLines), 40 dp together
        legend.setGravity(Gravity.CENTER_VERTICAL);
        legend.setContentDescription("Colours of the table. Tap for help.");
        legend.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                showHowToRead();
            }
        });
        if (!landscape) root.addView(chipRow, lp(MATCH, WRAP, 0, 0));
        if (!landscape && !fit) {   // fitted: "?" shows how to read the table, as sideways; the lines are the table's
            final LinearLayout info = new LinearLayout(this);
            info.setOrientation(LinearLayout.VERTICAL);
            info.setPadding(dp(Ui.S2), dp(Ui.HALF), dp(Ui.S2), 0);
            info.addView(subtitle, lp(MATCH, WRAP, 0, 0));
            info.addView(legend, lp(MATCH, WRAP, 0, 0));
            root.addView(info, lp(MATCH, WRAP, 0, 0));
            info.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { showHowToRead(); } });
            info.setFocusable(false);   // keys and a screen reader use the line itself
            info.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            infoLines = info;
        }

        // the table and the sheet under each other
        body.setOrientation(LinearLayout.VERTICAL);
        gridBox.setOrientation(LinearLayout.VERTICAL);
        gridBox.setPadding(dp(fit ? Ui.HALF : Ui.S1), dp(fit ? 2 : landscape ? 2 : Ui.HALF), dp(fit ? Ui.HALF : Ui.S1), dp(landscape && !fit ? 2 : 0));
        // the tools row above the table: Presets, "Clear selection (N)" while channels are selected, "Show song values"
        presetDialogs = new ChannelPresetDialogs(this, bridge, new Runnable() {
            @Override public void run() { showModel(); requestHostRefresh(); schedule(); }
        });
        presetsButton = new Button(this);
        presetsButton.setText("Presets");
        Ui.compactButton(presetsButton, pal, false);
        presetsButton.setContentDescription("Presets of forced channel values");
        presetsButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bridge.channelsState();
                presetDialogs.showMenu(selecting());
            }
        });
        routingButton = new Button(this);   // as on Windows: shown only while routing can be changed
        routingButton.setText("Track routing…");
        Ui.compactButton(routingButton, pal, false);
        routingButton.setVisibility(View.GONE);
        routingButton.setContentDescription("Track routing page");
        routingButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { startActivity(new Intent(ChannelsActivity.this, TrackRoutingActivity.class)); }
        });
        clearSelection = new Button(this);
        Ui.compactButton(clearSelection, pal, false);
        clearSelection.setVisibility(View.GONE);
        clearSelection.setContentDescription("Clear the selection of channels");
        clearSelection.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { bridge.channelsClearSelection(); showModel(); }
        });
        songBox = new CheckBox(this);
        songBox.setText(fitUp ? "Song values" : "Show song values");   // upright and fitted: so that all the tools stand on one line
        if (fitUp) songBox.setContentDescription("Show song values");
        Ui.checkBox(songBox, pal);
        songBox.setTextSize(fit ? Ui.CAPTION : Ui.LABEL);
        songBox.setChecked(true);
        songBox.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton b, boolean on) {
                if (syncingSongBox || closing) return;
                bridge.channelsSongValues(on);
                showModel();
            }
        });
        final CheckBox fitBox = new CheckBox(this);
        fitBox.setText("Fit to screen");
        Ui.checkBox(fitBox, pal);
        fitBox.setTextSize(fit ? Ui.CAPTION : Ui.LABEL);
        fitBox.setChecked(fit);
        fitBox.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(android.widget.CompoundButton b, boolean on) {
                if (on == fit || closing) return;
                AppPrefs.get(ChannelsActivity.this).putString(Prefs.CHANNELS_FIT, on ? "1" : "0");
                recreate();   // as a turn of the phone does: the session, the selection and an open value stay
            }
        });
        if (fit || landscape) {
            final int th = dp(fit ? 30 : Ui.COMPACT_TOUCH);
            for (TextView v : new TextView[] { songBox, fitBox, presetsButton, adjustButton, routingButton, clearSelection }) {
                v.setMinHeight(th);
                v.setMinimumHeight(th);
                if (v instanceof CheckBox) continue;
                v.setPadding(dp(fitUp ? 6 : 8), 0, dp(fitUp ? 6 : 8), 0);
                if (fit) v.setTextSize(Ui.CAPTION);
            }
        }
        if (!landscape && !fit) {   // no higher than "Track routing..." beside it: the switch takes no height from the table
            for (CheckBox b : new CheckBox[] { songBox, fitBox }) {
                b.setMinHeight(dp(Ui.COMPACT_TOUCH));
                b.setMinimumHeight(dp(Ui.COMPACT_TOUCH));
            }
        }
        final TableLines tools = new TableLines(this);
        tools.setOrientation(LinearLayout.VERTICAL);
        if (landscape || fit) {   // one line for all of them; more only for a large text size or a narrow window
            final FlowRow flow = new FlowRow(this, dp(fitUp ? Ui.HALF : Ui.S1));
            final Button how = new Button(this);
            how.setText("?");
            Ui.compactButton(how, pal, false);
            how.setContentDescription(HOW_TO_READ);
            how.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { showHowToRead(); } });
            final android.widget.FrameLayout howSlot = Ui.helpSlot(how);
            if (fit) how.getLayoutParams().height = how.getLayoutParams().width = dp(28);
            for (View v : fitUp ? new View[] { presetsButton, adjustButton, routingButton, fitBox, songBox } : new View[] { presetsButton, adjustButton, routingButton, clearSelection, fitBox, songBox }) flow.addView(v, new ViewGroup.LayoutParams(WRAP, WRAP));
            if (fitUp) {   // "?" beside the column chips, "Clear selection (3)" in the heading: a selection never moves the table
                chipRow.addView(howSlot, new LinearLayout.LayoutParams(dp(Ui.COMPACT_TOUCH), dp(chipDp)));
                final LinearLayout.LayoutParams cl = new LinearLayout.LayoutParams(WRAP, WRAP);
                cl.leftMargin = dp(Ui.S1);
                bar.addView(clearSelection, bar.indexOfChild(resetAll), cl);
            } else flow.addView(howSlot, new ViewGroup.LayoutParams(dp(Ui.COMPACT_TOUCH), dp(fit ? 30 : Ui.COMPACT_TOUCH)));
            flow.setFirstRight(fitBox);
            flow.setPadding(0, 0, 0, dp(2));
            tools.addView(flow, lp(MATCH, WRAP, 0, 0));
        } else {
        final FlowRow flow = new FlowRow(this, dp(Ui.S1));   // the three buttons on one line, the two switches on the next; a large text size takes a third
        for (Button b : new Button[] { presetsButton, adjustButton, routingButton }) b.setPadding(dp(8), 0, dp(8), 0);
        for (View v : new View[] { presetsButton, adjustButton, routingButton, fitBox, songBox }) flow.addView(v, new ViewGroup.LayoutParams(WRAP, WRAP));
        tools.addView(flow, lp(MATCH, WRAP, 0, 0));
        // The hint line never leaves its place (the table must not jump while channels are selected); "Clear selection (N)" sits on it.
        final LinearLayout hintRow = new LinearLayout(this);
        hintRow.setOrientation(LinearLayout.HORIZONTAL);
        hintRow.setGravity(Gravity.CENTER_VERTICAL);
        hintRow.setMinimumHeight(dp(Ui.COMPACT_TOUCH));   // the button's height, also while it is not there: the hint then has the whole line
        hintRow.addView(selectionHint, new LinearLayout.LayoutParams(0, WRAP, 1));
        final LinearLayout.LayoutParams hcp = new LinearLayout.LayoutParams(WRAP, WRAP);
        hcp.leftMargin = dp(Ui.S1);
        hintRow.addView(clearSelection, hcp);
        final LinearLayout.LayoutParams hrp = lp(MATCH, WRAP, 0, 0);
        hrp.bottomMargin = dp(2);
        tools.addView(hintRow, hrp);
        }
        gridBox.addView(tools, lp(MATCH, WRAP, 0, 0));
        gridBox.addView(grid, lp(MATCH, 0, 1, 0));
        final PanelScroll scroll = new PanelScroll(this);
        scroll.setFillViewport(false);
        scroll.addView(sheet, new ViewGroup.LayoutParams(MATCH, WRAP));
        sheetHolder = scroll;
        body.addView(gridBox, new LinearLayout.LayoutParams(MATCH, 0, 1));
        body.addView(sheetHolder, new LinearLayout.LayoutParams(MATCH, WRAP));
        body.lines = tools;
        body.table = gridBox;
        body.sheetHolder = sheetHolder;
        root.addView(body, lp(MATCH, 0, 1, 0));
        // The playback bar is docked at the bottom edge (it carries the bottom inset).
        root.addView(playbar, lp(MATCH, WRAP, 0, 0));
        return root;
    }
}
