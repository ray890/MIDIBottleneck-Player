package org.midibottleneck.player;

/**
 * The timing rules of the companion status link, apart from Android: when an open link is closed to look again, and when
 * a closed link is tried again. {@link CompanionStatusReader} evaluates them from a timer on its own worker thread every
 * {@link #TICK_MS}, so they work while the player is in the background (the screen's per-frame callback is not running then).
 */
final class CompanionLinkRules {
    private CompanionLinkRules() { }

    /** How often the worker thread evaluates the rules. */
    static final long TICK_MS = 500;
    /** A link with no status for this long is closed and looked for again. */
    static final long REOPEN_AFTER_MS = 6000;
    /** A failed or missing link is tried again after this long. */
    static final long RETRY_MS = 5000;

    /**
     * @param hasStatus  a status message has been received on this link
     * @param ageMs      the age of the newest status (used when {@code hasStatus})
     * @param sinceOpenMs time since the link opened (used when no status has arrived yet)
     */
    static boolean shouldClose(boolean connected, boolean hasStatus, long ageMs, long sinceOpenMs) {
        return connected && (hasStatus ? ageMs : sinceOpenMs) > REOPEN_AFTER_MS;
    }

    static boolean shouldTryOpen(boolean connected, boolean opening, long now, long lastTry) {
        return !connected && !opening && now - lastTry >= RETRY_MS;
    }
}
