package org.midibottleneck.player;

import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.MidiRoute;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * when the player asks Android for a USB device and when an idle output is released. Plain main, no JUnit.
 * Tests the decisions ({@link UsbPermissionFlow}), the catalog's permission calls, the auto-select position and the
 * background release of the opener. The Android pieces (PlayerHost, the activity lifecycle, the real dialog) are
 * exercised by hand on the phone.
 */
public final class UsbPermissionHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    /** A route standing in for the direct USB route: listed with no permission, asks and answers like Android. */
    static final class PermRoute implements MidiRoute {
        final String routeName;
        final boolean direct, hardware;
        volatile CountDownLatch holdClose;
        final String[] devices;
        volatile boolean permitted;
        volatile boolean open;
        volatile int opens, closes, asks;
        Listener listener;

        PermRoute(String routeName, boolean direct, boolean hardware, String... devices) {
            this.routeName = routeName;
            this.direct = direct;
            this.hardware = hardware;
            this.devices = devices;
        }

        @Override public String name() { return routeName; }
        @Override public boolean isAvailable() { return true; }
        @Override public boolean isHardware() { return hardware; }
        @Override public boolean isDirectUsb() { return direct; }
        @Override public String[] listDevices() { return devices.clone(); }   // listing needs no permission
        @Override public String open(int index) {
            if (direct && !permitted) return RouteCatalog.PERMISSION_PENDING;
            opens++;
            open = true;
            return null;
        }
        @Override public void close() {
            closes++;
            CountDownLatch h = holdClose;
            if (h != null) { try { h.await(1, TimeUnit.SECONDS); } catch (InterruptedException ignored) { } }
            open = false;
        }
        @Override public boolean isOpen() { return open; }
        @Override public boolean sendShort(int packed) { return open; }
        @Override public boolean sendLong(byte[] data, int offset, int length) { return open; }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        @Override public void setListener(Listener l) { listener = l; }
        @Override public boolean needsPermission(String deviceName) { return direct && !permitted; }
        @Override public void askPermission(String deviceName) { asks++; }

        void answer(String deviceName, boolean granted) {
            permitted = granted;
            if (listener != null) listener.onPermissionAnswer(deviceName, granted);
        }
    }

    /** The environment of the flow: counts the dialogs asked for. */
    static final class FakeEnv implements UsbPermissionFlow.Env {
        boolean needs;
        final List<String> asked = new ArrayList<String>();
        @Override public boolean needsPermission(RouteCatalog.Target target) { return needs; }
        @Override public void ask(RouteCatalog.Target target) { asked.add(target.name); }
    }

    static RouteCatalog.Target target(String name) { return new RouteCatalog.Target(0, 0, name, true); }

    static final String DIRECT = "DreamBlaster X2 (direct USB)";
    static final String SERVICE = "Serdaco BVBA DreamBlaster X2";

    static void testPick() {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        env.needs = true;
        check(!flow.onPick(target(DIRECT)), "pick of a direct entry without permission opens nothing ahead");
        check(env.asked.size() == 1 && env.asked.get(0).equals(DIRECT), "pick asks for the permission once");
        check(!flow.onPick(target(DIRECT)) && env.asked.size() == 2, "picking it again asks again");
        env.needs = false;
        check(flow.onPick(target(DIRECT)) && env.asked.size() == 2, "pick with the permission opens ahead and does not ask");
        check(!flow.onPick(null) && env.asked.size() == 2, "pick None asks nothing");
        env.needs = true;
        check(!flow.onPick(null) && env.asked.size() == 2, "pick None never asks, whatever the previous entry needed");
    }

    static void testPlay() {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        env.needs = true;
        check(flow.onPlay(target(DIRECT), false) == UsbPermissionFlow.PlayStep.WAIT_FOR_PERMISSION, "Play without permission waits for the dialog");
        check(env.asked.size() == 1, "Play asks once");
        check(flow.onPlay(target(DIRECT), false) == UsbPermissionFlow.PlayStep.WAIT_FOR_PERMISSION && env.asked.size() == 1,
            "pressing Play twice does not stack a second dialog");
        flow.forgetAsked();   // Stop
        flow.onPlay(target(DIRECT), false);
        check(env.asked.size() == 2, "after Stop a new Play asks again");
        env.needs = false;
        check(flow.onPlay(target(DIRECT), false) == UsbPermissionFlow.PlayStep.OPEN_FIRST && env.asked.size() == 2,
            "Play with the permission opens first, no dialog");
        check(flow.onPlay(target(DIRECT), true) == UsbPermissionFlow.PlayStep.START, "Play with the output ready starts");
        check(flow.onPlay(null, true) == UsbPermissionFlow.PlayStep.START, "Play with None starts");
        env.needs = true;
        check(flow.onPlay(target(DIRECT), true) == UsbPermissionFlow.PlayStep.START && env.asked.size() == 2,
            "an output that is open is never asked about");
    }

    static void testNeverAsksAhead() {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        env.needs = true;
        check(!flow.mayOpenAhead(target(DIRECT)), "no permission: not opened ahead (start-up, plug-in, remembered, device change)");
        check(flow.mayOpenAhead(null), "None may always be applied");
        check(env.asked.isEmpty(), "opening ahead never asks");
        env.needs = false;
        check(flow.mayOpenAhead(target(DIRECT)), "with the permission it may be opened ahead");
    }

    static void testDenied() {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        env.needs = true;
        flow.onPlay(target(DIRECT), false);
        String m = flow.onAnswer(DIRECT, false);
        check(m != null && m.startsWith("Android did not allow the player to use " + DIRECT + "."), "denied: plain sentence names the device");
        check(m != null && m.contains("choose another output") && !m.contains("Details:"), "denied: tells what to do, no technical block");
        check(flow.onAnswer(DIRECT, true) == null, "granted: no message");
        check(!flow.mayOpenAhead(target(DIRECT)) && env.asked.size() == 1, "after a refusal nothing opens and nothing is asked again by itself");
        check(flow.onPlay(target(DIRECT), false) == UsbPermissionFlow.PlayStep.WAIT_FOR_PERMISSION && env.asked.size() == 2,
            "Play after a refusal asks again");
    }

    static void testBackground() {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        final int stopped = PlayerBridge.STATE_STOPPED, playing = PlayerBridge.STATE_PLAYING, paused = PlayerBridge.STATE_PAUSED;
        check(!flow.onBackground(playing, true, false), "playing: no release");
        check(!flow.onBackground(paused, true, false), "paused: no release");
        check(!flow.onBackground(stopped, true, false), "service still running: no release");
        check(!flow.onBackground(stopped, false, true), "a Play waits for the output: no release");
        check(!flow.isReleased(), "nothing released so far");
        check(flow.onBackground(stopped, false, false), "stopped and idle: released");
        check(!flow.onBackground(stopped, false, false), "released only once");
        check(!flow.mayOpenAhead(target(DIRECT)), "a released output is not opened again ahead of Play");
        check(flow.onPlay(target(DIRECT), false) == UsbPermissionFlow.PlayStep.OPEN_FIRST, "the next Play opens it again");
        check(flow.mayOpenAhead(target(DIRECT)), "after Play the output is in use again");
        check(flow.onBackground(stopped, false, false), "released again at the next background");
        flow.onPick(target(DIRECT));
        check(flow.mayOpenAhead(target(DIRECT)), "a pick ends the release too");
    }

    // choosing None while stopped closes the open output (the built-in synthesizer stayed open, its threads
    // running, because onPick returns false for None and the caller then skipped warmSelected, which does the close).
    static void testPickNoneCloses() throws Exception {
        FakeEnv env = new FakeEnv();
        UsbPermissionFlow flow = new UsbPermissionFlow(env);
        OutputOpener.ChosenOutput chosen = new OutputOpener.ChosenOutput();
        final int stopped = PlayerBridge.STATE_STOPPED;
        check(flow.onBackground(stopped, false, false), "released in the background first (as on the Sony)");
        chosen.choseNone();
        boolean openAhead = flow.onPick(null);
        check(UsbPermissionFlow.warmAfterPick(null, openAhead), "a pick of None warms the selection (closes what is open)");
        check(chosen.mayWarm(null) && flow.mayOpenAhead(null), "and warmSelected passes its checks for None, also after a background release");
        check(UsbPermissionFlow.warmAfterPick(target(DIRECT), true) && !UsbPermissionFlow.warmAfterPick(target(DIRECT), false),
            "a device pick warms only when it may be opened ahead (unchanged)");
        // The pick itself (PlayerHost.selectOutput, an Android class) is checked in its source; the runner passes the path.
        String path = System.getProperty("playerHost");
        check(path != null, "the runner passes PlayerHost.java (-DplayerHost)");
        if (path != null) {
            String src = new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(path)), "UTF-8");
            check(src.contains("if (UsbPermissionFlow.warmAfterPick(t, openAhead)) warmSelected();"), "PlayerHost.selectOutput uses the rule");
        }
    }

    static void testAutoSelectPosition() {
        // The list as the phone showed it: the direct route first, then Android's MIDI service entry of the same device.
        PermRoute direct = new PermRoute("Direct USB MIDI", true, true, DIRECT);
        PermRoute service = new PermRoute("Android MIDI", false, true, SERVICE);
        PermRoute synth = new PermRoute("Built-in", false, false, "Built-in synth (Sonivox)");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { direct, service, synth });
        for (int r = 0; r < catalog.routeCount(); r++) catalog.list(r);   // the lists exist before any permission
        check(UsbPermissionFlow.directEntryPosition(catalog, DIRECT) == 1, "auto-select picks the direct entry (position 1)");
        check(catalog.resolve(2).name.equals(SERVICE) && !catalog.isDirectUsb(catalog.resolve(2).route), "the service entry is position 2");
        check(UsbPermissionFlow.directEntryPosition(catalog, SERVICE) == -1, "the service entry is never chosen, even by its own name");
        check(UsbPermissionFlow.directEntryPosition(catalog, "Other (direct USB)") == -1, "an unlisted device chooses nothing");
        check(UsbPermissionFlow.directEntryPosition(catalog, null) == -1, "no name chooses nothing");
        check(!direct.permitted && catalog.needsPermission(catalog.resolve(1)), "listed and selectable with no permission yet");
        check(direct.asks == 0 && !direct.open && direct.opens == 0, "listing and choosing asked for nothing and opened nothing");
        // Direct entry listed after another route's entry: still found by name and route.
        PermRoute other = new PermRoute("Android MIDI", false, true, SERVICE);
        PermRoute direct2 = new PermRoute("Direct USB MIDI", true, true, "Other (direct USB)", DIRECT);
        RouteCatalog c2 = new RouteCatalog(new MidiRoute[] { other, direct2 });
        for (int r = 0; r < c2.routeCount(); r++) c2.list(r);
        check(UsbPermissionFlow.directEntryPosition(c2, DIRECT) == 3, "found by name when the list is longer");
    }

    static void testCatalogPermission() throws Exception {
        PermRoute direct = new PermRoute("Direct USB MIDI", true, true, DIRECT);
        PermRoute service = new PermRoute("Android MIDI", false, true, SERVICE);
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { direct, service });
        for (int r = 0; r < catalog.routeCount(); r++) catalog.list(r);
        final List<String> answers = new ArrayList<String>();
        final CountDownLatch latch = new CountDownLatch(1);
        catalog.setEvents(new RouteCatalog.Events() {
            @Override public void onDevicesChanged() {}
            @Override public void onDeviceLost(String message) {}
            @Override public void onPermissionAnswer(String name, boolean granted) {
                synchronized (answers) { answers.add(name + ":" + granted); }
                latch.countDown();
            }
        });
        RouteCatalog.Target d = catalog.resolve(1), s = catalog.resolve(2);
        check(catalog.needsPermission(d), "direct entry needs permission");
        check(!catalog.needsPermission(s), "service entry never needs the app's permission");
        check(!catalog.needsPermission(null), "None needs nothing");
        catalog.askPermission(d);
        BusyPc.until(() -> direct.asks > 0, 2000, "askPermission arrives");
        check(direct.asks == 1 && service.asks == 0, "askPermission reaches the direct route only");
        direct.answer(DIRECT, false);
        BusyPc.within(latch, 2000, "the answer reaches the player");
        synchronized (answers) { check(answers.size() == 1 && answers.get(0).equals(DIRECT + ":false"), "refusal reported: " + answers); }
        check(catalog.needsPermission(d), "still needs permission after a refusal");
        check(direct.opens == 0 && !direct.open, "a refusal opens nothing");
        direct.answer(DIRECT, true);
        check(!catalog.needsPermission(d), "granted: no longer needed");
        check(catalog.open(d.route, d.index, d.name) == null && direct.open, "after the grant the device opens");
    }

    static void testBackgroundRelease() throws Exception {
        PermRoute direct = new PermRoute("Direct USB MIDI", true, true, DIRECT);
        direct.permitted = true;
        PermRoute service = new PermRoute("Android MIDI", false, true, SERVICE);
        PermRoute synth = new PermRoute("Built-in", false, false, "Built-in synth (Sonivox)");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { direct, service, synth });
        for (int r = 0; r < catalog.routeCount(); r++) catalog.list(r);
        OutputOpener opener = new OutputOpener(catalog);
        final CountDownLatch opened = new CountDownLatch(1);
        opener.request(catalog.resolve(1), new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target target, String problem) { opened.countDown(); }
        });
        BusyPc.within(opened, 2000, "the direct device opens");
        check(direct.open, "the direct device is open");
        // Keep the opener's worker busy (the synth's close is held): a release that is queued for it cannot have closed anything when
        // the call returns, one that closes on the calling thread has.
        final CountDownLatch busy = new CountDownLatch(1);
        synth.holdClose = busy;
        final int synthClosesStart = synth.closes;
        for (int r = 0; r < catalog.routeCount(); r++) if (!catalog.isHardware(r)) opener.closeAsync(r);
        BusyPc.until(() -> synth.closes > synthClosesStart, 2000, "the worker is busy closing the synth");
        int synthClosesBefore = synth.closes, directClosesBefore = direct.closes;
        opener.closeHardwareAsync();
        timed(direct.closes == directClosesBefore && direct.open, "releasing does not close on the calling thread (so it returns at once)");
        busy.countDown();
        BusyPc.until(() -> !direct.open, 2000, "the idle output closes");
        check(!direct.open, "the idle hardware output is closed");
        check(!opener.isReady(catalog.resolve(1)), "the next Play must open it again");
        final CountDownLatch again = new CountDownLatch(1);
        opener.request(catalog.resolve(1), new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target target, String problem) { again.countDown(); }
        });
        BusyPc.within(again, 2000, "it opens again");
        check(direct.open, "it opens again on request");
        check(synth.closes == synthClosesBefore, "the built-in synthesizer was not closed");
        opener.shutdown();
    }

    /**
     * pick a direct USB entry, Android's box, "Cancel", OK on the plain dialog, press Play. Seen on the phone:
     * the first Play showed "The output is still opening" instead of asking again. The pieces are the real ones (catalog,
     * opener with its permission gate, flow); the few lines of PlayerHost around them are repeated here.
     */
    static void testRefusalThenPlay() throws Exception {
        final PermRoute direct = new PermRoute("Direct USB MIDI", true, true, DIRECT);
        PermRoute synth = new PermRoute("Built-in", false, false, "Built-in synth (Sonivox)");
        final RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { direct, synth });
        for (int r = 0; r < catalog.routeCount(); r++) catalog.list(r);
        final OutputOpener opener = new OutputOpener(catalog);
        final UsbPermissionFlow flow = new UsbPermissionFlow(new UsbPermissionFlow.Env() {
            @Override public boolean needsPermission(RouteCatalog.Target t) { return catalog.needsPermission(t); }
            @Override public void ask(RouteCatalog.Target t) { catalog.askPermission(t); }
        });
        opener.setGate(new OutputOpener.Gate() {
            @Override public boolean needsPermission(RouteCatalog.Target t) { return catalog.needsPermission(t); }
            @Override public void blocked(RouteCatalog.Target t) { flow.onBlockedOpen(t); }
        });
        final List<String> refusals = new ArrayList<String>();
        catalog.setEvents(new RouteCatalog.Events() {
            @Override public void onDevicesChanged() {}
            @Override public void onDeviceLost(String message) {}
            @Override public void onPermissionAnswer(String name, boolean granted) { refusals.add(flow.onAnswer(name, granted)); }
        });
        RouteCatalog.Target t = catalog.resolve(1);

        // pick: Android's box appears (one ask), nothing is opened
        check(!flow.onPick(t), "pick: nothing to open ahead");
        waitFor(direct, 1);
        check(direct.asks == 1 && direct.opens == 0, "pick asked once, opened nothing");
        // Cancel
        direct.answer(DIRECT, false);
        check(refusals.size() == 1 && refusals.get(0) != null && refusals.get(0).contains("Press Play"), "refusal gives the plain sentence");
        // first Play: asks again at once, no real open, no "still opening"
        UsbPermissionFlow.PlayStep step = flow.onPlay(t, opener.isReady(t));
        check(step == UsbPermissionFlow.PlayStep.WAIT_FOR_PERMISSION, "first Play after the refusal waits for a new answer");
        waitFor(direct, 2);
        check(direct.asks == 2, "first Play after the refusal asks Android again (asks=" + direct.asks + ")");
        check(direct.opens == 0 && !opener.isOpening(t), "no open started, the opener is not busy");

        // Even if the core asked to open the device by itself (a Play that skipped the flow, a live switch): never "still opening"
        direct.answer(DIRECT, false);
        String answer = opener.forBridge().open(t.route, t.index, t.name);
        check(answer != null && !answer.equals(OutputOpener.STILL_OPENING), "the core is not told \"still opening\"");
        check(answer != null && answer.equals(OutputOpener.notAllowedYet(DIRECT)), "the core hears what is missing: " + answer);
        check(!opener.isOpening(t) && direct.opens == 0, "no hidden open was queued");
        waitFor(direct, 3);
        check(direct.asks == 3, "that attempt asked Android again at once (asks=" + direct.asks + ")");
        // the same attempt while the box is still open does not stack a second box
        opener.forBridge().open(t.route, t.index, t.name);
        Thread.sleep(50);
        check(direct.asks == 3, "no second box while one is open (asks=" + direct.asks + ")");

        // Allow: Play opens first, then plays
        direct.answer(DIRECT, true);
        check(refusals.get(refusals.size() - 1) == null, "granted: no message");
        check(flow.onPlay(t, opener.isReady(t)) == UsbPermissionFlow.PlayStep.OPEN_FIRST, "after Allow, Play opens first");
        final CountDownLatch opened = new CountDownLatch(1);
        final String[] problem = new String[1];
        opener.request(t, new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target target, String p) { problem[0] = p; opened.countDown(); }
        });
        BusyPc.within(opened, 2000, "the open after Allow answers");
        check(problem[0] == null && direct.open, "the device opens after Allow");
        check(flow.onPlay(t, opener.isReady(t)) == UsbPermissionFlow.PlayStep.START, "then Play starts");
        check(opener.forBridge().open(t.route, t.index, t.name) == null, "the core finds the device ready");
        opener.shutdown();
    }

    static void waitFor(PermRoute route, int asks) throws Exception {
        BusyPc.until(() -> route.asks >= asks, 2000, "ask number " + asks + " arrives");
    }

    /**
     * the user picks another output while playing. The core closes the old output (close of its route, queued on
     * the worker) and asks for the new device in the same call. Seen on the phone: that call got "still opening" and every
     * live change failed. With the switching mode the call waits for the queued close, opens the device, and the old
     * route's close cannot shut the new device (same route, two devices). Without the mode the answer is unchanged.
     */
    static void testLiveSwitch() throws Exception {
        PermRoute direct = new PermRoute("Direct USB MIDI", true, true, "USB2.0-MIDI (direct USB)", "DreamBlaster X2 (direct USB)");
        direct.permitted = true;
        PermRoute synth = new PermRoute("Built-in", false, false, "Built-in synth (Sonivox)");
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] { direct, synth });
        for (int r = 0; r < catalog.routeCount(); r++) catalog.list(r);
        OutputOpener opener = new OutputOpener(catalog);
        PlayerBridge.OutputCatalog forCore = opener.forBridge();
        // Play had opened the first device.
        check(forCore.open(0, 0, "USB2.0-MIDI (direct USB)") != null, "an unopened device answers 'still opening' at first");
        BusyPc.until(() -> opener.isReady(catalog.resolve(1)), 2000, "the first device opens");
        check(opener.isReady(catalog.resolve(1)), "the first device is open");
        // The change to the second device of the same route, as the core does it.
        opener.setSwitching(true);
        forCore.close(0);   // the old output is closed (queued on the worker)
        String answer = forCore.open(0, 1, "DreamBlaster X2 (direct USB)");
        opener.setSwitching(false);
        check(answer == null, "the live change opens the new device and answers success, got: " + answer);
        check(opener.isReady(catalog.resolve(2)), "the new device is open and ready");
        Thread.sleep(100);
        check(opener.isReady(catalog.resolve(2)), "the old output's close did not shut the new device");
        // Without the mode a closed device still answers 'still opening' (Play without PlayerHost.play).
        forCore.close(0);
        check(OutputOpener.STILL_OPENING.equals(forCore.open(0, 0, "USB2.0-MIDI (direct USB)")), "outside a change the answer is unchanged");
        opener.shutdown();
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        BusyPc.steadyIfFailed("testLiveSwitch", UsbPermissionHostTest::testLiveSwitch);
        BusyPc.steadyIfFailed("testRefusalThenPlay", UsbPermissionHostTest::testRefusalThenPlay);
        BusyPc.steadyIfFailed("testPick", UsbPermissionHostTest::testPick);
        BusyPc.steadyIfFailed("testPlay", UsbPermissionHostTest::testPlay);
        BusyPc.steadyIfFailed("testNeverAsksAhead", UsbPermissionHostTest::testNeverAsksAhead);
        BusyPc.steadyIfFailed("testDenied", UsbPermissionHostTest::testDenied);
        BusyPc.steadyIfFailed("testBackground", UsbPermissionHostTest::testBackground);
        BusyPc.steadyIfFailed("testPickNoneCloses", UsbPermissionHostTest::testPickNoneCloses);
        BusyPc.steadyIfFailed("testAutoSelectPosition", UsbPermissionHostTest::testAutoSelectPosition);
        BusyPc.steadyIfFailed("testCatalogPermission", UsbPermissionHostTest::testCatalogPermission);
        BusyPc.steadyIfFailed("testBackgroundRelease", UsbPermissionHostTest::testBackgroundRelease);
        System.exit(BusyPc.summary("UsbPermissionHostTest"));
    }
}
