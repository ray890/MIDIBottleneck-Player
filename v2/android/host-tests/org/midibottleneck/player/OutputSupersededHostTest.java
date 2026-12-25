package org.midibottleneck.player;

import org.midibottleneck.core.route.MidiRoute;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * an open still waiting on the output opener's worker must never close the output that is playing. A queued open
 * for a device the user no longer wants does nothing, an open never replaces the output while the player uses it, and
 * neither reports an error. Plain Java, no Android classes.
 */
public final class OutputSupersededHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** One route with one device; its close can be held on a latch. */
    static final class Fake implements MidiRoute {
        final String device;
        volatile boolean open;
        volatile int opens, closes;
        volatile CountDownLatch holdClose;
        Fake(String device) { this.device = device; }
        @Override public String name() { return "Route " + device; }
        @Override public boolean isAvailable() { return true; }
        @Override public boolean isDirectUsb() { return false; }
        @Override public String[] listDevices() { return new String[] { device }; }
        @Override public String open(int index) { opens++; open = true; return null; }
        @Override public void close() {
            CountDownLatch h = holdClose;
            if (h != null) { try { h.await(60, TimeUnit.SECONDS); } catch (InterruptedException ignored) { } }
            if (open) closes++;
            open = false;
        }
        @Override public boolean isOpen() { return open; }
        @Override public boolean sendShort(int packed) { return open; }
        @Override public boolean sendLong(byte[] d, int o, int l) { return open; }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        @Override public boolean needsPermission(String deviceName) { return false; }
        @Override public String deviceIdentity(String deviceName) { return ""; }
    }

    static RouteCatalog.Target t(int route, String name) { return new RouteCatalog.Target(route, 0, name, true); }

    static final class Result { volatile String problem = "unset"; final CountDownLatch done = new CountDownLatch(1); }

    static Result ask(OutputOpener o, RouteCatalog.Target target) {
        final Result r = new Result();
        o.request(target, new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target tt, String problem) { r.problem = problem; r.done.countDown(); }
        });
        return r;
    }

    /** The user's story: A open, B picked (queued behind other work), A picked again and played, then B's turn comes. */
    static void testStaleOpenAfterNewerPick() throws Exception {
        Fake a = new Fake("A"), b = new Fake("B"), blocker = new Fake("Blocker");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { a, b, blocker });
        OutputOpener o = new OutputOpener(catalog);
        Result first = ask(o, t(0, "A"));
        check(first.done.await(30, TimeUnit.SECONDS) && first.problem == null && a.open, "A opens");
        // Keep the worker busy so B's open waits in the queue.
        blocker.holdClose = new CountDownLatch(1);
        o.closeAsync(2);
        Result pickB = ask(o, t(1, "B"));
        int genAfterB = o.generation();
        check(o.isOpening(t(1, "B")), "B's open waits in the queue");
        Result pickA = ask(o, t(0, "A"));
        check(pickA.done.await(2, TimeUnit.SECONDS) && pickA.problem == null, "picking A again (already open) answers at once");
        check(o.generation() == genAfterB + 1, "the pick counter moved on with the newer pick");
        blocker.holdClose.countDown();   // the worker gets to B (Play started on A meanwhile)
        check(pickB.done.await(30, TimeUnit.SECONDS), "B's queued open finished");
        check(RouteCatalog.NOT_WANTED.equals(pickB.problem), "B's open was superseded and says so (no error text)");
        check(b.opens == 0, "B was never opened");
        check(a.open && a.closes == 0 && catalog.isReady(0, "A"), "A is still open and ready: the playing output was not closed");
        check(!o.isOpening(t(1, "B")), "nothing is left queued for B");
        o.shutdown();
    }

    /** An open that is still wanted but arrives while the player uses the output must not replace it either. */
    static void testWantedButBusy() throws Exception {
        Fake a = new Fake("A"), b = new Fake("B");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { a, b });
        OutputOpener o = new OutputOpener(catalog);
        Result first = ask(o, t(0, "A"));
        check(first.done.await(30, TimeUnit.SECONDS) && a.open, "A opens");
        o.setOutputBusy(true);
        Result r = ask(o, t(1, "B"));
        check(r.done.await(30, TimeUnit.SECONDS) && RouteCatalog.NOT_WANTED.equals(r.problem), "an open while the output is in use is refused quietly");
        check(a.open && a.closes == 0 && b.opens == 0, "A keeps playing, B is not opened");
        o.shutdown();
    }

    /** Regression: with nothing playing, the newest pick opens and replaces the older output as before. */
    static void testNewestPickStillOpens() throws Exception {
        Fake a = new Fake("A"), b = new Fake("B");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { a, b });
        OutputOpener o = new OutputOpener(catalog);
        check(ask(o, t(0, "A")).done.await(30, TimeUnit.SECONDS) && a.open, "A opens");
        Result r = ask(o, t(1, "B"));
        check(r.done.await(30, TimeUnit.SECONDS) && r.problem == null, "B opens when it is the newest pick and nothing plays");
        check(b.open && !a.open && a.closes == 1, "and A is closed by it");
        // a live switch is allowed to replace the open output
        o.setOutputBusy(true);
        o.setSwitching(true);
        Result s = ask(o, t(0, "A"));
        check(s.done.await(30, TimeUnit.SECONDS) && s.problem == null && a.open && !b.open, "a live output change still replaces the open output");
        o.setSwitching(false);
        o.setOutputBusy(false);
        o.shutdown();
        // None wanted: a queued open for a device does nothing
        Fake c = new Fake("C"), blocker = new Fake("Blocker");
        RouteCatalog cat2 = new RouteCatalog(new MidiRoute[] { c, blocker });
        OutputOpener o2 = new OutputOpener(cat2);
        blocker.holdClose = new CountDownLatch(1);
        o2.closeAsync(1);
        Result pickC = ask(o2, t(0, "C"));
        o2.want(null);   // the user picked None: PlayerHost.selectOutput now calls exactly this for every pick; closeAllAsync is not on that path
        blocker.holdClose.countDown();
        check(pickC.done.await(30, TimeUnit.SECONDS) && RouteCatalog.NOT_WANTED.equals(pickC.problem) && c.opens == 0, "picking None (want(null) only) cancels a queued open");
        o2.shutdown();
    }

    /** the same device under a new list position is still wanted (P3-4). */
    static void testSameDeviceOtherPosition() throws Exception {
        Fake a = new Fake("A"), blocker = new Fake("Blocker");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { a, blocker });
        OutputOpener o = new OutputOpener(catalog);
        check(OutputOpener.sameDevice(new RouteCatalog.Target(0, 2, "A", true), new RouteCatalog.Target(0, 3, "A", true)), "same name, other position = same device");
        check(!OutputOpener.sameDevice(new RouteCatalog.Target(0, 2, "A", true), new RouteCatalog.Target(0, 2, "B", true)), "other name = other device");
        check(!OutputOpener.sameDevice(new RouteCatalog.Target(0, 2, "A", true), new RouteCatalog.Target(1, 2, "A", true)), "other route = other device");
        blocker.holdClose = new CountDownLatch(1);
        o.closeAsync(1);
        Result r = ask(o, new RouteCatalog.Target(0, 2, "A", true));
        int g = o.generation();
        o.want(new RouteCatalog.Target(0, 3, "A", true));   // a plug-in moved A in the list
        check(o.generation() == g, "a new position of the same device is no change of the wanted output");
        blocker.holdClose.countDown();
        check(r.done.await(30, TimeUnit.SECONDS) && r.problem == null && a.open, "the queued open of the moved device is not cancelled");
        o.shutdown();
    }

    /** (P2-1): a cancelled open of the device Play waits for ends the Play wait; other cases keep their meaning. */
    static void testPlayWaitRules() {
        RouteCatalog.Target b = new RouteCatalog.Target(0, 1, "B", true), other = new RouteCatalog.Target(0, 0, "A", true);
        check(PlayWaitRules.onOpenFinished(b, b, RouteCatalog.NOT_WANTED, false) == PlayWaitRules.Step.CLEAR, "cancelled open of the awaited device clears the wait");
        check(PlayWaitRules.onOpenFinished(b, other, RouteCatalog.NOT_WANTED, false) == PlayWaitRules.Step.NONE, "cancelled open of another device keeps the wait");
        check(PlayWaitRules.onOpenFinished(null, b, RouteCatalog.NOT_WANTED, false) == PlayWaitRules.Step.NONE, "no wait: nothing to clear");
        check(PlayWaitRules.onOpenFinished(b, new RouteCatalog.Target(0, 4, "B", true), RouteCatalog.NOT_WANTED, false) == PlayWaitRules.Step.CLEAR, "awaited device at a new list position still matches");
        check(PlayWaitRules.onOpenFinished(b, b, null, true) == PlayWaitRules.Step.START, "opened: start");
        check(PlayWaitRules.onOpenFinished(b, b, RouteCatalog.PERMISSION_PENDING, true) == PlayWaitRules.Step.KEEP_WAITING, "permission pending: keep waiting");
        check(PlayWaitRules.onOpenFinished(b, b, "The device did not answer.", true) == PlayWaitRules.Step.CLEAR_WITH_NOTICE, "a real problem shows a notice");
        check(PlayWaitRules.onOpenFinished(b, b, RouteCatalog.NOT_WANTED, true) == PlayWaitRules.Step.CLEAR_WITH_NOTICE, "output only busy (still wanted): a notice, not a silent clear");
    }

    public static void main(String[] args) throws Exception {
        testStaleOpenAfterNewerPick();
        testWantedButBusy();
        testNewestPickStillOpens();
        testSameDeviceOtherPosition();
        testPlayWaitRules();
        System.out.println(failures == 0 ? "OutputSupersededHostTest: " + checks + " checks passed" : "OutputSupersededHostTest: " + failures + " of " + checks + " FAILED");
        if (failures != 0) System.exit(1);
    }
}
