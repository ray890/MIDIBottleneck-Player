package org.midibottleneck.player;

/**
 * The tight-backpressure rule for the BASSMIDI Synth companion. Android's MIDI connection between the two apps
 * has a buffer of its own that hides the companion's "Wait" from the player: the player can write many messages before the
 * companion's event buffer is felt. So the player counts the messages it writes and the companion reports, in every status
 * message of version 3, how many it has handed to BASSMIDI ({@code appliedMessages}). While
 * <pre>   written - applied  &gt;  limit,   limit = the companion's event buffer size + {@link #MARGIN}</pre>
 * the native output holds the next write (send_gate.h). Since version 5 the number the gate subtracts is the companion's
 * "handled" figure (applied + dropped + refused + cleared), so messages the companion threw away no longer count as in flight forever;
 * an older companion (no such figure) gives applied only, as before. The rule:
 * <ol>
 *   <li>The companion in <b>Wait</b> mode (and a status of version 3): the gate follows it with that limit.</li>
 *   <li>The companion in <b>Drop</b> mode: no holding (the gate only counts). An older companion: the gate is switched off.
 *       Discarding stays the default; the gate is the option that comes with Wait.</li>
 *   <li>A companion restart (the figure goes back), a restart of its sound or of the companion (version 2's readyCount or
 *       bootId changes), or a changed limit, starts the count again from nothing, so messages the restart
 *       threw away are never waited for.</li>
 *   <li>Stop, Pause, a normal seek and closing end a wait at once and keep the gate open until playback resumes (the engine's
 *       release_blocked_sender / resume_blocked_sender, as for Sonivox); a change of output and leaving the synth end a wait
 *       too. A seek with "Preserve playback queue on Pause and Seek" on does NOT end a wait: it takes effect when the companion
 *       has made room, like the next message of playback would (the built-in Sonivox output behaves the same). A wait also ends
 *       after the companion's own Wait limit (status version 6; 0 = no limit, so Wait never loses a message to the player's
 *       timer; an older companion: 0.5 s), or when no status message has come for 1 s (send_gate.h), so a silent companion can
 *       never hold the player.</li>
 * </ol>
 * Since version 6 the handled figure counts a message once it has left the companion's event buffer, except while it is late in
 * the companion's timed queue (its time to be heard has passed and the synth has not played it yet). So the sound
 * buffer and the fixed delay are not counted as backlog (a larger sound buffer no longer makes Wait slow the player down harder,
 * but a synth that really falls behind still holds the player back.
 * Pure decision part (run with a fake gate in the host tests). Threads: one lock.
 */
final class SendGateControl {
    /** Messages allowed in flight beyond the companion's event buffer size (the statuses are a few milliseconds old). */
    static final long MARGIN = 64;

    /** The native side (RouteNative). */
    interface Gate {
        /** {@code base}: the finished figure (late messages not subtracted); {@code applied}: the handled figure. */
        void arm(long limit, long base, long applied);
        void applied(long applied);
        void disarm();
        void release();
        /** How long one held write may wait, in ms (0 = no limit). */
        void maxWait(long ms);
    }

    private final Gate gate;
    private boolean armed;
    private long limit = -1, lastApplied, lastEpoch = -1, maxWaitMs = -1;

    SendGateControl(Gate gate) { this.gate = gate; }

    /** The margin in use: {@link #MARGIN}, or the number in the debug file (see {@link #loadMarginOverride}). */
    private static volatile long margin = MARGIN;

    static long margin() { return margin; }

    static void setMargin(long m) { margin = Math.max(0, Math.min(4096, m)); }

    /**
     * Debug builds only (for the phone run that settles 64 or 512): the number in the file {@code files/gate-margin} of the
     * app (one line, e.g. 512) replaces the margin; no file = {@link #MARGIN}. Set it with
     * {@code adb shell "run-as org.midibottleneck.player sh -c 'echo 512 > files/gate-margin'"} and remove the file for the default.
     * Read each time the synth becomes the output.
     */
    static void loadMarginOverride(java.io.File filesDir, boolean debuggable) {
        long m = MARGIN;
        if (debuggable && filesDir != null) {
            try {
                java.io.File f = new java.io.File(filesDir, "gate-margin");
                if (f.isFile() && f.length() < 32) {
                    java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f));
                    try { m = Long.parseLong(r.readLine().trim()); } finally { r.close(); }
                }
            } catch (java.io.IOException | RuntimeException ignored) { m = MARGIN; }
        }
        setMargin(m);
    }

    /** The limit for a companion whose event buffer holds {@code evSize} messages. */
    static long limitFor(long evSize) { return evSize + margin; }

    /**
     * One status message arrived: {@code hasV3} (the event buffer figures are there), {@code waitMode}, {@code evSize}, {@code applied}
     * (the gate figure), {@code epoch} (changes when the companion's sound or the companion restarts; -1 = not reported) and
     * {@code maxWaitMs} (how long one write may be held; 0 = no limit).
     */
    synchronized void onStatus(boolean hasV3, boolean waitMode, long evSize, long applied, long epoch, long maxWaitMs) {
        onStatus(hasV3, waitMode, evSize, applied, applied, epoch, maxWaitMs);
    }

    /**
     * The same, with {@code armBase}: the companion's "finished" figure (late messages not subtracted; {@code applied} is the
     * handled figure, late messages subtracted). A re-arm starts the backlog at armBase - applied, so messages that are due but
     * still unplayed in the companion keep counting as in flight (review P2-2). Older companions: armBase = applied.
     */
    synchronized void onStatus(boolean hasV3, boolean waitMode, long evSize, long applied, long armBase, long epoch, long maxWaitMs) {
        if (!hasV3) {
            if (armed) { armed = false; limit = -1; gate.disarm(); }
            return;
        }
        final long ms = Math.max(0, maxWaitMs);
        if (ms != this.maxWaitMs) { this.maxWaitMs = ms; gate.maxWait(ms); }
        final long want = waitMode ? limitFor(evSize) : 0;
        if (!armed || want != limit || applied < lastApplied || epoch != lastEpoch) {
            armed = true;
            limit = want;
            gate.arm(want, Math.max(armBase, applied), applied);
        } else {
            gate.applied(applied);
        }
        lastApplied = applied;
        lastEpoch = epoch;
    }

    /** Ends any wait now (Stop, Pause, output changed). */
    synchronized void release() { gate.release(); }

    /** The synth is no longer the output (or the app goes to the background). */
    synchronized void stop() {
        if (armed) { armed = false; limit = -1; gate.disarm(); }
        else gate.release();
    }

    synchronized boolean armed() { return armed; }
    synchronized long limit() { return armed ? limit : 0; }
}
