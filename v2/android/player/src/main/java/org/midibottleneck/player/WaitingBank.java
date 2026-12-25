package org.midibottleneck.player;

/**
 * the soundfont chosen while another one was still loading (the app was closed behind the file picker, came back with
 * the choice and was loading the soundfont of last time). It waits for its turn instead of being dropped without a word. Only the
 * newest choice counts. Used on the main thread only. Pure Java (host-tested).
 */
final class WaitingBank<T> {
    private T bank;

    void put(T chosen) { bank = chosen; }

    void clear() { bank = null; }

    boolean waits() { return bank != null; }

    /** The choice, once, when nothing is loading any more; else null. */
    T take(boolean loading) {
        if (loading) return null;
        final T out = bank;
        bank = null;
        return out;
    }
}
