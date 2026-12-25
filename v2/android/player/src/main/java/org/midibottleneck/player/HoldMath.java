package org.midibottleneck.player;

/**
 * the pure decision of {@link HoldFill} (host-tested): has a finger that went down at one point and is
 * now at another moved far enough to be a drag, so that it is no longer a hold.
 */
final class HoldMath {
    private HoldMath() { }

    /** True when the finger is further than {@code slop} (the touch system's own distance) from where it went down. */
    static boolean movedAway(float downX, float downY, float x, float y, float slop) {
        float dx = x - downX, dy = y - downY;
        return dx * dx + dy * dy > slop * slop;
    }
}
