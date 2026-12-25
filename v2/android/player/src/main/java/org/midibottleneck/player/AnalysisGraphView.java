package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import android.text.TextPaint;
import android.text.TextUtils;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewParent;

import org.midibottleneck.core.PlayerBridge;

/**
 * The workload graph of the Analysis page, drawn by hand. The shared core decides what the graph shows (the view, the plot,
 * the ticks, the series, the legend, the pin, the markers, the inspection) and hands over the drawing as a list of steps
 * ({@link GraphOps}); this view only draws them and turns touches into the same pointer events the desktop window gets:
 * a tap pins a time, a sideways drag pans, a double tap pins and seeks, a pinch zooms around the fingers. An up-or-down drag is
 * left to the page, which scrolls; in the full-screen view every drag pans. The part that changes only
 * with the data, the view or the size is drawn into a bitmap once; the markers, pin and tip are drawn on top every time.
 */
final class AnalysisGraphView extends View implements PlayerBridge.TextMeasurer {
    /** What the page does after a touch changed something in the model. */
    interface Listener {
        void graphTouched();
        /** A tap (not a drag) at this point of the graph. */
        void graphTapped(int x, int y);
        /** A double tap: the model pinned a time and asked the player to seek there. */
        void graphSeeked();
    }

    private final PlayerBridge bridge;
    private final float scale;           // device pixels per canonical (96 dpi) pixel
    private final TextPaint text = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final int[] colors = GraphColors.colors();
    private final int textHeight;
    private final String[][] textOut = new String[1][];
    private final float slop;
    private final GraphGestures.Pinch pinch;
    private final int doubleTapMs = ViewConfiguration.getDoubleTapTimeout();
    private final float doubleTapSlop;
    private Bitmap statics;
    private long staticRevision = -1;    // the revision the bitmap shows
    private long wantedRevision = -2;    // the revision the model has now
    private Listener listener;

    // touch state
    private float downX, downY;
    private boolean down, sentDown, multi, skipUp;
    private boolean unclear;             // the finger has moved like a drag, up or down more than sideways, but not yet far enough to scroll the page
    private long lastTapTime;
    private float lastTapX, lastTapY;

    AnalysisGraphView(Context context, PlayerBridge bridge, Palette pal) {
        super(context);
        this.bridge = bridge;
        float density = context.getResources().getDisplayMetrics().density;
        this.scale = density;
        text.setTextSize(11f * context.getResources().getDisplayMetrics().scaledDensity);
        text.setTypeface(Typeface.DEFAULT);
        Paint.FontMetrics fm = text.getFontMetrics();
        textHeight = (int) Math.ceil(fm.descent - fm.ascent);
        slop = ViewConfiguration.get(context).getScaledTouchSlop();
        doubleTapSlop = ViewConfiguration.get(context).getScaledDoubleTapSlop();
        setContentDescription("Workload graph. Drag to move along the song, pinch to zoom, tap to pin a time, double-tap to seek there.");
        // our own pinch (GraphGestures.Pinch), not ScaleGestureDetector: that one ends the gesture when the fingers come within
        // about 27 dp of each other, so a pinch stopped early; here only a span of under 4 dp is treated as 4 dp
        pinch = new GraphGestures.Pinch(4f * density);
        setFocusable(false);
    }

    void setListener(Listener l) { listener = l; }

    float scale() { return scale; }
    int textHeight() { return textHeight; }

    /** Width of a text in the graph's font (called by the shared layout, on the main thread). */
    @Override public int width(String s) {
        return s == null ? 0 : (int) Math.ceil(text.measureText(s));
    }

    /** The model has a newer static frame (revision) than the bitmap shows. */
    void setStaticRevision(long revision) {
        if (revision != wantedRevision) {
            wantedRevision = revision;
            invalidate();
        }
    }

    /** Forces the next draw to fetch the static frame again (a new session). */
    void forgetStatic() {
        staticRevision = -1;
        wantedRevision = -2;
        invalidate();
    }

    /** Zooms around the middle of the view with the same step as one wheel notch. */
    void zoom(int steps) {
        bridge.analysisPointer(PlayerBridge.P_WHEEL, getWidth() / 2, getHeight() / 2, steps * 120);
        touched();
    }

    private void touched() {
        invalidate();
        if (listener != null) listener.graphTouched();
    }

    // ------------------------------------------------------------------------------------------------ size

    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        statics = null;
        staticRevision = -1;
        if (w > 0 && h > 0) {
            bridge.analysisSetSize(w, h);
            statics = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        }
        post(new Runnable() {
            @Override public void run() { touched(); }
        });
    }

    // ------------------------------------------------------------------------------------------------ touch

    private void disallowIntercept(boolean value) {
        if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(value);
    }

    /** True while the graph stands on a page that can scroll up or down (not in the full-screen view). */
    private boolean pageScrolls() {
        for (ViewParent p = getParent(); p instanceof View; p = p.getParent())
            if (((View) p).canScrollVertically(1) || ((View) p).canScrollVertically(-1)) return true;
        return false;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        if (e.getPointerCount() > 1) {
            // A second finger: a pinch. A press that was not yet a drag is dropped (it must not pin).
            if (!multi) disallowIntercept(true);   // also when the first finger had just been left to the page
            multi = true;
            if (sentDown) {
                bridge.analysisPointer(PlayerBridge.P_UP, Math.round(downX), Math.round(downY), 0);   // after a drag: no pin
                sentDown = false;
            }
            down = false;
            if (action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_CANCEL) {
                pinch.end();
            } else {
                // the first two fingers, in whatever direction they lie: the span is their straight distance
                final float span = GraphGestures.span(e.getX(0), e.getY(0), e.getX(1), e.getY(1));
                if (!pinch.active()) {
                    pinch.begin(span);
                } else if (action == MotionEvent.ACTION_MOVE) {
                    final int delta = pinch.move(span);
                    if (delta != 0) {
                        bridge.analysisPointer(PlayerBridge.P_WHEEL, Math.round((e.getX(0) + e.getX(1)) / 2f),Math.round((e.getY(0) + e.getY(1)) / 2f), delta);
                        touched();
                    }
                }
            }
            return true;
        }
        pinch.end();
        final float x = e.getX(), y = e.getY();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                disallowIntercept(true);   // the page must not scroll until the finger's direction is known (ACTION_MOVE)
                unclear = false;
                multi = false;
                down = true;
                sentDown = false;
                skipUp = false;
                downX = x;
                downY = y;
                if (lastTapTime != 0 && e.getEventTime() - lastTapTime <= doubleTapMs
                        && !GraphGestures.isDrag(lastTapX, lastTapY, x, y, doubleTapSlop)) {
                    lastTapTime = 0;
                    skipUp = true;   // the second tap of a double tap: pin and seek now, nothing at release
                    bridge.analysisPointer(PlayerBridge.P_DOUBLE, Math.round(x), Math.round(y), 0);
                    if (listener != null) listener.graphSeeked();
                    touched();
                }
                return true;
            case MotionEvent.ACTION_MOVE:
                if (!down || skipUp || multi) return true;
                if (!sentDown) {
                    final int way = GraphGestures.direction(downX, downY, x, y, slop, pageScrolls());
                    if (way == GraphGestures.UP_DOWN) {
                        down = false;               // no pan, no pin
                        disallowIntercept(false);   // the page's ScrollView takes the finger over with its next move
                        return true;
                    }
                    if (way == GraphGestures.UNCLEAR) unclear = true;
                    if (way == GraphGestures.SIDEWAYS) {
                        bridge.analysisPointer(PlayerBridge.P_DOWN, Math.round(downX), Math.round(downY), 0);
                        sentDown = true;
                    }
                }
                if (sentDown) {
                    bridge.analysisPointer(PlayerBridge.P_MOVE, Math.round(x), Math.round(y), 0);
                    touched();
                }
                return true;
            case MotionEvent.ACTION_UP:
                disallowIntercept(false);
                if (down && !skipUp && !multi && (sentDown || !unclear)) {   // a drag that ended before its direction was clear is no tap
                    if (!sentDown) {
                        bridge.analysisPointer(PlayerBridge.P_DOWN, Math.round(downX), Math.round(downY), 0);
                        lastTapTime = e.getEventTime();
                        lastTapX = x;
                        lastTapY = y;
                    }
                    bridge.analysisPointer(PlayerBridge.P_UP, Math.round(x), Math.round(y), 0);
                    touched();
                    if (!sentDown && listener != null) listener.graphTapped(Math.round(x), Math.round(y));
                }
                down = false;
                sentDown = false;
                return true;
            case MotionEvent.ACTION_CANCEL:
                disallowIntercept(false);
                if (sentDown) bridge.analysisPointer(PlayerBridge.P_UP, Math.round(x), Math.round(y), 0);
                down = false;
                sentDown = false;
                return true;
            default:
                return true;
        }
    }

    // ------------------------------------------------------------------------------------------------ drawing

    @Override protected void onDraw(Canvas canvas) {
        if (statics == null) return;
        if (staticRevision != wantedRevision) {
            // Fetch before the revision is read again: the frame may be built (not changed) by this call.
            long rev = wantedRevision;
            int[] ops = bridge.analysisFrame(false, textOut);
            Canvas c = new Canvas(statics);
            render(c, ops, textOut[0]);
            staticRevision = rev;
        }
        canvas.drawBitmap(statics, 0, 0, null);
        int[] ops = bridge.analysisFrame(true, textOut);
        render(canvas, ops, textOut[0]);
    }

    private void render(Canvas c, int[] ops, String[] texts) {
        if (texts == null) texts = new String[0];
        if (!GraphOps.valid(ops, texts.length)) return;   // a broken frame is not drawn
        int at = 0;
        while (at < ops.length) {
            final int n = GraphOps.length(ops, at);
            switch (ops[at]) {
                case GraphOps.FILL:
                    paint.setStyle(Paint.Style.FILL);
                    paint.setPathEffect(null);
                    paint.setColor(GraphColors.withAlpha(colors[ops[at + 5]], ops[at + 6]));
                    c.drawRect(ops[at + 1], ops[at + 2], ops[at + 1] + ops[at + 3], ops[at + 2] + ops[at + 4], paint);
                    break;
                case GraphOps.STROKE_RECT:
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setPathEffect(null);
                    paint.setStrokeWidth(1f);
                    paint.setColor(GraphColors.withAlpha(colors[ops[at + 5]], ops[at + 6]));
                    c.drawRect(ops[at + 1] + 0.5f, ops[at + 2] + 0.5f, ops[at + 1] + 0.5f + ops[at + 3], ops[at + 2] + 0.5f + ops[at + 4], paint);
                    break;
                case GraphOps.LINE:
                    final float lineWidth = GraphOps.lineWidth(ops[at + 5], ops[at + 8], scale);
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(lineWidth);
                    paint.setStrokeCap(Paint.Cap.BUTT);
                    paint.setColor(GraphColors.withAlpha(colors[ops[at + 5]], ops[at + 6]));
                    paint.setPathEffect(dash(ops[at + 7], lineWidth));
                    c.drawLine(ops[at + 1] + 0.5f, ops[at + 2] + 0.5f, ops[at + 3] + 0.5f, ops[at + 4] + 0.5f, paint);
                    paint.setPathEffect(null);
                    break;
                case GraphOps.POLY: {
                    final int count = ops[at + 4];
                    path.reset();
                    for (int i = 0; i < count; i++) {
                        float px = ops[at + 1] + i + 0.5f, py = ops[at + 5 + i] + 0.5f;
                        if (i == 0) path.moveTo(px, py); else path.lineTo(px, py);
                    }
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setPathEffect(null);
                    paint.setStrokeJoin(Paint.Join.ROUND);
                    paint.setStrokeWidth(ops[at + 3] / 10f);
                    paint.setColor(colors[ops[at + 2]]);
                    c.drawPath(path, paint);
                    break;
                }
                case GraphOps.DIAMOND: {
                    final float cx = ops[at + 1], cy = ops[at + 2], r = ops[at + 3];
                    path.reset();
                    path.moveTo(cx, cy - r);
                    path.lineTo(cx + r, cy);
                    path.lineTo(cx, cy + r);
                    path.lineTo(cx - r, cy);
                    path.close();
                    paint.setStyle(Paint.Style.FILL);
                    paint.setPathEffect(null);
                    paint.setColor(GraphColors.withAlpha(colors[ops[at + 4]], ops[at + 5]));
                    c.drawPath(path, paint);
                    break;
                }
                case GraphOps.TEXT:
                    drawText(c, texts[ops[at + 8]], ops[at + 1], ops[at + 2], ops[at + 3], ops[at + 4], colors[ops[at + 5]], ops[at + 6], ops[at + 7]);
                    break;
                default:
                    break;
            }
            at += n;
        }
    }

    /** The shared dash patterns of the desktop window (a thick line gets dots as wide as itself: see {@link GraphOps#dash}). */
    private android.graphics.PathEffect dash(int kind, float width) {
        final float[] pattern = GraphOps.dash(kind, scale, width);
        return pattern == null ? null : new DashPathEffect(pattern, 0);
    }

    private void drawText(Canvas c, String s, int x, int y, int w, int h, int color, int flags, int alpha) {
        if (s == null || s.isEmpty() || w <= 0) return;
        final int align = flags & 3;
        CharSequence shown = s;
        if ((flags & GraphOps.SHORTEN) != 0 && text.measureText(s) > w) shown = TextUtils.ellipsize(s, text, w, TextUtils.TruncateAt.END);
        final float tw = text.measureText(shown, 0, shown.length());
        float tx = x;
        if (align == GraphOps.ALIGN_CENTER) tx = x + (w - tw) / 2f;
        else if (align == GraphOps.ALIGN_RIGHT) tx = x + w - tw;
        final Paint.FontMetrics fm = text.getFontMetrics();
        final float baseline = y + (h - (fm.descent - fm.ascent)) / 2f - fm.ascent;
        text.setColor(GraphColors.withAlpha(color, alpha));
        c.save();
        c.clipRect(x, y, x + w, y + h);
        c.drawText(shown, 0, shown.length(), tx, baseline, text);
        c.restore();
    }
}
