import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.route.UsbMidiSender;
import org.midibottleneck.core.route.UsbSendMode;
import org.midibottleneck.core.route.UsbSendStats;
import org.midibottleneck.core.route.UsbTransport;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.atomic.AtomicReference;

/**
 * on a plain JVM: the fourth USB sending choice "Classic" (the transfer behaviour of the first
 * direct USB version: everything that is waiting, up to the whole endpoint packet, in one blocking transfer, no waiting for
 * company), and the search for a reason why "Large batches" can lose notes on a USB-native device below its limit. The
 * fake devices here are the ones of a real USB device: they push back (a transfer takes time until the device has room),
 * they accept a transfer in pieces, they time out. Nothing in these checks can pass by changing MIDI data.
 */
public final class UsbClassicHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    static UsbMidiSender sender(UsbTransport t, int endpointBytes, UsbSendMode m) {
        return new UsbMidiSender(t, 0, endpointBytes, 1000, 4096, 3000, null, new AtomicReference<UsbSendMode>(m));
    }

    static boolean waitFor(Callable<Boolean> c, long ms) throws Exception { return UsbSendModesHostTest.waitFor(c, ms); }

    static boolean completed(final UsbMidiSender s, final long n, long ms) throws Exception {
        return waitFor(new Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == n; } }, ms);
    }

    // ------------------------------------------------------------------------------------------------ the choice

    static void testStorage() {
        UsbSendMode c = UsbSendMode.CLASSIC_MODE;
        check(c.kind == UsbSendMode.CLASSIC && c.toStorage().equals("classic"), "classic is stored as text 'classic': " + c.toStorage());
        check(UsbSendMode.parse("classic").equals(c) && UsbSendMode.parse(" classic ").equals(c), "'classic' reads back");
        check(c.label().equals("Classic") && c.describe().equals("Classic"), "label: " + c.label());
        check(!c.equals(UsbSendMode.HONEST_MODE) && !c.equals(UsbSendMode.ADAPTIVE_MODE) && !c.equals(UsbSendMode.defaultLarge()), "different from the others");
        check(UsbSendMode.parse("classic:8").equals(UsbSendMode.HONEST_MODE) && UsbSendMode.parse("Classic").equals(UsbSendMode.HONEST_MODE),
            "damaged text is still the safe default (honest)");
    }

    // ------------------------------------------------------------------------------------------------ the old transfer behaviour

    /** Sizes of the transfers when a backlog of 100 messages waits behind a transfer that takes 20 ms. */
    static List<Integer> backlogSizes(UsbSendMode mode, int endpointBytes) throws Exception {
        UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 4096, 20000000L, false, 1);   // 20 ms per transfer at first
        final UsbMidiSender s = sender(d, endpointBytes, mode);
        s.send(UsbSendModesHostTest.notes(1, 0), 0, 3);                       // taken at once, blocks for 20 ms
        for (long w0 = System.nanoTime(); d.sizes.isEmpty() && System.nanoTime() - w0 < 5000000000L; ) Thread.sleep(1);   // the first transfer has started (a loaded machine may start the sender thread late)
        d.overheadNs = 100000L;                                               // the rest goes fast: only the batching decides
        byte[] rest = new byte[0];
        s.send(UsbSendModesHostTest.notes(100, 0), 0, 300);                   // 100 messages queue up behind it
        check(completed(s, 101, 4000), mode + " " + endpointBytes + ": all 101 messages complete");
        check(d.lost == 0 && !s.isFailed(), mode + ": nothing lost, not failed");
        List<Integer> sizes;
        synchronized (d.sizes) { sizes = new ArrayList<Integer>(d.sizes); }
        s.close(100);
        return sizes;
    }

    static void testOldTransferShape() throws Exception {
        // The first version: min(waiting, whole endpoint packet) per transfer.
        List<Integer> c64 = backlogSizes(UsbSendMode.CLASSIC_MODE, 64);
        check(c64.get(0) == 1 && c64.get(1) == 16 && c64.get(2) == 16 && c64.get(c64.size() - 1) == 100 % 16 && sum(c64) == 101 && c64.size() == 1 + 6 + 1,
            "classic, 64-byte endpoint: 1, then full packets of 16, then the rest: " + c64);
        List<Integer> c32 = backlogSizes(UsbSendMode.CLASSIC_MODE, 32);
        check(c32.get(0) == 1 && c32.get(1) == 8 && max(c32) == 8 && sum(c32) == 101, "classic, 32-byte endpoint: 8 per transfer: " + c32);
        List<Integer> c512 = backlogSizes(UsbSendMode.CLASSIC_MODE, 512);
        check(c512.size() == 2 && c512.get(1) == 100, "classic, 512-byte endpoint (high speed): the whole backlog in one transfer: " + c512);
        // The same backlog with the other choices, to show what Classic changes.
        List<Integer> h = backlogSizes(UsbSendMode.HONEST_MODE, 64);
        check(max(h) == 1 && h.size() == 101, "honest: one per transfer");
        List<Integer> l8 = backlogSizes(UsbSendMode.large(8, 0, 1), 64);
        check(max(l8) == 8, "large 8 (the default numbers) on a 64-byte endpoint: only 8 per transfer, half of what the endpoint takes: " + l8);
        List<Integer> l64 = backlogSizes(UsbSendMode.large(64, 0, 1), 64);
        check(l64.equals(c64), "large with the most messages, no wait, one in flight is the same as classic on the transfer level: " + l64);
    }

    static int sum(List<Integer> l) { int s = 0; for (int v : l) s += v; return s; }

    static int max(List<Integer> l) { int m = 0; for (int v : l) m = Math.max(m, v); return m; }

    /** A USB-native device model: each transfer costs about one USB frame (1 ms), the device itself is fast. */
    static void testClassicRateAndNothingLost() throws Exception {
        double[] rates = new double[3];
        UsbSendMode[] modes = { UsbSendMode.HONEST_MODE, UsbSendMode.CLASSIC_MODE, UsbSendMode.large(8, 0, 1) };
        for (int i = 0; i < modes.length; i++) {
            UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 1024, 1000000L, false, 1);
            final UsbMidiSender s = sender(d, 64, modes[i]);
            long t0 = System.nanoTime();
            long n = 0;
            byte[] burst = UsbSendModesHostTest.notes(30, 0);
            // As fast as accepted. Long enough to time: 600 messages took Classic only 38 ms, so a pause of 14 ms decided the result.
            for (int k = 0; k < (i == 0 ? 20 : 200); k++) { s.send(burst, 0, burst.length); n += 30; }
            check(completed(s, n, 8000), modes[i] + ": all complete");
            rates[i] = n * 1e9 / (System.nanoTime() - t0);
            check(d.lost == 0 && UsbSendModesHostTest.inOrder(d.log.toByteArray(), (int) n), modes[i] + ": nothing lost, in order");
            check(s.packetsAccepted() == n && s.packetsWaiting() == 0, modes[i] + ": counters");
            s.close(100);
        }
        timed(rates[1] > 8 * rates[0], "classic is much faster than honest on a 1 ms per transfer device: " + (int) rates[1] + " vs " + (int) rates[0] + " messages/s");
        timed(rates[1] > 1.5 * rates[2], "classic (16 per transfer) is faster than large 8 on a 64-byte endpoint: " + (int) rates[1] + " vs " + (int) rates[2]);
    }

    static void testFigureAndLiveSwitch() throws Exception {
        UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 4096, 2000000L, false, 4);
        AtomicReference<UsbSendMode> ref = new AtomicReference<UsbSendMode>(UsbSendMode.CLASSIC_MODE);
        final UsbMidiSender s = new UsbMidiSender(d, 0, 64, 1000, 4096, 3000, null, ref);
        byte[] burst = UsbSendModesHostTest.notes(30, 0);
        long n = 0;
        for (int k = 0; k < 10; k++) { s.send(burst, 0, burst.length); n += 30; }
        check(completed(s, n, 5000), "classic: complete");
        UsbSendStats st = s.sendStats();
        check(st.transfers == s.completedTransfers() && st.messages == n && st.overall > 4 && st.capacity == 16 && s.maxPacketsPerTransfer() == 16,
            "Messages per transfer works for classic: " + st.text() + ", capacity " + st.capacity);
        check(st.text().contains("overall"), "text: " + st.text());
        // Live switches in all directions lose nothing and keep the order (the bytes in order over the whole run).
        UsbSendMode[] seq = { UsbSendMode.HONEST_MODE, UsbSendMode.CLASSIC_MODE, UsbSendMode.large(8, 0, 4), UsbSendMode.CLASSIC_MODE,
            UsbSendMode.ADAPTIVE_MODE, UsbSendMode.CLASSIC_MODE };
        for (UsbSendMode m : seq) {
            ref.set(m);
            for (int k = 0; k < 4; k++) { s.send(burst, 0, burst.length); n += 30; }
        }
        check(completed(s, n, 8000), "live switches: complete (" + s.packetsCompleted() + " of " + n + ")");
        check(d.lost == 0 && UsbSendModesHostTest.inOrder(d.log.toByteArray(), (int) n) && !s.isFailed(), "live switches: nothing lost, in order");
        s.close(100);
    }

    /** A cable that fails: classic keeps the unplug handling (told before the failure is visible, once). */
    static void testClassicUnplug() throws Exception {
        final List<String> log = Collections.synchronizedList(new ArrayList<String>());
        UsbTransport dead = new UsbTransport() {
            int calls;
            @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) { return ++calls > 3 ? -1 : length; }
            @Override public void close() { }
        };
        final UsbMidiSender[] holder = new UsbMidiSender[1];
        UsbMidiSender s = new UsbMidiSender(dead, 0, 32, 1000, 4096, 500, new UsbMidiSender.Events() {
            @Override public void onFailed(String message) { log.add("failed"); }
            @Override public String deviceUnplugged(long graceMs) { log.add("asked"); return "The USB MIDI device \"X\" was unplugged. Choose the output again."; }
        }, new AtomicReference<UsbSendMode>(UsbSendMode.CLASSIC_MODE));
        holder[0] = s;
        for (int i = 0; i < 20 && !s.isFailed(); i++) { s.send(UsbSendModesHostTest.notes(1, i), 0, 3); Thread.sleep(2); }
        check(waitFor(new Callable<Boolean>() { public Boolean call() { return log.size() == 2; } }, 3000), "classic: asked once, then failed once: " + log);
        check(log.size() == 2 && log.get(0).equals("asked") && log.get(1).equals("failed") && s.wasUnplugged(), "classic: the unplug is told before the failure: " + log);
        check(!s.send(UsbSendModesHostTest.notes(1, 0), 0, 3) && s.failure().contains("was unplugged"), "classic: later sends refused with the plain sentence");
        s.close(50);
    }

    // ------------------------------------------------------------------------------------------------ why Large batches may lose notes

    /** A device that takes a transfer in pieces, like a pipe whose far end takes what fits (counts are not multiples of 4). */
    static final class PartialDevice implements UsbTransport {
        final java.io.ByteArrayOutputStream log = new java.io.ByteArrayOutputStream();
        final java.util.Random rnd = new java.util.Random(7);
        volatile long calls;
        @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) {
            calls++;
            int r = 1 + rnd.nextInt(length);
            log.write(data, offset, r);
            UsbSendModesHostTest.spinUntil(System.nanoTime() + 150000L);
            return r;
        }
        @Override public void close() { }
    }

    static void testPartialAcceptanceLosesNothing() throws Exception {
        UsbSendMode[] modes = { UsbSendMode.HONEST_MODE, UsbSendMode.ADAPTIVE_MODE, UsbSendMode.CLASSIC_MODE, UsbSendMode.large(8, 0, 1),
            UsbSendMode.large(64, 3, 1), UsbSendMode.large(3, 0, 1) };
        for (UsbSendMode m : modes) {
            PartialDevice d = new PartialDevice();
            final UsbMidiSender s = sender(d, 64, m);
            long n = 0;
            byte[] burst = UsbSendModesHostTest.notes(30, 0);
            for (int k = 0; k < 12; k++) { s.send(burst, 0, burst.length); n += 30; }
            check(completed(s, n, 8000), m + ": a device that takes transfers in pieces: all complete");
            byte[] all = d.log.toByteArray();
            check(UsbSendModesHostTest.inOrder(all, (int) n), m + ": the pieces add up to exactly the bytes sent, in order, none twice (" + all.length + " of " + n * 4 + ")");
            s.close(100);
        }
    }

    /** A device that stops taking data: the failure is loud, and every message is either completed or part of the failure. */
    static void testTimeoutIsLoudNotSilent() throws Exception {
        for (int variant = 0; variant < 2; variant++) {
            final int stopAfter = 5;
            final List<String> events = Collections.synchronizedList(new ArrayList<String>());
            UsbTransport stuck = new UsbTransport() {
                int calls;
                @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) {
                    if (++calls <= stopAfter) return length;
                    UsbSendModesHostTest.spinUntil(System.nanoTime() + 30000000L);   // a (short) timeout
                    return -1;
                }
                @Override public void close() { }
            };
            UsbMidiSender s = new UsbMidiSender(stuck, 0, 64, 30, 4096, 500, new UsbMidiSender.Events() {
                @Override public void onFailed(String message) { events.add(message); }
            }, new AtomicReference<UsbSendMode>(variant == 0 ? UsbSendMode.CLASSIC_MODE : UsbSendMode.large(8, 0, 1)));
            byte[] burst = UsbSendModesHostTest.notes(30, 0);
            for (int k = 0; k < 10 && !s.isFailed(); k++) { s.send(burst, 0, burst.length); Thread.sleep(5); }
            check(waitFor(new Callable<Boolean>() { public Boolean call() { return events.size() == 1; } }, 3000), "timeout: reported exactly once (" + events.size() + ")");
            check(s.isFailed() && !s.send(burst, 0, burst.length) && s.failure().contains("stopped accepting data"), "timeout: later sends refused, plain sentence");
            s.close(50);
        }
    }

    /** Slow pushback (NAK) with a tiny buffer: every mode keeps everything, only later. */
    static void testSlowPushbackLosesNothing() throws Exception {
        UsbSendMode[] modes = { UsbSendMode.CLASSIC_MODE, UsbSendMode.large(8, 0, 1), UsbSendMode.large(8, 2, 1), UsbSendMode.large(16, 0, 4) };
        for (UsbSendMode m : modes) {
            UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(4000, 16, 300000L, false, 4);   // 4,000 msg/s, 16-message buffer
            final UsbMidiSender s = sender(d, 64, m);
            long n = 0;
            byte[] burst = UsbSendModesHostTest.notes(30, 0);
            for (int k = 0; k < 8; k++) { s.send(burst, 0, burst.length); n += 30; }
            check(completed(s, n, 10000), m + ": slow device: all complete (" + s.packetsCompleted() + " of " + n + ")");
            check(d.lost == 0 && UsbSendModesHostTest.inOrder(d.log.toByteArray(), (int) n), m + ": slow device: nothing lost, in order");
            s.close(100);
        }
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        testStorage();
        testOldTransferShape();
        BusyPc.steady("the rates", UsbClassicHostTest::testClassicRateAndNothingLost);
        testFigureAndLiveSwitch();
        testClassicUnplug();
        testPartialAcceptanceLosesNothing();
        testTimeoutIsLoudNotSilent();
        testSlowPushbackLosesNothing();
        System.exit(BusyPc.summary("UsbClassicHostTest"));
    }
}
