package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.View;

/**
 * Decision 12: the one-line status at the top of the synth tab ({@link SynthStatusLine} decides what it says). A
 * rounded band in the state's faint colour with a small icon and the words in the state's colour, as in the mock-up the user
 * approved: a tick in a circle (Playing normally), an hourglass (Synth busy), a warning triangle (Synth too slow) and a wave
 * (Sound gaps). "Held by the send limit" has no icon (the user: no pause icon); its place stays empty so the words never move.
 * <p>
 * Always one line of the same height, so nothing below it moves when the state changes; words too long for a narrow phone
 * are made smaller (down to 75 %), never cut. It draws only when the state changes ({@link #show}): no redraw loop.
 */
final class StatusLineView extends View {
    private final Palette pal;
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG), icon = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF rect = new RectF();
    private final float density, basePx;
    private SynthStatusLine.Shown shown;

    StatusLineView(Context c, Palette p) {
        super(c);
        pal = p;
        density = c.getResources().getDisplayMetrics().density;
        basePx = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, Ui.LABEL, c.getResources().getDisplayMetrics());
        text.setTextSize(basePx);
        text.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        icon.setStyle(Paint.Style.STROKE);
        icon.setStrokeWidth(1.8f * density);
        icon.setStrokeCap(Paint.Cap.ROUND);
        icon.setStrokeJoin(Paint.Join.ROUND);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
    }

    /** Shows {@code s} (null: nothing drawn, the space is kept). Redraws only on a change. */
    void show(SynthStatusLine.Shown s) {
        if (s == shown || (s != null && s.same(shown))) return;
        shown = s;
        setContentDescription(s == null ? "" : "Synth status: " + s.text);
        invalidate();
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        final Paint.FontMetrics fm = text.getFontMetrics();
        final int h = Math.round(Math.max(36 * density, (fm.descent - fm.ascent) + 16 * density));
        setMeasuredDimension(View.MeasureSpec.getSize(widthSpec), h);
    }

    @Override protected void onDraw(Canvas canvas) {
        final SynthStatusLine.Shown s = shown;
        if (s == null) return;
        final int w = getWidth(), h = getHeight();
        final int fg = SynthStatusLine.textColor(pal.dark, s.state);
        fill.setColor(SynthStatusLine.fillColor(pal.dark, s.state, pal.surface));
        rect.set(0, 0, w, h);
        canvas.drawRoundRect(rect, Ui.CONTROL_RADIUS * density, Ui.CONTROL_RADIUS * density, fill);
        final float pad = 10 * density, iconSize = 18 * density, gap = 8 * density;
        final float cx = pad + iconSize / 2, cy = h / 2f;
        icon.setColor(fg);
        drawIcon(canvas, s.state, cx, cy, iconSize / 2);
        // the words: shrunk (down to 75 %) when the line is too narrow for them
        final float x = pad + iconSize + gap, avail = w - x - pad;
        text.setTextSize(basePx);
        final float tw = text.measureText(s.text);
        text.setTextSize(PairFit.statusSize(basePx, Ui.LABEL * density, tw, avail));
        text.setColor(fg);
        final Paint.FontMetrics fm = text.getFontMetrics();
        canvas.drawText(s.text, x, cy - (fm.ascent + fm.descent) / 2, text);
    }

    /** The mock-up's icons, drawn as lines (r: half the icon's size). The send limit has none. */
    private void drawIcon(Canvas c, int state, float cx, float cy, float r) {
        path.reset();
        switch (state) {
            case SynthStatusLine.NORMAL:   // a tick in a circle
                c.drawCircle(cx, cy, r * 0.85f, icon);
                path.moveTo(cx - r * 0.4f, cy + r * 0.02f);
                path.lineTo(cx - r * 0.1f, cy + r * 0.32f);
                path.lineTo(cx + r * 0.42f, cy - r * 0.3f);
                c.drawPath(path, icon);
                break;
            case SynthStatusLine.BUSY:     // an hourglass
                path.moveTo(cx - r * 0.55f, cy - r * 0.85f); path.lineTo(cx + r * 0.55f, cy - r * 0.85f);
                path.moveTo(cx - r * 0.55f, cy + r * 0.85f); path.lineTo(cx + r * 0.55f, cy + r * 0.85f);
                path.moveTo(cx - r * 0.45f, cy - r * 0.85f); path.lineTo(cx + r * 0.45f, cy + r * 0.85f);
                path.moveTo(cx + r * 0.45f, cy - r * 0.85f); path.lineTo(cx - r * 0.45f, cy + r * 0.85f);
                c.drawPath(path, icon);
                break;
            case SynthStatusLine.SLOW:     // a warning triangle
                path.moveTo(cx, cy - r * 0.85f);
                path.lineTo(cx + r * 0.9f, cy + r * 0.75f);
                path.lineTo(cx - r * 0.9f, cy + r * 0.75f);
                path.close();
                path.moveTo(cx, cy - r * 0.25f); path.lineTo(cx, cy + r * 0.2f);
                path.moveTo(cx, cy + r * 0.48f); path.lineTo(cx, cy + r * 0.5f);
                c.drawPath(path, icon);
                break;
            case SynthStatusLine.GAPS:     // a wave
                path.moveTo(cx - r * 0.9f, cy);
                path.cubicTo(cx - r * 0.6f, cy - r * 0.9f, cx - r * 0.3f, cy - r * 0.9f, cx, cy);
                path.cubicTo(cx + r * 0.3f, cy + r * 0.9f, cx + r * 0.6f, cy + r * 0.9f, cx + r * 0.9f, cy);
                c.drawPath(path, icon);
                break;
            case SynthStatusLine.STOPPED:  // a small square (stop sign)
                rect.set(cx - r * 0.5f, cy - r * 0.5f, cx + r * 0.5f, cy + r * 0.5f);
                c.drawRect(rect, icon);
                break;
            default:                       // Held by the send limit: no icon (the user's wish), the place kept
                break;
        }
    }
}
