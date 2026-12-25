package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;

/**
 * The big slider of the Channels sheet: a 48 dp tall touch area (the whole height takes the finger, so no precise tap on a thin
 * thumb is needed), a thick track, a 30 dp thumb and, for a range with a middle (pitch bend), a centre mark. A press anywhere on
 * the track jumps there and keeps following the finger. The slider only reports the value under the finger; the page sends it
 * to the shared editor and sets the value back from the editor, so the slider never invents a value of its own.
 */
final class ValueSlider extends View {
    interface Listener {
        /** The finger is on the track and stands for {@code value}; {@code finished} is true when it lifted. */
        void onValue(int value, boolean finished);
        /** A screen reader asked for a step (+1 or -1). */
        void onStep(int direction);
    }

    private final Palette pal;
    private final float density;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private int min, max = 127, value;
    private boolean dragging, forced;
    private String minText = "", maxText = "";
    private float size = 1;   // less than 1 in "Fit to screen"
    private Listener listener;

    ValueSlider(Context c, Palette p) {
        super(c);
        pal = p;
        density = c.getResources().getDisplayMetrics().density;
        setMinimumHeight(Math.round(36 * density));
        setContentDescription("Value slider");
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        setFocusable(true);   // the arrow keys step it, as on every other slider of the app
    }

    void setListener(Listener l) { listener = l; }

    void setRange(int minimum, int maximum) {
        if (minimum == min && maximum == max) return;
        min = minimum;
        max = Math.max(minimum, maximum);
        invalidate();
    }

    /** The value the editor holds now (ignored while the finger is on the slider). */
    void setValue(int v, boolean isForced) {
        if (dragging) return;
        if (v == value && isForced == forced) return;
        value = v;
        forced = isForced;
        invalidate();
    }

    /** the ends of the range, small under the ends of the track: they had a line of their own under the slider. */
    void setEnds(String least, String most) {
        if (least.equals(minText) && most.equals(maxText)) return;
        minText = least;
        maxText = most;
        invalidate();
    }

    void setSmall(float s) { size = s; }

    private float left() { return 18 * density * size; }
    private float right() { return getWidth() - 18 * density * size; }

    @Override protected void onMeasure(int w, int h) {
        setMeasuredDimension(MeasureSpec.getSize(w), MeasureSpec.getMode(h) == MeasureSpec.EXACTLY ? MeasureSpec.getSize(h) : Math.round(48 * density));
    }

    @Override protected void onDraw(Canvas canvas) {
        final float density = this.density * size, l = left(), r = right();
        final float cy = getHeight() / 2f - 5 * density;
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pal.textSecondary);
        paint.setTextSize(Math.min(11 * this.density * Math.min(1.3f, getResources().getConfiguration().fontScale), 0.26f * getHeight()));
        final float base = getHeight() - paint.descent();
        canvas.drawText(minText, Math.max(0, l - paint.measureText(minText) / 2), base, paint);
        final float mw = paint.measureText(maxText);
        canvas.drawText(maxText, Math.min(getWidth() - mw, r - mw / 2), base, paint);
        final float x = l + ChannelSheetModel.fraction(value, min, max) * (r - l);
        paint.setStyle(Paint.Style.FILL);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeWidth(8 * density);
        paint.setColor(ChannelPalette.gridLine(pal));
        canvas.drawLine(l, cy, r, cy, paint);   // the empty track, as visible as the grid lines
        paint.setColor(pal.accent);
        final float from = ChannelSheetModel.hasCentre(min, max) ? l + ChannelSheetModel.fraction(0, min, max) * (r - l) : l;
        canvas.drawLine(from, cy, x, cy, paint);
        if (ChannelSheetModel.hasCentre(min, max)) {
            paint.setColor(pal.text);
            paint.setStrokeWidth(2 * density);
            final float c = l + ChannelSheetModel.fraction(0, min, max) * (r - l);
            canvas.drawLine(c, cy - 14 * density, c, cy + 14 * density, paint);
        }
        paint.setColor(pal.surface);
        canvas.drawCircle(x, cy, (dragging ? 17 : 15) * density, paint);
        paint.setColor(pal.accent);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(4 * density);
        canvas.drawCircle(x, cy, (dragging ? 15 : 13) * density, paint);
    }

    /** Left and right (and - and +) step the value as the buttons beside the slider do; the page sends and keeps each step. */
    @Override public boolean onKeyDown(int key, android.view.KeyEvent ev) {
        final int way = stepOf(key);
        if (way == 0 || !isEnabled() || listener == null) return super.onKeyDown(key, ev);
        listener.onStep(way);
        return true;
    }

    /** +1, -1 or 0 (not a key of the slider). */
    static int stepOf(int key) {
        switch (key) {
            case android.view.KeyEvent.KEYCODE_DPAD_RIGHT: case android.view.KeyEvent.KEYCODE_PLUS: case android.view.KeyEvent.KEYCODE_EQUALS: return 1;
            case android.view.KeyEvent.KEYCODE_DPAD_LEFT: case android.view.KeyEvent.KEYCODE_MINUS: return -1;
            default: return 0;
        }
    }

    private int valueAtX(float x) {
        final float l = left(), r = right();
        return ChannelSheetModel.valueAt(r <= l ? 0f : (x - l) / (r - l), min, max);
    }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        if (!isEnabled() && !dragging) return false;
        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                getParent().requestDisallowInterceptTouchEvent(true);
                dragging = true;
                value = valueAtX(ev.getX());
                invalidate();
                if (listener != null) listener.onValue(value, false);
                return true;
            case MotionEvent.ACTION_MOVE:
                if (dragging) {
                    final int v = valueAtX(ev.getX());
                    if (v != value) {
                        value = v;
                        invalidate();
                        if (listener != null) listener.onValue(value, false);
                    }
                }
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                if (dragging) {
                    dragging = false;
                    if (ev.getActionMasked() == MotionEvent.ACTION_UP) value = valueAtX(ev.getX());   // a cancelled touch can come with place 0, which is the least value
                    invalidate();
                    if (listener != null) listener.onValue(value, true);
                }
                return true;
            default:
                return true;
        }
    }

    @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
        super.onInitializeAccessibilityNodeInfo(info);
        info.setClassName("android.widget.SeekBar");
        info.setRangeInfo(AccessibilityNodeInfo.RangeInfo.obtain(AccessibilityNodeInfo.RangeInfo.RANGE_TYPE_INT, min, max, value));
        info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
        info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
    }

    @Override public boolean performAccessibilityAction(int action, Bundle arguments) {
        if (action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD || action == AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) {
            if (listener != null) listener.onStep(action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ? 1 : -1);
            return true;
        }
        return super.performAccessibilityAction(action, arguments);
    }
}
