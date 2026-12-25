package org.midibottleneck.player;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.CheckBox;
import android.widget.TextView;

import org.midibottleneck.core.PlayerBridge;

/**
 * The "Pages" sheet of design option F: a bottom sheet with a grid of every page (Analysis, Channels, Track routing, Synth
 * settings, Help, About) and the playback options (six check boxes and the "USB sending" row). It replaces the old top-right menu; nothing of that menu
 * is missing (the lists are in {@link PagesModel}, and a host test checks them). A page that cannot be opened now is shown
 * dimmed and a tap on it says why, like the greyed menu entries before. The options are read again from the player core on
 * every {@link #refresh()} (the main screen calls it on every redraw while the sheet is open). A tap outside the sheet or Back
 * closes it. Built from plain framework views in a Dialog (no Material library).
 */
final class PagesSheet {
    interface Callbacks {
        PlayerBridge bridge();
        /** A page tile was tapped and the page is available. */
        void openPage(int pageId);
        /** Option {@code which} (0..5 the core's toggles) was flipped by the user. */
        void optionToggled(int which);
        /** The Android-only "USB sending" row was tapped (opens its dialog). */
        void usbSendClicked();
        /** Short name of the present way of USB sending, for the row ("Honest", "Adaptive", "Large batches"). */
        String usbModeLabel();
        /** the "Output-paced timeline allowance" row was tapped (opens its dialog). */
        void allowanceClicked();
        /** MIDI In (post-2.0): the row was tapped (opens its dialog). */
        void midiInClicked();
        /** The row text ("MIDI In: Off"), or null when this phone offers no MIDI In. */
        String midiInText();
        /** P16: the first row, "Open MIDI..." (the Setup tab button's text, so "Cancel loading" while a file loads); its tap does what that button does. */
        String openMidiText();
        void openMidiClicked();
        /** "Songs in this zip (12)" was tapped (opens the list of the loaded file's songs). */
        void songsClicked();
        /** the state of "Pause when headphones are pulled out" (on by default). */
        boolean pauseHeadphones();
        void pauseHeadphonesToggled(boolean on);
        /** the state of "Show individual MIDIBottleneck Synth ports" (off by default). */
        default boolean showBassPorts() { return false; }
        /** Whether the MIDIBottleneck Synth app is on this phone: its tick box is shown only then. */
        default boolean bassAppInstalled() { return true; }
        /** the user ticked or cleared "Show individual MIDIBottleneck Synth ports". */
        default void bassPortsToggled(boolean on) { }
    }

    private final Activity activity;
    private final Palette pal;
    private final Callbacks cb;
    private final Dialog dialog;
    private final View[] tiles = new View[PagesModel.PAGES.length];
    private final TextView[] tileLabels = new TextView[PagesModel.PAGES.length];
    private final PageIcon[] tileIcons = new PageIcon[PagesModel.PAGES.length];
    private final CheckBox[] switches = new CheckBox[PagesModel.TOGGLES];
    private TextView openRow, songsRow;
    private TextView usbRow, midiRow, allowanceRow;
    private CheckBox bassPortsBox, headphonesBox;
    private final int[] iconKinds = { PageIcon.BARS, PageIcon.GRID, PageIcon.ROUTE, PageIcon.HELP, PageIcon.INFO };

    PagesSheet(Activity a, Palette p, Callbacks callbacks) {
        activity = a;
        pal = p;
        cb = callbacks;
        dialog = new Dialog(a);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setContentView(build());
        Window w = dialog.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
            int screen = a.getResources().getDisplayMetrics().widthPixels;
            w.setLayout(Math.min(screen, Ui.dp(a, 640)), ViewGroup.LayoutParams.WRAP_CONTENT);
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(0.6f);
        }
    }

    boolean isShowing() { return dialog.isShowing(); }

    /** Sets a row's text and what a screen reader says for it, each only when it differs. */
    private static void showRow(TextView row, String text, String spoken) {
        if (!text.contentEquals(row.getText())) row.setText(text);
        if (!spoken.contentEquals(String.valueOf(row.getContentDescription()))) row.setContentDescription(spoken);
    }

    void show() {
        refresh();
        dialog.show();
    }

    void dismiss() { if (dialog.isShowing()) dialog.dismiss(); }

    /** Sets the dimmed look of the page tiles and the state of the switches from the player core's present state. */
    void refresh() {
        PlayerBridge b = cb.bridge();
        if (b == null) return;
        boolean seek = b.n[PlayerBridge.N_SEEK_ENABLED] != 0, song = b.n[PlayerBridge.N_HAS_SONG] != 0, routing = b.n[PlayerBridge.N_ROUTING_AVAILABLE] != 0;
        for (int i = 0; i < PagesModel.PAGES.length; i++) {
            boolean ok = PagesModel.available(PagesModel.PAGES[i], seek, song, routing);
            int color = ok ? pal.text : pal.disabledText;
            tileLabels[i].setTextColor(color);
            tileIcons[i].setColor(ok ? pal.accent : pal.disabledText);
            tiles[i].setAlpha(ok ? 1f : 0.85f);
        }
        for (int i = 0; i < PagesModel.TOGGLES; i++) {
            CheckBox s = switches[i];
            boolean on = Remembered.state(b, i);
            boolean enabled = Remembered.enabled(b, i);
            if (s.isChecked() != on) s.setChecked(on);
            if (s.isEnabled() != enabled) s.setEnabled(enabled);
        }
        long allowanceUs = b.n[PlayerBridge.N_PACED_ALLOWANCE_US];
        String allowance = PagesModel.allowanceText(allowanceUs);
        showRow(allowanceRow, allowance, PagesModel.allowanceDescription(allowance));
        boolean pacedOn = Remembered.state(b, PagesModel.PACED_TOGGLE) && Remembered.enabled(b, PagesModel.PACED_TOGGLE);
        allowanceRow.setEnabled(pacedOn);   // greyed while the option is off, as the Windows tool window greys its box
        allowanceRow.setTextColor(pacedOn ? pal.text : pal.disabledText);
        String usb = PagesModel.usbText(cb.usbModeLabel());
        showRow(usbRow, usb, PagesModel.usbDescription(usb));
        String open = cb.openMidiText();
        if (open != null) showRow(openRow, open, PagesModel.openDescription(open));
        if (open != null) OpenMidiLook.setLoading(openRow, pal, !open.equals(PagesModel.OPEN_MIDI));
        int songs = (int) b.n[PlayerBridge.N_LISTED_SONGS];
        songsRow.setVisibility(songs == 0 ? View.GONE : View.VISIBLE);
        if (songs != 0) {
            String title = b.listedSongsTitle(), text = PagesModel.songsText(title, songs);
            if (!text.contentEquals(songsRow.getText())) {
                songsRow.setText(text);
                songsRow.setContentDescription(PagesModel.songsDescription(title, songs));
            }
        }
        String midi = cb.midiInText();
        midiRow.setVisibility(midi == null ? View.GONE : View.VISIBLE);
        if (midi != null) showRow(midiRow, midi, PagesModel.midiInDescription(midi));
        boolean headphones = cb.pauseHeadphones();
        if (headphonesBox.isChecked() != headphones) headphonesBox.setChecked(headphones);
        boolean ports = cb.showBassPorts();
        if (bassPortsBox.isChecked() != ports) bassPortsBox.setChecked(ports);
        bassPortsBox.setVisibility(cb.bassAppInstalled() ? View.VISIBLE : View.GONE);
    }

    // ------------------------------------------------------------------------------------------------ layout

    /** The scrolling part may use at most 80 % of the screen height (a small phone, or a phone held sideways, scrolls). */
    private final class Limited extends ScrollView {
        Limited(Activity a) { super(a); }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int limit = (int) (getResources().getDisplayMetrics().heightPixels * 0.8f);
            super.onMeasure(widthSpec, MeasureSpec.makeMeasureSpec(limit, MeasureSpec.AT_MOST));
        }
    }

    private LinearLayout.LayoutParams lp(int w, int h, float weight, int topDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h, weight);
        p.topMargin = Ui.dp(activity, topDp);
        return p;
    }

    private View build() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        final Activity a = activity;
        LinearLayout sheet = new LinearLayout(a);
        sheet.setOrientation(LinearLayout.VERTICAL);
        float r = Ui.dp(a, 20);
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(pal.surface);
        shape.setCornerRadii(new float[] { r, r, r, r, 0, 0, 0, 0 });
        sheet.setBackground(shape);
        // the space kept free at the bottom is what the navigation bar covers of this sheet's own window. It was the
        // main screen's navigation bar height, also where the sheet's window ends above the bar (Android 7 on the LG G6): a blank
        // band of about 280 px hid the last options.
        final int bottomPad = Ui.dp(a, Ui.S1);
        sheet.setPadding(Ui.dp(a, Ui.S2), Ui.dp(a, Ui.S1), Ui.dp(a, Ui.S2), bottomPad);
        sheet.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public android.view.WindowInsets onApplyWindowInsets(View v, android.view.WindowInsets insets) {
                final int want = bottomPad + insets.getSystemWindowInsetBottom();
                if (v.getPaddingBottom() != want) v.setPadding(v.getPaddingLeft(), v.getPaddingTop(), v.getPaddingRight(), want);
                return insets;
            }
        });

        View handle = new View(a);
        handle.setBackground(Ui.box(a, pal.inputBorder, pal.inputBorder, 0, 2));
        LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(Ui.dp(a, 36), Ui.dp(a, 4));
        hp.gravity = Gravity.CENTER_HORIZONTAL;
        sheet.addView(handle, hp);

        Limited scroll = new Limited(a);
        scroll.setScrollbarFadingEnabled(false);   // a list taller than the sheet shows its scroll bar, a sign that it goes on
        LinearLayout content = new LinearLayout(a);
        content.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(content, new ViewGroup.LayoutParams(MATCH, WRAP));
        sheet.addView(scroll, lp(MATCH, WRAP, 0, Ui.S1));

        // P16: "Open MIDI..." is the first row of the sheet; it does what the Setup tab button does, and closes the sheet
        // drawn as the same raised, outlined button with a folder as the Setup tab's, not as plain bold text
        openRow = Ui.text(a, pal, PagesModel.OPEN_MIDI, Ui.BODY - 1, true, pal.text);
        OpenMidiLook.apply(openRow, pal);
        openRow.setMinHeight(Ui.dp(a, 48));
        openRow.setContentDescription(PagesModel.OPEN_MIDI_DESCRIPTION);
        openRow.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { dismiss(); cb.openMidiClicked(); }
        });
        LinearLayout.LayoutParams openLp = lp(WRAP, WRAP, 0, Ui.HALF);
        openLp.bottomMargin = Ui.dp(a, Ui.S1);   // room for the shadow above the divider
        content.addView(openRow, openLp);
        songsRow = Ui.text(a, pal, "", Ui.BODY - 1, false, pal.text);
        songsRow.setPadding(0, Ui.dp(a, Ui.S1), 0, Ui.dp(a, Ui.S1));
        songsRow.setMinHeight(Ui.dp(a, 48));
        songsRow.setGravity(Gravity.CENTER_VERTICAL);
        songsRow.setClickable(true);
        songsRow.setFocusable(true);
        songsRow.setVisibility(View.GONE);
        songsRow.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { dismiss(); cb.songsClicked(); }
        });
        content.addView(songsRow, lp(MATCH, WRAP, 0, 0));
        content.addView(Look.divider(a, pal));
        TextView pages = Look.caption(a, pal, org.midibottleneck.words.UiWords.PAGES_AND_OPTIONS);
        pages.setContentDescription(org.midibottleneck.words.UiWords.PAGES_AND_OPTIONS);
        content.addView(pages, lp(MATCH, WRAP, 0, Ui.S1));
        // three tiles to a row
        LinearLayout row = null;
        for (int i = 0; i < PagesModel.PAGES.length; i++) {
            if (i % 3 == 0) {
                row = new LinearLayout(a);
                row.setOrientation(LinearLayout.HORIZONTAL);
                content.addView(row, lp(MATCH, WRAP, 0, Ui.S1));
            }
            final PagesModel.Page page = PagesModel.PAGES[i];
            LinearLayout tile = new LinearLayout(a);
            tile.setOrientation(LinearLayout.VERTICAL);
            tile.setGravity(Gravity.CENTER);
            tile.setBackground(Ui.box(a, pal.tile, pal.outline, 1, Ui.CARD_RADIUS));
            tile.setMinimumHeight(Ui.dp(a, 76));
            tile.setPadding(Ui.dp(a, Ui.HALF), Ui.dp(a, Ui.S1), Ui.dp(a, Ui.HALF), Ui.dp(a, Ui.S1));
            tile.setClickable(true);
            tile.setFocusable(true);
            tile.setContentDescription(page.description);
            PageIcon icon = new PageIcon(a, iconKinds[i], pal.accent);
            tile.addView(icon, new LinearLayout.LayoutParams(Ui.dp(a, 28), Ui.dp(a, 28)));
            TextView label = new FitText(a);   // a word wider than its tile gets smaller, not broken ("Analysi" / "s")
            label.setText(page.label);
            label.setTextSize(Ui.LABEL);
            label.setTextColor(pal.text);
            label.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            label.setGravity(Gravity.CENTER);
            tile.addView(label, lp(MATCH, WRAP, 0, 4));
            tile.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    PlayerBridge b = cb.bridge();
                    boolean ok = b != null && PagesModel.available(page, b.n[PlayerBridge.N_SEEK_ENABLED] != 0,
                            b.n[PlayerBridge.N_HAS_SONG] != 0, b.n[PlayerBridge.N_ROUTING_AVAILABLE] != 0);
                    if (ok) {
                        dismiss();
                        cb.openPage(page.id);
                    } else {
                        android.widget.Toast.makeText(activity, page.whyNot == null ? "Not available now." : page.whyNot, android.widget.Toast.LENGTH_SHORT).show();
                    }
                }
            });
            tiles[i] = tile;
            tileLabels[i] = label;
            tileIcons[i] = icon;
            LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(0, MATCH, 1);
            if (i % 3 != 0) tp.leftMargin = Ui.dp(a, Ui.S1);
            row.addView(tile, tp);
        }

        content.addView(Look.caption(a, pal, org.midibottleneck.words.UiWords.PLAYBACK_OPTIONS), lp(MATCH, WRAP, 0, Ui.S2));
        for (int i = 0; i < PagesModel.TOGGLES; i++) {
            final int which = i;
            CheckBox s = new CheckBox(a);
            s.setText(PagesModel.optionText(i, ""));
            s.setTextSize(Ui.BODY - 1);
            Ui.checkBox(s, pal);
            s.setPadding(0, Ui.dp(a, Ui.HALF), 0, Ui.dp(a, Ui.HALF));
            s.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    cb.optionToggled(which);
                    refresh();
                }
            });
            switches[i] = s;
            content.addView(s, lp(MATCH, WRAP, 0, 0));
            content.addView(Look.divider(a, pal));
            if (i == PagesModel.PACED_TOGGLE) {   // the allowance row directly under "Output-paced timeline"
                allowanceRow = Ui.text(a, pal, PagesModel.allowanceText(0), Ui.BODY - 1, false, pal.text);
                allowanceRow.setPadding(Ui.dp(a, Ui.S3), Ui.dp(a, Ui.S1), 0, Ui.dp(a, Ui.S1));
                allowanceRow.setMinHeight(Ui.dp(a, 48));
                allowanceRow.setGravity(Gravity.CENTER_VERTICAL);
                allowanceRow.setClickable(true);
                allowanceRow.setFocusable(true);
                allowanceRow.setContentDescription(PagesModel.allowanceDescription(PagesModel.allowanceText(0)));
                allowanceRow.setOnClickListener(new View.OnClickListener() {
                    @Override public void onClick(View v) { cb.allowanceClicked(); }
                });
                content.addView(allowanceRow, lp(MATCH, WRAP, 0, 0));
                content.addView(Look.divider(a, pal));
            }
        }
        // an Android-only switch, like the ports one below
        headphonesBox = new CheckBox(a);
        headphonesBox.setText(org.midibottleneck.words.HeadphonesPause.TEXT);
        headphonesBox.setTextSize(Ui.BODY - 1);
        Ui.checkBox(headphonesBox, pal);
        headphonesBox.setPadding(0, Ui.dp(a, Ui.HALF), 0, Ui.dp(a, Ui.HALF));
        headphonesBox.setContentDescription(org.midibottleneck.words.HeadphonesPause.PLAYER_DESCRIPTION);
        headphonesBox.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { cb.pauseHeadphonesToggled(headphonesBox.isChecked()); refresh(); }
        });
        content.addView(headphonesBox, lp(MATCH, WRAP, 0, 0));
        content.addView(Look.divider(a, pal));
        // MIDI In: a row like the USB one, above it (shown only when the phone has the MIDI service); it opens the MIDI In dialog.
        midiRow = Ui.text(a, pal, "MIDI In: Off", Ui.BODY - 1, false, pal.text);
        midiRow.setPadding(0, Ui.dp(a, Ui.S1), 0, Ui.dp(a, Ui.S1));
        midiRow.setMinHeight(Ui.dp(a, 48));
        midiRow.setGravity(Gravity.CENTER_VERTICAL);
        midiRow.setClickable(true);
        midiRow.setFocusable(true);
        midiRow.setContentDescription(PagesModel.midiInDescription("MIDI In: Off"));
        midiRow.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { cb.midiInClicked(); }
        });
        content.addView(midiRow, lp(MATCH, WRAP, 0, 0));
        content.addView(Look.divider(a, pal));
        // The last entry is a row, not a switch: "USB sending: Honest" opens a small dialog with the three ways of sending.
        usbRow = Ui.text(a, pal, PagesModel.usbText(cb.usbModeLabel()) , Ui.BODY - 1, false, pal.text);
        usbRow.setPadding(0, Ui.dp(a, Ui.S1), 0, Ui.dp(a, Ui.S1));
        usbRow.setMinHeight(Ui.dp(a, 48));
        usbRow.setGravity(Gravity.CENTER_VERTICAL);
        usbRow.setClickable(true);
        usbRow.setFocusable(true);
        usbRow.setContentDescription(PagesModel.usbDescription(PagesModel.usbText(cb.usbModeLabel())));
        usbRow.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { cb.usbSendClicked(); }
        });
        content.addView(usbRow, lp(MATCH, WRAP, 0, 0));
        content.addView(Look.divider(a, pal));
        // output option: by default the list has one BASSMIDI entry; this brings back the separate port entries (remembered)
        bassPortsBox = new CheckBox(a);
        bassPortsBox.setText(PagesModel.BASS_PORTS_TEXT);
        bassPortsBox.setTextSize(Ui.BODY - 1);
        Ui.checkBox(bassPortsBox, pal);
        bassPortsBox.setPadding(0, Ui.dp(a, Ui.HALF), 0, Ui.dp(a, Ui.HALF));
        bassPortsBox.setContentDescription(PagesModel.BASS_PORTS_DESCRIPTION);
        bassPortsBox.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { cb.bassPortsToggled(bassPortsBox.isChecked()); refresh(); }
        });
        content.addView(bassPortsBox, lp(MATCH, WRAP, 0, 0));
        // debug builds only: the measurement switches of the built-in synth's Wait mode (the Wait time limit and render wait)
        if (BuildConfig.SHOW_TEST_SWITCHES) {
            content.addView(Look.divider(a, pal));
            TextView testRow = Ui.text(a, pal, TestSwitches.TITLE, Ui.BODY - 1, false, pal.text);
            testRow.setPadding(0, Ui.dp(a, Ui.S1), 0, Ui.dp(a, Ui.S1));
            testRow.setMinHeight(Ui.dp(a, 48));
            testRow.setGravity(Gravity.CENTER_VERTICAL);
            testRow.setClickable(true);
            testRow.setFocusable(true);
            testRow.setContentDescription("Test switches, experimental. Opens a screen with the switches for comparing the built-in synthesizer's Wait mode.");
            testRow.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { new TestSwitchesDialog(activity, pal).show(); }
            });
            content.addView(testRow, lp(MATCH, WRAP, 0, 0));
        }
        return sheet;
    }
}
