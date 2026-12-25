package org.midibottleneck.player;

/** how far a page scrolls so that a part just opened can be seen. No Android classes, so the host test runs it. */
final class Reveal {
    private Reveal() { }

    /**
     * The pixels to scroll down. `top` = the top of the button or heading that was tapped, `bottom` = the end of what it opened (both in
     * the page's own coordinates), `scroll` and `height` = the part of the page on the screen, `gap` = the room left at the edge.
     * 0 when all of it is on the screen already; never so far that what was tapped leaves the screen.
     */
    static int by(int top, int bottom, int scroll, int height, int gap) {
        final int need = bottom + gap - (scroll + height);
        final int room = top - gap - scroll;
        return Math.max(0, Math.min(need, room));
    }
}
