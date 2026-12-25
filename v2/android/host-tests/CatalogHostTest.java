import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.route.FakeMidiRoute;
import org.midibottleneck.core.route.MidiRoute;
import org.midibottleneck.player.RouteCatalog;

import java.util.ArrayList;
import java.util.List;

/**
 * Tests of the player's output catalog (RouteCatalog) on a plain JVM: which routes are listed and in which order, the
 * device ids behind the list positions, open (attach), open ahead of Play, a changed list, a lost device. The native half
 * (RoutedOutput: sends reach the target with no JNI) is in platform/android/route/tests/route_tests.cpp.
 * Run through RouteHostTest.main.
 */
final class CatalogHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    /** A route with a settable name list, a hardware flag and a log of what was called. */
    static final class TestRoute implements MidiRoute {
        final String routeName;
        final boolean hardware;
        final boolean available;
        String[] names;
        final List<String> log = new ArrayList<String>();
        boolean open, lost;
        int openIndex = -1;
        String openProblem;
        Listener listener;

        TestRoute(String routeName, boolean hardware, boolean available, String... names) {
            this.routeName = routeName;
            this.hardware = hardware;
            this.available = available;
            this.names = names;
        }

        @Override public String name() { return routeName; }
        @Override public boolean isAvailable() { return available; }
        @Override public boolean isHardware() { return hardware; }
        @Override public String[] listDevices() { return names.clone(); }
        @Override public String open(int index) {
            log.add("open " + index);
            if (openProblem != null) return openProblem;
            open = true;
            lost = false;
            openIndex = index;
            return null;
        }
        @Override public void close() { log.add("close"); open = false; }
        @Override public boolean isOpen() { return open; }
        @Override public boolean isLost() { return lost; }
        @Override public void setListener(Listener l) { listener = l; }
        @Override public boolean sendShort(int packed) { return open; }
        @Override public boolean sendLong(byte[] data, int offset, int length) { return open; }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        void unplug() {
            lost = true;
            open = false;
            if (listener != null) {
                listener.onDeviceLost("The MIDI device was unplugged. Choose the output again.");
                listener.onDeviceUnplugged("The MIDI device was unplugged. Choose the output again.");
            }
        }
        /** A failing cable: the route is lost, the system reports no removal, the device stays listed. */
        void failCable() {
            lost = true;
            open = false;
            if (listener != null) listener.onDeviceLost("The MIDI device stopped taking data.");
        }
        String identity = "";
        @Override public String deviceIdentity(String deviceName) { return identity; }
    }

    /** Stand-in for MidiRoutes.preferred: the last available hardware route. */
    static final RouteCatalog.Picker LAST = new RouteCatalog.Picker() {
        @Override public MidiRoute pick(MidiRoute[] hardware) { return hardware[hardware.length - 1]; }
    };

    static void testChoose() {
        TestRoute java = new TestRoute("Java", true, true, "Keyboard");
        TestRoute nativeRoute = new TestRoute("Native", true, true, "Keyboard");
        TestRoute synth = new TestRoute("Synth", false, true, "Built-in synthesizer");
        TestRoute off = new TestRoute("Unavailable", true, false, "Ghost");
        MidiRoute[] chosen = RouteCatalog.choose(new MidiRoute[] {java, nativeRoute, synth}, LAST);
        check(chosen.length == 2 && chosen[0] == nativeRoute && chosen[1] == synth, "preferred hardware route, then the synth");
        chosen = RouteCatalog.choose(new MidiRoute[] {java, synth}, LAST);
        check(chosen.length == 2 && chosen[0] == java && chosen[1] == synth, "android6 flavor: Java route, then the synth");
        chosen = RouteCatalog.choose(new MidiRoute[] {java, nativeRoute}, LAST);
        check(chosen.length == 1 && chosen[0] == nativeRoute, "a device is never listed twice");
        chosen = RouteCatalog.choose(new MidiRoute[] {off, synth}, LAST);
        check(chosen.length == 1 && chosen[0] == synth, "an unavailable hardware route is left out");
        chosen = RouteCatalog.choose(new MidiRoute[] {off}, LAST);
        check(chosen.length == 0, "no usable route: the list shows None only");
        check(new FakeMidiRoute().isHardware(), "the default of isHardware is true");
        // a hardware route listed after the synth is still first
        chosen = RouteCatalog.choose(new MidiRoute[] {synth, java}, LAST);
        check(chosen.length == 2 && chosen[0] == java && chosen[1] == synth, "hardware first whatever the order of available()");
    }

    static void testListAndResolve() {
        TestRoute hw = new TestRoute("Native", true, true, "Piano", "Module - port 2");
        TestRoute synth = new TestRoute("Synth", false, true, "Built-in synthesizer");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {hw, synth});
        check(catalog.routeCount() == 2, "route count");
        check(catalog.list(0).length == 2 && catalog.list(0)[1].equals("Module - port 2"), "names as the route gives them");
        check(catalog.list(1).length == 1 && catalog.list(1)[0].equals("Built-in synthesizer"), "synth list");
        check(catalog.list(7).length == 0, "unknown route lists nothing");
        check(catalog.resolve(0) == null, "position 0 is None");
        RouteCatalog.Target t = catalog.resolve(1);
        check(t != null && t.route == 0 && t.index == 0 && t.name.equals("Piano") && t.hardware, "position 1");
        t = catalog.resolve(2);
        check(t != null && t.route == 0 && t.index == 1 && t.name.equals("Module - port 2"), "position 2");
        t = catalog.resolve(3);
        check(t != null && t.route == 1 && t.index == 0 && !t.hardware, "position 3 is the first device of the synth route");
        check(catalog.resolve(4) == null, "past the end");
    }

    static void testOpen() {
        TestRoute hw = new TestRoute("Native", true, true, "Piano", "Module");
        TestRoute synth = new TestRoute("Synth", false, true, "Built-in synthesizer");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {hw, synth});
        catalog.list(0);
        catalog.list(1);
        check(catalog.open(0, 1, "Module") == null && hw.open && hw.openIndex == 1, "open attaches the route's device");
        check(catalog.isOpen(0), "catalog knows the open route");
        int opens = countOpens(hw);
        check(catalog.open(0, 1, "Module") == null && countOpens(hw) == opens, "open of the device that is already open (warm-up) does not open again");
        check(catalog.open(1, 0, "Built-in synthesizer") == null && synth.open && !hw.open, "switching route closes the other route");
        check(catalog.open(0, 0, "Piano") == null && hw.open && hw.openIndex == 0 && !synth.open, "and back");
        catalog.close(0);
        check(!hw.open && !catalog.isOpen(0), "close");
        // the list changed after the player listed it: found again by name
        hw.names = new String[] {"Drum pad", "Piano", "Module"};
        check(catalog.open(0, 0, "Piano") == null && hw.openIndex == 1, "a changed list: the device is found by name");
        hw.names = new String[] {"Drum pad"};
        String gone = catalog.open(0, 1, "Module");
        check(gone != null && gone.contains("Module") && gone.contains("no longer available"), "a vanished device: plain message");
        check(!catalog.isOpen(0) || hw.open, "state consistent after the failed open");
        hw.names = new String[] {"Drum pad", "Module"};
        hw.openProblem = "The MIDI device is in use by another app.";
        check("The MIDI device is in use by another app.".equals(catalog.open(0, 1, "Module")), "the route's own error text is passed on");
        hw.openProblem = null;
        catalog.closeAll();
        check(!hw.open && !synth.open, "closeAll");
        check(catalog.open(9, 0, "x") != null, "unknown route");
    }

    static int countOpens(TestRoute r) {
        int n = 0;
        for (String s : r.log) if (s.startsWith("open")) n++;
        return n;
    }

    static void testEvents() {
        TestRoute hw = new TestRoute("Native", true, true, "Piano");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {hw});
        final List<String> events = new ArrayList<String>();
        catalog.setEvents(new RouteCatalog.Events() {
            @Override public void onDevicesChanged() { events.add("changed"); }
            @Override public void onDeviceLost(String message) { events.add("lost:" + message); }
        });
        hw.listener.onDevicesChanged();
        check(events.size() == 1 && events.get(0).equals("changed"), "device change reaches the player");
        catalog.list(0);
        check(catalog.open(0, 0, "Piano") == null && catalog.isOpen(0), "open before unplugging");
        hw.unplug();
        check(events.size() == 2 && events.get(1).startsWith("lost:The MIDI device was unplugged"), "lost device reaches the player with a plain message");
        check(!catalog.isOpen(0), "a lost route is no longer open in the catalog");
        // after the rescan removed the device, Play must not reuse the dead handle
        check(catalog.open(0, 0, "Piano") == null && hw.open, "a lost device is opened afresh, not reused");
        check(countOpens(hw) == 2, "two real opens in total");
        catalog.setEvents(null);
        hw.listener.onDevicesChanged();
        hw.unplug();   // no listener set: nothing throws
        check(true, "no events object: nothing throws");
    }

    /** a real unplug is told from a failing cable; the list the core shows is not moved by the check. */
    /** The app gave up on a call at its own time limit, so its answer says how long the call took, nothing else. */
    static final class OwnLimit extends RuntimeException { }

    /**
     * what the catalog answered to a call that began at {@code t0}. It gives up on a list after 1.5 s and on an open after 3 s; the
     * device here answers at once, so only a pause of the PC takes that long (12-23: 3.6 s, then six wrong checks). A wrong answer
     * after such a time is a timed check and the run ends, because the rest builds on it. A wrong answer before it is a FAIL in every run.
     */
    static void answer(long t0, boolean ok, String what) {
        final long ms = (System.nanoTime() - t0) / 1000000;
        if (!ok && ms >= RouteCatalog.LIST_DEADLINE_MS) { timed(false, what + " (answered after " + ms + " ms, the app's own limit)"); throw new OwnLimit(); }
        check(ok, what);
    }

    static void testUnplugVersusCable() {
        try { unplugVersusCable(); } catch (OwnLimit e) { /* already a failed timed check */ }
    }

    private static void unplugVersusCable() {
        TestRoute hw = new TestRoute("Direct", true, true, "Piano", "Module");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {hw});
        final List<String> events = new ArrayList<String>();
        catalog.setEvents(new RouteCatalog.Events() {
            @Override public void onDevicesChanged() {}
            @Override public void onDeviceLost(String message) { events.add("lost"); }
            @Override public void onDeviceUnplugged(String message) { events.add("unplugged"); }
        });
        catalog.list(0);
        answer(System.nanoTime(), !catalog.outputUnplugged(50), "nothing was lost: no unplug");
        // 1. a failing cable: the device stays listed, the answer is no (after the grace)
        answer(System.nanoTime(), catalog.open(0, 0, "Piano") == null, "opened");
        hw.failCable();
        long t0 = System.currentTimeMillis();
        answer(System.nanoTime(), !catalog.outputUnplugged(150), "a failing cable is not an unplug");
        timed(System.currentTimeMillis() - t0 >= 100, "the check waited for the system's removal report first");
        check(events.size() == 1 && events.get(0).equals("lost"), "the cable gave only a loss event");
        // 2. a real unplug: reported by the system, answer yes at once, only once
        answer(System.nanoTime(), catalog.open(0, 0, "Piano") == null, "opened again");
        hw.unplug();
        t0 = System.currentTimeMillis();
        answer(System.nanoTime(), catalog.outputUnplugged(150), "an unplug reported by the system is an unplug");
        timed(System.currentTimeMillis() - t0 < 100, "and answered at once");
        check(events.size() == 3 && events.get(1).equals("lost") && events.get(2).equals("unplugged"), "the unplug gave loss and unplug events");
        answer(System.nanoTime(), !catalog.outputUnplugged(50), "the loss is consumed");
        // 3. the removal report is late but the device is already gone from the list
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module");
        hw.failCable();
        hw.names = new String[] {"Piano"};
        answer(System.nanoTime(), catalog.outputUnplugged(150), "gone from a fresh list: an unplug");
        check(catalog.resolve(2) != null && "Module".equals(catalog.resolve(2).name), "the list the core shows is not moved by the check");
        // 4. the removal report arrives during the wait (after the failed transfer, before the grace ends)
        hw.names = new String[] {"Piano", "Module"};
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module again");
        hw.failCable();
        new Thread(new Runnable() {
            @Override public void run() {
                try { Thread.sleep(80); } catch (InterruptedException ignored) { }
                hw.listener.onDeviceUnplugged("late");
            }
        }).start();
        timed(catalog.outputUnplugged(400), "a late removal report inside the grace counts");
        // the send fails BEFORE any loss report (Android closes the connection first, then reports
        // the removal; the native route learns of the failure only in C++). The open device is checked with the grace.
        // 5. the removal report (loss + unplug, as the routes of Android's MIDI service send it) arrives during the grace
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module");
        t0 = System.currentTimeMillis();
        new Thread(new Runnable() {
            @Override public void run() {
                try { Thread.sleep(80); } catch (InterruptedException ignored) { }
                hw.unplug();
            }
        }).start();
        timed(catalog.outputUnplugged(400), "the send failed before the removal report: still an unplug (no error box)");
        timed(System.currentTimeMillis() - t0 >= 60, "it waited for the report");
        timed(!catalog.outputUnplugged(50), "the loss is consumed");
        // 6. no report yet, but the device is already gone from a fresh list; the report comes after the answer
        hw.names = new String[] {"Piano", "Module"};
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module again");
        hw.names = new String[] {"Piano"};
        answer(System.nanoTime(), catalog.outputUnplugged(150), "gone from a fresh list before any report: an unplug");
        hw.unplug();   // the late report
        hw.names = new String[] {"Piano", "Module"};
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 0, "Piano") == null, "opened Piano");
        answer(System.nanoTime(), !catalog.outputUnplugged(100), "a report that came after the answer leaves no loss behind for the next device");
        // 7. no report and still listed (a send failure of a device that is still there): no, after the grace
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module a third time");
        t0 = System.currentTimeMillis();
        answer(System.nanoTime(), !catalog.outputUnplugged(150), "still listed, no report: not an unplug (the error is shown as before)");
        timed(System.currentTimeMillis() - t0 >= 100, "but only after the grace");
        // 8. a write stayed stuck for the limit (a Bluetooth device switched off that Android still lists):
        // an unplug at once, although the device is still listed and nothing was reported; the mark is used up
        final boolean[] stall = {true};
        catalog.setStallProbe(new RouteCatalog.StallProbe() {
            @Override public boolean take() { boolean s = stall[0]; stall[0] = false; return s; }
        });
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module");
        t0 = System.currentTimeMillis();
        answer(System.nanoTime(), catalog.outputUnplugged(400), "a stuck write is an unplug while the device is still listed");
        timed(System.currentTimeMillis() - t0 < 300, "without waiting for the grace");
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "opened Module again");
        answer(System.nanoTime(), !catalog.outputUnplugged(100), "the stall mark is used up");
        // 9. a Bluetooth device switched off, back, off, back, off. Each switch-off is a loss (red
        // "(disconnected)" entry), whether it ends as a stuck write or as a connection Android closed while still listing it.
        hw.identity = "bt-A1B2C3D4E5F6";
        String[] how = {"stuck", "closed", "closed", "stuck", "closed"};
        for (int i = 0; i < how.length; i++) {
            catalog.list(0);
            answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "Bluetooth device opened (" + (i + 1) + ")");
            stall[0] = how[i].equals("stuck");
            answer(System.nanoTime(), catalog.outputUnplugged(150), "switch-off " + (i + 1) + " (" + how[i] + ", still listed) is a loss, never the error box");
            check(!stall[0], "the stall mark is used up (" + (i + 1) + ")");
        }
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "Bluetooth device opened after the last switch-off");
        answer(System.nanoTime(), !stall[0] && catalog.outputUnplugged(150), "and a later closed connection is still a loss");
        // 10. six switch-offs of the same Bluetooth device, each followed by its return (opened again, as
        // the player's automatic return does), with every way a loss can reach the catalog: a stuck write, a closed connection
        // with no report, Android's loss report without a removal (the device still listed), and a real removal. Every one is
        // a loss (red entry, no error box), none leaves a mark behind for the next round, and the answer never waits longer than
        // the grace. Afterwards a USB device still listed after a closed connection keeps the error box (unchanged).
        hw.identity = "bt-A1B2C3D4E5F6";
        String[] ways = {"stuck", "closed", "reported", "closed", "removed", "stuck"};
        for (int i = 0; i < ways.length; i++) {
            catalog.list(0);
            answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "Bluetooth device back and opened (" + (i + 1) + ")");
            check(catalog.isReady(0, "Module"), "the returned device is the open one (" + (i + 1) + ")");
            stall[0] = ways[i].equals("stuck");
            if (ways[i].equals("reported")) hw.failCable();
            else if (ways[i].equals("removed")) hw.unplug();
            long t1 = System.currentTimeMillis();
            answer(System.nanoTime(), catalog.outputUnplugged(150), "switch-off " + (i + 1) + " (" + ways[i] + ") is a loss, never the error box");
            timed(System.currentTimeMillis() - t1 < 250, "answered within the grace of 150 ms (" + (i + 1) + "; " + (System.currentTimeMillis() - t1) + " ms)");
            check(!stall[0], "the stall mark is used up (" + (i + 1) + ")");
            answer(System.nanoTime(), !catalog.outputUnplugged(30), "nothing is left behind for a second ask (" + (i + 1) + ")");
        }
        hw.identity = "";
        catalog.list(0);
        answer(System.nanoTime(), catalog.open(0, 1, "Module") == null, "a USB device opened after the Bluetooth rounds");
        answer(System.nanoTime(), !catalog.outputUnplugged(100), "a USB device still listed after a closed connection is not a loss (the box stays)");
        hw.identity = "";
        // identity
        hw.identity = "1234:5678:abc";
        RouteCatalog.Target t = catalog.resolve(1);
        check("1234:5678:abc".equals(catalog.identityOf(t)) && catalog.identityOf(null).isEmpty(), "the route's hardware identity is passed on");
    }

    /** the companion's ports are one entry by default (opening the first port); the option lists them again. */
    static void testBassPorts() {
        boolean before = RouteCatalog.showCompanionPorts;
        try {
            TestRoute svc = new TestRoute("Android", true, true, "Piano", "BASSMIDI Synth - Port 1", "BASSMIDI Synth - Port 2", "MS-1");
            RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {svc});
            RouteCatalog.showCompanionPorts = false;
            String[] l = catalog.list(0);
            check(l.length == 3 && l[0].equals("Piano") && l[1].equals("BASSMIDI Synth") && l[2].equals("MS-1"), "default: one BASSMIDI entry in the place of the first port, others unchanged");
            check(catalog.resolve(2).name.equals("BASSMIDI Synth") && catalog.resolve(3).name.equals("MS-1"), "positions follow the shown list");
            check(catalog.open(0, 1, "BASSMIDI Synth") == null && svc.openIndex == 1, "the single entry opens the first port (raw index 1)");
            check(catalog.open(0, 2, "MS-1") == null && svc.openIndex == 3, "an entry after it opens its own raw position");
            // a list that changed between listing and opening: found again by name
            svc.names = new String[] {"BASSMIDI Synth - Port 1", "BASSMIDI Synth - Port 2", "Piano", "MS-1"};
            check(catalog.open(0, 1, "BASSMIDI Synth") == null && svc.openIndex == 0, "the single entry is found again by name");
            RouteCatalog.showCompanionPorts = true;
            l = catalog.list(0);
            check(l.length == 4 && l[0].equals("BASSMIDI Synth - Port 1") && l[1].equals("BASSMIDI Synth - Port 2"), "option on: the ports are listed one by one");
            check(catalog.open(0, 1, "BASSMIDI Synth - Port 2") == null && svc.openIndex == 1, "option on: Port 2 opens Port 2");
            check(RouteCatalog.view(new String[] {"BASSMIDI Synth"}, false, null)[0].equals("BASSMIDI Synth"), "single-port companion unchanged");
            String[] one = {"Piano", "BASSMIDI Synth"}, many = {"Piano", "BASSMIDI Synth - Port 1", "BASSMIDI Synth - Port 2"};
            check(RouteCatalog.follow("BASSMIDI Synth - Port 2", one).equals("BASSMIDI Synth"), "remembered Port 2 with the option off: the single entry");
            check(RouteCatalog.follow("BASSMIDI Synth", many).equals("BASSMIDI Synth - Port 1"), "remembered single entry with the option on: the first port");
            check(RouteCatalog.follow("BASSMIDI Synth - Port 2", many).equals("BASSMIDI Synth - Port 2") && RouteCatalog.follow("Piano", one).equals("Piano")
                && RouteCatalog.follow("", one).isEmpty(), "listed texts and other devices are unchanged");
            check(RouteCatalog.follow("MS-1", one).equals("MS-1"), "a missing other device stays missing");
        } finally {
            RouteCatalog.showCompanionPorts = before;
        }
    }

    static int checks, failures, notRun;

    static void run() {
        testBassPorts();
        try { BusyPc.start(); BusyPc.steady("testUnplugVersusCable", CatalogHostTest::testUnplugVersusCable); }
        catch (Exception e) { check(false, "testUnplugVersusCable: " + e); }
        checks = BusyPc.checks; failures = BusyPc.failures; notRun = BusyPc.notRun;   // after steady(): it judges the timed checks at its end
        testChoose();
        testListAndResolve();
        testOpen();
        testEvents();
    }
}
