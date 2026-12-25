package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The desktop's queue pressure meter on the phone: a line of text ("30 / 40 - 75%", from the core, the same words as the
 * Windows statistics) over a bar that fills as the queue fills, both in the Windows meter's colours (see {@link MeterColors}:
 * green, amber from 65 %, red from 90 % or while the overflow pulse shows, purple above 100 %). The text sits above the bar,
 * not beside it, so a text that grows longer never moves the bar. The small variant (a thinner bar, smaller text) is the
 * copy in the Setup tab's processing model part. Shown only while a queue limit is on, like the Windows meter.
 */
final class QueueMeterView extends LinearLayout {
    private final boolean dark;
    private final TextView text;
    private final Bar bar;
    private int level = -1;

    QueueMeterView(Context c, Palette p, boolean small) {
        super(c);
        dark = p.dark;
        setOrientation(VERTICAL);
        text = Ui.text(c, p, "", small ? Ui.CAPTION : Ui.DETAIL, true, p.text);
        text.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        text.setFontFeatureSettings("tnum");
        text.setSingleLine(true);
        text.setEllipsize(android.text.TextUtils.TruncateAt.END);
        addView(text, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        bar = new Bar(c, small ? 6 : 10);
        LayoutParams bp = new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(c, small ? 6 : 10));
        bp.topMargin = Ui.dp(c, small ? 2 : 3);
        addView(bar, bp);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
    }

    /**
     * @param occupied events (or microseconds of waiting time) in the queue now
     * @param limit the queue limit
     * @param pulse the overflow pulse (something was just dropped)
     * @param shown the text of the core's pressure line
     */
    void update(long occupied, long limit, boolean pulse, String shown) {
        double ratio = MeterColors.ratio(occupied, limit);
        int now = MeterColors.level(ratio, pulse);
        bar.set(ratio, MeterColors.fill(dark, now));
        if (now != level) { level = now; text.setTextColor(MeterColors.text(dark, now)); }
        if (shown == null) shown = "";
        if (!shown.contentEquals(text.getText())) { text.setText(shown); setContentDescription("Queue pressure " + shown); }
    }

    /** The bar: the Windows light-grey track, the filled part in the level's colour, a thin outline. */
    private final class Bar extends View {
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF(), part = new RectF();
        private final float density;
        private double ratio;

        Bar(Context c, int heightDp) {
            super(c);
            density = c.getResources().getDisplayMetrics().density;
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeWidth(Math.max(1f, density));
            line.setColor(MeterColors.outline(dark));
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        void set(double r, int color) {
            if (r == ratio && color == fill.getColor()) return;
            ratio = r;
            fill.setColor(color);
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            float half = line.getStrokeWidth() / 2f, radius = 2 * density;
            box.set(half, half, getWidth() - half, getHeight() - half);
            fill.setStyle(Paint.Style.FILL);
            int color = fill.getColor();
            fill.setColor(MeterColors.track(dark));
            canvas.drawRoundRect(box, radius, radius, fill);
            fill.setColor(color);
            float w = (float) Math.min(1.0, ratio) * box.width();
            if (w > 0.5f) {
                part.set(box.left, box.top, box.left + w, box.bottom);
                canvas.save();
                canvas.clipRect(part);
                canvas.drawRoundRect(box, radius, radius, fill);
                canvas.restore();
            }
            canvas.drawRoundRect(box, radius, radius, line);
        }
    }
}
