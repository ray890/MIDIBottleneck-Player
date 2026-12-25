package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.BluetoothMidiPlan;
import org.midibottleneck.core.route.BoundedCall;
import org.midibottleneck.core.route.MidiRoute;
import org.midibottleneck.core.route.RouteNative;

/**
 * The output devices of the player, across the routes it uses (see {@link PlayerRoutes#choose}): the preferred hardware
 * route first, then every non-hardware route. The native player lists and opens through this class
 * ({@link PlayerBridge.OutputCatalog}); once a device is open, messages go from C++ straight into the route's native
 * output and never come back here.
 *
 * Plain Java (no Android classes) so the host tests run it with {@code FakeMidiRoute}.
 *
 * Threads: open and close block (open up to the 3 s deadline), so the player never hands this class to the native side
 * directly: {@link OutputOpener} wraps it, opens on a worker and answers the UI thread at once. Each route has its own
 * lock, and every call into a route that can hang is bounded ({@link BoundedCall}). The route listeners run on
 * background threads of the routes and take no lock.
 */
public final class RouteCatalog implements PlayerBridge.OutputCatalog {
    /** Called on a background thread. */
    public interface Events {
        /** A device was plugged in or removed: read the lists again. */
        void onDevicesChanged();

        /** The open device went away; {@code message} is a plain sentence. */
        void onDeviceLost(String message);

        /** The user answered Android's USB permission dialog for the device {@code name} (granted or refused). */
        default void onPermissionAnswer(String name, boolean granted) {}

        /** The open device was really unplugged (the system reported the removal), as opposed to a failing cable. */
        default void onDeviceUnplugged(String message) {}
    }

    /** One output device: where it is and what it is called. */
    public static final class Target {
        public final int route;
        public final int index;
        public final String name;
        public final boolean hardware;

        Target(int route, int index, String name, boolean hardware) {
            this.route = route;
            this.index = index;
            this.name = name;
            this.hardware = hardware;
        }
    }

    /** Picks the one hardware route to use (the app passes MidiRoutes.preferred). */
    public interface Picker {
        MidiRoute pick(MidiRoute[] hardware);
    }

    /**
     * The routes the player lists, in list order: the picked hardware route first, then every route that is not
     * hardware, in the order given. Routes that cannot work on this device ({@code isAvailable()} false) are left out.
     */
    public static MidiRoute[] choose(MidiRoute[] all, Picker picker) {
        java.util.List<MidiRoute> hardware = new java.util.ArrayList<MidiRoute>();
        java.util.List<MidiRoute> others = new java.util.ArrayList<MidiRoute>();
        for (MidiRoute route : all) {
            if (!route.isAvailable()) continue;
            if (route.isHardware()) hardware.add(route); else others.add(route);
        }
        java.util.List<MidiRoute> chosen = new java.util.ArrayList<MidiRoute>();
        if (!hardware.isEmpty()) {
            MidiRoute picked = picker.pick(hardware.toArray(new MidiRoute[0]));
            if (picked != null) chosen.add(picked);
        }
        chosen.addAll(others);
        return chosen.toArray(new MidiRoute[0]);
    }

    // ---- the BASSMIDI companion's ports. The companion offers one Android device with two input ports, listed as
    // "BASSMIDI Synth - Port 1" and "BASSMIDI Synth - Port 2". By default the list holds ONE entry, "BASSMIDI Synth" (shown as
    // "BASSMIDI (Companion app)"), which opens the first port (the port file playback uses); live MIDI In still goes to Port 2
    // by itself (AndroidMidiHost.livePort, chosen by the device's identity). The option "Show individual BASSMIDI ports" lists
    // the ports separately again.
    public static final String COMPANION_DEVICE = "BASSMIDI Synth";
    private static final String COMPANION_PORT_PREFIX = COMPANION_DEVICE + " - ";

    /** The option "Show individual BASSMIDI ports" (remembered by the player; off by default). Read at every list. */
    public static volatile boolean showCompanionPorts = false;

    /** True when this entry text is one port of the companion ("BASSMIDI Synth - Port 2"). */
    public static boolean isCompanionPort(String name) { return name != null && name.startsWith(COMPANION_PORT_PREFIX); }

    /**
     * The list the player shows for one route's raw device names. With {@code showPorts} false the companion's ports become
     * ONE entry "BASSMIDI Synth" (in the place of the first port); other entries are unchanged. {@code rawIndex}
     * (may be null) receives each shown entry's position in {@code raw}.
     */
    public static String[] view(String[] raw, boolean showPorts, int[] rawIndex) {
        java.util.List<String> out = new java.util.ArrayList<String>();
        java.util.List<Integer> at = new java.util.ArrayList<Integer>();
        boolean seen = false;
        for (int i = 0; i < raw.length; i++) {
            String n = raw[i];
            if (!showPorts && isCompanionPort(n)) {
                if (seen) continue;
                seen = true;
                n = COMPANION_DEVICE;
            }
            out.add(n);
            at.add(i);
        }
        if (rawIndex != null) for (int k = 0; k < rawIndex.length && k < at.size(); k++) rawIndex[k] = at.get(k);
        return out.toArray(new String[0]);
    }

    /**
     * A remembered or selected entry text mapped onto the present list: with the ports hidden "BASSMIDI Synth - Port 2" is
     * the single entry "BASSMIDI Synth"; with the ports shown "BASSMIDI Synth" is the first port. Any other text, and a text
     * that is listed, is returned unchanged.
     */
    public static String follow(String name, String[] items) {
        if (name == null || name.isEmpty()) return name;
        for (String i : items) if (name.equals(i)) return name;
        if (isCompanionPort(name)) {
            for (String i : items) if (COMPANION_DEVICE.equals(i)) return i;
        } else if (COMPANION_DEVICE.equals(name)) {
            for (String i : items) if (isCompanionPort(i)) return i;
        }
        return name;
    }

    /** The plain sentence shown when a device does not answer (the technical part follows under "Details:"). */
    public static final String STUCK_SENTENCE = "The MIDI output did not answer. "
        + "Unplug it and plug it in again, or choose another output.";

    /**
     * What a route's open returns when it has asked the user for permission (the USB dialog) and the answer is still
     * to come: not an error; the route reports the device list changed once the answer is in.
     */
    public static final String PERMISSION_PENDING = "Waiting for permission to use the USB device.";
    /** The answer of an open that did nothing because it was no longer wanted, or would have closed the output in use. Never shown. */
    public static final String NOT_WANTED = "The open was not needed any more.";

    /** Asked just before an open would replace the device that is open: false = leave it alone (the open was superseded, or the output is playing). */
    public interface Permit { boolean mayReplaceOpen(); }

    /** Longest wait for a route to open a device (ms). */
    public static final long OPEN_DEADLINE_MS = 3000;
    /** Longest wait for a route to close, and for a device list (ms). */
    public static final long CLOSE_DEADLINE_MS = 1500;
    public static final long LIST_DEADLINE_MS = 1500;
    /** Longest wait for a route's own lock (another request to the same route is running) (ms). */
    public static final long LOCK_WAIT_MS = 300;

    private final MidiRoute[] routes;
    private final String[][] listed;         // last list() result per route, as shown (guarded by listLock)
    private final int[][] listedRaw;         // for each shown entry, its position in the route's own list (guarded by listLock)
    private final Object listLock = new Object();
    private final java.util.concurrent.locks.ReentrantLock[] locks;   // one per route: serializes open/close of that route
    private final java.util.concurrent.atomic.AtomicInteger[] stuckCalls;   // calls to this route that were abandoned and still run
    private final java.util.concurrent.atomic.AtomicBoolean[] listing;      // a device list call is in flight
    private final String[] stuckWhere;       // where the latest abandoned call is stuck (stuckLock)
    private final Object stuckLock = new Object();
    private volatile int openRoute = -1;      // route with an open device, or -1
    private volatile String openName = "";    // name of that device
    private volatile int lostRoute = -1;       // route whose open device was lost last (cleared by the next successful open), or -1
    private volatile String lostName = "";    // name of that device
    private volatile boolean lostUnplugged;    // the system reported its removal (not just a failing cable)
    private volatile Events events;
    private volatile long openDeadlineMs = OPEN_DEADLINE_MS;

    public RouteCatalog(MidiRoute[] routes) {
        this.routes = routes;
        this.listed = new String[routes.length][];
        this.listedRaw = new int[routes.length][];
        this.locks = new java.util.concurrent.locks.ReentrantLock[routes.length];
        this.stuckCalls = new java.util.concurrent.atomic.AtomicInteger[routes.length];
        this.listing = new java.util.concurrent.atomic.AtomicBoolean[routes.length];
        this.stuckWhere = new String[routes.length];
        for (int i = 0; i < routes.length; i++) {
            listed[i] = new String[0];
            listedRaw[i] = new int[0];
            locks[i] = new java.util.concurrent.locks.ReentrantLock();
            stuckCalls[i] = new java.util.concurrent.atomic.AtomicInteger();
            listing[i] = new java.util.concurrent.atomic.AtomicBoolean();
            stuckWhere[i] = "";
            final int number = i;
            routes[i].setListener(new MidiRoute.Listener() {
                @Override public void onDevicesChanged() {
                    Events e = events;
                    if (e != null) e.onDevicesChanged();
                }

                @Override public void onDeviceLost(String message) {
                    if (openRoute == number) { lostName = openName; lostRoute = number; lostUnplugged = false; openRoute = -1; }
                    Events e = events;
                    if (e != null) e.onDeviceLost(message);
                }

                @Override public void onDeviceUnplugged(String message) {
                    if (lostRoute == number) lostUnplugged = true;
                    Events e = events;
                    if (e != null) e.onDeviceUnplugged(message);
                }

                @Override public void onPermissionAnswer(String deviceName, boolean granted) {
                    Events e = events;
                    if (e != null) e.onPermissionAnswer(deviceName, granted);
                }
            });
        }
    }

    public void setEvents(Events events) { this.events = events; }

    /** Tests: shorter open deadline. */
    public void setOpenDeadlineMs(long ms) { openDeadlineMs = ms; }

    @Override public int routeCount() { return routes.length; }

    /**
     * The device names of one route. A route that does not answer within {@link #LIST_DEADLINE_MS} (or one whose earlier
     * list call is still running) gives the previous list; this never blocks for long.
     */
    @Override public String[] list(final int route) {
        if (route < 0 || route >= routes.length) return new String[0];
        String[] names = null;
        if (listing[route].compareAndSet(false, true)) {
            final String[][] box = new String[1][];
            BoundedCall.Result r = BoundedCall.run("midibn-list", LIST_DEADLINE_MS, new Runnable() {
                @Override public void run() {
                    try {
                        box[0] = routes[route].listDevices();
                    } catch (RuntimeException e) {
                        box[0] = null;
                    } finally {
                        listing[route].set(false);
                    }
                }
            }, null, null);
            if (r.finished && box[0] != null) {
                int[] raw = new int[box[0].length];
                names = view(box[0], showCompanionPorts, raw);
                synchronized (listLock) { listed[route] = names.clone(); listedRaw[route] = raw; }
                return names;
            }
            synchronized (listLock) { names = listed[route].clone(); }
        } else {
            synchronized (listLock) { names = listed[route].clone(); }
        }
        return names;
    }

    /**
     * The device behind position {@code position} of the output list (0 is "None" and gives null), counted over the
     * lists read by the latest {@link #list} calls.
     */
    public Target resolve(int position) {
        int remaining = position - 1;
        if (remaining < 0) return null;
        synchronized (listLock) {
            for (int r = 0; r < routes.length; r++) {
                if (remaining < listed[r].length) {
                    return new Target(r, remaining, listed[r][remaining], routes[r].isHardware());
                }
                remaining -= listed[r].length;
            }
        }
        return null;
    }

    /**
     * The device with exactly this entry text (null for None, for an empty text and for a text that is not listed now).
     * Used instead of a list position whenever the entry the user chose must be found again: positions move when a device
     * comes or goes, the text of the entry does not.
     */
    public Target resolveByName(String name) {
        if (name == null || name.isEmpty()) return null;
        synchronized (listLock) {
            for (int r = 0; r < routes.length; r++) {
                for (int i = 0; i < listed[r].length; i++) {
                    if (name.equals(listed[r][i])) return new Target(r, i, listed[r][i], routes[r].isHardware());
                }
            }
        }
        return null;
    }

    /** True when this route reaches real MIDI devices (USB, Bluetooth), false for the built-in synthesizer. */
    public boolean isHardware(int route) { return route >= 0 && route < routes.length && routes[route].isHardware(); }

    /**
     * True when {@code target} is listed but the user has not yet allowed the app to use it (the direct USB route).
     * Reads what the route found at its last list; never blocks.
     */
    public boolean needsPermission(Target target) {
        if (target == null || target.route < 0 || target.route >= routes.length) return false;
        try {
            return routes[target.route].needsPermission(target.name);
        } catch (RuntimeException e) {
            return false;
        }
    }

    /**
     * Shows Android's permission dialog for {@code target}. Returns at once: the call runs on its own thread and is
     * abandoned if the system does not answer; the answer arrives as {@link Events#onPermissionAnswer}.
     */
    public void askPermission(final Target target) {
        if (target == null || target.route < 0 || target.route >= routes.length) return;
        final MidiRoute r = routes[target.route];
        BoundedCall.detached("midibn-permission", new Runnable() {
            @Override public void run() {
                try { r.askPermission(target.name); } catch (RuntimeException ignored) { }
            }
        });
    }

    /** How long {@link #outputUnplugged} waits for the system to report a removal (ms). */
    public static final long UNPLUG_GRACE_MS = 400;

    /** asks (once) whether the native output was marked lost because a write stayed stuck (tests replace it). */
    public interface StallProbe { boolean take(); }

    private volatile StallProbe stallProbe = new StallProbe() {
        @Override public boolean take() { return RouteNative.takeSendStall(); }
    };

    public void setStallProbe(StallProbe probe) { stallProbe = probe; }

    /**
     * Playback stopped with an output failure: was the open device unplugged? True when the route's last loss
     * came with the system's removal report, or when the device is no longer in a fresh list of its route; the system
     * may report the removal a few milliseconds after the failed transfer, so this waits up to {@code graceMs} before
     * answering no (a failing cable stays listed). Main thread; consumes the loss (a second ask answers no).
     *
     * the system closes the connection to a device it is removing before it reports the removal (Android's
     * MidiDeviceServer.close closes the ports, then unregisters the device), and the routes of Android's MIDI service learn
     * of a failed send only from the engine (the native route sends from C++). So the failure often arrives before any loss
     * report: then the device that was open is the one checked, with the same grace, instead of answering no at once (which
     * showed "The MIDI device accepted no data" for a Bluetooth device switched off during playback).
     */
    public boolean outputUnplugged(long graceMs) {
        // a write stayed stuck inside Android's send for 2 s (a Bluetooth device switched off that Android
        // still lists for 20 to 30 s): the device is gone for the player, listed or not, so no grace is needed.
        StallProbe probe = stallProbe;
        final boolean stalled = probe != null && probe.take();
        int candidate = lostRoute;
        String candidateName = lostName;
        final boolean reported = candidate >= 0;
        if (!reported) { candidate = openRoute; candidateName = openName; }   // the send failed before the loss was reported
        final int route = candidate;
        if (route < 0 || route >= routes.length || candidateName == null || candidateName.isEmpty()) return false;
        final String name = candidateName;
        // a Bluetooth device switched off can also end as a closed connection (Android's send answers
        // 0) BEFORE the 2-second stuck-write limit, while Android still lists the device for 20 to 30 seconds. Which of the two
        // happens depends on when Android notices the lost radio link, so it can change from one switch-off to the next (the
        // user saw the red entry the first time and the old "connection was closed" box the second time). For a Bluetooth
        // device the failure is therefore always the switch-off: the red "(disconnected)" entry and the automatic return.
        final boolean bluetooth = isBluetooth(route, name);   // read before the fresh list below
        final String[] keep;   // the list the core is showing: reading a fresh one below must not move its positions
        final int[] keepRaw;
        synchronized (listLock) { keep = listed[route].clone(); keepRaw = listedRaw[route].clone(); }
        try {
            long end = System.currentTimeMillis() + Math.max(0, graceMs);
            while (true) {
                boolean gone = stalled || lostRoute == route && lostUnplugged;   // the system's removal report (it may arrive during the grace)
                if (!gone) {
                    String[] now = list(route);
                    gone = true;
                    for (String n : now) if (n != null && n.equals(name)) gone = false;
                }
                if (!gone && bluetooth && System.currentTimeMillis() >= end) gone = true;   // still listed after the grace: switched off all the same
                if (gone) {
                    if (openRoute == route) openRoute = -1;   // a removal report still to come must not leave a loss behind for a later ask
                    lostRoute = -1;
                    lostUnplugged = false;
                    return true;
                }
                if (System.currentTimeMillis() >= end) return false;
                try {
                    Thread.sleep(40);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    return false;
                }
            }
        } finally {
            synchronized (listLock) { listed[route] = keep; listedRaw[route] = keepRaw; }
        }
    }

    /** True when the device {@code name} of this route is a Bluetooth device (its identity is a Bluetooth address). Never blocks. */
    private boolean isBluetooth(int route, String name) {
        try {
            return BluetoothMidiPlan.isBluetoothIdentity(routes[route].deviceIdentity(name));
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** {@link #outputUnplugged(long)} with the normal grace. */
    @Override public boolean outputUnplugged() { return outputUnplugged(UNPLUG_GRACE_MS); }

    /** True when {@code target} is a real USB device of Android's MIDI service (not a virtual app device, not Bluetooth). Reads the last list; never blocks. */
    public boolean isUsbDevice(Target target) {
        if (target == null || target.route < 0 || target.route >= routes.length) return false;
        try {
            return routes[target.route].isUsbDevice(target.name);
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** What tells this device from another one with the same name ("" = not known). Reads the last list; never blocks. */
    public String identityOf(Target target) {
        if (target == null || target.route < 0 || target.route >= routes.length) return "";
        try {
            String id = routes[target.route].deviceIdentity(target.name);
            return id == null ? "" : id;
        } catch (RuntimeException e) {
            return "";
        }
    }

    /** True when this route is the direct USB route. */
    public boolean isDirectUsb(int route) { return route >= 0 && route < routes.length && routes[route].isDirectUsb(); }

    /** True when the device {@code name} of this route is open and usable: opening it again costs nothing. Never blocks. */
    public boolean isReady(int route, String name) {
        if (route < 0 || route >= routes.length) return false;
        MidiRoute r = routes[route];
        return openRoute == route && name != null && name.equals(openName) && r.isOpen() && !r.isLost();
    }

    /** From now on the route counts as closed (so a later open does a real open); the physical close follows with close(). Never blocks. */
    public void markClosing(int route) {
        if (openRoute == route) openRoute = -1;
    }

    /** True while an abandoned call to this route is still stuck: the route is not used until it returns. */
    public boolean isStuck(int route) {
        return route >= 0 && route < routes.length && stuckCalls[route].get() > 0;
    }

    private String stuckMessage(int route, String what) {
        String where;
        synchronized (stuckLock) { where = stuckWhere[route]; }
        return STUCK_SENTENCE + "\n\nDetails: " + what + " (" + routes[route].name() + ")"
            + (where.isEmpty() ? "" : "; stuck in: " + where);
    }

    /**
     * Opens a device (blocks the calling thread, up to the open deadline plus short lock waits; call it from a worker,
     * never from the UI thread: {@link OutputOpener} does). A route call that does not return in time is abandoned on
     * its own thread and reported with the plain sentence and the details; a late success is closed again.
     */
    @Override public String open(final int route, int index, String name) { return open(route, index, name, null); }

    /** As open, but {@code permit} (may be null) is asked before an open device would be replaced; refused: {@link #NOT_WANTED}, nothing closed. */
    public String open(final int route, int index, String name, Permit permit) {
        if (route < 0 || route >= routes.length) return "No such MIDI route.";
        if (isReady(route, name)) return null;   // opened ahead by the warm-up: nothing to wait for
        if (isStuck(route)) return stuckMessage(route, "an earlier request to this route has still not returned");
        java.util.concurrent.locks.ReentrantLock lock = locks[route];
        if (!tryLock(lock, LOCK_WAIT_MS)) return stuckMessage(route, "another request to this route is still running");
        try {
            if (isReady(route, name)) return null;
            final MidiRoute r = routes[route];
            if (permit != null && openRoute >= 0 && !permit.mayReplaceOpen()) return NOT_WANTED;   // a stale open never closes the output in use
            if (openRoute >= 0 && openRoute != route) closeRoute(openRoute);
            // The list may have changed since the player listed it: find the device again by its name.
            String[] names = null;
            int[] rawAt = null;
            if (listing[route].compareAndSet(false, true)) {
                final String[][] box = new String[1][];
                BoundedCall.Result lr = BoundedCall.run("midibn-list", LIST_DEADLINE_MS, new Runnable() {
                    @Override public void run() {
                        try { box[0] = r.listDevices(); } catch (RuntimeException e) { box[0] = null; } finally { listing[route].set(false); }
                    }
                }, null, null);
                if (lr.finished && box[0] != null) {
                    rawAt = new int[box[0].length];
                    names = view(box[0], showCompanionPorts, rawAt);
                }
            }
            if (names == null) {
                synchronized (listLock) { names = listed[route].clone(); rawAt = listedRaw[route].clone(); }
            }
            int at = -1;
            if (names != null) {
                if (index >= 0 && index < names.length && (name == null || name.equals(names[index]))) at = index;
                else if (name != null) {
                    for (int i = 0; i < names.length && at < 0; i++) if (name.equals(names[i])) at = i;
                }
            }
            if (at < 0) return "The MIDI device \"" + (name == null ? "" : name) + "\" is no longer available. Choose the output again.";
            final int device = rawAt != null && at < rawAt.length ? rawAt[at] : at;   // the position in the route's own list
            final String[] problem = new String[1];
            final boolean[] ok = new boolean[1];
            final String openedName = names[at];
            BoundedCall.Result result = BoundedCall.run("midibn-open", openDeadlineMs, new Runnable() {
                @Override public void run() {
                    try {
                        problem[0] = r.open(device);
                    } catch (RuntimeException e) {
                        problem[0] = "The MIDI device could not be opened.";
                    }
                    ok[0] = problem[0] == null;
                }
            }, new Runnable() {
                @Override public void run() { stuckCalls[route].incrementAndGet(); }
            }, new Runnable() {
                // The open came back after the caller gave up: nobody waits for this device, so close it again
                // (unless another request has meanwhile made this route's device the open one).
                @Override public void run() {
                    stuckCalls[route].decrementAndGet();
                    if (openRoute != route) {
                        try { r.close(); } catch (RuntimeException ignored) { }
                    }
                }
            });
            if (!result.finished) {
                openRoute = -1;
                synchronized (stuckLock) { stuckWhere[route] = result.where; }
                return stuckMessage(route, "opening \"" + openedName + "\" had not returned after " + openDeadlineMs + " ms");
            }
            if (!ok[0]) {
                openRoute = -1;
                return problem[0];
            }
            openName = openedName;
            openRoute = route;
            lostRoute = -1;
            lostUnplugged = false;
            return null;
        } finally {
            lock.unlock();
        }
    }

    @Override public void close(int route) {
        if (route >= 0 && route < routes.length) closeRoute(route);
    }

    /** Closes whatever is open. */
    public void closeAll() {
        for (int r = 0; r < routes.length; r++) closeRoute(r);
    }

    /** Closes one route without ever waiting long: the route's lock for a short time, the route's own close for a bounded time. */
    private void closeRoute(final int route) {
        if (openRoute == route) openRoute = -1;
        final MidiRoute r = routes[route];
        java.util.concurrent.locks.ReentrantLock lock = locks[route];
        boolean locked = tryLock(lock, LOCK_WAIT_MS);
        try {
            BoundedCall.run("midibn-close", CLOSE_DEADLINE_MS, new Runnable() {
                @Override public void run() { r.close(); }
            }, null, null);
        } finally {
            if (locked) lock.unlock();
        }
        if (openRoute == route) openRoute = -1;
    }

    private static boolean tryLock(java.util.concurrent.locks.ReentrantLock lock, long ms) {
        try {
            return lock.tryLock(ms, java.util.concurrent.TimeUnit.MILLISECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    /** True when a device of this route is open (tests). */
    public boolean isOpen(int route) { return openRoute == route && routes[route].isOpen(); }
}
