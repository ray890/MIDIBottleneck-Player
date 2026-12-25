package org.midibottleneck.words;

import android.app.Activity;
import android.content.Context;
import android.graphics.Rect;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

/**
 * A number field for touch with the desktop's "drag to scrub, or type" behaviour: a tap without moving opens the
 * keyboard for typing; a sideways drag on the box changes the value (see {@link NumberScrub}) and never opens the keyboard;
 * touch and hold (without moving) opens the box's list of common values ({@link CommonValues}) when the owner gives one.
 * While typing, Done, the keyboard's Back/close button and a tap anywhere outside the box all apply the typed value and
 * leave the box (focus goes to the screen's home view, the keyboard is hidden). The owner supplies the value to start a
 * drag from and receives each new value; applying the typed text stays with the owner's focus-change listener.
 * <p>
 * the behaviour is shared by the player (its NumberBox adds the player's look) and the BASSMIDI Companion (its
 * voice limit box); it was the player's NumberBox. It has no look of its own: each app styles it.
 */
public class NumberField extends EditText {
    public interface Scrub {
        long current();
        void changed(long value);
    }

    private Scrub scrub;
    private long min, max = Long.MAX_VALUE;
    private View home;                 // takes the focus when typing ends
    private float downX, downY, originX;
    private long startValue, lastValue;
    private boolean down, scrubbing;
    private final float unit;          // finger travel per step, in pixels
    private final int slop;
    // touch and hold (without moving) opens the box's list of common values instead of the keyboard
    private Runnable onHold;
    private boolean held;
    private final Runnable holdFired = new Runnable() {
        @Override public void run() {
            if (!down || scrubbing || onHold == null) return;
            held = true;
            performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
            onHold.run();
        }
    };

    public NumberField(Context c) {
        super(c);
        setInputType(InputType.TYPE_CLASS_NUMBER);
        setImeOptions(EditorInfo.IME_ACTION_DONE);
        setSingleLine(true);
        unit = 2 * c.getResources().getDisplayMetrics().density;
        slop = ViewConfiguration.get(c).getScaledTouchSlop();
    }

    public void setRange(long min, long max) { this.min = min; this.max = max; }

    public void setScrub(Scrub scrub) { this.scrub = scrub; }

    /** runs once when a sideways drag that moved ends (lifted or cancelled); while one runs, isScrubbing() is true. */
    public void setOnScrubEnd(Runnable ended) { this.scrubEnd = ended; }
    public boolean isScrubbing() { return scrubbing; }
    private Runnable scrubEnd;

    private void endScrub() {
        final boolean was = scrubbing;
        scrubbing = false;
        if (was && scrubEnd != null) scrubEnd.run();
    }

    /** what touch and hold does (null = nothing: a hold then types like a tap). */
    public void setOnHold(Runnable onHold) { this.onHold = onHold; }

    /** Starts typing (the keyboard) as a tap does; "Custom..." in the list of common values uses it. */
    public void typeNow() { startTyping(); }

    /** The view that takes the focus when typing ends (the screen's root, which must be focusable in touch mode). */
    public void setHome(View home) { this.home = home; }

    @Override public boolean onTouchEvent(MotionEvent ev) {
        if (!isEnabled() || scrub == null || hasFocus()) return super.onTouchEvent(ev);   // typing: ordinary text handling
        switch (ev.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                down = true;
                scrubbing = false;
                held = false;
                downX = ev.getX();
                downY = ev.getY();
                startValue = lastValue = scrub.current();
                if (onHold != null) postDelayed(holdFired, ViewConfiguration.getLongPressTimeout());
                return true;
            case MotionEvent.ACTION_MOVE:
                if (!down) return true;
                if (!scrubbing && Math.abs(ev.getX() - downX) > slop && Math.abs(ev.getX() - downX) > Math.abs(ev.getY() - downY)) {
                    scrubbing = true;
                    removeCallbacks(holdFired);
                    originX = ev.getX();
                    if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(true);   // sideways drag is ours, not the scroll view's
                }
                if (scrubbing) {
                    long steps = (long) ((ev.getX() - originX) / unit);
                    long v = NumberScrub.map(startValue, steps, min, max);
                    if (v != lastValue) { lastValue = v; scrub.changed(v); }
                }
                return true;
            case MotionEvent.ACTION_UP:
                removeCallbacks(holdFired);
                if (down && !scrubbing && !held) {
                    down = false;
                    startTyping();
                }
                down = false;
                endScrub();
                return true;
            case MotionEvent.ACTION_CANCEL:
                removeCallbacks(holdFired);
                down = false;
                endScrub();
                return true;
            default:
                return true;
        }
    }

    /** a screen reader hears the number too, not only what the touches do. */
    @Override public void onInitializeAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeInfo info) {
        super.onInitializeAccessibilityNodeInfo(info);
        if (getContentDescription() != null) info.setContentDescription(SpokenNumber.of(getContentDescription(), getText()));
    }

    /** the hold asked for by a screen reader or switch control (no finger on the box) opens the list too. */
    @Override public boolean performAccessibilityAction(int action, android.os.Bundle arguments) {
        if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_LONG_CLICK && onHold != null && isEnabled() && !hasFocus()) { onHold.run(); return true; }
        return super.performAccessibilityAction(action, arguments);
    }

    private void startTyping() {
        requestFocus();
        selectAll();
        InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.showSoftInput(this, InputMethodManager.SHOW_IMPLICIT);
    }

    /** Ends typing: the owner's focus listener applies the text, the keyboard goes away and the focus moves to the home view. */
    public void finishTyping() {
        InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (home != null) home.requestFocus(); else clearFocus();   // losing the focus applies the value
        if (imm != null) imm.hideSoftInputFromWindow(getWindowToken(), 0);
    }

    /** The keyboard's Back (close) button: apply and leave. */
    @Override public boolean onKeyPreIme(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP && hasFocus()) {
            finishTyping();
            return true;
        }
        return super.onKeyPreIme(keyCode, event);
    }

    /**
     * Call at the start of an activity's dispatchTouchEvent: a finger going down anywhere outside the box that is being
     * typed in applies its value and leaves it (the touch itself still goes on to the view that was tapped).
     */
    public static void outsideTap(Activity a, MotionEvent ev) {
        if (ev.getActionMasked() != MotionEvent.ACTION_DOWN) return;
        View f = a.getCurrentFocus();
        if (!(f instanceof NumberField)) return;
        Rect r = new Rect();
        f.getGlobalVisibleRect(r);   // counted from the window, like getX() here; getRawX() counts from the screen (split screen, beside a camera notch)
        if (!r.contains((int) ev.getX(), (int) ev.getY())) ((NumberField) f).finishTyping();
    }

    /** The same for a plain text field (a dialog's number): the description given to it, plus the text in it at that moment. */
    public static void speak(final android.widget.EditText field) {
        field.setAccessibilityDelegate(new android.view.View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(android.view.View host, android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                if (host.getContentDescription() != null) info.setContentDescription(SpokenNumber.of(host.getContentDescription(), field.getText()));
            }
        });
    }
}
