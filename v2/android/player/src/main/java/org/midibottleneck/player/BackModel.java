package org.midibottleneck.player;

/**
 * what the Back button (or gesture) does. Pure Java, host-tested (BackHostTest).
 * The main screen needs two presses within {@link #WINDOW_MS} to close; the file picker goes up one folder at a time.
 */
final class BackModel {
    /** The second Back must come within this many milliseconds of the first. */
    static final long WINDOW_MS = 2000;

    /** The picker's answers. */
    static final int CLOSE = 0, UP = 1, STORAGE_LIST = 2;

    private long first = -1;

    /** Call on each Back at the main screen; true when this is the second press in time (the screen should close). */
    boolean confirmClose(long nowMs) {
        if (first >= 0 && nowMs >= first && nowMs - first <= WINDOW_MS) { first = -1; return true; }
        first = nowMs;
        return false;
    }

    /**
     * The picker's Back. {@code path} is the folder shown (null = the storage list or nothing remembered), {@code parent}
     * the folder one level up (null at a storage root), {@code volumes} how many storage places there are.
     */
    static int pickerBack(boolean browseTab, String path, String parent, int volumes) {
        if (path == null) return CLOSE;
        if (parent != null) return UP;
        if (browseTab && volumes > 1) return STORAGE_LIST;
        return CLOSE;
    }
}
