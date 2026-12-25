package org.midibottleneck.player;

/**
 * Where the "?" and reset icons of a tapped box sit vertically. The user's words: "slightly moved down so half of it
 * is inside and outside of the top border of the box, it may be allowed to overlap the box caption but don't overlap the value
 * text (0 or 1 pixel higher than the top pixel of the value text field)".
 * So the circle is centred on the box's top border line, and its bottom edge never goes below the top of the value text
 * (the circle's last pixel row is at least one pixel above the value's first). Plain Java (host-tested); all values in pixels,
 * in one coordinate system (the window's).
 */
final class IconOverlayGeometry {
    private IconOverlayGeometry() {}

    /** The value of {@code valueTop} that means "not known": only the centring applies. */
    static final int UNKNOWN = Integer.MIN_VALUE;

    /**
     * The top of the icon bar (the transparent touch area, {@code touch} px tall, with the visible circle {@code icon} px tall
     * centred in it).
     *
     * @param boxTop   the box's top border line (its first pixel row)
     * @param valueTop the first pixel row of the value text field, or {@link #UNKNOWN}
     */
    static int barTop(int boxTop, int valueTop, int touch, int icon) {
        int margin = (touch - icon) / 2;                       // transparent rows above the circle inside the bar
        int centred = boxTop - icon / 2 - margin;              // the circle's middle on the border line
        if (valueTop == UNKNOWN) return centred;
        int highest = valueTop - icon - margin;                // the circle's bottom edge (exclusive) at the value's first row: its last row is 1 px above
        return Math.min(centred, highest);
    }

    /** The first pixel row of the visible circle for a bar top. */
    static int circleTop(int barTop, int touch, int icon) { return barTop + (touch - icon) / 2; }
}
