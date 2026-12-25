package org.midibottleneck.player;

/**
 * Track routing): how far a page that scrolls must move on opening so that a box that sticks out under the
 * bottom edge of the scrolling area (the panel pinned below it) shows whole. Pure arithmetic (host-tested).
 */
final class ScrollFit {
    private ScrollFit() { }

    /**
     * The extra scroll distance (px, never negative) that brings the bottom of the box into view.
     *
     * @param boxTop    top of the box in the scrolled content's own coordinates
     * @param boxBottom bottom of the box (with its bottom margin) in the same coordinates
     * @param scrollY   how far the content is scrolled now
     * @param viewport  height of the visible part of the scrolling area
     * @param contentH  height of the whole scrolled content (the scroll can never go past contentH - viewport)
     *
     * The box's own top is never pushed out of view: when the box is taller than the viewport only its top is brought in.
     */
    static int extraScroll(int boxTop, int boxBottom, int scrollY, int viewport, int contentH) {
        int overhang = boxBottom - (scrollY + viewport);
        if (overhang <= 0) return 0;
        int most = Math.max(0, boxTop - scrollY);          // moving further would hide the box's own top
        int room = Math.max(0, contentH - viewport - scrollY);
        return Math.min(overhang, Math.min(most, room));
    }

    /**
     * How far under a list's top edge the chosen row begins, so that the row above it is in sight and shows that there is more above
     * The chosen row stays whole: where both do not fit, only the lower part of the row above shows; a chosen row as
     * high as the list begins at the top.
     *
     * @param above  height of the row above, with the line between the two
     * @param chosen height of the chosen row
     * @param list   height of the visible part of the list
     */
    static int belowRowAbove(int above, int chosen, int list) {
        return Math.max(0, Math.min(above, list - chosen));
    }
}
