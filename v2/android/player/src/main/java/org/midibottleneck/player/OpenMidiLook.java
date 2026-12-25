package org.midibottleneck.player;

import android.animation.ObjectAnimator;
import android.animation.StateListAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.TextView;

/**
 * the "Open MIDI..." button was "easily confused as not being a button"). The look of the two
 * "Open MIDI..." controls, the Setup tab button and the first row of the Pages sheet: a raised, outlined button sized to its
 * text, with a folder symbol before the words. Its fill is the light tonal tint of the secondary buttons with an accent outline,
 * so it no longer matches the solid accent of the title bar; it sits 2 dp above the page with a shadow and rises to 6 dp while
 * pressed (the fill darkens too). While a file loads the text is "Cancel loading" and the folder becomes a cross.
 */
final class OpenMidiLook {
    private OpenMidiLook() { }

    static final int RAISED_DP = 2, PRESSED_DP = 6, OUTLINE_DP = 2, ICON_DP = 20;

    /** Styles {@code t} (a Button or a clickable TextView) as the Open MIDI button. */
    static void apply(TextView t, Palette p) {
        Context c = t.getContext();
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { -android.R.attr.state_enabled }, Ui.box(c, p.disabledFill, p.outline, 1, Ui.CONTROL_RADIUS));
        s.addState(new int[] { android.R.attr.state_pressed }, Ui.box(c, p.tonalPressed, p.accent, OUTLINE_DP, Ui.CONTROL_RADIUS));
        s.addState(new int[] { android.R.attr.state_focused }, Ui.box(c, p.tonalPressed, p.accent, OUTLINE_DP + 1, Ui.CONTROL_RADIUS));
        s.addState(new int[] {}, Ui.box(c, p.tonal, p.accent, OUTLINE_DP, Ui.CONTROL_RADIUS));
        t.setBackground(s);
        t.setTextColor(Ui.colors(p.accentText, p.disabledText));
        t.setAllCaps(false);
        t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        t.setTextSize(Ui.LABEL + 1);
        t.setGravity(Gravity.CENTER);
        t.setMinHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        t.setMinimumHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        t.setPadding(Ui.dp(c, 14), 0, Ui.dp(c, 20), 0);
        t.setCompoundDrawablePadding(Ui.dp(c, 10));
        t.setClickable(true);
        t.setFocusable(true);
        Ui.noHyphens(t);
        // raised: a shadow at rest, a higher one while pressed (the outline of the rounded background casts it)
        float rest = Ui.dp(c, RAISED_DP), up = Ui.dp(c, PRESSED_DP);
        t.setElevation(rest);
        StateListAnimator anim = new StateListAnimator();
        anim.addState(new int[] { android.R.attr.state_pressed, android.R.attr.state_enabled },
                ObjectAnimator.ofFloat(t, "translationZ", up - rest).setDuration(100));
        anim.addState(new int[] {}, ObjectAnimator.ofFloat(t, "translationZ", 0f).setDuration(100));
        t.setStateListAnimator(anim);
        setLoading(t, p, false);
    }

    /** The symbol before the text: a folder normally, a cross while a file loads (the text is then "Cancel loading"). */
    static void setLoading(TextView t, Palette p, boolean loading) {
        Drawable now = t.getCompoundDrawablesRelative()[0];
        if (now instanceof Symbol && ((Symbol) now).cross == loading) return;
        Symbol d = new Symbol(t.getContext(), p, loading);
        int side = Ui.dp(t.getContext(), ICON_DP);
        d.setBounds(0, 0, side, side);
        t.setCompoundDrawablesRelative(d, null, null, null);
    }

    /** Folder or cross, drawn on a 24 x 24 grid in the accent text colour; greyed when the button is disabled. */
    private static final class Symbol extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Palette p;
        private final boolean cross;
        private boolean enabled = true;

        Symbol(Context c, Palette p, boolean cross) {
            this.p = p;
            this.cross = cross;
            paint.setStyle(Paint.Style.STROKE);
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
            float s = Math.min(r.width(), r.height()) / 24f;
            paint.setStrokeWidth(2f * s);
            paint.setColor(enabled ? p.accentText : p.disabledText);
            canvas.save();
            canvas.translate(r.left, r.top);
            Path path = new Path();
            if (cross) {
                path.moveTo(6 * s, 6 * s); path.lineTo(18 * s, 18 * s);
                path.moveTo(18 * s, 6 * s); path.lineTo(6 * s, 18 * s);
            } else {
                // the folder of the file picker (PickerIcon.FOLDER), with its tab
                path.moveTo(3 * s, 7 * s); path.lineTo(3 * s, 18 * s); path.lineTo(21 * s, 18 * s); path.lineTo(21 * s, 9 * s);
                path.lineTo(11 * s, 9 * s); path.lineTo(9 * s, 6 * s); path.lineTo(4 * s, 6 * s); path.close();
            }
            canvas.drawPath(path, paint);
            canvas.restore();
        }

        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }
        @Override public void setColorFilter(ColorFilter cf) { paint.setColorFilter(cf); }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
