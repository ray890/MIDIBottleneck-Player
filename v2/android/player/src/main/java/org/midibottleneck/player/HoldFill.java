package org.midibottleneck.player;

import android.animation.ValueAnimator;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.animation.LinearInterpolator;

/**
 * project decision of 12-20): the hold feedback of a control that does something when it is touched and
 * held. While a finger stays down on it, a coloured fill sweeps across the control from left to right in exactly the time the
 * hold takes (the system's long-press time, {@link ViewConfiguration#getLongPressTimeout}, unless the control has its own), so
 * the hold action fires as the sweep reaches the right edge. Lifting the finger, moving it further than the touch slop (a drag
 * or a scroll) or a cancelled touch takes the fill away again.
 *
 * It only watches the touches (the listener returns false), so the control's own behaviour (tap, scrub, its own hold action) is
 * unchanged. The fill is drawn in the view's overlay, over its content, in the palette's accent at a low opacity.
 * a view whose parts have holds (a grid cell, a list row) gives the part's rectangle under the finger
 * ({@link Area}); a view with its own touch listener calls {@link #watcher} from it instead of {@link #attach}.
 * The drag decision is {@link HoldMath}, host-tested ({@code HoldFillHostTest}).
 */
final class HoldFill {
    /** The fill's opacity (0 to 255): the accent colour stays readable text underneath. */
    static final int ALPHA = 80;

    interface Armed { boolean now(); }

    /** The rectangle (in the view's own coordinates) whose hold the finger at (x, y) starts, or null: no hold there now. */
    interface Area { Rect at(float x, float y); }

    private HoldFill() { }

    /**
     * Shows the sweep on the whole of {@code v} while it is held, over the system's long-press time. {@code armed} is asked at
     * each touch down: false (a control that is greyed, or being typed in, where a hold does nothing) shows no fill.
     * {@code radiusPx} rounds the fill's corners like the control's. Sets the view's touch listener.
     */
    static void attach(final View v, final int colour, final float radiusPx, final Armed armed) {
        v.setOnTouchListener(watcher(v, colour, radiusPx, 0, whole(v, armed)));
    }

    /** As {@link #attach}, for a view whose parts have holds: the sweep covers the part under the finger. */
    static void attach(final View v, final int colour, final float radiusPx, final Area area) {
        v.setOnTouchListener(watcher(v, colour, radiusPx, 0, area));
    }

    /** The whole view while {@code armed} says a hold would act. */
    static Area whole(final View v, final Armed armed) {
        return new Area() {
            @Override public Rect at(float x, float y) { return armed.now() ? new Rect(0, 0, v.getWidth(), v.getHeight()) : null; }
        };
    }

    /**
     * The watching touch listener itself (always returns false), for a view that already has a touch listener: call its
     * {@code onTouch} first from that listener. {@code durationMs} is the hold's own time, or 0 for the system's long-press time.
     */
    static View.OnTouchListener watcher(final View v, final int colour, final float radiusPx, final long durationMs, final Area area) {
        final Sweep sweep = new Sweep(v, colour, radiusPx);
        final ValueAnimator anim = ValueAnimator.ofFloat(0f, 1f);
        anim.setInterpolator(new LinearInterpolator());
        anim.addUpdateListener(new ValueAnimator.AnimatorUpdateListener() {
            @Override public void onAnimationUpdate(ValueAnimator a) { sweep.set((Float) a.getAnimatedValue()); }
        });
        final float slop = ViewConfiguration.get(v.getContext()).getScaledTouchSlop();
        final float[] down = new float[2];
        final boolean[] shown = new boolean[1];
        final Runnable stop = new Runnable() {
            @Override public void run() {
                anim.cancel();
                if (shown[0]) { v.getOverlay().remove(sweep); shown[0] = false; }
            }
        };
        v.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override public void onViewAttachedToWindow(View x) { }
            @Override public void onViewDetachedFromWindow(View x) { stop.run(); }
        });
        return new View.OnTouchListener() {
            @Override public boolean onTouch(View view, MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN: {
                        stop.run();
                        final Rect r = area.at(ev.getX(), ev.getY());
                        if (r == null || r.isEmpty()) return false;
                        down[0] = ev.getX();
                        down[1] = ev.getY();
                        sweep.setBounds(r);
                        sweep.set(0f);
                        v.getOverlay().add(sweep);
                        shown[0] = true;
                        anim.setDuration(durationMs > 0 ? durationMs : ViewConfiguration.getLongPressTimeout());
                        anim.start();
                        break;
                    }
                    case MotionEvent.ACTION_MOVE:
                        if (shown[0] && HoldMath.movedAway(down[0], down[1], ev.getX(), ev.getY(), slop)) stop.run();
                        break;
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL:
                    case MotionEvent.ACTION_POINTER_DOWN:   // a second finger (a pinch) is no hold
                        stop.run();
                        break;
                    default:
                        break;
                }
                return false;   // only watching: the control's own touch handling goes on as before
            }
        };
    }

    /**
     * The drawable: a rounded rectangle filled from the left edge to {@code share} of the width.
     * A view's overlay is drawn in its scrolled content coordinates: a view that scrolls its content (a single-line text box
     * keeps its text in a very wide line and may scroll it) would leave a fill at (0, 0) outside what is on screen, so the fill is
     * moved by the host's scroll (a view with no scroll is unchanged).
     */
    private static final class Sweep extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final View host;
        private final float radius;
        private float share;

        Sweep(View host, int colour, float radius) {
            this.host = host;
            paint.setColor(colour);
            paint.setAlpha(ALPHA);
            this.radius = radius;
        }

        void set(float s) { share = s; invalidateSelf(); }

        @Override public void draw(Canvas c) {
            Rect b = getBounds();
            if (share <= 0f || b.isEmpty()) return;
            int save = c.save();
            c.translate(host.getScrollX(), host.getScrollY());
            c.clipRect(b.left, b.top, b.left + Math.round(b.width() * share), b.bottom);
            c.drawRoundRect(new RectF(b), radius, radius, paint);
            c.restoreToCount(save);
        }

        @Override public void setAlpha(int a) { paint.setAlpha(a); }
        @Override public void setColorFilter(ColorFilter f) { paint.setColorFilter(f); }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
