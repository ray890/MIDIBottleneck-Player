package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.FmMidiRoute;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ThreadFactory;

/**
 * Opens and closes output devices off the UI thread, so the screen never waits for a MIDI device. One worker thread
 * runs {@link RouteCatalog#open} and {@link RouteCatalog#close} one after the other (those calls are bounded: a device
 * that does not answer is given up after a few seconds with a plain message). The UI thread only asks "is it ready?"
 * and says "open it", both without waiting.
 *
 * {@link #forBridge} is the catalog handed to the native player: its {@code open} (called by the player core on the UI
 * thread when Play is tapped) answers at once, either "open" or a plain sentence, and starts the real open on the worker.
 * {@link PlayerHost#play} uses {@link #request} first, so in normal use the core only ever finds the device ready.
 *
 * Plain Java (host-tested).
 */
final class OutputOpener {
    /** Called on the worker thread (or at once on the caller's thread when the device is already open). */
    interface Callback {
        /** {@code problem} is null when the device is open, else the message (plain sentence, then "Details:"). */
        void onOpened(RouteCatalog.Target target, String problem);
    }

    /** What the core shows when it asks for a device that is still being opened (only when PlayerHost.play was not used). */
    static final String STILL_OPENING = "The output is still opening. Press Play again in a moment.";

    /**
     * The start-up rule: the player opens an output ahead of Play only when the user chose it (the remembered
     * output applied at start-up, a pick in the list, or a USB device just plugged in). The core's default entry (the
     * first listed device) is never opened by itself: it opens when Play is tapped, through the bounded path.
     */
    static final class ChosenOutput {
        private String name;        // the chosen entry's device name; null = nothing chosen yet
        private boolean none;       // the user chose "None"

        void choseNone() { name = null; none = true; }

        void chose(String deviceName) { name = deviceName; none = false; }

        /** True when {@code target} (null = None is selected) may be opened or closed ahead of Play. */
        boolean mayWarm(RouteCatalog.Target target) {
            if (target == null) return none;
            return name != null && name.equals(target.name);
        }
    }

    /**
     * Asked by the catalog handed to the native player before it starts a real open. A direct USB entry that
     * Android has not allowed yet is never opened behind the user's back: the core gets a plain sentence at once (not
     * "still opening") and the player is told to ask for the permission now.
     */
    interface Gate {
        /** True when the target is a listed device Android has not allowed the app to use. Never blocks. */
        boolean needsPermission(RouteCatalog.Target target);

        /** The core tried to open {@code target} without the permission: ask for it now (any thread; must not block). */
        void blocked(RouteCatalog.Target target);
    }

    /** What the core shows when it tried to open a USB device that Android has not allowed yet. */
    static String notAllowedYet(String deviceName) {
        return "Android has not allowed the player to use " + deviceName + " yet. Allow it in the box that appears, "
            + "then press Play again.";
    }

    private static final class Job {
        final RouteCatalog.Target target;
        final List<Callback> callbacks = new ArrayList<Callback>();

        Job(RouteCatalog.Target target) { this.target = target; }
    }

    private final RouteCatalog catalog;
    private final ExecutorService worker;
    private final Object lock = new Object();
    private final List<Job> pending = new ArrayList<Job>();
    private RouteCatalog.Target failedTarget;     // latest failed open and its message (lock)
    private String failedProblem;
    private volatile Gate gate;
    private volatile boolean switching;           // a live output change is running: the core's open waits for the device
    private RouteCatalog.Target wanted;            // the output the user last asked for (lock); null = None
    private int generation;                          // counts every change of the wanted output (lock)
    private volatile boolean outputBusy;             // the player is playing, paused or running MIDI In on the open output

    /** Longest wait for the worker to finish what it was doing before a live switch opens the new device (ms). */
    static final long SWITCH_DRAIN_MS = 1500;

    OutputOpener(RouteCatalog catalog) {
        this.catalog = catalog;
        this.worker = Executors.newSingleThreadExecutor(new ThreadFactory() {
            @Override public Thread newThread(Runnable r) {
                Thread t = new Thread(r, "midibn-output-open");
                t.setDaemon(true);
                return t;
            }
        });
    }

    /**
     * The user's latest choice (a pick, Play, MIDI In, None): {@code target}, or null for None. An open still queued for
     * any other device does nothing when its turn comes: it must never close the output that is playing, nor
     * open a device nobody wants now. Cheap; any thread.
     */
    void want(RouteCatalog.Target target) {
        synchronized (lock) {
            if (wanted == null && target == null) return;
            if (sameDevice(wanted, target)) { wanted = target; return; }   // the same device under a new list position (after a plug or unplug): still wanted
            wanted = target;
            generation++;
        }
    }

    /** The number of changes of the wanted output so far (tests). */
    int generation() { synchronized (lock) { return generation; } }

    /** True while the player plays, is paused or has MIDI In on: an open then never replaces the open output (a live switch is the exception). */
    void setOutputBusy(boolean busy) { outputBusy = busy; }

    boolean stillWanted(RouteCatalog.Target t) {
        synchronized (lock) { return sameDevice(wanted, t); }
    }

    /** The permission gate for the core's opens (may be null: no gate). */
    void setGate(Gate gate) { this.gate = gate; }

    private volatile Runnable unplugListener;

    /** Told (on the main thread, inside the core's pump) when the core asked whether a failed output was unplugged and the answer was yes. */
    void setUnplugListener(Runnable listener) { this.unplugListener = listener; }

    /** Forgets the latest failed open of {@code target} (null = any): a refused permission must not colour the next Play. */
    void clearFailure(RouteCatalog.Target target) {
        synchronized (lock) {
            if (failedTarget != null && (target == null || same(failedTarget, target))) { failedTarget = null; failedProblem = null; }
        }
    }

    /**
     * A live output change (the user picked another output while playing or paused) is running. The core
     * stops the old output and then asks for the new one in one call on the main thread, and it cannot be told "still
     * opening" there: that failed every change. While this is on, the core's open waits for the device (the old output's
     * close and any open in progress finish first, then the device opens, bounded by the catalog's deadlines), so the
     * change continues on the new output. Set by {@link PlayerHost#selectOutput} around the one core call.
     */
    void setSwitching(boolean on) { switching = on; }

    /** Waits (bounded) until everything queued on the worker so far has run. True when it has. */
    boolean drainWorker(long ms) {
        try {
            java.util.concurrent.Future<?> barrier = worker.submit(new Runnable() { @Override public void run() { } });
            barrier.get(ms, java.util.concurrent.TimeUnit.MILLISECONDS);
            return true;
        } catch (java.util.concurrent.TimeoutException e) {
            return false;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        } catch (java.util.concurrent.ExecutionException e) {
            return false;
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** Stops the worker thread after its queued work (tests). */
    void shutdown() { worker.shutdown(); }

    /** True when the device is open and usable: Play can start at once. Never blocks. */
    boolean isReady(RouteCatalog.Target target) {
        return target != null && catalog.isReady(target.route, target.name);
    }

    /** True while an open of this device is queued or running. */
    boolean isOpening(RouteCatalog.Target target) {
        synchronized (lock) {
            for (Job j : pending) if (same(j.target, target)) return true;
        }
        return false;
    }

    /** Starts opening {@code target} unless it is open; {@code callback} (may be null) hears the result. Never blocks. */
    void request(RouteCatalog.Target target, Callback callback) {
        if (target == null) return;
        want(target);
        if (catalog.isReady(target.route, target.name)) {
            if (callback != null) callback.onOpened(target, null);
            return;
        }
        final Job job;
        synchronized (lock) {
            Job existing = null;
            for (Job j : pending) if (same(j.target, target)) existing = j;
            if (existing != null) {
                if (callback != null) existing.callbacks.add(callback);
                return;
            }
            job = new Job(target);
            if (callback != null) job.callbacks.add(callback);
            pending.add(job);
        }
        worker.execute(new Runnable() {
            @Override public void run() {
                String problem;
                try {
                    if (!stillWanted(job.target)) problem = RouteCatalog.NOT_WANTED;   // superseded while it waited: do nothing
                    else problem = catalog.open(job.target.route, job.target.index, job.target.name, new RouteCatalog.Permit() {
                        @Override public boolean mayReplaceOpen() { return stillWanted(job.target) && (!outputBusy || switching); }
                    });
                } catch (RuntimeException e) {
                    problem = "The MIDI device could not be opened.\n\nDetails: " + e;
                }
                List<Callback> toCall;
                synchronized (lock) {
                    pending.remove(job);
                    toCall = new ArrayList<Callback>(job.callbacks);
                    if (problem != null && !problem.equals(RouteCatalog.NOT_WANTED)) { failedTarget = job.target; failedProblem = problem; }
                    else if (failedTarget != null && same(failedTarget, job.target)) { failedTarget = null; failedProblem = null; }
                }
                for (Callback c : toCall) {
                    try { c.onOpened(job.target, problem); } catch (RuntimeException ignored) { }
                }
            }
        });
    }

    /** Marks the route closed now and closes it on the worker (after any open already queued). Never blocks. */
    void closeAsync(final int route) {
        catalog.markClosing(route);
        worker.execute(new Runnable() {
            @Override public void run() { catalog.close(route); }
        });
    }

    /** Closes whatever is open, on the worker. Never blocks. */
    void closeAllAsync() {
        want(null);
        for (int r = 0; r < catalog.routeCount(); r++) catalog.markClosing(r);
        worker.execute(new Runnable() {
            @Override public void run() { catalog.closeAll(); }
        });
    }

    /**
     * Releases every hardware device on the worker (the app is in the background and idle: other apps may use the device).
     * The built-in synthesizer is left alone. The next Play opens the device again. Never blocks.
     */
    void closeHardwareAsync() {
        for (int r = 0; r < catalog.routeCount(); r++) if (catalog.isHardware(r)) closeAsync(r);
    }

    /**
     * The open of a live output change, on the caller's thread (the main thread, inside the core's change). The worker
     * first finishes what it was doing (the old output's close, a warm-up open of this device), so the close of the old
     * route cannot run after, and shut, the new device. Then the device opens (a no-op when it is already open).
     * Returns null on success, else the plain sentence.
     */
    private String openForSwitch(RouteCatalog.Target t) {
        want(t);
        drainWorker(SWITCH_DRAIN_MS);
        if (catalog.isReady(t.route, t.name)) return null;
        String problem;
        FmMidiRoute.setDeferStartWait(true);   // this thread is the UI thread; see FmMidiRoute
        try {
            problem = catalog.open(t.route, t.index, t.name);
        } catch (RuntimeException e) {
            problem = "The MIDI device could not be opened.\n\nDetails: " + e;
        } finally {
            FmMidiRoute.setDeferStartWait(false);
        }
        synchronized (lock) {
            if (problem != null) { failedTarget = t; failedProblem = problem; }
            else if (failedTarget != null && same(failedTarget, t)) { failedTarget = null; failedProblem = null; }
        }
        return problem;
    }

    /** The same device: same route and name. The list position is not part of the identity (it moves when devices are plugged or unplugged). */
    static boolean sameDevice(RouteCatalog.Target a, RouteCatalog.Target b) {
        return a != null && b != null && a.route == b.route && (a.name == null ? b.name == null : a.name.equals(b.name));
    }

    private static boolean same(RouteCatalog.Target a, RouteCatalog.Target b) {
        return a != null && b != null && a.route == b.route && a.index == b.index
            && (a.name == null ? b.name == null : a.name.equals(b.name));
    }

    /** The catalog for the native player: lists as before; open and close answer at once and work on the worker. */
    PlayerBridge.OutputCatalog forBridge() {
        return new PlayerBridge.OutputCatalog() {
            @Override public int routeCount() { return catalog.routeCount(); }

            @Override public String[] list(int route) { return catalog.list(route); }

            @Override public String open(int route, int index, String name) {
                RouteCatalog.Target t = new RouteCatalog.Target(route, index, name, true);
                if (catalog.isReady(route, name)) return null;
                Gate g = gate;
                if (g != null && g.needsPermission(t)) {
                    // No real open without Android's permission: that would show the box out of turn and the core would
                    // only hear "still opening". Say what is missing and ask now.
                    clearFailure(t);
                    g.blocked(t);
                    return notAllowedYet(name);
                }
                if (switching) return openForSwitch(t);
                String earlier = null;
                synchronized (lock) {
                    if (failedTarget != null && same(failedTarget, t)) {
                        earlier = failedProblem;
                        failedTarget = null;
                        failedProblem = null;
                    }
                }
                request(t, null);   // Play again retries
                return earlier != null ? earlier : STILL_OPENING;
            }

            @Override public void close(int route) { closeAsync(route); }

            @Override public boolean outputUnplugged() {
                boolean unplugged = catalog.outputUnplugged();
                Runnable l = unplugListener;
                if (unplugged && l != null) {
                    try { l.run(); } catch (RuntimeException ignored) { }
                }
                return unplugged;
            }
        };
    }
}
