package org.midibottleneck.player;

/** The pure arithmetic of the graph's touch gestures. No Android classes, so the host test runs it. */
final class GraphGestures {
    private GraphGestures() { }

    /**
     * The shared graph zooms by 0.8 per 120 wheel units; this is how many units a pinch of the given span ratio
     * (new span / old span, above 1 = fingers apart = zoom in) is worth.
     */
    static int wheelDelta(float spanRatio) {
        if (!(spanRatio > 0f) || Float.isInfinite(spanRatio)) return 0;
        double steps = Math.log(spanRatio) / Math.log(1.25);
        double delta = Math.rint(steps * 120.0);
        if (delta > 1200) delta = 1200;
        if (delta < -1200) delta = -1200;
        return (int) delta;
    }

    /** True when a finger moved far enough from where it went down to count as a drag, not a tap. */
    static boolean isDrag(float downX, float downY, float x, float y, float slop) {
        float dx = x - downX, dy = y - downY;
        return dx * dx + dy * dy > slop * slop;
    }

    /** What one finger on the graph means so far: still a tap or a hold, a drag along the song, an up-or-down drag that belongs to the page, or not yet clear. */
    static final int STILL = 0, SIDEWAYS = 1, UP_DOWN = 2, UNCLEAR = 3;

    /**
     * the direction of a drag that has not been decided yet. A drag at least as wide as high is the graph's, as before. One higher than
     * wide is the page's, but only from the height at which Android's own ScrollView starts to scroll (more than the touch slop up or down); until then
     * it is unclear, so that no drag ends up with neither. {@code pageScrolls} false (the graph alone, full screen): every drag is the graph's.
     */
    static int direction(float downX, float downY, float x, float y, float slop, boolean pageScrolls) {
        if (!isDrag(downX, downY, x, y, slop)) return STILL;
        final float dx = Math.abs(x - downX), dy = Math.abs(y - downY);
        if (!pageScrolls || dx >= dy) return SIDEWAYS;
        return dy > slop ? UP_DOWN : UNCLEAR;
    }

    /**
     * The distance between two fingers: the straight line between them, whatever the direction. Near-horizontal,
     * near-vertical and diagonal pairs of the same distance give the same value, so a pinch works in any finger direction
     * (the graph zooms along the time axis only, but the fingers need not lie along it).
     */
    static float span(float x0, float y0, float x1, float y1) {
        double dx = x1 - x0, dy = y1 - y0;
        return (float) Math.sqrt(dx * dx + dy * dy);
    }

    /**
     * Turns the changing distance of two fingers into wheel units, in steps. Unlike Android's ScaleGestureDetector it never
     * ends the gesture because the fingers came close (that detector gives up below a minimum span of about 27 dp, which
     * is what stopped a pinch early): a span below {@code minSpan} is simply counted as {@code minSpan}. A change too
     * small for one wheel unit is kept and added to the next, so a slow pinch is not lost.
     */
    static final class Pinch {
        private final float minSpan;
        private float reference;
        private boolean active;

        Pinch(float minSpan) { this.minSpan = Math.max(1f, minSpan); }

        boolean active() { return active; }

        /** Two fingers went down at this distance. */
        void begin(float span) {
            reference = Math.max(minSpan, span);
            active = true;
        }

        /** The fingers are now this far apart; returns the wheel units to apply (0 = nothing yet). */
        int move(float span) {
            if (!active || !(span >= 0f) || Float.isInfinite(span)) return 0;
            float now = Math.max(minSpan, span);
            int delta = wheelDelta(now / reference);
            // the reference moves only by what was applied (the part below one wheel unit stays for the next move)
            if (delta != 0) reference *= (float) Math.pow(1.25, delta / 120.0);
            return delta;
        }

        /** A finger went up. */
        void end() { active = false; }
    }
}
