package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.text.InputFilter;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.midibottleneck.words.UiWords;

/**
 * A box of the synth tab that can be changed (P15, Step 3.2): a caption over a value, in the colours of the bottom buttons
 * (tonal fill, accent-coloured bold value) so it reads as something to touch, where the statistics-only boxes keep the quiet
 * tile look. It is only as wide as its longest value ({@link SynthTabModel.Cell#longest}), and its value is right aligned with
 * equal-width digits.
 * <ul>
 * <li>A number ({@link SynthTabModel#NUMBER}): the box is a {@link NumberBox}. A tap types (Done, the keyboard's close button or
 *     a tap outside apply it), a sideways drag on the box scrubs the value ({@link NumberScrub}) and never opens the keyboard.
 *     A typed value outside the range is brought to the nearest end and shown that way.</li>
 * <li>A choice ({@link SynthTabModel#CHOICE}): a tap opens the short list in a pop-up.</li>
 * </ul>
 * The caption is part of the touch area. The owner receives every change through {@link Owner}; the box never touches a synth.
 */
final class EditableValueBox extends LinearLayout {
    /** dp between a card's caption and its value (setting and figure cards alike), project decision of 12-14. */
    static final int CAPTION_GAP = 4;
    interface Owner {
        /** The value a scrub starts from (the real current one). */
        long current(String id);
        void number(String id, long value);
        void choice(String id, int index);
        /** W4: the tick box of a box that has one (the Wait limit): ticked = limited. */
        void tick(String id, boolean on);
        /** The page's focusable root: takes the focus when typing ends. */
        View home();
    }

    private final Palette pal;
    private final String id;
    private final boolean isNumber;
    private final TextView caption;
    private final TextView noteText;       // small grey words under the caption ("restarts sound", "Used only by Wait"); gone when empty
    private final TextView valueText;      // a choice
    private final NumberBox valueNumber;   // a number
    private final Drawable idle, active;
    private String[] choices;
    private int chosen;   // the entry in force (index into choices)
    private boolean checkOnlyBox;
    private String title;
    private boolean applying;
    // P16: the mini help and reset buttons. A number box shows them while it is being typed in; a choice box offers them in
    // its pop-up. The help text is the box's description (SynthTabText.Help); reset restores the starting value.
    private final String help;
    private final long resetNumber;
    private final int resetChoice;
    private CornerTools corner;   // R1: the overlay icons (see CornerTools)
    private final Runnable hideTools = new Runnable() { @Override public void run() { if (corner != null && (valueNumber == null || !valueNumber.hasFocus())) corner.hide(); } };

    EditableValueBox(final Context c, Palette p, final SynthTabModel.Cell cell, final Owner owner) {
        super(c);
        pal = p;
        id = cell.id;
        isNumber = cell.kind == SynthTabModel.NUMBER;
        title = cell.caption;
        help = cell.help;
        resetNumber = cell.resetNumber;
        resetChoice = cell.resetChoice;
        setOrientation(VERTICAL);
        setPadding(Ui.dp(c, 10), Ui.dp(c, 6), Ui.dp(c, 10), Ui.dp(c, 6));
        idle = state(c, p, false);
        active = Ui.box(c, p.tonal, p.accent, 2, Ui.CONTROL_RADIUS);
        setBackground(idle);
        caption = Ui.text(c, p, cell.caption, Ui.CAPTION, false, p.textSecondary);
        Look.tileCaption(caption);
        Look.balancedCaption(caption);
        addView(caption, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        noteText = Ui.text(c, p, cell.note, Ui.CAPTION - 2, false, p.textSecondary);
        noteText.setAlpha(0.75f);
        noteText.setVisibility(cell.note.isEmpty() ? GONE : VISIBLE);
        addView(noteText, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        LayoutParams vp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        // (project decision of 12-14): caption to value CAPTION_GAP (was 2 dp), the same in figure boxes,
        // so the gap under the caption looks like the padding above it (about 9 dp of space on the LG G6 either way)
        vp.topMargin = Ui.dp(c, CAPTION_GAP);
        if (isNumber) {
            valueText = null;
            valueNumber = new NumberBox(c, p);
            valueNumber.setBackground(null);                       // the box itself carries the look
            valueNumber.setPadding(0, 0, 0, 0);
            valueNumber.setMinHeight(0);
            valueNumber.setMinimumHeight(0);
            valueNumber.setTextSize(Ui.VALUE - 1);
            valueNumber.setTextColor(p.accentText);
            SteadyText.steady(valueNumber);
            // settings start at the left): a number starts at the left like a text value; its width
            // stays reserved for its longest value (below), so the box does not jump as the number changes. (It was right-aligned
            // in that slot, so "6000" or "64" looked indented.) Figures stay right-aligned: they are a different kind.
            valueNumber.setGravity(Gravity.START);
            valueNumber.setIncludeFontPadding(false);
            valueNumber.setFilters(new InputFilter[] { new InputFilter.LengthFilter(Math.max(1, cell.longest.length())) });
            SteadyText.reserveWidth(valueNumber, cell.longest);
            valueNumber.setRange(cell.min, cell.max);
            valueNumber.setHome(owner.home());
            final boolean hasCommon = CommonValues.has(cell.id);
            commonList = hasCommon;
            valueNumber.setContentDescription(cell.caption + ": tap to type a number from " + cell.min + " to " + cell.max + ", or drag sideways on the box to change it"
                    + (hasCommon ? ", or touch and hold for a list of common values" : ""));
            if (hasCommon) valueNumber.setOnHold(new Runnable() {
                @Override public void run() { if (!locked()) showCommon(owner); }   // a greyed box does not open it
            });
            if (hasCommon) HoldFill.attach(this, p.accent, Ui.dp(c, Ui.CONTROL_RADIUS), new HoldFill.Armed() {   // the hold's fill
                @Override public boolean now() { return !locked() && !valueNumber.hasFocus(); }   // the box forwards its touches to the number field (onInterceptTouchEvent), so the fill listens on the box
            });
            valueNumber.setScrub(new NumberBox.Scrub() {
                @Override public long current() { return owner.current(id); }
                @Override public void changed(long value) { show(String.valueOf(value)); owner.number(id, value); }
            });
            valueNumber.setOnEditorActionListener(new TextView.OnEditorActionListener() {
                @Override public boolean onEditorAction(TextView v, int actionId, KeyEvent event) {
                    if (actionId == EditorInfo.IME_ACTION_DONE || (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER)) {
                        valueNumber.finishTyping();
                        return true;
                    }
                    return false;
                }
            });
            // Leaving the box in any way (Done, the keyboard's close button, a tap outside) applies what was typed.
            valueNumber.setOnFocusChangeListener(new View.OnFocusChangeListener() {
                @Override public void onFocusChange(View v, boolean hasFocus) {
                    setBackground(hasFocus ? active : idle);
                    if (corner != null) { removeCallbacks(hideTools); if (hasFocus) corner.show(); else postDelayed(hideTools, 400); }   // (a tap on a mini button still lands)
                    if (!hasFocus && !applying) applyTyped(owner);
                }
            });
            addView(valueNumber, vp);
            // The box shows its value from the start: the Advanced dialog builds the box once and never calls bind(), so the
            // fixed delay box was empty there (seen on the phone). The tab's boxes get the same value again from bind().
            setRange(cell.min, cell.max);
            show(cell.value);
            if (!help.isEmpty() || resetNumber >= 0) {
                corner = new CornerTools(this, valueNumber);
                if (!help.isEmpty()) corner.add(mini(c, p, "?", "Help: " + cell.caption, new View.OnClickListener() {
                    @Override public void onClick(View v) { showHelp(); }
                }));
                if (resetNumber >= 0) corner.add(mini(c, p, "\u21BA", "Reset " + cell.caption + " to " + resetNumber, new View.OnClickListener() {
                    @Override public void onClick(View v) { show(String.valueOf(resetNumber)); owner.number(id, resetNumber); if (owner.home() != null) owner.home().requestFocus(); }
                }));
            }
        } else {
            valueNumber = null;
            choices = cell.choices;
            chosen = SynthTabText.chosen(cell);
            hasTick = cell.tick;
            checkOnlyBox = cell.checkOnly && cell.tick;
            valueText = Ui.text(c, p, cell.value, Ui.VALUE - 1, true, p.accentText);
            SteadyText.steady(valueText);
            mayShow = cell.mayShow;
            valueText.setMaxLines(mayShow != null ? 3 : 2);   // ("Stopped by Android" and "retrying" take three lines in a narrow box); one line; a value with a second bracketed part (Mode) may put it on a second line (see StatUnits.breakBeforeLastBracket)
            // every value of a setting starts at the left under its caption (a number field already did,
            // a choice was pushed right), so settings read alike in the grid and apart from the right-aligned figures
            valueText.setGravity(Gravity.START);
            valueText.setIncludeFontPadding(false);
            SteadyText.reserveWidth(valueText, cell.longest);
            fullMinWidth = valueText.getMinimumWidth();
            longestValue = cell.longest;
            setValue(cell.value);
            if (cell.tick) {
                // W4: the user's own tick box to the left of the value (unticked = no limit); the value is untouchable while it is off
                LinearLayout line = new LinearLayout(c);
                line.setOrientation(HORIZONTAL);
                line.setGravity(Gravity.CENTER_VERTICAL);
                tickBox = new CheckBox(c);
                Ui.checkBox(tickBox, p);
                tickBox.setChecked(cell.ticked);
                tickBox.setContentDescription(!cell.spoken.isEmpty() ? cell.spoken : cell.checkOnly ? cell.caption : cell.caption + " (untick for no limit)");
                tickBox.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                    @Override public void onCheckedChanged(CompoundButton b, boolean on) {
                        if (applying || dimmed) return;
                        owner.tick(id, on);
                        if (cell.checkOnly && corner != null) { corner.show(); removeCallbacks(hideTools); postDelayed(hideTools, 5000); }   // its help button
                    }
                });
                final LayoutParams tp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                // "fix inconsistent card sizing"; project decision of 12-14): the tick box's own 48 dp touch height made its card (and the box beside it,
                // When full beside Lateness limit) much taller than the rest. A tick-only box is ticked by a tap anywhere on it; a tick
                // beside a value keeps a tap area the whole height of its line (TouchDelegate below)
                tickBox.setMinHeight(0);
                tickBox.setMinimumHeight(0);
                // (the tick draws into these margins, inside the card's padding: seen cut to "| |" on the G6 without this)
                // (project decision of 12-14, above): the tick was pulled 6 dp up towards its caption (4 dp of space
                // left against about 9 dp above the caption); now 3 dp, so caption to tick matches caption to value
                // and 3 dp below as well (with -6 the tick sat 1.3 dp from the card's bottom edge on the LG G6 once it moved down).
                // final: a 2 dp push instead. Measured on the LG G6 from caption to the drawn tick against 9.0 (text) and
                // 9.5 (number) from caption to value, and from the tick to the card's bottom edge (6 dp padding): -3 dp gave 6.0 and
                // 2.8 to 3.8 dp; 0 gave 7.3 and 4.0 to 5.0 (the tick is the tallest thing on its line, so the line is its height)
                tp.topMargin = Ui.dp(c, 2);
                tp.bottomMargin = Ui.dp(c, 2);
                line.setClipChildren(false);
                setClipChildren(false);
                setClipToPadding(false);
                if (!cell.checkOnly) {
                    final LinearLayout tickLine = line;
                    final int extra = Ui.dp(c, 8);
                    tickLine.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
                        @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                            final android.graphics.Rect hit = new android.graphics.Rect();
                            tickBox.getHitRect(hit);
                            hit.top = 0;
                            hit.bottom = b - t;
                            hit.left = 0;
                            hit.right += extra;
                            tickLine.setTouchDelegate(new android.view.TouchDelegate(hit, tickBox));
                        }
                    });
                }
                line.addView(tickBox, tp);
                line.addView(valueText, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                addView(line, vp);
            } else {
                addView(valueText, vp);
            }
            setClickable(true);
            Ui.keys(this, p);
            final boolean checkOnly = cell.checkOnly && tickBox != null;   // a tap anywhere ticks or unticks it
            // a tick-only box has no pop-up, so its help was out of reach. As a number box shows its help
            // button while it is being typed in, a tick-only box shows it on its corner for a few seconds after a tap (a tap on it
            // opens the help); touch and hold opens the help at once (also TalkBack's "double-tap and hold").
            if (checkOnly && !help.isEmpty()) {
                corner = new CornerTools(this, valueText);
                corner.add(mini(c, p, "?", "Help: " + cell.caption, new View.OnClickListener() {
                    @Override public void onClick(View v) { showHelp(); }
                }));
                setOnLongClickListener(new View.OnLongClickListener() {
                    @Override public boolean onLongClick(View v) { showHelp(); return true; }
                });
            }
            // a choice box with help opens that help on touch and hold, as a tick-only box does; both
            // show the hold's fill sweeping across the box until the help opens
            if (!checkOnly && !help.isEmpty()) {
                setOnLongClickListener(new View.OnLongClickListener() {
                    @Override public boolean onLongClick(View v) { if (!dimmed) showHelp(); return true; }
                });
            }
            if (!help.isEmpty()) HoldFill.attach(this, p.accent, Ui.dp(c, Ui.CONTROL_RADIUS), new HoldFill.Armed() {
                @Override public boolean now() { return !dimmed; }
            });
            setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    if (dimmed) return;
                    if (checkOnly) tickBox.toggle();   // its listener shows the help button
                    else if (tickBox == null || tickBox.isChecked()) choose(owner);
                }
            });
        }
    }

    private static Drawable state(Context c, Palette p, boolean unused) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { android.R.attr.state_pressed }, Ui.box(c, p.tonalPressed, p.tonalPressed, 0, Ui.CONTROL_RADIUS));
        // "slightly more contrasting background colours between the interactive and non-interactive
        // boxes"): a hairline of the accent colour, faded into the fill, marks a box that can be changed; figures keep the flat tile
        // (the colour is Palette.editOutline(), 3:1 or more against the page in both themes, checked by PaletteHostTest)
        s.addState(new int[] {}, Ui.box(c, p.tonal, p.editOutline(), 1, Ui.CONTROL_RADIUS));
        return s;
    }

    String id() { return id; }


    /**
     * R1: the icons of a tapped box (help "?" and reset), drawn as an overlay: they sit on the box's top-right corner, half outside
     * it, on the window's top layer. They take no room in the box (no text moves, the box keeps its height), no row or scroll view
     * clips them, and a tap on them works. They follow the box while the page scrolls and hide when the box is out of view.
     */
    static final class CornerTools {
        private final View anchor;
        private final LinearLayout bar;
        private android.widget.FrameLayout root;
        private final android.view.ViewTreeObserver.OnPreDrawListener follow = new android.view.ViewTreeObserver.OnPreDrawListener() {
            @Override public boolean onPreDraw() { place(); return true; }
        };

        /** The box's value text field: the icons stay above its top edge (null = not known). */
        private final View value;

        CornerTools(View anchor) { this(anchor, null); }

        CornerTools(View anchor, View value) {
            this.anchor = anchor;
            this.value = value;
            bar = new LinearLayout(anchor.getContext());
            bar.setOrientation(LinearLayout.HORIZONTAL);
        }

        void add(View icon) { bar.addView(icon); }

        boolean isShowing() { return root != null; }

        void show() {
            if (root != null) return;
            View top = anchor.getRootView();
            if (!(top instanceof android.widget.FrameLayout)) return;
            if (bar.getParent() != null) ((ViewGroup) bar.getParent()).removeView(bar);   // hideLater() has not come to it yet
            root = (android.widget.FrameLayout) top;
            root.addView(bar, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.START));
            root.getViewTreeObserver().addOnPreDrawListener(follow);
            bar.setElevation(Ui.dp(anchor.getContext(), 8));
            place();
        }

        void hide() {
            if (root == null) return;
            if (root.getViewTreeObserver().isAlive()) root.getViewTreeObserver().removeOnPreDrawListener(follow);
            root.removeView(bar);
            root = null;
        }

        /**
         * the box leaves its window. When the whole page goes (the phone is turned), the root is just then going through its
         * children, and taking one out closed the app (NullPointerException in ViewGroup.dispatchDetachedFromWindow, seen on the LG G6): so a moment later.
         */
        void hideLater() {
            if (root == null) return;
            final android.widget.FrameLayout was = root;
            if (was.getViewTreeObserver().isAlive()) was.getViewTreeObserver().removeOnPreDrawListener(follow);
            root = null;
            bar.setVisibility(INVISIBLE);
            new android.os.Handler(android.os.Looper.getMainLooper()).post(new Runnable() { @Override public void run() { if (root == null) was.removeView(bar); } });
        }

        private void place() {
            if (root == null) return;
            android.graphics.Rect seen = new android.graphics.Rect();
            boolean visible = anchor.isShown() && anchor.getGlobalVisibleRect(seen);
            bar.setVisibility(visible ? VISIBLE : INVISIBLE);
            if (!visible) return;
            int[] a = new int[2], r = new int[2];
            anchor.getLocationInWindow(a);
            root.getLocationInWindow(r);
            bar.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            Context c = anchor.getContext();
            // the circle is centred on the box's top border (half outside, half inside), right-aligned with the box, and
            // never lower than the top of the value text (it may cover the caption, never the value); kept inside the window at the
            // left and right edges. The vertical rule is IconOverlayGeometry (host-tested).
            int inset = (Ui.dp(c, Ui.COMPACT_TOUCH) - Ui.dp(c, Ui.HELP_ICON)) / 2;   // the transparent touch margin around each circle
            int x = a[0] - r[0] + anchor.getWidth() - bar.getMeasuredWidth() + inset;
            x = Math.max(0, Math.min(x, root.getWidth() - bar.getMeasuredWidth()));
            bar.setTranslationX(x);
            int valueTop = IconOverlayGeometry.UNKNOWN;
            if (value != null) {
                int[] v = new int[2];
                value.getLocationInWindow(v);
                valueTop = v[1] - r[1];
            }
            bar.setTranslationY(IconOverlayGeometry.barTop(a[1] - r[1], valueTop, bar.getMeasuredHeight(), bar.getMeasuredHeight() - 2 * inset));
        }
    }

    @Override protected void onDetachedFromWindow() {
        if (corner != null) corner.hideLater();
        super.onDetachedFromWindow();
    }

    /** A small round help or reset icon: {@link Ui#HELP_ICON} dp to look at, {@link Ui#COMPACT_TOUCH} dp to touch. */
    static TextView mini(Context c, Palette p, String label, String description, View.OnClickListener click) {
        TextView t = Ui.text(c, p, label, Ui.LABEL, true, p.accentText);
        t.setGravity(Gravity.CENTER);
        t.setBackground(Ui.helpIconBackground(c, p.surface, p.outline));
        Ui.capToBox(t, Ui.HELP_ICON);
        t.setContentDescription(description);
        t.setOnClickListener(click);
        t.setLayoutParams(new LinearLayout.LayoutParams(Ui.dp(c, Ui.COMPACT_TOUCH), Ui.dp(c, Ui.COMPACT_TOUCH)));
        return t;
    }

    private boolean commonList;   // this number box has a list of common values (touch and hold)

    private void showHelp() {
        Ui.helpWindow(getContext(), title, commonList ? help + "\n\n" + CommonValues.HINT : help);
    }

    /** Typed text applied: brought into the range, shown, handed to the owner. */
    private void applyTyped(Owner owner) {
        String typed = valueNumber.getText().toString().trim();
        long v;
        try { v = Long.parseLong(typed); } catch (NumberFormatException e) { show(String.valueOf(owner.current(id))); return; }   // nothing usable typed: back to the real value
        applyValue(owner, v);
    }

    /** One value applied, typed or picked from the list of common values: brought into the range, shown, handed to the owner. */
    private void applyValue(Owner owner, long v) {
        // the range is held by the NumberBox's setRange only for scrubbing: clamp here for typing
        v = Math.max(rangeMin, Math.min(rangeMax, v));
        show(String.valueOf(v));
        owner.number(id, v);
    }

    /**
     * touch and hold on a number box opens the list of common values for it (the default marked, the value in
     * use marked when it is none of them), with "Custom..." last, which starts typing like a tap. A pick is applied as typing it
     * would be ({@link #applyValue}). Help and Reset are as in a choice box's list.
     */
    private void showCommon(final Owner owner) {
        final java.util.List<CommonValues.Entry> list = CommonValues.list(id, rangeMin, rangeMax, resetNumber, owner.current(id));
        if (list == null) return;
        final int n = list.size();
        String[] items = new String[n + 1];
        for (int i = 0; i < n; i++) items[i] = list.get(i).label;
        items[n] = UiWords.CUSTOM;
        int selected = CommonValues.indexOf(list, owner.current(id));
        Ui.wholeList(new AlertDialog.Builder(getContext())
                .setTitle(title)
                .setSingleChoiceItems(items, selected, new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        d.dismiss();
                        if (which < n) { applyValue(owner, list.get(which).value); return; }
                        valueNumber.typeNow();   // "Custom...": type it
                    }
                })
                .setNegativeButton("Cancel", null)
                .setNeutralButton(help.isEmpty() ? null : "Help", help.isEmpty() ? null : new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { showHelp(); }
                })
                .setPositiveButton(resetNumber >= 0 ? "Reset" : null, resetNumber < 0 ? null : new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { applyValue(owner, resetNumber); }
                })
                .show());
    }

    private long rangeMin, rangeMax = Long.MAX_VALUE;

    /** Sets the range (called by the page with every model; a build maximum can differ per phone). */
    void setRange(long min, long max) {
        rangeMin = min;
        rangeMax = max;
        if (valueNumber != null) valueNumber.setRange(min, max);
    }

    private void show(String s) {
        applying = true;
        if (!s.contentEquals(valueNumber.getText())) valueNumber.setText(s);
        applying = false;
        long n = -1;
        try { n = Long.parseLong(s.trim()); } catch (NumberFormatException e) { /* not a number: the usual colour */ }
        paintExtreme(org.midibottleneck.words.ExtremeValues.phoneTyped(id, n, rangeMin, rangeMax));   // follows a scrub live; (P3-3): a typed 0 is not orange
    }

    /** an extreme value's own text is orange (the box, its outline and its caption keep their colours). */
    private void paintExtreme(boolean extreme) {
        final int colour = pal.numberValueText(extreme);
        if (valueNumber.getCurrentTextColor() != colour) valueNumber.setTextColor(colour);
    }

    /** Takes a model cell: value, dimmed or not. A number being typed is left alone. */
    void bind(SynthTabModel.Cell cell) {
        setRange(cell.min, cell.max);
        if (isNumber) {
            if (!valueNumber.hasFocus()) { show(cell.value); paintExtreme(cell.extreme); }
        } else {
            if (!cell.value.equals(valueRaw)) setValue(cell.value);
            choices = cell.choices;   // always: the list can change while the value stays ("None" beside a new Sound buffer's times)
            chosen = SynthTabText.chosen(cell);
        }
        if (tickBox != null && tickBox.isChecked() != cell.ticked) { applying = true; tickBox.setChecked(cell.ticked); applying = false; }
        dimmed = cell.dim;
        if (tickBox != null && tickBox.isEnabled() == cell.dim) tickBox.setEnabled(!cell.dim);   // a greyed tick box cannot be ticked either
        if (!cell.note.contentEquals(noteText.getText())) noteText.setText(cell.note);
        final int noteVis = cell.note.isEmpty() ? GONE : VISIBLE;
        if (noteText.getVisibility() != noteVis) noteText.setVisibility(noteVis);
        setAlpha(cell.dim ? 0.55f : 1f);
    }

    private CheckBox tickBox;   // W4: the Wait limit's tick box (null for every other box)
    private boolean dimmed;   // a greyed box ignores touches until it is enabled again

    private boolean locked() { return SynthTabModel.ignoresTouch(dimmed, isNumber && valueNumber.hasFocus()); }

    private boolean hasTick;        // a tick box stands beside the value (known before the first setValue)
    private String valueRaw = "";   // a choice's value as the model gave it (the shown text has no-break spaces, see setValue)
    private int fullMinWidth;       // the width reserved for the longest value
    private String longestValue = "";
    private String[] mayShow;       // every value the box can show (null = not said)

    private void setValue(String raw) {
        valueRaw = raw;
        setContentDescription(SynthTabText.spoken(title, raw, checkOnlyBox, !help.isEmpty()));
        valueText.setText(StatUnits.boxValue(raw, hasTick));
        valueText.requestLayout();   // Android skips the new measuring when the line count stays the same, and onMeasure makes a wide value fit ("200 m" / "s" at large text)
    }

    /** a box that is narrower than its longest value (a narrow phone) reserves what it has and wraps the value at its last bracket instead of cutting it. */
    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        if (valueText != null && fullMinWidth > 0 && View.MeasureSpec.getMode(widthSpec) != View.MeasureSpec.UNSPECIFIED) {
            final int inner = Math.max(0, View.MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight());
            final int beside = tickWidth();
            int want = Math.min(fullMinWidth, Math.max(0, inner - beside));
            if (valueText.getMinimumWidth() != want) { valueText.setMinWidth(want); valueText.setMinimumWidth(want); }
            // a word of the value that is wider than the box ("(default)" beside the Wait limit's tick box) is made
            // smaller until it fits, instead of being cut ("2 s (de-")
            if (valueBasePx < 0) valueBasePx = valueText.getTextSize();
            fitPaint.set(valueText.getPaint());
            final float size = PairFit.boxValueSize(valueBasePx, Ui.normalPx(this, valueBasePx), inner - beside, valueText.getLetterSpacing(), valueWidth);
            if (Math.abs(size - valueText.getTextSize()) > 0.4f) valueText.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, size);
        }
        super.onMeasure(widthSpec, heightSpec);
    }

    private float valueBasePx = -1;
    private final android.graphics.Paint fitPaint = new android.graphics.Paint();
    private final PairFit.WidthAt valueWidth = new PairFit.WidthAt() {   // the value's widest word at a size (fitPaint holds the value's own font)
        @Override public float of(float px) { fitPaint.setTextSize(px); return FitText.widestPiece(valueText.getText(), fitPaint); }
    };

    /** The width the tick box takes beside the value (0 for a box without one). */
    private int tickWidth() {
        if (tickBox == null) return 0;
        if (tickBox.getMeasuredWidth() == 0) tickBox.measure(View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED), View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        return tickBox.getMeasuredWidth();
    }

    /**
     * the narrowest this box can be without cutting a word: its caption's widest word, or the widest word of its
     * longest value (with the tick box beside it), whichever is wider, plus its padding. Used by {@link FairShare}.
     */
    int leastWidth() {
        float w = 0;
        for (String word : CaptionFit.words(Look.caps(caption.getText().toString()))) w = Math.max(w, caption.getPaint().measureText(word));
        if (valueText != null) {
            fitPaint.set(valueText.getPaint());
            if (valueBasePx > 0) fitPaint.setTextSize(valueBasePx);
            w = Math.max(w, tickWidth() + Math.max(FitText.widestPiece(StatUnits.boxValue(longestValue, hasTick), fitPaint),
                    FitText.widestPiece(valueText.getText(), fitPaint)));
        } else if (valueNumber != null) {
            w = Math.max(w, valueNumber.getMinimumWidth());
        }
        return (int) Math.ceil(w) + getPaddingLeft() + getPaddingRight();
    }

    /**
     * the width this box wants: its caption on one line, or its longest value on one line (with the tick box beside
     * it), whichever is wider, plus its padding; what it took before when there was room. Used by {@link FairShare}.
     */
    int wantWidth() {
        float w = caption.getPaint().measureText(Look.caps(caption.getText().toString()));
        if (valueText != null) {
            fitPaint.set(valueText.getPaint());
            if (valueBasePx > 0) fitPaint.setTextSize(valueBasePx);
            w = Math.max(w, tickWidth() + Math.max(fullMinWidth, fitPaint.measureText(valueText.getText().toString())));
        }
        else if (valueNumber != null) w = Math.max(w, valueNumber.getMinimumWidth());
        return (int) Math.ceil(w) + getPaddingLeft() + getPaddingRight();
    }

    /**
     * the narrowest width at which the caption takes at most two lines (it wraps only at spaces, like the captions
     * beside it), plus the padding.
     */
    int captionTwoLines() {
        final String[] words = CaptionFit.words(Look.caps(caption.getText().toString()));
        final android.graphics.Paint paint = caption.getPaint();
        float best = paint.measureText(join(words, 0, words.length));
        for (int i = 1; i < words.length; i++) best = Math.min(best, Math.max(paint.measureText(join(words, 0, i)), paint.measureText(join(words, i, words.length))));
        return (int) Math.ceil(best + caption.getLetterSpacing() * caption.getTextSize() + 2) + getPaddingLeft() + getPaddingRight();
    }

    /**
     * the width in which this box shows every value it can have with no word cut (a value may wrap where
     * {@link StatUnits#boxValue} lets it), its caption on at most two lines and its small note on one; -1 = the box does not say its values.
     */
    int steadyWidth() {
        if (mayShow == null || valueText == null) return -1;
        fitPaint.set(valueText.getPaint());
        if (valueBasePx > 0) fitPaint.setTextSize(valueBasePx);
        float w = tickWidth() + FairShare.widestPiece(mayShow, hasTick, new FairShare.Width() {
            @Override public float of(CharSequence text) { return fitPaint.measureText(text, 0, text.length()); }
        });
        if (noteText.getVisibility() != GONE) w = Math.max(w, noteText.getPaint().measureText(noteText.getText().toString()));
        return Math.max(captionTwoLines(), (int) Math.ceil(w) + 2 + getPaddingLeft() + getPaddingRight());
    }

    /** the width a setting asks of the page's grid: its value on one line, its caption on at most two lines. */
    int gridWidth() {
        int w = captionTwoLines();
        if (valueText != null) {
            fitPaint.set(valueText.getPaint());
            if (valueBasePx > 0) fitPaint.setTextSize(valueBasePx);
            w = Math.max(w, (int) Math.ceil(tickWidth() + Math.max(fullMinWidth, fitPaint.measureText(valueText.getText().toString()))) + getPaddingLeft() + getPaddingRight());
        } else if (valueNumber != null) {
            w = Math.max(w, valueNumber.getMinimumWidth() + getPaddingLeft() + getPaddingRight());
        }
        return w;
    }

    private static String join(String[] words, int from, int to) {
        final StringBuilder b = new StringBuilder();
        for (int i = from; i < to; i++) { if (i > from) b.append(' '); b.append(words[i]); }
        return b.toString();
    }

    private void choose(final Owner owner) {
        if (choices == null) return;
        Ui.wholeList(new AlertDialog.Builder(getContext())
                .setTitle(title)
                .setSingleChoiceItems(choices, chosen, new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        d.dismiss();
                        if (SynthTabText.shownAtOnce(choices[which])) { chosen = which; setValue(SynthTabText.plain(choices[which])); }
                        owner.choice(id, which);
                    }
                })
                .setNegativeButton("Cancel", null)
                .setNeutralButton(help.isEmpty() ? null : "Help", help.isEmpty() ? null : new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { showHelp(); }
                })
                .setPositiveButton(resetChoice >= 0 && resetChoice < choices.length ? "Reset" : null, resetChoice < 0 ? null : new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { chosen = resetChoice; setValue(SynthTabText.plain(choices[resetChoice])); owner.choice(id, resetChoice); }
                })
                .show());
    }

    // ---- the caption is part of the touch area: a touch on it goes to the number box (unless that is being typed in)

    @Override public boolean onInterceptTouchEvent(MotionEvent ev) {
        return locked() || (isNumber && !valueNumber.hasFocus());
    }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        if (locked()) return true;   // greyed: swallow the touch, nothing opens or changes
        if (isNumber && !valueNumber.hasFocus()) {
            MotionEvent copy = MotionEvent.obtain(ev);
            copy.offsetLocation(-valueNumber.getLeft(), -valueNumber.getTop());
            boolean used = valueNumber.onTouchEvent(copy);
            copy.recycle();
            return used;
        }
        return super.onTouchEvent(ev);
    }
}
