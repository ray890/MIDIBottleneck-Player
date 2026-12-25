package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.text.Layout;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.style.StyleSpan;
import android.os.Bundle;
import android.view.GestureDetector;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;

/**
 * The parts list of the Track routing page, drawn by hand: one rounded two-line card per part ("Melody · ch 1 — Grand
 * Piano, 12,004 notes" / "Plays on: Automatic (channel 1) · Own channel"), tinted like the desktop list (no channel, left
 * out, warning). Only the rows of the current filter are shown. The view is as tall as all its rows and sits inside the
 * page's scroll view, so the page scrolls as a whole; only the rows that are on screen are drawn. A tap on a card reports
 * its model row (the page then opens that part's "Plays on" choice). Text wraps to the width, so nothing is cut off.
 */
final class LaneListView extends View {
    interface Listener {
        void rowTapped(int modelRow);
    }

    private final Palette pal;
    private final float density;
    private final TextPaint headPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG), bodyPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG),
            placeholderPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF box = new RectF();
    private final Rect clip = new Rect();
    private final GestureDetector taps;
    private final int pad, gap, radius;

    private LaneRows rows = new LaneRows(null);
    private int[] shown = new int[0];
    private String playsOnWord = "";
    private Layout[] heads = new Layout[0], bodies = new Layout[0];
    private int[] tops = new int[0], bottoms = new int[0];
    private int builtWidth = -1, totalHeight;
    private String placeholder = "";
    private Layout placeholderLayout;
    private Listener listener;

    LaneListView(Context c, Palette p) {
        super(c);
        pal = p;
        density = c.getResources().getDisplayMetrics().density;
        pad = Math.round(12 * density);
        gap = Math.round(6 * density);
        radius = Math.round(Ui.CONTROL_RADIUS * density);
        float scale = c.getResources().getConfiguration().fontScale;
        headPaint.setTextSize(Ui.BODY * density * scale);
        bodyPaint.setTextSize(Ui.LABEL * density * scale);
        placeholderPaint.setTextSize(Ui.LABEL * density * scale);
        placeholderPaint.setColor(p.textSecondary);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(density);
        taps = new GestureDetector(c, new GestureDetector.SimpleOnGestureListener() {
            @Override public boolean onDown(MotionEvent e) { return true; }
            @Override public boolean onSingleTapUp(MotionEvent e) {
                int k = LaneRows.rowAt(bottoms, shown.length, Math.round(e.getY()));
                // The gap between two cards belongs to the card above it, so every pixel of the list is a target.
                tap(k);
                return true;
            }
        });
        setFocusable(true);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
    }

    void setListener(Listener l) { listener = l; }

    /** Shown instead of the rows while there are none (for example while the first plan is calculated). */
    void setPlaceholder(String text) {
        if (text == null) text = "";
        if (text.equals(placeholder)) return;
        placeholder = text;
        builtWidth = -1;
        requestLayout();
        invalidate();
    }

    /** The parts, the model rows to show (the filter's) and the core's word "Plays on". */
    void setRows(LaneRows all, int[] visible, String playsOn) {
        rows = all;
        shown = visible == null ? new int[0] : visible;
        playsOnWord = playsOn == null ? "" : playsOn;
        keyRow = Math.max(0, Math.min(keyRow, shown.length - 1));
        if (readerRow >= shown.length) readerRow = -1;
        hoverRow = -1;
        sendAccessibilityEvent(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
        builtWidth = -1;
        requestLayout();
        invalidate();
    }

    // ---- the rows answered touch only. The arrow keys now walk them and Enter opens one; a screen reader gets each
    // row with its text (LaneRows.describe).

    private int keyRow, readerRow = -1, hoverRow = -1;   // positions in shown; -1 = none
    private boolean keyHeld;

    private void tap(int k) { if (k >= 0 && k < shown.length && listener != null) listener.rowTapped(shown[k]); }

    private void rowBounds(int k, Rect out) {
        build(getWidth());
        if (k < 0 || k >= shown.length) out.set(0, 0, getWidth(), getHeight());
        else out.set(0, tops[k], getWidth(), bottoms[k] - gap);
    }

    private void bringToScreen(int k) {
        final Rect r = new Rect();
        rowBounds(k, r);
        requestRectangleOnScreen(r);
    }

    private static boolean presses(int key) { return key == KeyEvent.KEYCODE_ENTER || key == KeyEvent.KEYCODE_DPAD_CENTER || key == KeyEvent.KEYCODE_NUMPAD_ENTER || key == KeyEvent.KEYCODE_SPACE; }

    @Override public boolean onKeyDown(int key, KeyEvent ev) {
        if (shown.length > 0 && (key == KeyEvent.KEYCODE_DPAD_DOWN || key == KeyEvent.KEYCODE_DPAD_UP)) {
            final int to = LaneRows.keyStep(keyRow, shown.length, key == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : -1);
            if (to < 0) return super.onKeyDown(key, ev);   // past the first or last row: on to the next control
            keyRow = to;
            bringToScreen(to);
            invalidate();
            return true;
        }
        if (shown.length > 0 && presses(key)) { keyHeld = true; return true; }
        return super.onKeyDown(key, ev);
    }

    @Override public boolean onKeyUp(int key, KeyEvent ev) {
        if (!keyHeld || !presses(key)) return super.onKeyUp(key, ev);
        keyHeld = false;
        if (!ev.isCanceled()) tap(keyRow);
        return true;
    }

    @Override protected void onFocusChanged(boolean gained, int direction, Rect before) {
        keyHeld = false;
        if (gained && direction == FOCUS_UP) keyRow = Math.max(0, shown.length - 1);
        else if (gained && direction == FOCUS_DOWN) keyRow = 0;
        super.onFocusChanged(gained, direction, before);
    }

    @Override public void getFocusedRect(Rect r) { rowBounds(keyRow, r); }

    private void tellReader(int type, int k) {
        final AccessibilityManager am = (AccessibilityManager) getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (am == null || !am.isEnabled() || getParent() == null || k < 0 || k >= shown.length) return;
        final AccessibilityEvent e = AccessibilityEvent.obtain(type);
        e.setPackageName(getContext().getPackageName());
        e.setClassName("android.widget.Button");
        e.setContentDescription(rows.describe(shown[k], playsOnWord));
        e.setSource(this, k);
        getParent().requestSendAccessibilityEvent(this, e);
    }

    @Override public boolean dispatchHoverEvent(MotionEvent ev) {
        final AccessibilityManager am = (AccessibilityManager) getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (shown.length == 0 || am == null || !am.isTouchExplorationEnabled()) return super.dispatchHoverEvent(ev);
        final int k = ev.getActionMasked() == MotionEvent.ACTION_HOVER_EXIT ? -1 : LaneRows.rowAt(bottoms, shown.length, Math.round(ev.getY()));
        if (k != hoverRow) {
            tellReader(AccessibilityEvent.TYPE_VIEW_HOVER_EXIT, hoverRow);
            hoverRow = k;
            tellReader(AccessibilityEvent.TYPE_VIEW_HOVER_ENTER, k);
        }
        return true;
    }

    @Override public AccessibilityNodeProvider getAccessibilityNodeProvider() { return shown.length == 0 ? null : nodes; }

    private final AccessibilityNodeProvider nodes = new AccessibilityNodeProvider() {
        @Override public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
            if (id == View.NO_ID) {
                final AccessibilityNodeInfo all = AccessibilityNodeInfo.obtain(LaneListView.this);
                onInitializeAccessibilityNodeInfo(all);
                for (int k = 0; k < shown.length; k++) all.addChild(LaneListView.this, k);
                return all;
            }
            if (id < 0 || id >= shown.length) return null;
            final AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain();
            info.setPackageName(getContext().getPackageName());
            info.setClassName("android.widget.Button");
            info.setSource(LaneListView.this, id);
            info.setParent(LaneListView.this);
            info.setContentDescription(rows.describe(shown[id], playsOnWord));
            final Rect r = new Rect(), seen = new Rect();
            rowBounds(id, r);
            info.setBoundsInParent(r);
            info.setVisibleToUser(isShown() && getLocalVisibleRect(seen) && Rect.intersects(seen, r));
            final int[] at = new int[2];
            getLocationOnScreen(at);
            r.offset(at[0], at[1]);
            info.setBoundsInScreen(r);
            info.setEnabled(true);
            info.setClickable(true);
            info.addAction(AccessibilityNodeInfo.ACTION_CLICK);
            info.setAccessibilityFocused(readerRow == id);
            info.addAction(readerRow == id ? AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS : AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS);
            return info;
        }

        @Override public boolean performAction(int id, int action, Bundle arguments) {
            if (id == View.NO_ID) return performAccessibilityAction(action, arguments);
            if (id < 0 || id >= shown.length) return false;
            if (action == AccessibilityNodeInfo.ACTION_CLICK) { tap(id); return true; }
            if (action == AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS && readerRow != id) {
                readerRow = id;
                bringToScreen(id);
                invalidate();
                tellReader(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED, id);
                return true;
            }
            if (action == AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS && readerRow == id) {
                readerRow = -1;
                invalidate();
                tellReader(AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED, id);
                return true;
            }
            return false;
        }
    };

    LaneRows rows() { return rows; }

    int shownCount() { return shown.length; }

    @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
        super.onInitializeAccessibilityNodeInfo(info);
        info.setClassName("android.widget.ListView");
        if (shown.length == 0 && !placeholder.isEmpty()) info.setContentDescription(placeholder);
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int w = MeasureSpec.getSize(widthSpec);
        build(w);
        setMeasuredDimension(w, totalHeight);
    }

    private static Layout layout(CharSequence text, TextPaint paint, int width) {
        return StaticLayout.Builder.obtain(text, 0, text.length(), paint, Math.max(1, width)).setAlignment(Layout.Alignment.ALIGN_NORMAL).build();
    }

    private void build(int width) {
        if (width == builtWidth) return;
        builtWidth = width;
        final int n = shown.length;
        heads = new Layout[n];
        bodies = new Layout[n];
        tops = new int[n];
        bottoms = new int[n];
        int y = 0;
        final int inner = width - 2 * pad;
        for (int k = 0; k < n; k++) {
            final int i = shown[k];
            SpannableString head = new SpannableString(rows.headline(i));
            head.setSpan(new StyleSpan(Typeface.BOLD), 0, Math.min(head.length(), rows.part(i).length()), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            heads[k] = layout(head, headPaint, inner);
            bodies[k] = layout(rows.detail(i, playsOnWord), bodyPaint, inner);
            tops[k] = y;
            y += pad / 2 + heads[k].getHeight() + gap / 2 + bodies[k].getHeight() + pad / 2 + gap;
            bottoms[k] = y;
        }
        if (n == 0 && !placeholder.isEmpty()) {
            placeholderLayout = layout(placeholder, placeholderPaint, inner);
            y = placeholderLayout.getHeight() + 2 * pad;
        } else {
            placeholderLayout = null;
        }
        totalHeight = y;
    }

    @Override protected void onDraw(Canvas canvas) {
        build(getWidth());
        if (placeholderLayout != null) {
            canvas.save();
            canvas.translate(pad, pad);
            placeholderLayout.draw(canvas);
            canvas.restore();
            return;
        }
        final int n = shown.length;
        if (n == 0 || !canvas.getClipBounds(clip)) return;
        int first = Math.max(0, LaneRows.rowAt(bottoms, n, Math.max(0, clip.top)));
        for (int k = first; k < n && tops[k] < clip.bottom; k++) {
            final int style = rows.style(shown[k]);
            final int top = tops[k], bottom = bottoms[k] - gap;
            box.set(0, top, getWidth(), bottom);
            fill.setStyle(Paint.Style.FILL);
            fill.setColor(LaneRows.tint(pal, style));
            canvas.drawRoundRect(box, radius, radius, fill);
            line.setColor(pal.outline);
            canvas.drawRoundRect(box, radius, radius, line);
            if (k == keyRow && isFocused()) {   // where the arrow keys stand: the mark every focused button here has
                line.setColor(pal.accent);
                line.setStrokeWidth(3 * density);
                box.inset(1.5f * density, 1.5f * density);
                canvas.drawRoundRect(box, radius, radius, line);
                line.setStrokeWidth(density);
            }
            final boolean tinted = style != LaneRows.NORMAL;
            headPaint.setColor(pal.text);
            bodyPaint.setColor(tinted ? pal.text : pal.textSecondary);
            canvas.save();
            canvas.translate(pad, top + pad / 2f);
            heads[k].draw(canvas);
            canvas.translate(0, heads[k].getHeight() + gap / 2f);
            bodies[k].draw(canvas);
            canvas.restore();
        }
    }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        boolean handled = taps.onTouchEvent(ev);
        return handled || super.onTouchEvent(ev);
    }
}
