package org.midibottleneck.player;

/**
 * The BUSY rule: the companion synth reports BUSY (its "Report busy" policy: its buffer is more than half full)
 * in its status message; Android MIDI has no way to tell a sender "wait", so the player does it itself by holding its own
 * sending. The rule, exactly:
 * <ol>
 *   <li>When a status message with BUSY arrives and no BUSY episode is running, a new episode begins and the player holds
 *       sending for at most {@link #HOLD_MS} (2 s) from that moment. The events that are not sent stay in the player's own
 *       queue, so its Queue and Lag figures show the hold; nothing is dropped.</li>
 *   <li>The hold ends at once when a status message arrives without BUSY.</li>
 *   <li>The hold also ends when 2 s have passed since the episode began, even if BUSY is still reported. Then the player
 *       sends at full speed again (the synth's own policy drops what it cannot take) and does NOT hold again until it has
 *       seen a status message without BUSY. So a synth that stays BUSY can slow the player by 2 s once, never forever.</li>
 *   <li>A hold also ends when no status message has arrived for {@link #SILENCE_MS} (2 s): a BUSY flag that is no longer
 *       refreshed counts as cleared.</li>
 *   <li>Stop, Pause, a change of output and leaving the synth as the output end the hold at once.</li>
 * </ol>
 * The hold itself runs in the native player (routed_output.h waits before each burst of sends, in slices of 2 ms, against a
 * deadline this class hands over through {@link Gate#holdFor}); the time it really waited is counted there
 * ({@code RouteNative.holdStats}). This class is the pure decision part, run with a fake clock in the host tests: every method
 * takes the time in milliseconds. Threads: all calls under one lock (the MIDI receiver thread and the main thread).
 */
final class BusyHold {
    static final long HOLD_MS = 2000, SILENCE_MS = 2000;

    /** The native side: hold sending for up to {@code ms} from now; 0 = end the hold now. */
    interface Gate { void holdFor(long ms); }

    private final Gate gate;
    private boolean episode;       // BUSY seen and no status without BUSY since
    private boolean expired;       // this episode's 2 s are over (no new hold in it)
    private long episodeStart;
    private long lastStatus = Long.MIN_VALUE / 4;
    private int episodes, timeouts;

    BusyHold(Gate gate) { this.gate = gate; }

    /** A status message arrived at {@code nowMs}. */
    synchronized void onStatus(boolean busy, long nowMs) {
        lastStatus = nowMs;
        if (busy) {
            if (!episode) {
                episode = true;
                expired = false;
                episodeStart = nowMs;
                episodes++;
                gate.holdFor(HOLD_MS);
            }
        } else if (episode) {
            episode = false;
            expired = false;
            gate.holdFor(0);
        }
    }

    /** Called now and then (the screen refresh): ends a hold whose status went silent, and notes a hold that ran out. */
    synchronized void tick(long nowMs) {
        if (!episode) return;
        if (nowMs - lastStatus > SILENCE_MS) {
            episode = false;
            expired = false;
            gate.holdFor(0);
        } else if (!expired && nowMs - episodeStart >= HOLD_MS) {
            expired = true;
            timeouts++;
        }
    }

    /** Ends any hold at once (Stop, Pause, output changed, the synth is no longer the output). */
    synchronized void release() {
        episode = false;
        expired = false;
        gate.holdFor(0);
    }

    /** True while the player is (by this rule) holding its sending at {@code nowMs}. */
    synchronized boolean holding(long nowMs) {
        return episode && nowMs - lastStatus <= SILENCE_MS && nowMs - episodeStart < HOLD_MS;
    }

    /** BUSY episodes begun. */
    synchronized int episodes() { return episodes; }

    /** Episodes whose 2 s ran out while BUSY was still reported. */
    synchronized int timeouts() { return timeouts; }
}
