package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

/**
 * The small icons of the file picker, drawn by hand on a 24 x 24 grid (no image files): search, menu dots, the two stars of
 * Faves, folder, music note, a disk, an arrow up, a chevron and a question mark. One colour each; screen readers skip them
 * (the row or button around an icon carries the spoken name).
 */
final class PickerIcon extends View {
    static final int SEARCH = 0, MORE = 1, STAR_ON = 2, STAR_OFF = 3, FOLDER = 4, NOTE = 5, DISK = 6, UP = 7, CHEVRON = 8, QUESTION = 9, CLOSE = 10;

    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float u;
    private final int size;
    private int kind;

    PickerIcon(Context c, int kind, int color, int sizeDp) {
        super(c);
        u = c.getResources().getDisplayMetrics().density;
        this.kind = kind;
        this.size = sizeDp;
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(2f * u * sizeDp / 24f);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        stroke.setStrokeJoin(Paint.Join.ROUND);
        fill.setStyle(Paint.Style.FILL);
        fill.setTypeface(Typeface.DEFAULT_BOLD);
        fill.setTextAlign(Paint.Align.CENTER);
        setColor(color);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    void setKind(int k) { if (k != kind) { kind = k; invalidate(); } }

    void setColor(int color) { stroke.setColor(color); fill.setColor(color); invalidate(); }

    @Override protected void onMeasure(int w, int h) {
        int side = Math.round(size * u);
        setMeasuredDimension(resolveSize(side, w), resolveSize(side, h));
    }

    @Override protected void onDraw(Canvas c) {
        float s = Math.min(getWidth(), getHeight()) / 24f;
        c.save();
        c.translate((getWidth() - 24 * s) / 2f, (getHeight() - 24 * s) / 2f);
        c.scale(s, s);
        float sw = stroke.getStrokeWidth();
        stroke.setStrokeWidth(2f);
        Path p = new Path();
        switch (kind) {
            case SEARCH:
                c.drawCircle(10.5f, 10.5f, 6f, stroke);
                c.drawLine(15f, 15f, 20f, 20f, stroke);
                break;
            case MORE:
                c.drawCircle(12f, 5f, 1.9f, fill); c.drawCircle(12f, 12f, 1.9f, fill); c.drawCircle(12f, 19f, 1.9f, fill);
                break;
            case STAR_ON: case STAR_OFF: {
                for (int i = 0; i < 10; i++) {
                    double a = -Math.PI / 2 + i * Math.PI / 5;
                    float r = (i % 2 == 0) ? 10f : 4.4f;
                    float x = 12f + (float) Math.cos(a) * r, y = 12.8f + (float) Math.sin(a) * r;
                    if (i == 0) p.moveTo(x, y); else p.lineTo(x, y);
                }
                p.close();
                if (kind == STAR_ON) c.drawPath(p, fill);
                c.drawPath(p, stroke);
                break;
            }
            case FOLDER:
                p.moveTo(3f, 7f); p.lineTo(3f, 18f); p.lineTo(21f, 18f); p.lineTo(21f, 9f); p.lineTo(11f, 9f); p.lineTo(9f, 6f); p.lineTo(4f, 6f); p.close();
                c.drawPath(p, stroke);
                break;
            case NOTE:
                c.drawCircle(8f, 17.5f, 3f, fill);
                c.drawLine(11f, 17f, 11f, 5f, stroke);
                p.moveTo(11f, 5f); p.lineTo(18f, 7.5f); p.lineTo(18f, 10.5f); p.lineTo(11f, 8f); p.close();
                c.drawPath(p, fill);
                break;
            case DISK:
                c.drawRoundRect(new RectF(4f, 4f, 20f, 20f), 3f, 3f, stroke);
                c.drawRect(new RectF(9f, 9f, 15f, 15f), fill);
                break;
            case UP:
                c.drawLine(12f, 19f, 12f, 6f, stroke); c.drawLine(6f, 11f, 12f, 5f, stroke); c.drawLine(18f, 11f, 12f, 5f, stroke);
                break;
            case CHEVRON:
                p.moveTo(9f, 5f); p.lineTo(16f, 12f); p.lineTo(9f, 19f);
                c.drawPath(p, stroke);
                break;
            case QUESTION:
                fill.setTextSize(20f);
                c.drawText("?", 12f, 19f, fill);
                break;
            default:
                c.drawLine(6f, 6f, 18f, 18f, stroke); c.drawLine(18f, 6f, 6f, 18f, stroke);
                break;
        }
        stroke.setStrokeWidth(sw);
        c.restore();
    }
}
