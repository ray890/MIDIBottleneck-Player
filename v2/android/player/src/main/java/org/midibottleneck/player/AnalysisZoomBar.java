package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;

/**
 * The small bar on the corner of the Analysis graph (design C): zoom in, zoom out, reset zoom and full screen, in one slim
 * dark pill laid over the graph's right edge, below the heading rows. It uses the graph panel's own overlay colours (the graph
 * is dark in both themes), is slightly see-through so the plot shows through, and every button is 40 dp to touch. The marks are
 * drawn as shapes, so no font has to have them. The full-screen button shows the way back while the graph is full screen.
 */
final class AnalysisZoomBar extends LinearLayout {
    /** The size (dp) of one button of the bar, and how far below the top of the graph the bar starts (under the heading rows the core draws there). */
    static final int BUTTON_DP = 40, TOP_DP = 44, EDGE_DP = 3;
    static final int PLUS = 0, MINUS = 1, RESET = 2, FULL = 3;

    private final Glyph zoomIn, zoomOut, reset, full;

    AnalysisZoomBar(Context c) {
        super(c);
        final float density = c.getResources().getDisplayMetrics().density;
        setOrientation(VERTICAL);
        final int[] colors = GraphColors.colors();
        final GradientDrawable back = new GradientDrawable();
        back.setColor(GraphColors.withAlpha(colors[GraphOps.C_OVERLAY_BACKGROUND], 190));
        back.setCornerRadius(BUTTON_DP / 2f * density);
        back.setStroke(Math.max(1, Math.round(density)), GraphColors.withAlpha(colors[GraphOps.C_OVERLAY_OUTLINE], 110));
        setBackground(back);
        final int pad = Math.round(2 * density);
        setPadding(0, pad, 0, pad);
        zoomIn = new Glyph(c, PLUS, AnalysisText.ZOOM_IN_DESCRIPTION);
        zoomOut = new Glyph(c, MINUS, AnalysisText.ZOOM_OUT_DESCRIPTION);
        reset = new Glyph(c, RESET, AnalysisText.RESET_ZOOM_DESCRIPTION);
        full = new Glyph(c, FULL, AnalysisText.fullScreenDescription(false));
        final int size = Math.round(BUTTON_DP * density);
        for (Glyph g : new Glyph[] { zoomIn, zoomOut, reset, full }) addView(g, new LayoutParams(size, size));
    }

    /** on a sideways phone the graph is lower than the four buttons: they get lower (never under 32 dp), so that the last one is not cut off. */

    void setGraphHeight(int px) {
        final float density = getResources().getDisplayMetrics().density;
        for (int n = 0; n < getChildCount(); n++) {
            final android.view.ViewGroup.LayoutParams p = getChildAt(n).getLayoutParams();
            final int h = AnalysisText.zoomButtonHeight(px, Math.round((TOP_DP + EDGE_DP) * density), p.width, Math.round(32 * density));
            if (p.height != h) { p.height = h; getChildAt(n).setLayoutParams(p); }
        }
    }

    /** The layout parameters that put the bar on the graph's top right corner, under the heading rows. */
    static android.widget.FrameLayout.LayoutParams cornerParams(Context c) {
        final float density = c.getResources().getDisplayMetrics().density;
        final android.widget.FrameLayout.LayoutParams p = new android.widget.FrameLayout.LayoutParams(
                android.view.ViewGroup.LayoutParams.WRAP_CONTENT, android.view.ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.END);
        p.topMargin = Math.round(TOP_DP * density);
        p.rightMargin = Math.round(EDGE_DP * density);
        return p;
    }

    void onZoomIn(OnClickListener l) { zoomIn.setOnClickListener(l); }
    void onZoomOut(OnClickListener l) { zoomOut.setOnClickListener(l); }
    void onReset(OnClickListener l) { reset.setOnClickListener(l); }
    void onFull(OnClickListener l) { full.setOnClickListener(l); }

    /** The zoom buttons work only while a song is attached to the analysis; full screen always works. */
    void setZoomEnabled(boolean enabled) {
        zoomIn.setEnabled(enabled);
        zoomOut.setEnabled(enabled);
        reset.setEnabled(enabled);
    }

    /** True while the graph is full screen: the last button then shows "leave full screen". */
    void setFull(boolean value) {
        full.setFullScreen(value);
        full.setContentDescription(AnalysisText.fullScreenDescription(value));
    }

    /** One button of the bar. */
    private static final class Glyph extends View {
        private final int kind;
        private final float density;
        private final int[] colors = GraphColors.colors();
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), mark = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF();
        private final Path path = new Path();
        private boolean fullScreen;

        Glyph(Context c, int kind, String description) {
            super(c);
            this.kind = kind;
            density = c.getResources().getDisplayMetrics().density;
            mark.setStyle(Paint.Style.STROKE);
            mark.setStrokeCap(Paint.Cap.ROUND);
            mark.setStrokeJoin(Paint.Join.ROUND);
            mark.setStrokeWidth(2f * density);
            setClickable(true);
            setFocusable(true);
            setContentDescription(description);
        }

        /** this view has no background, so Android does not draw it again by itself when a finger presses it. */
        @Override protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();
        }

        void setFullScreen(boolean value) {
            fullScreen = value;
            invalidate();
        }

        @Override public void setEnabled(boolean enabled) {
            super.setEnabled(enabled);
            invalidate();
        }

        @Override protected void onDraw(Canvas canvas) {
            final float w = getWidth(), h = getHeight(), cx = w / 2f, cy = h / 2f, r = 8 * density;
            if (isPressed() || isFocused()) {
                fill.setStyle(Paint.Style.FILL);
                fill.setColor(GraphColors.withAlpha(colors[GraphOps.C_OVERLAY_TEXT], isPressed() ? 60 : 36));
                canvas.drawCircle(cx, cy, 17 * density, fill);
            }
            mark.setColor(GraphColors.withAlpha(colors[GraphOps.C_OVERLAY_TEXT], isEnabled() ? 255 : 100));
            path.reset();
            switch (kind) {
                case PLUS:
                    path.moveTo(cx - r, cy);
                    path.lineTo(cx + r, cy);
                    path.moveTo(cx, cy - r);
                    path.lineTo(cx, cy + r);
                    canvas.drawPath(path, mark);
                    break;
                case MINUS:
                    path.moveTo(cx - r, cy);
                    path.lineTo(cx + r, cy);
                    canvas.drawPath(path, mark);
                    break;
                case RESET: {
                    // an open circle with an arrowhead at its end: "start over"
                    final float rr = 7.5f * density;
                    box.set(cx - rr, cy - rr, cx + rr, cy + rr);
                    path.arcTo(box, -60f, 300f, true);
                    canvas.drawPath(path, mark);
                    // the arrowhead sits on the arc's end (240 degrees), pointing the way the arc runs (clockwise on the screen)
                    final double a = Math.toRadians(240);
                    final float ex = cx + (float) Math.cos(a) * rr, ey = cy + (float) Math.sin(a) * rr, k = 4.5f * density;
                    final float dx = (float) -Math.sin(a), dy = (float) Math.cos(a);   // the way along the arc
                    path.reset();
                    path.moveTo(ex - dx * k - dy * k * 0.8f, ey - dy * k + dx * k * 0.8f);
                    path.lineTo(ex, ey);
                    path.lineTo(ex - dx * k + dy * k * 0.8f, ey - dy * k - dx * k * 0.8f);
                    canvas.drawPath(path, mark);
                    break;
                }
                default: {
                    // four corner brackets: pointing outwards for "full screen", inwards for "back to the page"
                    final float a = 7.5f * density, k = 4.5f * density;
                    for (int sx = -1; sx <= 1; sx += 2) {
                        for (int sy = -1; sy <= 1; sy += 2) {
                            path.reset();
                            if (!fullScreen) {
                                final float px = cx + sx * a, py = cy + sy * a;
                                path.moveTo(px - sx * k, py);
                                path.lineTo(px, py);
                                path.lineTo(px, py - sy * k);
                            } else {
                                final float qx = cx + sx * (a - k), qy = cy + sy * (a - k);
                                path.moveTo(qx + sx * k, qy);
                                path.lineTo(qx, qy);
                                path.lineTo(qx, qy + sy * k);
                            }
                            canvas.drawPath(path, mark);
                        }
                    }
                    break;
                }
            }
        }
    }
}
