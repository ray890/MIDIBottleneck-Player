package org.midibottleneck.player;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

/**
 * Small building blocks of design option F ("Pro console"), next to {@link Ui} (which stays as it is for the pages that have
 * not been restyled): section captions in small accent capitals, tile captions, the flat value-on-the-right spinner of the
 * Synth settings list, and the switch of the Pages sheet.
 */
final class Look {
    private Look() { }

    /** Section caption: accent colour, small bold capitals with a little letter spacing. */
    static TextView caption(Context c, Palette p, String s) {
        TextView t = Ui.text(c, p, s, 13, true, p.accentText);
        t.setAllCaps(true);
        t.setLetterSpacing(0.06f);
        return t;
    }

    /**
     * a caption in capitals, with the unit "µs" kept as written. Android's own capitals turn "µ" into the Greek
     * capital "Μ", so "Steady step (µs)" (the user's caption, 12:12 AM 12-14) would read "STEADY STEP (ΜS)".
     */
    static String caps(String s) {
        if (s == null) return null;
        final String[] parts = s.split("\u00B5s", -1);
        final StringBuilder b = new StringBuilder(s.length());
        for (int i = 0; i < parts.length; i++) {
            if (i > 0) b.append("\u00B5s");
            b.append(parts[i].toUpperCase(java.util.Locale.getDefault()));
        }
        return b.toString();
    }

    static final android.text.method.TransformationMethod CAPS = new android.text.method.TransformationMethod() {
        @Override public CharSequence getTransformation(CharSequence source, View view) { return source == null ? null : caps(source.toString()); }
        @Override public void onFocusChanged(View view, CharSequence sourceText, boolean focused, int direction, android.graphics.Rect previouslyFocusedRect) { }
    };

    /** Caption of a statistics tile: small secondary capitals. */
    static void tileCaption(TextView t) {
        t.setTransformationMethod(CAPS);
        t.setLetterSpacing(0.04f);
        t.setTextSize(11);
        fitWords(t);
    }

    /**
     * (project decision of 12-14KEEP AUDIO BLOCKS ON | TIME" it could be "KEEP EACH AUDIO | BLOCKS ON TIME""): a synth-tab card caption that
     * needs two lines breaks where the lines are closest to equal, and only between words (Android 6 to 9 hyphenate by default;
     * the LG G6 showed "SOUND-ING" and "NO VARI-ATION"). EditableValueBox.captionTwoLines() asks the grid for the width of the
     * same most-equal break.
     */
    static void balancedCaption(TextView t) {
        t.setBreakStrategy(android.text.Layout.BREAK_STRATEGY_BALANCED);
        Ui.noHyphens(t);
    }

    /**
     * The caption wraps only at spaces: when one word is wider than the box, the text gets smaller until the word fits (CaptionFit).
     * The size the caller asked for is remembered and comes back when the box is wide enough again.
     */
    static void fitWords(final TextView t) {
        t.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            private float wanted = -1;
            private boolean busy;
            @Override public void onLayoutChange(View v, int l, int tp, int r, int b, int ol, int ot, int or, int ob) {
                if (busy) return;
                float avail = (r - l) - t.getPaddingLeft() - t.getPaddingRight();
                if (avail <= 0) return;
                float current = t.getTextSize();
                if (wanted < 0 || Math.abs(current - wanted) > 0.5f && Math.abs(current - lastSet) > 0.5f) wanted = current;   // the caller changed the size
                // the words as they are shown. A one-line caption (setSingleLine) loses its capitals, and measuring
                // "LEVEL" against the room of "Level" shrank the level meter's "Level" and "Peak" below "Clipped blocks"
                final android.text.method.TransformationMethod tm = t.getTransformationMethod();
                final CharSequence shown = tm != null ? tm.getTransformation(t.getText(), t) : t.getText();
                final String[] words = CaptionFit.words(shown.toString());
                // a word exactly as wide as the box still broke ("STOLE" / "N"): the letter spacing after the last letter
                // and rounding are not in the measured width, so the word must fit with a margin (the spacing plus 2 pixels)
                // (not for a one-line caption: it never wraps, and its box is as wide as its text, so a margin would shrink it)
                final float margin = t.getMaxLines() == 1 ? 0f : t.getLetterSpacing() * wanted + 2f;
                float target = CaptionFit.size(wanted, margin, avail, new CaptionFit.Measure() {
                    @Override public float at(float size) {
                        t.getPaint().setTextSize(size);
                        float longest = 0;
                        for (String w : words) longest = Math.max(longest, t.getPaint().measureText(w));
                        return longest;
                    }
                });
                t.getPaint().setTextSize(current);
                if (Math.abs(target - current) > 0.5f) {
                    busy = true;
                    lastSet = target;
                    t.setTextSize(android.util.TypedValue.COMPLEX_UNIT_PX, target);
                    busy = false;
                }
            }
            private float lastSet = -1;
        });
    }

    /** One-pixel divider line. */
    static View divider(Context c, Palette p) {
        View v = new View(c);
        v.setBackgroundColor(p.outline);
        v.setLayoutParams(new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Ui.dp(c, 1))));
        return v;
    }

    /** A switch in the palette: accent knob on its pale track when on, a quiet grey look when off. */
    static void switchStyle(Switch s, Palette p) {
        // Android draws the track at 30 % of its colour: a dark knob on it made "on" harder to see than "off", so the knob has the accent.
        // The track is drawn in every state, also while the switch is locked (during playback): its right and left ends are then
        // the same on every row, and a thumb at the left or the right end reads as off or on, not as a different alignment.
        int[][] states = { { -android.R.attr.state_enabled, android.R.attr.state_checked }, { -android.R.attr.state_enabled },
                { android.R.attr.state_checked }, {} };
        s.setThumbTintList(new ColorStateList(states, new int[] { ClipMeterView.blend(p.accent, p.surface, 0.7f), p.disabledText, p.accent, p.textSecondary }));
        s.setTrackTintList(new ColorStateList(states, new int[] { ClipMeterView.blend(p.accent, p.surface, 0.4f),
                ClipMeterView.blend(p.inputBorder, p.surface, 0.5f), p.accent, ClipMeterView.blend(p.inputBorder, p.surface, 0.55f) }));
        s.setTextColor(Ui.colors(p.text, p.disabledText));
        s.setMinHeight(Ui.dp(s.getContext(), Ui.TOUCH));
        s.setMinimumHeight(Ui.dp(s.getContext(), Ui.TOUCH));
    }

    /** A spinner that shows only its value (accent colour) and a chevron: for rows with the title on the left. */
    static void flatSpinner(Spinner sp, Palette p) {
        Context c = sp.getContext();
        sp.setBackground(new Chevron(c, p));
        sp.setPadding(0, 0, Ui.dp(c, 28), 0);
        sp.setMinimumHeight(Ui.dp(c, Ui.TOUCH));
        sp.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
    }

    /** Items of a flat spinner: accent-coloured, right aligned, one line (the drop-down list keeps the theme's colours). */
    static ArrayAdapter<String> flatAdapter(final Context c, String[] items, final Palette p) {
        return new ArrayAdapter<String>(c, android.R.layout.simple_spinner_item, items) {
            @Override public View getView(int position, View convertView, ViewGroup parent) {
                TextView t = (TextView) super.getView(position, convertView, parent);
                t.setTextColor(p.accentText);
                t.setTextSize(Ui.BODY);
                t.setPadding(0, 0, 0, 0);
                t.setSingleLine(true);
                t.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
                t.setEllipsize(android.text.TextUtils.TruncateAt.END);
                return t;
            }
            @Override public View getDropDownView(int position, View convertView, ViewGroup parent) {
                TextView t = (TextView) super.getDropDownView(position, convertView, parent);
                t.setTextSize(Ui.BODY);
                t.setMinHeight(Ui.dp(c, Ui.TOUCH));
                t.setGravity(Gravity.CENTER_VERTICAL);
                return t;
            }
        };
    }

    /** Draws only a chevron at the right end (no frame); dimmed when disabled. */
    private static final class Chevron extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Palette p;
        private final float density;
        private boolean enabled = true;

        Chevron(Context c, Palette p) {
            this.p = p;
            density = c.getResources().getDisplayMetrics().density;
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(2 * density);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
        }

        @Override public boolean isStateful() { return true; }

        @Override protected boolean onStateChange(int[] state) {
            boolean en = false;
            for (int s : state) if (s == android.R.attr.state_enabled) en = true;
            boolean changed = en != enabled;
            enabled = en;
            if (changed) invalidateSelf();
            return changed;
        }

        @Override public void draw(Canvas canvas) {
            Rect r = getBounds();
            paint.setColor(enabled ? p.accentText : p.disabledText);
            float cx = r.right - 10 * density, cy = r.centerY(), w = 5 * density, h = 2.5f * density;
            Path path = new Path();
            path.moveTo(cx - w, cy - h);
            path.lineTo(cx, cy + h);
            path.lineTo(cx + w, cy - h);
            canvas.drawPath(path, paint);
        }

        @Override public void setAlpha(int alpha) { }
        @Override public void setColorFilter(ColorFilter cf) { }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
