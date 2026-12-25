package org.midibottleneck.player;

/**
 * decides when the playback service is started and stopped, so that every start reaches startForeground() before
 * anything stops it. Android 8 and later crash the app ("Context.startForegroundService() did not then call
 * Service.startForeground()") when a service started with startForegroundService() is stopped before its onStartCommand has
 * called startForeground(). That happened when Play was pressed on a song already at its end: the state went to playing and
 * back to stopped within one or two screen refreshes, and the stop reached the system before the service had started.
 * Here a stop asked for while a start is still on its way is only remembered; the service reaches the foreground first and
 * then stops itself. Pure Java (no Android classes), main thread only, tested by ServiceGateHostTest.
 */
final class ServiceGate {
    enum Do { NOTHING, START, STOP }

    private boolean started;      // a start was sent and no stop has been sent since
    private boolean foreground;   // the service of the current start has called startForeground()
    private boolean stopWanted;   // stop asked for before the service reached the foreground

    /** Called on every refresh with whether playback (or MIDI In) wants the service. START: call startSent() or nothing on failure. */
    Do onWanted(boolean wanted) {
        if (wanted) {
            stopWanted = false;
            return started ? Do.NOTHING : Do.START;
        }
        if (!started) return Do.NOTHING;
        if (!foreground) { stopWanted = true; return Do.NOTHING; }   // the service stops itself once it is in the foreground
        started = false;
        foreground = false;
        return Do.STOP;
    }

    /** The start request was accepted by the system. */
    void startSent() { started = true; foreground = false; stopWanted = false; }

    /** The service has just called startForeground(). True: keep running; false: stop now (stopForeground, then stopSelf). */
    boolean onForeground() {
        if (!started || stopWanted) {
            started = false;
            foreground = false;
            stopWanted = false;
            return false;
        }
        foreground = true;
        return true;
    }

    /** True while the service is started (or starting) and still wanted: what the rest of the player treats as "running". */
    boolean active() { return started && !stopWanted; }
}
