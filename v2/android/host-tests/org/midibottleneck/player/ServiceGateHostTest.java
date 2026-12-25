package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * the playback service is never stopped before it has reached the foreground (the crash "startForegroundService()
 * did not then call startForeground()" when Play was pressed on a song already at its end), and the service calls
 * startForeground() before anything else on every start. Args: PlayerService.java, PlayerHost.java.
 */
public final class ServiceGateHostTest {
    private static int failures;
    private static void check(boolean ok, String what) { if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    public static void main(String[] args) throws Exception {
        // the crash case: playing for one refresh, stopped on the next, before the service started
        ServiceGate g = new ServiceGate();
        check(g.onWanted(false) == ServiceGate.Do.NOTHING && !g.active(), "idle: nothing");
        check(g.onWanted(true) == ServiceGate.Do.START, "Play: start");
        g.startSent();
        check(g.active(), "starting counts as running");
        check(g.onWanted(true) == ServiceGate.Do.NOTHING, "still playing: no second start");
        check(g.onWanted(false) == ServiceGate.Do.NOTHING, "song ended before the service started: no stop sent (this was the crash)");
        check(!g.active(), "song ended: no longer counted as running");
        check(g.onWanted(false) == ServiceGate.Do.NOTHING, "later refreshes: still no stop sent");
        check(!g.onForeground(), "service reaches the foreground, then stops itself");
        check(g.onWanted(false) == ServiceGate.Do.NOTHING && !g.active(), "after it stopped itself: idle");
        check(g.onWanted(true) == ServiceGate.Do.START, "next Play: a fresh start");
        g.startSent();

        // the normal case: started, in the foreground, stopped by the player
        check(g.onForeground(), "normal start: service keeps running");
        check(g.active(), "running");
        check(g.onWanted(true) == ServiceGate.Do.NOTHING, "playing: nothing");
        check(g.onWanted(false) == ServiceGate.Do.STOP, "song ended after the service started: stop");
        check(!g.active() && g.onWanted(false) == ServiceGate.Do.NOTHING, "stopped: idle, no second stop");

        // stop asked, then Play again before the service started: it keeps running
        ServiceGate h = new ServiceGate();
        h.onWanted(true); h.startSent();
        h.onWanted(false);
        check(h.onWanted(true) == ServiceGate.Do.NOTHING && h.active(), "Play again while starting: no second start, running");
        check(h.onForeground(), "Play again while starting: the service keeps running");
        check(h.onWanted(false) == ServiceGate.Do.STOP, "then the normal stop");

        // a refused start (app in the background): tried again on the next refresh
        ServiceGate r = new ServiceGate();
        check(r.onWanted(true) == ServiceGate.Do.START, "first try");
        check(!r.active() && r.onWanted(true) == ServiceGate.Do.START, "refused start: tried again");

        // stopped and started again quickly: the new service is kept
        ServiceGate q = new ServiceGate();
        q.onWanted(true); q.startSent(); q.onForeground();
        check(q.onWanted(false) == ServiceGate.Do.STOP, "stop");
        check(q.onWanted(true) == ServiceGate.Do.START, "start again at once");
        q.startSent();
        check(q.onForeground(), "the new service is kept");

        // the sources: startForeground() first in onStartCommand, then the gate, then the wake lock; the host stops the
        // service only on the gate's STOP
        String svc = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
        int start = svc.indexOf("public int onStartCommand(");
        int fg = svc.indexOf("startForeground(NOTIFICATION_ID", start);
        int gate = svc.indexOf("serviceInForeground()", start);
        int lock = svc.indexOf("wakeLock.acquire()", start);
        int stopAction = svc.indexOf("ACTION_STOP.equals", start);
        check(start > 0 && stopAction > start && fg > stopAction && gate > fg && lock > gate,
                "PlayerService: startForeground() before the gate's check, the wake lock after it");
        String between = svc.substring(start, fg);
        check(between.indexOf("stopSelf") < 0, "PlayerService: no stopSelf before startForeground()");
        String host = new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8);
        int stops = 0;
        for (int i = host.indexOf("stopService("); i >= 0; i = host.indexOf("stopService(", i + 1)) stops++;
        check(stops == 1, "PlayerHost: exactly one stopService call (found " + stops + ")");
        int stopCall = host.indexOf("stopService(");
        int stopStep = host.lastIndexOf("ServiceGate.Do.STOP", stopCall);
        check(stopStep > 0 && stopCall - stopStep < 200, "PlayerHost: stopService only on the gate's STOP");

        System.out.println("ServiceGateHostTest: " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
