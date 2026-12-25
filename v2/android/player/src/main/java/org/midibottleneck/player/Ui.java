package org.midibottleneck.player;

import android.app.Activity;
import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.view.View;
import android.view.Window;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.ProgressBar;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;

/**
 * The player's design system in code, next to {@link Palette}: spacing on an 8 dp grid (4 dp half step), corner radii, text
 * sizes, and helpers that dress plain framework views (no AndroidX, no Material library) with the palette, including their
 * pressed, focused and disabled states. Used by MainActivity, HelpActivity and SynthSettingsActivity; the app-wide theme in res/values/styles.xml
 * carries the same colours for every other screen.
 */
final class Ui {
    private Ui() { }

    // ---- spacing (dp)
    static final int HALF = 4, S1 = 8, S2 = 16, S3 = 24;
    /** The id of a page's scroll box. Android keeps the place in a page over a turn of the phone only for a view with an id. */
    static final int SCROLL_ID = 1;
    // ---- shapes (dp)
    static final int CARD_RADIUS = 12, CONTROL_RADIUS = 8;
    static final int TOUCH = 48;                 // minimum touch target
    // ---- text (sp)
    static final float TITLE = 20, HEADING = 16, BODY = 16, LABEL = 14, VALUE = 15, DETAIL = 13, CAPTION = 12;

    /**
     * a choice window whose list shows every row when the screen has room. On the LG G6 at text size 1.3 Android gave
     * the list the height of three one-line rows while one choice took two lines, so the third choice was cut. The list gets the height
     * its rows need, at most what the window can grow by; a longer list still scrolls. Android opens such a list with the chosen row at
     * its top, so nothing showed that there are choices above it: once, at the opening, the row above comes into sight.
     */
    static android.app.AlertDialog wholeList(final android.app.AlertDialog d) {
        final android.widget.ListView list = d.getListView();
        if (list != null) list.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            private boolean placed;
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                list.post(new Runnable() { @Override public void run() { if (fitList(d, list) && !placed) { placed = true; showRowAbove(list); } } });
            }
        });
        return d;
    }

    /** True when the list has the height it keeps; false while it cannot be measured or a new height was just set. */
    private static boolean fitList(android.app.AlertDialog d, android.widget.ListView list) {
        final Window w = d.getWindow();
        final android.widget.ListAdapter rows = list.getAdapter();
        if (w == null || rows == null || !d.isShowing() || list.getWidth() <= 0) return false;
        final android.graphics.Rect screen = new android.graphics.Rect();
        w.getDecorView().getWindowVisibleDisplayFrame(screen);
        final int room = screen.height() - (w.getDecorView().getHeight() - ((View) list.getParent()).getHeight());   // the rest: title, buttons, edge
        if (room <= 0) return false;
        int need = list.getPaddingTop() + list.getPaddingBottom() + list.getDividerHeight() * Math.max(0, rows.getCount() - 1);
        for (int i = 0; i < rows.getCount() && need < room; i++) {   // a list of thousands stops at the first screenful
            need += rowHeight(list, i);
        }
        final int want = Math.min(need, room);
        if (list.getLayoutParams().height == want || (list.getLayoutParams().height < 0 && want <= list.getHeight())) return true;
        list.getLayoutParams().height = want;
        list.requestLayout();
        return false;
    }

    private static int rowHeight(android.widget.ListView list, int i) {
        final View row = list.getAdapter().getView(i, null, list);
        row.setLayoutDirection(list.getLayoutDirection());   // a row outside the window leaves its round button out of its width until it has a direction, and measures one line too few
        row.measure(View.MeasureSpec.makeMeasureSpec(list.getWidth() - list.getPaddingLeft() - list.getPaddingRight(), View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        return Math.max(row.getMeasuredHeight(), row.getMinimumHeight());
    }

    private static void showRowAbove(android.widget.ListView list) {
        final int chosen = list.getCheckedItemPosition();
        if (chosen <= 0 || chosen >= list.getCount()) return;
        final int at = list.getFirstVisiblePosition();
        if (at < chosen && list.getChildAt(chosen - at) != null && list.getChildAt(chosen - at).getBottom() <= list.getHeight() - list.getPaddingBottom()) return;   // already so
        list.setSelectionFromTop(chosen, ScrollFit.belowRowAbove(rowHeight(list, chosen - 1) + list.getDividerHeight(), rowHeight(list, chosen),
                list.getHeight() - list.getPaddingTop() - list.getPaddingBottom()));
    }

    /** A window with a title, some text and OK: what a "?" opens (the same window as the Synth app's). */
    static void helpWindow(Context c, String title, String text) {
        wholeWords(new android.app.AlertDialog.Builder(c).setTitle(title).setMessage(text).setPositiveButton(android.R.string.ok, null).show());
    }

    /** A window that is on the screen: its title is never cut off with dots and its words are not split at a line's end (large text). */
    static void wholeWords(android.app.Dialog d) {
        TextView title = (TextView) d.findViewById(d.getContext().getResources().getIdentifier("alertTitle", "id", "android"));
        if (title != null) { title.setSingleLine(false); title.setMaxLines(6); title.setEllipsize(null); }
        TextView words = (TextView) d.findViewById(android.R.id.message);
        if (words != null) words.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);
    }

    static int dp(Context c, float v) { return Math.round(v * c.getResources().getDisplayMetrics().density); }

    /** The palette for the system's current light or dark setting. */
    static Palette palette(Context c) {
        int night = c.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK;
        return Palette.of(night == Configuration.UI_MODE_NIGHT_YES);
    }

    static ColorStateList colors(int normal, int disabled) {
        return new ColorStateList(new int[][] { { -android.R.attr.state_enabled }, {} }, new int[] { disabled, normal });
    }

    static GradientDrawable box(Context c, int fill, int stroke, float strokeDp, float radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(dp(c, radiusDp));
        if (strokeDp > 0) g.setStroke(Math.max(1, dp(c, strokeDp)), stroke);
        return g;
    }

    /** Section card: surface colour, hairline outline, large corners. */
    static Drawable card(Context c, Palette p) { return box(c, p.surface, p.outline, 1, CARD_RADIUS); }

    /** Cell of the statistics: a quiet tile inside a card. */
    static Drawable tile(Context c, Palette p) { return box(c, p.tile, p.tile, 0, CONTROL_RADIUS); }

    /**
     * A view with a tap of its own that keys must reach too: from Android 8 every clickable view takes the focus and
     * shows it; Android 6 and 7 do neither by themselves.
     */
    static void keys(View v, Palette p) {
        v.setFocusable(true);
        if (android.os.Build.VERSION.SDK_INT >= 26) return;
        android.graphics.drawable.StateListDrawable s = new android.graphics.drawable.StateListDrawable();
        s.addState(new int[] { android.R.attr.state_focused }, box(v.getContext(), 0, p.accent, 2, CONTROL_RADIUS));
        v.setForeground(s);
    }

    // ---- text
    static TextView text(Context c, Palette p, String s, float sp, boolean bold, int color) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        noHyphens(t);
        return t;
    }

    /**
     * text wraps only at spaces, never with an added hyphen. Android 6 to 9 hyphenate by default (the G6 showed
     * "OUT-PUT" and "2 s (de-"); Android 10 and later do not, so this gives every phone the same wrapping.
     */
    static void noHyphens(TextView t) {
        t.setHyphenationFrequency(android.text.Layout.HYPHENATION_FREQUENCY_NONE);
    }

    // ---- buttons
    /** Primary: filled with the accent colour. Secondary (primary == false): tonal fill with accent-coloured text. */
    static void button(Button b, Palette p, boolean primary) {
        Context c = b.getContext();
        int fill = primary ? p.accent : p.tonal, pressed = primary ? p.accentPressed : p.tonalPressed;
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { -android.R.attr.state_enabled }, box(c, p.disabledFill, p.outline, 1, CONTROL_RADIUS));
        s.addState(new int[] { android.R.attr.state_pressed }, box(c, pressed, pressed, 0, CONTROL_RADIUS));
        s.addState(new int[] { android.R.attr.state_focused }, box(c, fill, primary ? p.onAccent : p.accentText, 2, CONTROL_RADIUS));
        s.addState(new int[] {}, box(c, fill, fill, 0, CONTROL_RADIUS));
        b.setBackground(s);
        b.setTextColor(colors(primary ? p.onAccent : p.accentText, p.disabledText));
        b.setAllCaps(false);
        b.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        b.setStateListAnimator(null);
        b.setElevation(0);
        b.setMinHeight(dp(c, TOUCH));
        b.setMinimumHeight(dp(c, TOUCH));
        b.setMinWidth(dp(c, TOUCH));
        b.setMinimumWidth(dp(c, TOUCH));
        b.setPadding(dp(c, S2), 0, dp(c, S2), 0);
    }

    /** Compact controls of the main screen: never lower than this (dp), and a little less padding than the 48 dp controls. */
    static final int COMPACT_TOUCH = 40;

    /** the least height (dp) of every page's heading; a larger text size makes it taller by itself. */
    static final int HEADING_BAR = 44;

    /**
     * R1: the one size (dp) of every "?" and reset icon you can see: the ones beside menu options and the ones that appear on a tapped
     * box. Halfway between the old tapped-box icon (32 dp) and the old menu-option "?" (40 dp). The finger target stays
     * {@link #COMPACT_TOUCH} (the icon sits in a slot of that size, so a tap just outside the round edge still counts).
     */
    static final int HELP_ICON = 36;

    /** A round icon background of {@link #HELP_ICON} dp drawn inside a {@link #COMPACT_TOUCH} dp view. */
    static Drawable helpIconBackground(Context c, int fill, int stroke) {
        int inset = dp(c, (COMPACT_TOUCH - HELP_ICON) / 2f);
        return new android.graphics.drawable.InsetDrawable(box(c, fill, stroke, 1, HELP_ICON / 2f), inset);
    }

    /**
     * A menu option's "?" button at the shared {@link #HELP_ICON} size, held in a {@link #COMPACT_TOUCH} dp slot (the slot forwards a tap
     * to the button). Add the returned slot to the row instead of the button.
     */
    static android.widget.FrameLayout helpSlot(final Button b) {
        Context c = b.getContext();
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(0, 0, 0, 0);
        capToBox(b, HELP_ICON);
        android.widget.FrameLayout slot = new android.widget.FrameLayout(c);
        slot.addView(b, new android.widget.FrameLayout.LayoutParams(dp(c, HELP_ICON), dp(c, HELP_ICON), android.view.Gravity.CENTER));
        slot.setLayoutParams(new android.widget.LinearLayout.LayoutParams(dp(c, COMPACT_TOUCH), dp(c, COMPACT_TOUCH)));
        slot.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { b.performClick(); } });
        // the slot only makes the finger's target larger. Android 8 and later let Tab stop on everything that can be tapped, so it
        // stopped on this empty frame before the button; a screen reader did too. Both go to the button inside.
        slot.setFocusable(false);
        slot.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return slot;
    }

    /** {@link #button} with a 40 dp height, 12 dp side padding and 14 sp text (the main screen's tabs). */
    static void compactButton(Button b, Palette p, boolean primary) {
        Context c = b.getContext();
        button(b, p, primary);
        b.setMinHeight(dp(c, COMPACT_TOUCH));
        b.setMinimumHeight(dp(c, COMPACT_TOUCH));
        b.setMinWidth(dp(c, COMPACT_TOUCH));
        b.setMinimumWidth(dp(c, COMPACT_TOUCH));
        b.setPadding(dp(c, 12), 0, dp(c, 12), 0);
        b.setTextSize(LABEL);
        noHyphens(b);
    }

    /** what a text of {@code px} pixels measures at the phone's normal font size. */
    static float normalPx(View v, float px) { return px / Math.max(1f, v.getResources().getConfiguration().fontScale); }

    /** true when the phone is set to texts so large that a row of a phone's width has no room for its parts beside each other. */
    static boolean hugeText(Context c) { return c.getResources().getConfiguration().fontScale > 1.3f; }

    /**
     * a sign or short word in a box of a fixed size ("?", "+", "CLIP"): its text grows with the phone's font size only as far
     * as the box can show it whole (at twice the size a "?" was cut down to a stroke). Unchanged at the normal font size.
     */
    static void capToBox(TextView t, int boxDp) {
        final float most = dp(t.getContext(), boxDp) / 1.34f;   // a line with its font padding is about 1.33 times the text size
        if (t.getTextSize() > most) t.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, most);
    }

    // ---- fields
    static void edit(EditText e, Palette p) {
        Context c = e.getContext();
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { -android.R.attr.state_enabled }, box(c, p.disabledFill, p.outline, 1, CONTROL_RADIUS));
        s.addState(new int[] { android.R.attr.state_focused }, box(c, p.surface, p.accent, 2, CONTROL_RADIUS));
        s.addState(new int[] {}, box(c, p.surface, p.inputBorder, 1, CONTROL_RADIUS));
        e.setBackground(s);
        e.setTextColor(colors(p.text, p.disabledText));
        e.setHighlightColor(0x663D7FBF);
        e.setMinHeight(dp(c, TOUCH));
        e.setMinimumHeight(dp(c, TOUCH));
        e.setPadding(dp(c, 12), dp(c, S1), dp(c, 12), dp(c, S1));
    }

    static void checkBox(CheckBox cb, Palette p) {
        cb.setButtonTintList(new ColorStateList(
                new int[][] { { -android.R.attr.state_enabled }, { android.R.attr.state_checked }, {} },
                new int[] { p.disabledText, p.accent, p.textSecondary }));
        cb.setTextColor(colors(p.text, p.disabledText));
        cb.setMinHeight(dp(cb.getContext(), TOUCH));
        cb.setMinimumHeight(dp(cb.getContext(), TOUCH));
    }

    /** a radio button in the same colours and touch size as {@link #checkBox}. */
    static void radioButton(android.widget.RadioButton rb, Palette p) {
        rb.setButtonTintList(new ColorStateList(
                new int[][] { { -android.R.attr.state_enabled }, { android.R.attr.state_checked }, {} },
                new int[] { p.disabledText, p.accent, p.textSecondary }));
        rb.setTextColor(colors(p.text, p.disabledText));
        rb.setMinHeight(dp(rb.getContext(), TOUCH));
        rb.setMinimumHeight(dp(rb.getContext(), TOUCH));
    }

    static void seekBar(SeekBar s, Palette p) {
        s.setProgressTintList(colors(p.accent, p.disabledText));
        s.setProgressBackgroundTintList(ColorStateList.valueOf(p.track));
        s.setThumbTintList(colors(p.accent, p.disabledText));
    }

    static void progress(ProgressBar bar, Palette p) {
        bar.setProgressTintList(ColorStateList.valueOf(p.accent));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(p.track));
    }

    /** Spinner as a rounded field with a chevron (the framework's own arrow background is replaced). */
    static void spinner(Spinner sp, Palette p) {
        Context c = sp.getContext();
        sp.setBackground(new SpinnerBackground(c, p));
        sp.setPadding(dp(c, 12), 0, dp(c, 36), 0);
        sp.setMinimumHeight(dp(c, TOUCH));
    }

    /** {@link #spinner} at 40 dp with less side padding (the main screen's drop-downs; items from {@link #compactAdapter}). */
    static void compactSpinner(Spinner sp, Palette p) {
        Context c = sp.getContext();
        spinner(sp, p);
        sp.setPadding(dp(c, 10), dp(c, 2), dp(c, 32), dp(c, 2));   // the top and bottom room shows only when a value needs two lines
        sp.setMinimumHeight(dp(c, COMPACT_TOUCH));
    }

    /** Items of a spinner in the palette's text colour (the drop-down list keeps the theme's own popup colours). */
    static ArrayAdapter<String> adapter(final Context c, String[] items, final Palette p) { return adapter(c, items, p, BODY, 1); }

    /** {@link #adapter} at 15 sp (the compact spinners); a value wider than its box takes a second line instead of "...". */
    static ArrayAdapter<String> compactAdapter(final Context c, String[] items, final Palette p) { return adapter(c, items, p, VALUE, 2); }

    private static ArrayAdapter<String> adapter(final Context c, String[] items, final Palette p, final float size, final int lines) {
        return new ArrayAdapter<String>(c, android.R.layout.simple_spinner_item, items) {
            @Override public View getView(int position, View convertView, android.view.ViewGroup parent) {
                TextView t = (TextView) super.getView(position, convertView, parent);
                t.setTextColor(p.shownValueText(parent == null || parent.isEnabled()));   // greyed while the box is turned off (the drop-down list uses getDropDownView)
                t.setTextSize(size);
                t.setPadding(0, 0, 0, 0);
                t.setSingleLine(lines == 1);
                t.setMaxLines(lines);
                t.setEllipsize(android.text.TextUtils.TruncateAt.END);
                return t;
            }
            @Override public View getDropDownView(int position, View convertView, android.view.ViewGroup parent) {
                TextView t = (TextView) super.getDropDownView(position, convertView, parent);
                t.setTextSize(BODY);
                t.setMinHeight(dp(c, TOUCH));
                t.setGravity(android.view.Gravity.CENTER_VERTICAL);
                return t;
            }
        };
    }

    // ---- system bars
    /**
     * For a page that builds itself again with recreate(): call it first in onCreate, before the content is set. Android 15 and
     * later draw the page behind the bars, but recreate() keeps the old window, and some versions put the older rule (the page lies
     * inside the bars) back on it: the strip behind the white status signs then showed the light page colour.
     * Once the content is set Android ignores this call. Android 14 and older: nothing changes.
     */
    static void behindBars(Activity a) {
        if (Build.VERSION.SDK_INT >= 35) a.getWindow().setDecorFitsSystemWindows(false);
    }

    /** Status and navigation bar colours (before Android 15; later versions draw the app behind them) and icon contrast. */
    static void systemBars(Activity a, Palette p, int navColor) {
        try {
            Window w = a.getWindow();
            w.setStatusBarColor(p.bar);
            w.setNavigationBarColor(navColor);
            boolean navLight = Palette.luminance(navColor) > 0.4;
            if (Build.VERSION.SDK_INT >= 30) {
                android.view.WindowInsetsController ic = w.getInsetsController();
                if (ic != null) {
                    ic.setSystemBarsAppearance(0, android.view.WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS);   // bar is dark
                    ic.setSystemBarsAppearance(navLight ? android.view.WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS : 0,
                            android.view.WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
                }
            } else {
                View d = w.getDecorView();
                int f = d.getSystemUiVisibility() & ~View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR;
                if (Build.VERSION.SDK_INT >= 26) f = navLight ? (f | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR) : (f & ~View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
                d.setSystemUiVisibility(f);
            }
        } catch (RuntimeException ignored) { }
    }

    /** Rounded outlined field background with a chevron on the right; follows the enabled state. */
    private static final class SpinnerBackground extends Drawable {
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
                chevron = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float radius, stroke, density;
        private final Palette p;
        private boolean enabled = true, pressed;

        SpinnerBackground(Context c, Palette p) {
            this.p = p;
            density = c.getResources().getDisplayMetrics().density;
            radius = CONTROL_RADIUS * density;
            stroke = Math.max(1f, density);
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeWidth(stroke);
            chevron.setStyle(Paint.Style.STROKE);
            chevron.setStrokeWidth(2 * density);
            chevron.setStrokeCap(Paint.Cap.ROUND);
            chevron.setStrokeJoin(Paint.Join.ROUND);
        }

        @Override public boolean isStateful() { return true; }

        @Override protected boolean onStateChange(int[] state) {
            boolean en = false, pr = false;
            for (int s : state) {
                if (s == android.R.attr.state_enabled) en = true;
                if (s == android.R.attr.state_pressed) pr = true;
            }
            boolean changed = en != enabled || pr != pressed;
            enabled = en;
            pressed = pr;
            if (changed) invalidateSelf();
            return changed;
        }

        @Override public void draw(Canvas canvas) {
            Rect r = getBounds();
            RectF box = new RectF(r.left + stroke / 2, r.top + stroke / 2, r.right - stroke / 2, r.bottom - stroke / 2);
            fill.setColor(!enabled ? p.disabledFill : pressed ? p.tile : p.surface);
            canvas.drawRoundRect(box, radius, radius, fill);
            line.setColor(enabled ? p.inputBorder : p.outline);
            canvas.drawRoundRect(box, radius, radius, line);
            chevron.setColor(enabled ? p.textSecondary : p.disabledText);
            float cx = r.right - 20 * density, cy = r.centerY(), w = 5 * density, h = 2.5f * density;
            Path path = new Path();
            path.moveTo(cx - w, cy - h);
            path.lineTo(cx, cy + h);
            path.lineTo(cx + w, cy - h);
            canvas.drawPath(path, chevron);
        }

        @Override public void setAlpha(int alpha) { }
        @Override public void setColorFilter(ColorFilter cf) { }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
