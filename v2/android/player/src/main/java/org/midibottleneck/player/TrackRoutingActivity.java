package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.StyleSpan;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.midibottleneck.core.PlayerBridge;

/**
 * The Track routing page: the Android counterpart of the desktop Track routing window (redesign of prompt 19). Every
 * decision and every word (the two questions, the banner with its fixes, the parts of the song with their "Plays on" choice
 * and "What happens", the tick box, when Apply and "Turn routing off" are enabled) comes from the same shared code as the
 * desktop window (the core's RoutingDialogModel and routing_plain_view, through {@link PlayerBridge}); this class is only the
 * touch layout.
 *
 * The plan is calculated on a native worker thread while the page stays usable: a change shows the grey "calculating"
 * banner with a moving bar, and the page asks for the finished plan every 100 ms until it arrives. Nothing changes in the
 * player until Apply (or "Turn routing off") is pressed; Cancel, Back or leaving the page any other way throws the edits
 * away, as closing the desktop window does. The edits survive a rotation of the phone.
 *
 * Layout, top to bottom: bar (Back, title) / in a scroll view: the intro line, Question 1 (how many channels; "More
 * choices" folded with the 16 channel boxes), Question 2 (three choice cards), the result banner with its fix buttons, the
 * parts of the song (filters and two-line part cards, drawn by {@link LaneListView}; tapping one opens its "Plays on"
 * choice), "Full plan details" (folded at first) / a pinned panel: a one-line copy of the banner, the tick box (when
 * needed) or the note, and the buttons Turn routing off, Cancel, Apply.
 */
public class TrackRoutingActivity extends Activity {
    private static final String STATE_FILTER = "routing.filter";
    private static final String STATE_ERROR = "routing.error";   // the "could not be applied" text survives a rotation
    private final Handler handler = new Handler(Looper.getMainLooper());
    private PlayerBridge bridge;
    private PlayerHost host;
    private Palette pal;
    private float density;
    private String[] words;
    private String[] plain = new String[0];
    private LaneRows rows = new LaneRows(new String[0]);
    private int filter = LaneRows.SHOW_ALL;
    private boolean visible, syncing, pollPosted, closing;
    private final DialogGuards.ErrorMemory errorMemory = new DialogGuards.ErrorMemory();   // the error text of the dialog on screen (host-tested)
    private long lastSerial = -1, pendingSince = -1;
    private String plainKey = "", fixKey = "";

    private TextView intro, capacityValue, channelsLine, previewText, bannerHeadline, bannerText, pinnedHeadline, applyNote;
    private Button capacityLess, capacityMore, applyButton, cancelButton, offButton;
    private final Button[] filterButtons = new Button[4];
    private final CheckBox[] usable = new CheckBox[16];
    private final LinearLayout[] choiceCards = new LinearLayout[3];
    private final RadioButton[] choiceRadios = new RadioButton[3];
    private CheckBox keepDrums, confirm;
    private Section channelsCard, moreChoices, partsCard;
    private LinearLayout banner, fixes;
    private View pinnedDot;
    private ProgressBar bannerBar;
    private LaneListView lanes;
    private ScrollView scroll;
    /** true from opening until the user touches the page or an explicit scroll happens; while true the page keeps the result box whole in view. */
    private boolean openingFit = true;
    private PlaybackBar playbar;      // the playback bar at the bottom (shared with the other pages)
    private long lastState = -1;      // the player's state when the page last looked

    private int dp(float v) { return Math.round(v * density); }

    private String word(int k) { return words[k] == null ? "" : words[k]; }

    private String plain(int k) { return k < plain.length && plain[k] != null ? plain[k] : ""; }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        density = getResources().getDisplayMetrics().density;
        pal = Ui.palette(this);
        host = PlayerHost.get(this);
        bridge = host.bridge();
        words = PlayerBridge.routingWords();
        String savedError = savedInstanceState == null ? null : savedInstanceState.getString(STATE_ERROR);
        if (DialogGuards.ErrorMemory.showAgain(savedError)) {   // rotated while the error was shown: the route is already closed, show the same dialog again
            closing = true;
            android.view.View blank = new android.view.View(this);
            blank.setBackgroundColor(pal.surface);
            setContentView(blank);
            Ui.systemBars(this, pal, pal.surface);
            showError(savedError);
            return;
        }
        // A new visit starts from the active route; a rotation keeps the edits made so far.
        boolean open = savedInstanceState != null && bridge.routingActive() ? true : bridge.routingOpen();
        if (!open || words == null || words.length < PlayerBridge.RW_COUNT) {
            Toast.makeText(this, "Load a file and stop playback first.", Toast.LENGTH_SHORT).show();
            closing = true;
            finish();
            return;
        }
        if (savedInstanceState != null) filter = savedInstanceState.getInt(STATE_FILTER, LaneRows.SHOW_ALL);
        org.midibottleneck.words.HalfTyped.restore(this, savedInstanceState);
        setContentView(build());
        Ui.systemBars(this, pal, pal.surface);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt(STATE_FILTER, filter);
        org.midibottleneck.words.HalfTyped.save(this, out);   // a tempo half typed in the bar's panel
        if (errorMemory.toSave() != null) out.putString(STATE_ERROR, errorMemory.toSave());
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (closing) return;
        visible = true;
        sync();
        schedulePoll();
        // The page has no refresh of the player of its own: the bar follows the player through the host's screen hook and
        // asks the host to refresh while a song plays.
        host.setScreen(new Runnable() {
            @Override public void run() {
                playbar.update();
                final long state = host.bridge().n[PlayerBridge.N_STATE];
                if (state != lastState) { lastState = state; sync(); }   // Play or Stop on the bar: the page's enabled states may change
            }
        });
        lastState = host.bridge().n[PlayerBridge.N_STATE];
        playbar.update();
        playbar.drive(true);
    }

    @Override
    protected void onPause() {
        visible = false;
        if (playbar != null) playbar.dismiss();
        host.setScreen(null);
        handler.removeCallbacks(poll);
        pollPosted = false;
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        // Leaving the page for good (Back, Cancel, Apply, a closed page) ends the session; a rotation keeps it.
        if (isFinishing() && bridge != null) bridge.routingClose();
        super.onDestroy();
    }

    // ------------------------------------------------------------------------------------------------ planner hand-over

    private final Runnable poll = new Runnable() {
        @Override public void run() {
            pollPosted = false;
            if (!visible) return;
            bridge.routingPoll();
            sync();
            schedulePoll();
        }
    };

    /** While a plan is being calculated, asks for it every 100 ms (the banner's seconds follow from it). */
    private void schedulePoll() {
        if (!visible || pollPosted || bridge.routingN[PlayerBridge.R_PENDING] == 0) return;
        pollPosted = true;
        handler.postDelayed(poll, 100);
    }

    /** A control was changed by the user: the model already has it; show the new state and look for the new plan. */
    private void changed() {
        sync();
        schedulePoll();
    }

    // ------------------------------------------------------------------------------------------------ showing the model

    private void sync() {
        bridge.routingState();
        final long[] n = bridge.routingN;
        if (n[PlayerBridge.R_STALE] != 0) {
            // The song was replaced or playback started while this page was open: its plan no longer fits.
            if (!closing) {
                closing = true;
                Toast.makeText(this, "The song or the playback state changed, so Track routing was closed.", Toast.LENGTH_LONG).show();
                finish();
            }
            return;
        }
        syncing = true;
        final boolean pending = n[PlayerBridge.R_PENDING] != 0;
        if (!pending) pendingSince = -1;
        else if (pendingSince < 0) pendingSince = SystemClock.elapsedRealtime();
        final long elapsed = pending ? (SystemClock.elapsedRealtime() - pendingSince) / 1000 : 0;

        final int tier = (int) n[PlayerBridge.R_TIER];
        for (int i = 0; i < 3; i++) {
            final boolean on = i == tier;
            choiceRadios[i].setChecked(on);
            choiceCards[i].setBackground(Ui.box(this, pal.surface, on ? pal.accent : pal.outline, on ? 2 : 1, 8));
            choiceCards[i].setSelected(on);
        }
        final int capacity = (int) n[PlayerBridge.R_CAPACITY];
        capacityValue.setText(String.valueOf(capacity));
        capacityLess.setEnabled(capacity > 1);
        capacityMore.setEnabled(capacity < 16);
        keepDrums.setChecked(n[PlayerBridge.R_PERCUSSION] == 0);
        for (int c = 0; c < 16; c++) {
            final boolean on = (n[PlayerBridge.R_USABLE_MASK] & (1L << c)) != 0, used = (n[PlayerBridge.R_USED_MASK] & (1L << c)) != 0;
            usable[c].setChecked(on);
            usable[c].setText((c + 1) + (used ? " •" : ""));
            usable[c].setTypeface(used ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);   // the desktop shows used channels in bold
            usable[c].setContentDescription("Channel " + (c + 1) + (used ? ", used by the plan" : ""));
        }

        final boolean newPlan = n[PlayerBridge.R_PLAN_SERIAL] != lastSerial;
        if (newPlan) {
            lastSerial = n[PlayerBridge.R_PLAN_SERIAL];
            rows = new LaneRows(bridge.routingPartRows());
            previewText.setText(bridge.routingT[1]);
        } else if (rows.count() == 0) {
            previewText.setText(bridge.routingT[1]);
        }
        final String key = lastSerial + "/" + n[PlayerBridge.R_PENDING] + "/" + elapsed + "/" + tier + "/" + capacity + "/"
                + n[PlayerBridge.R_PERCUSSION] + "/" + n[PlayerBridge.R_USABLE_MASK] + "/" + n[PlayerBridge.R_LOSSY_VISIBLE];
        if (!key.equals(plainKey)) {
            plainKey = key;
            plain = bridge.routingPlain(elapsed);
            showPlain();
        }
        if (newPlan) showRows();

        final boolean lossy = n[PlayerBridge.R_LOSSY_VISIBLE] != 0 && !plain(PlayerBridge.PT_CONFIRM).isEmpty();
        confirm.setVisibility(lossy ? View.VISIBLE : View.GONE);
        confirm.setEnabled(lossy);
        confirm.setChecked(n[PlayerBridge.R_LOSSY_CHECKED] != 0);
        final String note = plain(PlayerBridge.PT_APPLY_NOTE);
        applyNote.setVisibility(!lossy && !note.isEmpty() ? View.VISIBLE : View.GONE);
        applyButton.setEnabled(n[PlayerBridge.R_APPLY_ENABLED] != 0);
        final boolean offOk = n[PlayerBridge.R_ORIGINAL_ENABLED] != 0;
        // "Turn routing off" stays visible when it cannot be used; a tap then says why (the desktop's tip).
        offButton.setAlpha(offOk ? 1f : 0.45f);
        offButton.setContentDescription(word(PlayerBridge.RW_TURN_OFF) + (offOk ? "" : ". " + word(PlayerBridge.RW_TURN_OFF_TIP)));
        syncing = false;
    }

    /** The texts that come from routingPlain(): intro, channels line, banner, filters, tick box and note. */
    private void showPlain() {
        intro.setText(plain(PlayerBridge.PT_INTRO));
        channelsLine.setText(plain(PlayerBridge.PT_CHANNELS));
        int state = PlayerBridge.BANNER_CALCULATING;
        try { state = Integer.parseInt(plain(PlayerBridge.PT_STATE).trim()); } catch (NumberFormatException e) { /* grey */ }
        final int fill = LaneRows.bannerFill(pal, state), edge = LaneRows.bannerEdge(pal, state);
        banner.setBackground(Ui.box(this, fill, edge, 2, 8));
        bannerHeadline.setText(plain(PlayerBridge.PT_HEADLINE));
        final String text = plain(PlayerBridge.PT_TEXT);
        bannerText.setText(text);
        bannerText.setVisibility(text.isEmpty() ? View.GONE : View.VISIBLE);
        bannerBar.setVisibility(state == PlayerBridge.BANNER_CALCULATING ? View.VISIBLE : View.GONE);
        pinnedDot.setBackground(Ui.box(this, fill, edge, 2, 6));
        pinnedHeadline.setText(plain(PlayerBridge.PT_HEADLINE));
        confirm.setText(plain(PlayerBridge.PT_CONFIRM));
        applyNote.setText(plain(PlayerBridge.PT_APPLY_NOTE));
        for (int f = 0; f < 4; f++) {
            filterButtons[f].setText(plain(PlayerBridge.PT_FILTER + f));
            Ui.button(filterButtons[f], pal, f == filter);
        }
        // The fix buttons: (kind, value, label) triplets after PT_COUNT; rebuilt only when they change.
        StringBuilder k = new StringBuilder();
        for (int i = PlayerBridge.PT_COUNT; i < plain.length; i++) k.append(plain[i]).append('\u0001');
        if (!k.toString().equals(fixKey)) {
            fixKey = k.toString();
            fixes.removeAllViews();
            // "Allow similar instruments" and "Fit at any cost" share one row (project decision of 12-05); the row
            // wraps to two lines only when the two labels do not fit side by side (narrow screen, large font).
            SideBySideRow pair = null;
            for (int i = PlayerBridge.PT_COUNT; i + 2 < plain.length; i += 3) {
                final int kind = parse(plain[i]), value = parse(plain[i + 1]);
                Button b = button(plain[i + 2], false);
                b.setOnClickListener(new View.OnClickListener() {
                    @Override public void onClick(View v) { fix(kind, value); }
                });
                if (kind == PlayerBridge.FIX_ALLOW_SIMILAR || kind == PlayerBridge.FIX_FIT_AT_ANY_COST) {
                    if (pair == null) {
                        pair = new SideBySideRow(this, dp(Ui.S1));
                        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                        rp.topMargin = dp(Ui.S1);
                        fixes.addView(pair, rp);
                    }
                    pair.addView(b);
                    continue;
                }
                LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                p.topMargin = dp(Ui.S1);
                fixes.addView(b, p);
            }
            fixes.setVisibility(fixes.getChildCount() == 0 ? View.GONE : View.VISIBLE);
        }
    }

    private static int parse(String s) {
        try { return Integer.parseInt(s == null ? "" : s.trim()); } catch (NumberFormatException e) { return -1; }
    }

    private void showRows() {
        lanes.setRows(rows, rows.visible(filter), word(PlayerBridge.RW_COLUMN + 3));
        lanes.setPlaceholder(rows.count() == 0 ? bridge.routingT[0] : "");
    }

    private void setFilter(int f) {
        filter = f;
        for (int i = 0; i < 4; i++) Ui.button(filterButtons[i], pal, i == filter);
        showRows();
    }

    // ------------------------------------------------------------------------------------------------ actions

    private void fix(int kind, int value) {
        if (bridge.routingFix(kind, value)) { changed(); return; }
        if (kind == PlayerBridge.FIX_OPEN_MORE_CHOICES) {
            channelsCard.setCollapsed(false);
            moreChoices.setCollapsed(false);
            scrollTo(moreChoices);
        } else if (kind == PlayerBridge.FIX_SHOW_PROBLEMS) {
            partsCard.setCollapsed(false);
            setFilter(LaneRows.SHOW_PROBLEMS);
            scrollTo(partsCard);
        }
    }

    private void scrollTo(final View v) {
        openingFit = false;   // an explicit scroll replaces the opening one
        scroll.post(new Runnable() {
            @Override public void run() {
                int y = 0;
                for (View c = v; c != null && c != scroll; c = (View) c.getParent()) y += c.getTop();
                scroll.smoothScrollTo(0, Math.max(0, y - dp(Ui.S1)));
            }
        });
    }

    /** Tapping a part opens its "Plays on" choice at once (Automatic, or Channel 1..16). */
    private void choosePlaysOn(final int row) {
        if (row < 0 || row >= rows.count()) return;
        final String[] items = new String[17];
        for (int i = 0; i < 17; i++) items[i] = word(PlayerBridge.RW_PLAYS_ON + i);
        if (rows.playsOnIndex(row) == 0 && !rows.playsOn(row).isEmpty()) items[0] = rows.playsOn(row);
        SpannableStringBuilder t = new SpannableStringBuilder(rows.part(row));
        t.setSpan(new StyleSpan(Typeface.BOLD), 0, t.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        t.setSpan(new android.text.style.RelativeSizeSpan(1.15f), 0, t.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        for (String s : new String[] { rows.instrumentTip(row).isEmpty() ? rows.instrument(row) : rows.instrumentTip(row),
                rows.notesWords(row), rows.whatTip(row).isEmpty() ? rows.what(row) : rows.whatTip(row) }) {
            if (!s.isEmpty()) t.append('\n').append(s);
        }
        TextView title = Ui.text(this, pal, "", Ui.LABEL, false, pal.text);
        title.setText(t);
        title.setPadding(dp(24), dp(Ui.S2), dp(24), dp(Ui.S1));
        Ui.wholeList(new AlertDialog.Builder(this)
                .setCustomTitle(title)
                .setSingleChoiceItems(items, rows.playsOnIndex(row), new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface dialog, int which) {
                        dialog.dismiss();
                        bridge.routingSetRowDestination(row, which);
                        changed();
                    }
                })
                .setNegativeButton(word(PlayerBridge.RW_CANCEL), null)
                .show());
    }

    private void finishWith(String result) {
        if (result == null) { sync(); return; }   // not enabled right now
        host.refresh();
        if (result.isEmpty()) {
            closing = true;
            finish();
            return;
        }
        // The route could not be applied: the plain sentence, the technical detail under "Details:".
        closing = true;
        showError(result);
    }

    private void showError(String result) {
        errorMemory.shown(result);
        new AlertDialog.Builder(this)
                .setTitle("Track routing")
                .setMessage(result)
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface dialog, int which) { finish(); }
                })
                .setOnCancelListener(new DialogInterface.OnCancelListener() {
                    @Override public void onCancel(DialogInterface dialog) { finish(); }
                })
                .show();
    }

    // ------------------------------------------------------------------------------------------------ layout

    private LinearLayout.LayoutParams lp(int w, int h, float weight, int topDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = dp(topDp);
        return p;
    }

    private TextView text(String s, float sp, boolean bold) { return Ui.text(this, pal, s, sp, bold, pal.text); }

    private TextView hint(String s) { return Ui.text(this, pal, s, Ui.DETAIL, false, pal.textSecondary); }

    private TextView heading(String s) { return Ui.text(this, pal, s, Ui.HEADING, true, pal.accentText); }

    /**
     * Buttons side by side in one row; when their natural widths do not fit the width offered, the same buttons stack
     * in a column instead (so large fonts and narrow screens never cut a label).
     */
    private static final class SideBySideRow extends LinearLayout {
        private final int gap;
        SideBySideRow(android.content.Context c, int gapPx) {
            super(c);
            gap = gapPx;
            setOrientation(HORIZONTAL);
        }
        @Override public void addView(View child) {
            super.addView(child, new LayoutParams(WRAP_CONTENT_, WRAP_CONTENT_));
        }
        private static final int WRAP_CONTENT_ = ViewGroup.LayoutParams.WRAP_CONTENT;
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int avail = MeasureSpec.getSize(widthSpec);
            int need = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                v.measure(MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                need += v.getMeasuredWidth() + (i > 0 ? gap : 0);
            }
            boolean fits = MeasureSpec.getMode(widthSpec) == MeasureSpec.UNSPECIFIED || need <= avail;
            setOrientation(fits ? HORIZONTAL : VERTICAL);
            for (int i = 0; i < getChildCount(); i++) {
                LayoutParams p = (LayoutParams) getChildAt(i).getLayoutParams();
                p.leftMargin = fits && i > 0 ? gap : 0;
                p.topMargin = !fits && i > 0 ? gap : 0;
            }
            super.onMeasure(widthSpec, heightSpec);
        }
    }

    private Button button(String label, boolean primary) {
        Button b = new WordsButton(this);   // "Cancel" was broken inside the word at a large font size
        b.setText(label);
        Ui.button(b, pal, primary);
        b.setAllCaps(false);
        b.setMinHeight(dp(Ui.TOUCH));
        b.setMinimumHeight(dp(Ui.TOUCH));
        return b;
    }

    private Section card(LinearLayout body, String id, String title) {
        Section c = new Section(this, pal, id, true);
        body.addView(c, lp(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, 0, Ui.HALF));
        c.setHeading(heading(title));
        return c;
    }

    /** The bottom panel may use at most 45 % of the screen height; when it needs more it scrolls. */
    private final class PanelScroll extends ScrollView {
        PanelScroll(android.content.Context c) { super(c); }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int limit = (int) (getResources().getDisplayMetrics().heightPixels * 0.45f);
            super.onMeasure(widthSpec, MeasureSpec.makeMeasureSpec(limit, MeasureSpec.AT_MOST));
        }
    }

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        final boolean landscape = getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(pal.background);
        final LinearLayout bar = PageBar.create(this, pal, "Track routing");   // design option F: Back arrow and title
        scroll = new ScrollView(this);
        playbar = new PlaybackBar(this, pal, host);
        final PanelScroll panelScroll = new PanelScroll(this);
        final LinearLayout panel = new LinearLayout(this);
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
                bar.setPadding(l + dp(Ui.HALF), t, r + dp(Ui.S2), 0);
                scroll.setPadding(l, 0, r, 0);
                panel.setPadding(l + dp(Ui.S2), dp(Ui.HALF), r + dp(Ui.S2), dp(6));
                playbar.setInsets(l, r, b);          // the playback bar carries the bottom inset
                return insets;
            }
        });

        root.addView(bar, lp(MATCH, WRAP, 0, 0));

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, 0, dp(Ui.S2));
        scroll.addView(body, new ViewGroup.LayoutParams(MATCH, WRAP));
        root.addView(scroll, lp(MATCH, 0, 1, 0));
        // on opening, the green result box stuck out under the bottom edge of the scrolling area (the pinned
        // panel starts there), so only its heading showed. Content must not be hidden below a pinned panel: until the user touches the
        // page, every layout moves the page just far enough up that the whole box shows (never further than the box's own top).
        scroll.setOnTouchListener(new View.OnTouchListener() {
            @Override public boolean onTouch(View v, MotionEvent e) { openingFit = false; return false; }
        });
        body.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (!openingFit || banner == null || banner.getVisibility() != View.VISIBLE) return;
                scroll.post(new Runnable() {
                    @Override public void run() {
                        if (!openingFit) return;
                        int viewport = scroll.getHeight() - scroll.getPaddingTop() - scroll.getPaddingBottom();
                        int bottom = banner.getBottom() + ((ViewGroup.MarginLayoutParams) banner.getLayoutParams()).bottomMargin;
                        int more = ScrollFit.extraScroll(banner.getTop(), bottom, scroll.getScrollY(), viewport, body.getHeight());
                        if (more > 0) scroll.scrollBy(0, more);
                    }
                });
            }
        });

        intro = text("", Ui.LABEL, false);
        intro.setPadding(dp(Ui.S2), dp(Ui.S1), dp(Ui.S2), dp(Ui.HALF));
        body.addView(intro, lp(MATCH, WRAP, 0, 0));

        // ---- Question 1: how many channels can your output use?
        channelsCard = card(body, "routing.channels", word(PlayerBridge.RW_CHANNELS_QUESTION));
        LinearLayout capacityRow = new LinearLayout(this);
        capacityRow.setOrientation(LinearLayout.HORIZONTAL);
        capacityRow.setGravity(Gravity.CENTER_VERTICAL);
        capacityRow.addView(text(word(PlayerBridge.RW_CHANNELS_LABEL), Ui.BODY, false), lp(0, WRAP, 1, 0));
        capacityLess = button("−", false);
        capacityLess.setContentDescription("Fewer channels");
        capacityValue = text("16", Ui.BODY, true);
        capacityValue.setGravity(Gravity.CENTER);
        capacityMore = button("+", false);
        capacityMore.setContentDescription("More channels");
        capacityRow.addView(capacityLess, lp(dp(Ui.TOUCH), dp(Ui.TOUCH), 0, 0));
        capacityRow.addView(capacityValue, lp(dp(40), WRAP, 0, 0));
        capacityRow.addView(capacityMore, lp(dp(Ui.TOUCH), dp(Ui.TOUCH), 0, 0));
        channelsCard.addView(capacityRow, lp(MATCH, WRAP, 0, 0));
        capacityLess.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bridge.routingSetCapacity((int) bridge.routingN[PlayerBridge.R_CAPACITY] - 1);
                changed();
            }
        });
        capacityMore.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                bridge.routingSetCapacity((int) bridge.routingN[PlayerBridge.R_CAPACITY] + 1);
                changed();
            }
        });
        keepDrums = new CheckBox(this);
        Ui.checkBox(keepDrums, pal);
        keepDrums.setText(word(PlayerBridge.RW_KEEP_DRUMS));
        keepDrums.setTextSize(Ui.BODY);
        keepDrums.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton v, boolean checked) {
                if (syncing) return;
                bridge.routingSetPercussion(checked ? 0 : 1);
                changed();
            }
        });
        channelsCard.addView(keepDrums, lp(MATCH, WRAP, 0, Ui.HALF));
        channelsLine = hint("");
        channelsCard.addView(channelsLine, lp(MATCH, WRAP, 0, Ui.HALF));

        final boolean moreFirstVisit = !Section.known("routing.more");
        moreChoices = new Section(this, pal, "routing.more", true);
        moreChoices.setHeading(text(word(PlayerBridge.RW_MORE_CHOICES), Ui.LABEL, true));
        if (moreFirstVisit) moreChoices.setCollapsed(true);
        channelsCard.addView(moreChoices, lp(MATCH, WRAP, 0, Ui.S1));
        moreChoices.addView(text(word(PlayerBridge.RW_USABLE_LABEL), Ui.LABEL, false), lp(MATCH, WRAP, 0, 0));
        final int perLine = landscape ? 8 : 4;
        for (int r = 0; r < 16 / perLine; r++) {
            LinearLayout line = new LinearLayout(this);
            line.setOrientation(LinearLayout.HORIZONTAL);
            for (int k = 0; k < perLine; k++) {
                final int channel = r * perLine + k;
                CheckBox box = new CheckBox(this);
                Ui.checkBox(box, pal);
                box.setText(String.valueOf(channel + 1));
                box.setTextSize(Ui.BODY);
                // Tighter rows (project decision of 12-05):
                // the 48 dp rows left 24 dp of air between the 24 dp tick boxes; these use the compact touch height (the
                // same one the main screen's check boxes use) so the rows are 8 dp closer.
                box.setMinHeight(dp(Ui.COMPACT_TOUCH));
                box.setMinimumHeight(dp(Ui.COMPACT_TOUCH));
                usable[channel] = box;
                box.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                    @Override public void onCheckedChanged(CompoundButton v, boolean checked) {
                        if (syncing) return;
                        bridge.routingSetUsable(channel, checked);
                        changed();
                    }
                });
                line.addView(box, lp(0, WRAP, 1, 0));
            }
            moreChoices.addView(line, lp(MATCH, WRAP, 0, 0));
        }

        // ---- Question 2: when parts don't fit, what may change? (three choice cards)
        Section fitCard = card(body, "routing.fit", word(PlayerBridge.RW_FIT_QUESTION));
        final ColorStateList radioTint = new ColorStateList(
                new int[][] { { -android.R.attr.state_enabled }, { android.R.attr.state_checked }, {} },
                new int[] { pal.disabledText, pal.accent, pal.textSecondary });
        for (int i = 0; i < 3; i++) {
            final int tier = i;
            LinearLayout c = new LinearLayout(this);
            c.setOrientation(LinearLayout.VERTICAL);
            c.setPadding(dp(Ui.S1), dp(Ui.HALF), dp(Ui.S2), dp(Ui.S1));
            RadioButton rb = new RadioButton(this);
            rb.setText(word(PlayerBridge.RW_FIT_CHOICE + i));
            rb.setTextSize(Ui.BODY);
            rb.setTypeface(Typeface.DEFAULT_BOLD);
            rb.setTextColor(pal.text);
            rb.setButtonTintList(radioTint);
            rb.setClickable(false);
            rb.setFocusable(false);
            rb.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            c.addView(rb, lp(MATCH, WRAP, 0, 0));
            TextView ex = hint(word(PlayerBridge.RW_FIT_EXPLANATION + i));
            ex.setPadding(dp(32), 0, 0, 0);
            c.addView(ex, lp(MATCH, WRAP, 0, 0));
            c.setClickable(true);
            c.setFocusable(true);
            c.setContentDescription(word(PlayerBridge.RW_FIT_CHOICE + i) + ". " + word(PlayerBridge.RW_FIT_EXPLANATION + i));
            c.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    if (bridge.routingN[PlayerBridge.R_TIER] == tier) return;
                    bridge.routingSetTier(tier);
                    changed();
                }
            });
            choiceCards[i] = c;
            choiceRadios[i] = rb;
            fitCard.addView(c, lp(MATCH, WRAP, 0, i == 0 ? 0 : Ui.S1));
        }

        // ---- the result banner
        banner = new LinearLayout(this);
        banner.setOrientation(LinearLayout.VERTICAL);
        banner.setPadding(dp(Ui.S2), dp(Ui.S1), dp(Ui.S2), dp(Ui.S1));
        bannerHeadline = text("", Ui.BODY, true);
        banner.addView(bannerHeadline, lp(MATCH, WRAP, 0, 0));
        bannerText = text("", Ui.LABEL, false);
        banner.addView(bannerText, lp(MATCH, WRAP, 0, Ui.HALF));
        bannerBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bannerBar.setIndeterminate(true);
        bannerBar.setIndeterminateTintList(ColorStateList.valueOf(pal.accent));
        banner.addView(bannerBar, lp(MATCH, WRAP, 0, Ui.HALF));
        fixes = new LinearLayout(this);
        fixes.setOrientation(LinearLayout.VERTICAL);
        banner.addView(fixes, lp(MATCH, WRAP, 0, 0));
        LinearLayout.LayoutParams bp = lp(MATCH, WRAP, 0, Ui.S1);
        bp.leftMargin = dp(Ui.S1);
        bp.rightMargin = dp(Ui.S1);
        body.addView(banner, bp);

        // ---- the parts of the song
        partsCard = card(body, "routing.parts", word(PlayerBridge.RW_PARTS_HEADING));
        LinearLayout filterLine = null;
        for (int f = 0; f < 4; f++) {
            if (filterLine == null || (!landscape && f == 2)) {
                filterLine = new LinearLayout(this);
                filterLine.setOrientation(LinearLayout.HORIZONTAL);
                partsCard.addView(filterLine, lp(MATCH, WRAP, 0, f == 0 ? 0 : Ui.HALF));
            }
            final int show = f;
            Button b = button(word(PlayerBridge.RW_FILTER + f), f == filter);
            b.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { setFilter(show); }
            });
            LinearLayout.LayoutParams p = lp(0, WRAP, 1, 0);
            if (filterLine.getChildCount() > 0) p.leftMargin = dp(Ui.HALF);
            filterLine.addView(b, p);
            filterButtons[f] = b;
        }
        lanes = new LaneListView(this, pal);
        lanes.setListener(new LaneListView.Listener() {
            @Override public void rowTapped(int modelRow) { choosePlaysOn(modelRow); }
        });
        partsCard.addView(lanes, lp(MATCH, WRAP, 0, Ui.S1));

        // ---- Full plan details (folded at first: it is long)
        final boolean firstVisit = !Section.known("routing.preview");
        Section previewCard = card(body, "routing.preview", word(PlayerBridge.RW_DETAILS));
        if (firstVisit) previewCard.setCollapsed(true);
        previewText = text("", Ui.DETAIL, false);
        previewText.setTypeface(Typeface.MONOSPACE);
        previewText.setTextIsSelectable(true);
        HorizontalScrollView across = new HorizontalScrollView(this);
        across.addView(previewText, new ViewGroup.LayoutParams(WRAP, WRAP));
        previewCard.addView(across, lp(MATCH, WRAP, 0, 0));

        // ---- the pinned panel: one-line banner copy, tick box or note, buttons
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(pal.surface);
        panel.setPadding(dp(Ui.S2), dp(Ui.HALF), dp(Ui.S2), dp(6));   // the side margins of the page content even when no window-inset event arrives (the G6 showed the block touching both screen edges)
        panel.setElevation(dp(4));
        // in landscape the three rows of the panel (headline, note or tick box, buttons) left the page only a
        // strip of the short screen; there the headline and note stand beside the buttons instead.
        final LinearLayout info;
        if (landscape) {
            info = new LinearLayout(this);
            info.setOrientation(LinearLayout.VERTICAL);
            panel.setOrientation(LinearLayout.HORIZONTAL);
            panel.setGravity(Gravity.CENTER_VERTICAL);
            panel.addView(info, lp(0, WRAP, 1, 0));
        } else {
            info = panel;
        }
        LinearLayout pinned = new LinearLayout(this);
        pinned.setOrientation(LinearLayout.HORIZONTAL);
        pinned.setGravity(Gravity.CENTER_VERTICAL);
        pinned.setMinimumHeight(dp(24));
        pinnedDot = new View(this);
        LinearLayout.LayoutParams dotP = new LinearLayout.LayoutParams(dp(12), dp(12));
        dotP.rightMargin = dp(Ui.S1);
        pinned.addView(pinnedDot, dotP);
        pinnedHeadline = text("", Ui.LABEL, true);
        pinnedHeadline.setSingleLine(true);
        pinnedHeadline.setEllipsize(TextUtils.TruncateAt.END);
        pinned.addView(pinnedHeadline, new LinearLayout.LayoutParams(0, WRAP, 1));
        pinned.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { scrollTo(banner); }
        });
        info.addView(pinned, lp(MATCH, WRAP, 0, 0));
        confirm = new CheckBox(this);
        Ui.checkBox(confirm, pal);
        confirm.setTextSize(Ui.LABEL);
        confirm.setVisibility(View.GONE);
        confirm.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(CompoundButton v, boolean checked) {
                if (syncing) return;
                bridge.routingSetConfirmed(checked);
                sync();
            }
        });
        info.addView(confirm, lp(MATCH, WRAP, 0, Ui.HALF));
        applyNote = hint("");
        applyNote.setVisibility(View.GONE);
        info.addView(applyNote, lp(MATCH, WRAP, 0, 2));
        TouchRoom.give(panel, pinned);   // drawn lower than a finger's height
        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.CENTER_VERTICAL);
        offButton = button(word(PlayerBridge.RW_TURN_OFF), false);
        cancelButton = button(word(PlayerBridge.RW_CANCEL), false);
        applyButton = button(word(PlayerBridge.RW_APPLY), true);
        buttons.addView(offButton, lp(0, WRAP, 1.4f, 0));
        buttons.addView(cancelButton, lp(0, WRAP, 1, 0));
        buttons.addView(applyButton, lp(0, WRAP, 1, 0));
        ((LinearLayout.LayoutParams) cancelButton.getLayoutParams()).leftMargin = dp(Ui.S1);
        ((LinearLayout.LayoutParams) applyButton.getLayoutParams()).leftMargin = dp(Ui.S1);
        if (landscape) {
            LinearLayout.LayoutParams beside = lp(0, WRAP, 1.4f, 0);
            beside.leftMargin = dp(Ui.S2);
            panel.addView(buttons, beside);
        } else {
            panel.addView(buttons, lp(MATCH, WRAP, 0, 6));
        }
        offButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (bridge.routingN[PlayerBridge.R_ORIGINAL_ENABLED] == 0) {
                    Toast.makeText(TrackRoutingActivity.this, word(PlayerBridge.RW_TURN_OFF_TIP), Toast.LENGTH_SHORT).show();
                    return;
                }
                finishWith(bridge.routingUseOriginal());
            }
        });
        cancelButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { closing = true; finish(); }
        });
        applyButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { finishWith(bridge.routingApply()); }
        });
        panelScroll.addView(panel, new ViewGroup.LayoutParams(MATCH, WRAP));
        root.addView(panelScroll, lp(MATCH, WRAP, 0, 0));
        root.addView(playbar, lp(MATCH, WRAP, 0, 0));   // the same playback bar as on the main screen
        return root;
    }
}
