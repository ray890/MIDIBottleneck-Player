package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

/**
 * The small line icons of design option F, drawn by hand (no image files, no icon font): the six pages of the Pages sheet, the
 * grid of the Pages button and the arrow of the page header's Back button. Every icon is drawn on a 24 x 24 grid scaled to
 * 24 dp, centred in the view, in one colour.
 */
final class PageIcon extends View {
    static final int BARS = 0, GRID = 1, ROUTE = 2, SLIDERS = 3, HELP = 4, INFO = 5, BACK = 6, MENU = 7;

    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float u;
    private int kind;

    PageIcon(Context c, int kind, int color) {
        super(c);
        u = c.getResources().getDisplayMetrics().density;
        this.kind = kind;
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(2f * u);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        stroke.setStrokeJoin(Paint.Join.ROUND);
        fill.setStyle(Paint.Style.FILL);
        text.setTypeface(Typeface.DEFAULT_BOLD);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTextSize(13f * u);
        setColor(color);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    void setColor(int color) {
        stroke.setColor(color);
        fill.setColor(color);
        text.setColor(color);
        invalidate();
    }

    @Override protected void onMeasure(int w, int h) {
        int side = Math.round(24 * u);
        setMeasuredDimension(resolveSize(side, w), resolveSize(side, h));
    }

    @Override protected void onDraw(Canvas canvas) {
        current = canvas;
        canvas.save();
        canvas.translate((getWidth() - 24 * u) / 2f, (getHeight() - 24 * u) / 2f);
        switch (kind) {
            case BARS:
                bar(4, 11, 8, 20); bar(10, 4, 14, 20); bar(16, 8, 20, 20);
                break;
            case GRID:
                square(4, 4, 10, 10); square(14, 4, 20, 10); square(4, 14, 10, 20); square(14, 14, 20, 20);
                break;
            case MENU:   // three lines, the usual Android menu icon
                line(4, 6, 20, 6); line(4, 12, 20, 12); line(4, 18, 20, 18);
                break;
            case ROUTE: {
                Path a = new Path();
                a.moveTo(4 * u, 6 * u); a.lineTo(20 * u, 18 * u);
                a.moveTo(15.5f * u, 18 * u); a.lineTo(20 * u, 18 * u); a.lineTo(20 * u, 13.5f * u);
                Path b = new Path();
                b.moveTo(4 * u, 18 * u); b.lineTo(20 * u, 6 * u);
                b.moveTo(15.5f * u, 6 * u); b.lineTo(20 * u, 6 * u); b.lineTo(20 * u, 10.5f * u);
                canvas.drawPath(a, stroke);
                canvas.drawPath(b, stroke);
                break;
            }
            case SLIDERS:
                line(4, 6, 20, 6); line(4, 12, 20, 12); line(4, 18, 20, 18);
                knob(9, 6); knob(15, 12); knob(8, 18);
                break;
            case HELP:
                canvas.drawCircle(12 * u, 12 * u, 9 * u, stroke);
                label("?");
                break;
            case INFO:
                canvas.drawCircle(12 * u, 12 * u, 9 * u, stroke);
                label("i");
                break;
            default: {   // BACK
                Path p = new Path();
                p.moveTo(20 * u, 12 * u); p.lineTo(5 * u, 12 * u);
                p.moveTo(11.5f * u, 5.5f * u); p.lineTo(5 * u, 12 * u); p.lineTo(11.5f * u, 18.5f * u);
                canvas.drawPath(p, stroke);
            }
        }
        canvas.restore();
    }

    private void bar(float l, float t, float r, float b) { canvas().drawRoundRect(new RectF(l * u, t * u, r * u, b * u), u, u, fill); }
    private void square(float l, float t, float r, float b) { canvas().drawRoundRect(new RectF(l * u, t * u, r * u, b * u), 1.5f * u, 1.5f * u, stroke); }
    private void line(float x1, float y1, float x2, float y2) { canvas().drawLine(x1 * u, y1 * u, x2 * u, y2 * u, stroke); }
    private void knob(float x, float y) { canvas().drawCircle(x * u, y * u, 2.4f * u, fill); }
    private void label(String s) {
        float y = 12 * u - (text.descent() + text.ascent()) / 2f;
        canvas().drawText(s, 12 * u, y, text);
    }

    private Canvas current;
    private Canvas canvas() { return current; }

}
