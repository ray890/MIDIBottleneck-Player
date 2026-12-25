import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.BoundedCall;
import org.midibottleneck.core.route.MidiRoute;
import org.midibottleneck.player.OutputOpenerTestAccess;
import org.midibottleneck.player.RouteCatalog;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * part A: nothing on the UI thread may wait for a MIDI device. A fake route that blocks forever (or for a
 * while) on open, on write and on close; the calls the UI thread makes (ready check, request, the catalog handed to the
 * native player, close) must return at once, a device that does not answer must give the plain message with details,
 * and the player must stay usable (another route opens, the stuck route is refused quickly). Plain main, no JUnit.
 */
public final class NeverFreezeHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    /** A route whose calls can be made to block (forever, or until released). */
    static final class HangRoute implements MidiRoute {
        final String routeName;
        final boolean hardware;
        volatile boolean hangOpen, hangClose, hangWrite;
        final CountDownLatch release = new CountDownLatch(1);
        volatile boolean open;
        volatile int closes;
        volatile int opens;
        volatile int openMs, closeMs;   // how long open() and close() take
        Listener listener;

        HangRoute(String name, boolean hardware) { this.routeName = name; this.hardware = hardware; }

        @Override public String name() { return routeName; }
        @Override public boolean isAvailable() { return true; }
        @Override public boolean isHardware() { return hardware; }
        @Override public String[] listDevices() { return new String[] {"USB2.0-MIDI"}; }
        @Override public String open(int index) {
            opens++;
            if (hangOpen) awaitRelease();
            if (openMs > 0) sleep(openMs);
            open = true;
            return null;
        }
        @Override public void close() {
            closes++;
            if (hangClose) awaitRelease();
            if (closeMs > 0) sleep(closeMs);
            open = false;
        }
        @Override public boolean isOpen() { return open; }
        @Override public boolean sendShort(int packed) { return open; }
        @Override public boolean sendLong(byte[] data, int offset, int length) { return open; }
        @Override public boolean sendBytes(byte[] data, int offset, int length) {
            if (hangWrite) awaitRelease();
            return open;
        }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        @Override public void setListener(Listener l) { listener = l; }

        static void sleep(long ms) {
            try { Thread.sleep(ms); } catch (InterruptedException ignored) { }
        }

        void awaitRelease() {
            try { release.await(); } catch (InterruptedException ignored) { }
        }
    }

    static long ms(long startNs) { return (System.nanoTime() - startNs) / 1000000L; }

    static RouteCatalog.Target target(RouteCatalog catalog, int route) {
        catalog.list(0);
        catalog.list(1);
        return catalog.resolve(route == 0 ? 1 : 2);
    }

    static void testOpenNeverReturns() throws Exception {
        HangRoute stuck = new HangRoute("Android MIDI service", true);
        stuck.hangOpen = true;
        HangRoute other = new HangRoute("Direct USB", true);
        final RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {stuck, other});
        catalog.setOpenDeadlineMs(400);
        Object opener = OutputOpenerTestAccess.create(catalog);
        RouteCatalog.Target t = target(catalog, 0);
        check(t != null, "target resolved");

        // UI-thread calls return at once while the open hangs.
        final List<String> results = Collections.synchronizedList(new ArrayList<String>());
        final CountDownLatch done = new CountDownLatch(1);
        long t0 = System.nanoTime();
        OutputOpenerTestAccess.request(opener, t, new OutputOpenerTestAccess.Done() {
            @Override public void done(String problem) { results.add(problem == null ? "ok" : problem); done.countDown(); }
        });
        timed(ms(t0) < 100, "request returns at once (" + ms(t0) + " ms)");
        PlayerBridge.OutputCatalog forBridge = OutputOpenerTestAccess.forBridge(opener);
        t0 = System.nanoTime();
        String early = forBridge.open(t.route, t.index, t.name);
        timed(ms(t0) < 100 && early != null, "the core's open answers at once with a sentence, not a wait (" + ms(t0) + " ms)");
        t0 = System.nanoTime();
        boolean ready = OutputOpenerTestAccess.isReady(opener, t);
        forBridge.close(t.route);
        timed(ms(t0) < 100 && !ready, "ready check and close do not wait");

        // The deadline passes: plain sentence first, details below.
        timed(done.await(3, TimeUnit.SECONDS), "the request ends by itself");
        String msg = results.isEmpty() ? "" : results.get(0);
        check(msg.startsWith("The MIDI output did not answer."), "plain sentence first: " + msg);
        check(msg.contains("Unplug it and plug it in again, or choose another output."), "advice in the sentence");
        int d = msg.indexOf("\n\nDetails: ");
        check(d > 0 && msg.contains("USB2.0-MIDI") && msg.contains("stuck in:"), "details below, with the device and where it is stuck");
        timed(catalog.isStuck(0), "the route is marked stuck");

        // The player stays usable: the stuck route is refused quickly, the other route opens.
        t0 = System.nanoTime();
        String again = catalog.open(0, 0, "USB2.0-MIDI");
        timed(ms(t0) < 100 && again != null && again.startsWith("The MIDI output did not answer"), "a stuck route is refused at once (" + ms(t0) + " ms)");
        RouteCatalog.Target t2 = target(catalog, 1);
        t0 = System.nanoTime();
        String r2 = catalog.open(t2.route, t2.index, t2.name);
        timed(r2 == null && other.open && ms(t0) < 1000, "another route opens although the first hangs");
        check(OutputOpenerTestAccess.isReady(opener, t2), "and is ready");

        // The hung call finally returns: the late device is closed again, the route is usable again.
        stuck.release.countDown();
        for (int i = 0; i < 200 && catalog.isStuck(0); i++) Thread.sleep(10);
        check(!catalog.isStuck(0), "when the hung call returns the route is no longer stuck");
        for (int i = 0; i < 200 && stuck.open; i++) Thread.sleep(10);
        check(!stuck.open && stuck.closes >= 1, "a device that opened too late is closed again");
        OutputOpenerTestAccess.shutdown(opener);
    }

    static void testCloseNeverReturns() throws Exception {
        HangRoute stuck = new HangRoute("Android MIDI service", true);
        HangRoute other = new HangRoute("Direct USB", true);
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {stuck, other});
        Object opener = OutputOpenerTestAccess.create(catalog);
        RouteCatalog.Target t = target(catalog, 0);
        check(catalog.open(t.route, t.index, t.name) == null, "opens");
        stuck.hangClose = true;
        long t0 = System.nanoTime();
        OutputOpenerTestAccess.forBridge(opener).close(0);
        timed(ms(t0) < 100, "close from the UI thread does not wait (" + ms(t0) + " ms)");
        check(!OutputOpenerTestAccess.isReady(opener, t), "and the output counts as closed at once");
        // Output switching still works: the next open waits at most the close deadline, not forever.
        RouteCatalog.Target t2 = target(catalog, 1);
        final CountDownLatch done = new CountDownLatch(1);
        final String[] out = new String[1];
        t0 = System.nanoTime();
        OutputOpenerTestAccess.request(opener, t2, new OutputOpenerTestAccess.Done() {
            @Override public void done(String problem) { out[0] = problem; done.countDown(); }
        });
        timed(ms(t0) < 100, "request returns at once");
        check(done.await(6, TimeUnit.SECONDS) && out[0] == null && other.open, "switching output works although the old close hangs (" + ms(t0) + " ms)");
        stuck.release.countDown();
        OutputOpenerTestAccess.shutdown(opener);
    }

    static void testWriteNeverReturns() throws Exception {
        // The engine thread is stuck in a write. Nothing the UI thread does may wait for it.
        HangRoute stuck = new HangRoute("Android MIDI service", true);
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {stuck});
        Object opener = OutputOpenerTestAccess.create(catalog);
        RouteCatalog.Target t = target(catalog, 0);
        check(catalog.open(t.route, t.index, t.name) == null, "opens");
        stuck.hangWrite = true;
        Thread engine = new Thread(new Runnable() {
            @Override public void run() { stuck.sendBytes(new byte[] {(byte) 0x90, 60, 100}, 0, 3); }
        }, "fake-engine");
        engine.setDaemon(true);
        engine.start();
        Thread.sleep(100);
        check(engine.isAlive(), "the engine thread is stuck in the write");
        long t0 = System.nanoTime();
        boolean ready = OutputOpenerTestAccess.isReady(opener, t);
        OutputOpenerTestAccess.forBridge(opener).close(0);
        String open = OutputOpenerTestAccess.forBridge(opener).open(t.route, t.index, t.name);
        timed(ms(t0) < 100, "ready check, close and open answer at once while a write hangs (" + ms(t0) + " ms)");
        check(ready && open != null, "state is consistent (was ready, closed, reopening)");
        stuck.release.countDown();
        OutputOpenerTestAccess.shutdown(opener);
    }

    /**
     * Play at 0, 100 and 1000 ms after Stop, with a route whose close takes 300 ms and whose open takes 200 ms.
     * Stop keeps the output open (the project's working rules), so Play finds it ready and the core's open answers "open" with no
     * close and no second open. The second part: when the output really was closed a moment before (for example the user
     * chose another output and back), Play must wait on the worker ("Opening the output...") and never reach the core's
     * "still opening" sentence.
     */
    static void testPlayAfterStop() throws Exception {
        final int[] delays = {0, 100, 1000};
        for (int d = 0; d < delays.length; d++) {
            HangRoute usb = new HangRoute("Direct USB", true);
            usb.openMs = 200;
            usb.closeMs = 300;
            RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {usb});
            Object opener = OutputOpenerTestAccess.create(catalog);
            RouteCatalog.Target t = target(catalog, 0);
            final CountDownLatch first = new CountDownLatch(1);
            OutputOpenerTestAccess.request(opener, t, new OutputOpenerTestAccess.Done() {
                @Override public void done(String problem) { first.countDown(); }
            });
            timed(first.await(3, TimeUnit.SECONDS) && usb.open, "delay " + delays[d] + ": the output is open before the first Play");
            PlayerBridge.OutputCatalog core = OutputOpenerTestAccess.forBridge(opener);
            check(core.open(t.route, t.index, t.name) == null, "first Play: the core's open answers open");
            // Stop: the engine stops, nothing closes the output. Wait, then Play again.
            Thread.sleep(delays[d]);
            long t0 = System.nanoTime();
            boolean ready = OutputOpenerTestAccess.isReady(opener, t);
            String answer = core.open(t.route, t.index, t.name);
            timed(ready && answer == null && ms(t0) < 50, "Play " + delays[d] + " ms after Stop starts at once, no message (" + answer + ")");
            check(usb.opens == 1 && usb.closes == 0 && usb.open, "and the device was neither closed nor opened again (opens " + usb.opens + ", closes " + usb.closes + ")");
            OutputOpenerTestAccess.shutdown(opener);

            // The output was closed just before (slow close, slow open): Play waits on the worker, then it is ready.
            HangRoute slow = new HangRoute("Direct USB", true);
            slow.openMs = 200;
            slow.closeMs = 300;
            RouteCatalog catalog2 = new RouteCatalog(new MidiRoute[] {slow});
            Object opener2 = OutputOpenerTestAccess.create(catalog2);
            RouteCatalog.Target t2 = target(catalog2, 0);
            check(catalog2.open(t2.route, t2.index, t2.name) == null, "slow route opens");
            OutputOpenerTestAccess.closeAsync(opener2, t2.route);
            Thread.sleep(delays[d]);
            t0 = System.nanoTime();
            boolean readyNow = OutputOpenerTestAccess.isReady(opener2, t2);
            final CountDownLatch again = new CountDownLatch(1);
            final String[] problem = {"unset"};
            if (!readyNow) {   // what PlayerHost.play does: show "Opening the output..." and wait for the worker
                OutputOpenerTestAccess.request(opener2, t2, new OutputOpenerTestAccess.Done() {
                    @Override public void done(String p) { problem[0] = p; again.countDown(); }
                });
            } else again.countDown();
            timed(ms(t0) < 50, "Play " + delays[d] + " ms after a real close returns at once (" + ms(t0) + " ms)");
            timed(again.await(3, TimeUnit.SECONDS) && problem[0] == null || (readyNow && again.getCount() == 0), "the reopen finishes without a message");
            check(OutputOpenerTestAccess.isReady(opener2, t2) && slow.open, "and the output is open for the player to start");
            OutputOpenerTestAccess.shutdown(opener2);
        }
    }

    /** start-up rule: only an output the user chose (or the remembered one applied) is opened ahead of Play. */
    static void testStartupRule() throws Exception {
        HangRoute usb = new HangRoute("Direct USB", true);
        HangRoute service = new HangRoute("Android MIDI service", true);
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {service, usb});
        RouteCatalog.Target first = target(catalog, 0);   // the core's default: the first listed hardware output
        Object chosen = OutputOpenerTestAccess.newChosen();
        check(!OutputOpenerTestAccess.mayWarm(chosen, first), "start-up: the default first output is not opened by itself");
        check(!OutputOpenerTestAccess.mayWarm(chosen, null), "start-up: nothing is closed either");
        OutputOpenerTestAccess.chose(chosen, "something else");
        check(!OutputOpenerTestAccess.mayWarm(chosen, first), "an output that was not chosen is not opened");
        OutputOpenerTestAccess.chose(chosen, first.name);
        check(OutputOpenerTestAccess.mayWarm(chosen, first), "the chosen (or remembered) output may be opened ahead");
        OutputOpenerTestAccess.choseNone(chosen);
        check(OutputOpenerTestAccess.mayWarm(chosen, null) && !OutputOpenerTestAccess.mayWarm(chosen, first), "None chosen: close, open nothing");
        check(!service.open && !usb.open && service.opens == 0 && usb.opens == 0, "no route was touched by the rule");
    }

    static void testBoundedCall() {
        long t0 = System.nanoTime();
        final CountDownLatch never = new CountDownLatch(1);
        BoundedCall.Result r = BoundedCall.run("test-hang", 200, new Runnable() {
            @Override public void run() { try { never.await(); } catch (InterruptedException ignored) { } }
        }, null, null);
        timed(!r.finished && ms(t0) >= 190 && ms(t0) < 600, "a hanging call is abandoned after its deadline");
        check(r.where.contains("CountDownLatch") || r.where.contains("await") || r.where.contains("park"), "where the thread is stuck: " + r.where);
        never.countDown();
        BoundedCall.Result quick = BoundedCall.run("test-quick", 1000, new Runnable() { @Override public void run() { } }, null, null);
        check(quick.finished, "a quick call finishes");
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        BusyPc.steady("testBoundedCall", NeverFreezeHostTest::testBoundedCall);
        BusyPc.steadyIfFailed("testOpenNeverReturns", NeverFreezeHostTest::testOpenNeverReturns);
        BusyPc.steadyIfFailed("testCloseNeverReturns", NeverFreezeHostTest::testCloseNeverReturns);
        BusyPc.steadyIfFailed("testWriteNeverReturns", NeverFreezeHostTest::testWriteNeverReturns);
        BusyPc.steadyIfFailed("testPlayAfterStop", NeverFreezeHostTest::testPlayAfterStop);
        testStartupRule();
        System.exit(BusyPc.summary("NeverFreezeHostTest"));
    }
}
