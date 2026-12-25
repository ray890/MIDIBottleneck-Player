package org.midibottleneck.player;

import android.graphics.Rect;
import android.view.MotionEvent;
import android.view.TouchDelegate;
import android.view.View;
import android.view.ViewGroup;

/**
 * (the user's less empty height): a control that is drawn lower than {@link Ui#COMPACT_TOUCH} still takes a finger over that height.
 * Set on a box around the controls ({@link #give}); Android asks it only for touches that no view of the box took itself, so a neighbour
 * never loses a tap. The framework's own class serves one view and always reports its middle; this one serves several and keeps the finger's place
 * along the control (the timeline needs it).
 */
final class TouchRoom extends TouchDelegate {
    private final ViewGroup box;
    private final View[] controls;
    private View target;                       // the control that has the finger now

    private TouchRoom(ViewGroup box, View[] controls) {
        super(new Rect(), controls[0]);
        this.box = box;
        this.controls = controls;
    }

    static void give(ViewGroup box, View... controls) { box.setTouchDelegate(new TouchRoom(box, controls)); }

    /** The middle of a control of height {@code height} from {@code top} (px) reaches over {@code least} px: true when {@code y} is inside. */
    static boolean inRoom(float y, int top, int height, int least) {
        final float more = Math.max(0, least - height) / 2f;
        return y >= top - more && y < top + height + more;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            target = null;
            final int least = Ui.dp(box.getContext(), Ui.COMPACT_TOUCH);
            final Rect r = new Rect();
            for (View v : controls) {
                if (!v.isShown() || !v.isEnabled()) continue;
                r.set(0, 0, v.getWidth(), v.getHeight());
                box.offsetDescendantRectToMyCoords(v, r);
                if (e.getX() >= r.left && e.getX() < r.right && inRoom(e.getY(), r.top, r.height(), least)) { target = v; break; }
            }
        }
        final View v = target;
        if (v == null) return false;
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) target = null;
        final Rect at = new Rect(0, 0, 0, 0);
        box.offsetDescendantRectToMyCoords(v, at);
        final MotionEvent own = MotionEvent.obtain(e);
        final float y = e.getY() - at.top;
        // inside the control for a finger in the room beside it; further away it stays outside, so that sliding off takes the tap back as usual
        final boolean near = inRoom(e.getY(), at.top, v.getHeight(), Ui.dp(box.getContext(), Ui.COMPACT_TOUCH));
        own.setLocation(e.getX() - at.left, near ? Math.max(0, Math.min(v.getHeight() - 1, y)) : y);
        final boolean taken = v.dispatchTouchEvent(own);
        own.recycle();
        return taken;
    }
}
