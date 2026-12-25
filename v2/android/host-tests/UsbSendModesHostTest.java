import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.route.UsbSendChoice;
import org.midibottleneck.core.route.UsbMidiSender;
import org.midibottleneck.core.route.UsbSendMode;
import org.midibottleneck.core.route.UsbTransport;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;

/**
 * on a plain JVM: the three ways of USB sending (Honest, Adaptive, Large batches with its three numbers) against a
 * fake device that has a speed: a drain rate, a small buffer, a fixed cost per transfer, and either proper pushing back
 * (a transfer waits until the whole of it fits) or the "chip" kind (a transfer is taken as soon as one message fits and the
 * rest of it is lost in silence). Checks that our code loses nothing, that the adaptive mode converges, and that it never
 * sends faster than 1.5 times what one message per transfer showed. Real time (the fake device waits with a spin); the checks that
 * compare with the clock run inside {@link BusyPc#steady}, which repeats a test the PC paused.
 */
public final class UsbSendModesHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    /** Waits until {@code ns}; what it wakes late by is the PC's doing and is told to {@link BusyPc}. */
    static void spinUntil(long ns) {
        long r;
        while ((r = ns - System.nanoTime()) > 0) {
            if (r > 20000000L) { try { Thread.sleep(1); } catch (InterruptedException ignored) { } }
            else Thread.onSpinWait();   // a sleep can end 15.6 ms late, longer than most transfers here
        }
        BusyPc.late(-r);
    }

    /** A USB MIDI device with a speed. Transfers are timed from their start; the buffer level is in messages (4-byte packets). */
    static final class FakeDevice implements UsbTransport {
        final int fifo;
        final boolean chip;                  // false: waits for room for the whole transfer; true: takes it when one message fits
        final int flightApi;                 // maxInFlight()
        volatile double drain;               // messages per second the device forwards
        volatile long overheadNs;            // cost of every transfer
        private double level;
        private long levelAt;
        private long lastComplete;
        final ArrayDeque<long[]> flight = new ArrayDeque<long[]>();
        final List<Integer> sizes = Collections.synchronizedList(new ArrayList<Integer>());
        final java.io.ByteArrayOutputStream log = new java.io.ByteArrayOutputStream();
        volatile long lost, taken, bulkCalls, submitCalls, firstStartNs;
        volatile int peakFlight;
        volatile boolean closed, failAwait;

        FakeDevice(double drain, int fifo, long overheadNs, boolean chip, int flightApi) {
            this.drain = drain; this.fifo = fifo; this.overheadNs = overheadNs; this.chip = chip; this.flightApi = flightApi;
        }

        /** Time the transfer started at {@code start} is complete. */
        private synchronized long accept(long start, byte[] d, int off, int len) {
            int msgs = len / 4;
            if (firstStartNs == 0) firstStartNs = start;
            double lv = Math.max(0, level - drain * (start - levelAt) / 1e9);
            long t = start + overheadNs, valid = start;
            double need = chip ? 1 : msgs;
            double over = lv + need - fifo;
            if (over > 0) {
                long wait = (long) (over / drain * 1e9);
                t += wait;
                valid = start + wait;
                lv = Math.max(0, lv - drain * wait / 1e9);
            }
            lv += msgs;
            if (lv > fifo + 1e-3) { lost += (long) Math.ceil(lv - fifo - 1e-3); lv = fifo; }
            level = lv;
            levelAt = valid;
            taken += msgs;
            sizes.add(msgs);
            log.write(d, off, len);
            lastComplete = t;
            return t;
        }

        @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) {
            bulkCalls++;
            long done = accept(System.nanoTime(), data, offset, length);
            spinUntil(done);
            return length;
        }

        @Override public int maxInFlight() { return flightApi; }

        @Override public boolean submit(byte[] data, int offset, int length) {
            submitCalls++;
            long done;
            synchronized (this) {
                done = accept(Math.max(System.nanoTime(), lastComplete), data, offset, length);
                flight.add(new long[] { done, length });
                if (flight.size() > peakFlight) peakFlight = flight.size();
            }
            return true;
        }

        @Override public int awaitOne(int timeoutMs) {
            long[] head;
            synchronized (this) { head = flight.poll(); }
            if (head == null) return -1;
            spinUntil(head[0]);
            return failAwait ? -1 : (int) head[1];
        }

        @Override public void close() { closed = true; }
    }

    static byte[] notes(int count, int first) {
        byte[] b = new byte[count * 3];
        for (int i = 0; i < count; i++) { b[i * 3] = (byte) 0x90; b[i * 3 + 1] = (byte) ((first + i) & 0x7F); b[i * 3 + 2] = 100; }
        return b;
    }

    static UsbMidiSender sender(UsbTransport t, AtomicReference<UsbSendMode> mode) {
        return new UsbMidiSender(t, 0, 32, 1000, 4096, 3000, null, mode);
    }

    /** Sends notes as fast as the sender takes them for {@code ms}; returns the packets accepted. */
    static long feed(UsbMidiSender s, long ms) {
        long end = System.nanoTime() + ms * 1000000L, n = 0;
        byte[] burst = notes(30, 0);
        while (System.nanoTime() < end) {
            if (!s.send(burst, 0, burst.length)) break;
            n += 30;
        }
        return n;
    }

    /**
     * Looks every 2 ms, {@code ms} / 2 times. Looks and not clock time: a PC that stops the whole program for 2 s must not use up a
     * limit before the sender had a chance to run.
     */
    static boolean waitFor(java.util.concurrent.Callable<Boolean> c, long ms) throws Exception {
        for (long looks = Math.max(1, ms / 2); looks > 0; looks--) {
            if (c.call()) return true;
            Thread.sleep(2);
        }
        return c.call();
    }

    static boolean inOrder(byte[] all, int expectedPackets) {
        if (all.length != expectedPackets * 4) return false;
        for (int i = 0; i < expectedPackets; i++) if ((all[i * 4 + 2] & 0xFF) != ((i % 30) & 0x7F)) return false;
        return true;
    }

    // ------------------------------------------------------------------------------------------------ the tests

    static void testModeText() {
        check(UsbSendMode.parse(null).equals(UsbSendMode.HONEST_MODE) && UsbSendMode.parse("junk").equals(UsbSendMode.HONEST_MODE)
                && UsbSendMode.parse("large:x:1:1").equals(UsbSendMode.HONEST_MODE) && UsbSendMode.parse("large:8:0").equals(UsbSendMode.HONEST_MODE),
            "damaged remembered text gives Honest");
        check(UsbSendMode.parse("adaptive").kind == UsbSendMode.ADAPTIVE && UsbSendMode.parse("honest").kind == UsbSendMode.HONEST, "adaptive and honest read back");
        UsbSendMode m = UsbSendMode.large(5, 3, 2);
        check(UsbSendMode.parse(m.toStorage()).equals(m) && m.toStorage().equals("large:5:3:2"), "large round trip: " + m.toStorage());
        UsbSendMode c = UsbSendMode.large(0, 99, 99);
        check(c.perTransfer == 1 && c.waitMs == UsbSendMode.MAX_WAIT_MS && c.inFlight == UsbSendMode.MAX_IN_FLIGHT, "numbers are clamped: " + c);
        check(UsbSendMode.large(999, -5, 0).perTransfer == UsbSendMode.MAX_PER_TRANSFER && UsbSendMode.large(999, -5, 0).waitMs == 0
                && UsbSendMode.large(999, -5, 0).inFlight == 1, "numbers are clamped (other end)");
        check(UsbSendMode.HONEST_MODE.label().equals("Honest") && UsbSendMode.ADAPTIVE_MODE.label().equals("Adaptive")
                && m.label().equals("Large batches"), "labels");
    }

    static void testHonestIsDefault() throws Exception {
        for (int variant = 0; variant < 2; variant++) {
            FakeDevice d = new FakeDevice(100000, 64, 200000, false, 1);
            AtomicReference<UsbSendMode> mode = variant == 0 ? null : new AtomicReference<UsbSendMode>(UsbSendMode.HONEST_MODE);
            UsbMidiSender s = sender(d, mode);
            long n = feed(s, 200);
            check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return true; } }, 1), "start");
            final UsbMidiSender fs = s;
            final long fn = n;
            check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return fs.packetsCompleted() == fn; } }, 4000), "honest: all " + n + " packets complete");
            boolean one = true;
            synchronized (d.sizes) { for (int sz : d.sizes) if (sz != 1) one = false; }
            check(one && d.sizes.size() == n, "honest (" + (variant == 0 ? "no mode" : "mode set") + "): one packet per transfer, " + d.sizes.size() + " transfers");
            check(d.lost == 0 && inOrder(d.log.toByteArray(), (int) n), "honest: nothing lost, in order");
            check(s.packetsAccepted() == n && s.packetsWaiting() == 0 && s.transfers() == n, "counters: accepted " + s.packetsAccepted() + ", waiting " + s.packetsWaiting());
            s.close(200);
        }
    }

    static void testLargePerTransfer() throws Exception {
        FakeDevice d = new FakeDevice(1e6, 256, 3000000L, false, 1);   // 3 ms per transfer: the queue backs up, batches fill
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.large(3, 0, 1));
        final UsbMidiSender s = sender(d, mode);
        s.send(notes(30, 0), 0, 90);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 30; } }, 3000), "large 3: all 30 packets complete");
        int max = 0, threes = 0;
        synchronized (d.sizes) { for (int sz : d.sizes) { max = Math.max(max, sz); if (sz == 3) threes++; } }
        check(max == 3 && threes >= 8, "large 3: never more than 3 per transfer (max " + max + "), most transfers full (" + threes + " of " + d.sizes.size() + ")");
        check(inOrder(d.log.toByteArray(), 30) && d.lost == 0, "large 3: in order, nothing lost");
        mode.set(UsbSendMode.large(100, 0, 1));   // more than the endpoint holds: limited to 32 bytes = 8 packets
        d.sizes.clear();
        s.send(notes(30, 0), 0, 90);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 60; } }, 3000), "large 100: complete");
        max = 0;
        synchronized (d.sizes) { for (int sz : d.sizes) max = Math.max(max, sz); }
        check(max <= 8 && max > 3, "large 100 is limited by the endpoint (8 packets of 4 bytes): max " + max + " live change of the number");
        s.close(200);
    }

    static void spinFor(long ns) { spinUntil(System.nanoTime() + ns); }

    static void testLargeWait() throws Exception {
        // Four messages 1.5 ms apart: with a 10 ms wait they leave in ONE transfer; without a wait, in several.
        // What the check needs from the PC is measured: the four sends took less than the 10 ms, and for "no wait" the sender's thread
        // ran between them. A try without that is made again (20 at most); a sender that waits when it must not never sends in several.
        for (final int wait : new int[] { 10, 0 }) {
            List<Integer> sizes = null;
            boolean usable = false;
            for (int n = 0; n < 20 && !usable; n++) {
                FakeDevice d = new FakeDevice(1e6, 256, 50000L, false, 1);
                AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.large(4, wait, 1));
                final UsbMidiSender s = sender(d, mode);
                long t0 = System.nanoTime();
                for (int i = 0; i < 4; i++) { s.send(notes(1, i), 0, 3); if (i < 3) spinFor(1500000L); }
                boolean quick = System.nanoTime() - t0 < 10000000L;
                if (!waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 4; } }, 2000)) check(false, "wait " + wait + ": four packets complete");
                synchronized (d.sizes) { sizes = new ArrayList<Integer>(d.sizes); }
                usable = quick && (wait == 10 || sizes.size() >= 2);
                s.close(200);
            }
            if (wait == 10) timed(usable && sizes.size() == 1 && sizes.get(0) == 4, "wait 10 ms: one transfer of 4 (" + sizes + ")");
            else timed(usable, "wait 0: sent without waiting for company (" + sizes + ")");
        }
        // A lone message is held for the wait, then sent (never kept for ever).
        FakeDevice d = new FakeDevice(1e6, 256, 50000L, false, 1);
        final UsbMidiSender s = sender(d, new AtomicReference<UsbSendMode>(UsbSendMode.large(8, 6, 1)));
        long t0 = System.nanoTime();
        s.send(notes(1, 0), 0, 3);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 1; } }, 2000), "a lone message is sent after the wait");
        long heldMs = (d.firstStartNs - t0) / 1000000L;
        timed(heldMs >= 5 && heldMs < 60, "and was held for about the wait of 6 ms (" + heldMs + " ms)");
        s.close(100);
    }

    static void testInFlight() throws Exception {
        FakeDevice d = new FakeDevice(1e6, 256, 2000000L, false, 4);   // 2 ms per transfer, the API allows 4 in flight
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.large(1, 0, 4));
        final UsbMidiSender s = sender(d, mode);
        s.send(notes(30, 0), 0, 90);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 30; } }, 4000), "in flight 4: all 30 complete");
        check(d.peakFlight == 4 && d.submitCalls == 30 && d.bulkCalls == 0, "four transfers were in flight at once (peak " + d.peakFlight + "), all queued (" + d.submitCalls + ")");
        check(inOrder(d.log.toByteArray(), 30) && d.lost == 0 && !s.isFailed(), "in order, nothing lost");
        check(s.transfers() == 30 && s.bytesSent() == 120, "counters: " + s.transfers() + " transfers, " + s.bytesSent() + " bytes");
        mode.set(UsbSendMode.HONEST_MODE);   // live switch back to blocking transfers
        d.sizes.clear();
        long b0 = d.bulkCalls;
        s.send(notes(10, 0), 0, 30);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s.packetsCompleted() == 40; } }, 3000), "switched to honest live: complete");
        check(d.bulkCalls - b0 == 10 && d.submitCalls == 30, "honest uses the blocking transfer again (" + (d.bulkCalls - b0) + ")");
        s.close(200);

        // A transport that cannot queue (flightApi 1) is used one transfer at a time even when 4 are asked for.
        FakeDevice sync = new FakeDevice(1e6, 256, 200000L, false, 1);
        final UsbMidiSender s2 = sender(sync, new AtomicReference<UsbSendMode>(UsbSendMode.large(1, 0, 8)));
        s2.send(notes(20, 0), 0, 60);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return s2.packetsCompleted() == 20; } }, 3000), "no queueing: complete");
        check(sync.submitCalls == 0 && sync.bulkCalls == 20, "no queueing: blocking transfers only");
        s2.close(100);

        // A queued transfer that fails: one honest failure, later sends refused.
        FakeDevice bad = new FakeDevice(1e6, 256, 100000L, false, 4);
        bad.failAwait = true;
        final List<String> events = Collections.synchronizedList(new ArrayList<String>());
        final UsbMidiSender s3 = new UsbMidiSender(bad, 0, 32, 1000, 4096, 500, new UsbMidiSender.Events() {
            @Override public void onFailed(String message) { events.add(message); }
        }, new AtomicReference<UsbSendMode>(UsbSendMode.large(2, 0, 3)));
        s3.send(notes(6, 0), 0, 18);
        check(waitFor(new java.util.concurrent.Callable<Boolean>() { public Boolean call() { return events.size() == 1; } }, 3000), "a failed queued transfer is reported once");
        check(s3.isFailed() && !s3.send(notes(1, 0), 0, 3) && s3.failure().contains("\n\nDetails: "), "later sends refused, plain sentence then Details");
        s3.close(100);
    }

    /** Rate over the last part of a run: packets completed between two times, per second. The time the PC woke the device late is taken out,
     *  up to a tenth of the span (so a rate reads at most 1.11 times too high); a longer pause reads low and the test is run again. */
    static double rate(UsbMidiSender s, long ms) throws Exception {
        long t0 = System.nanoTime(), lost0 = BusyPc.lostNs(), c0 = s.packetsCompleted();
        Thread.sleep(ms);
        long c1 = s.packetsCompleted();
        long span = System.nanoTime() - t0;
        return (c1 - c0) * 1e9 / (span - Math.min(span / 10, BusyPc.lostNs() - lost0));
    }

    /**
     * the ceiling of Adaptive's speed. The device gets at most 2 messages per transfer (the sender is given 8 bytes) and 0.5 ms per transfer, so
     * without pacing 2 per transfer would give twice the honest rate; the pacer allows 1.5 times (TRUST), and the check fails above 1.7.
     * Each 250 ms is judged by itself: it counts when the PC left the program alone in it and in the 250 ms before it.
     */
    static void testAdaptiveCeiling() throws Exception {
        final FakeDevice d = new FakeDevice(200000, 64, 500000L, false, 1);
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.HONEST_MODE);
        final UsbMidiSender s = new UsbMidiSender(d, 0, 8, 1000, 4096, 3000, null, mode);   // 8 bytes: 2 messages per transfer
        final boolean[] stop = { false };
        Thread feeder = new Thread(new Runnable() {
            @Override public void run() { byte[] b = notes(30, 0); while (!stop[0]) if (!s.send(b, 0, b.length)) break; }
        });
        feeder.start();
        Thread.sleep(300);
        double[] h = calmRates(s, 3, false), a = null;
        if (h != null) { mode.set(UsbSendMode.ADAPTIVE_MODE); a = calmRates(s, 8, true); }
        int batch = largestBatch;
        stop[0] = true;
        s.close(500);
        feeder.join(3000);
        if (h == null || a == null) { BusyPc.couldNotRun(2, "ceiling: the PC never left the program alone long enough"); return; }
        double honest = (h[0] + h[1] + h[2]) / 3, highest = 0;
        for (double r : a) highest = Math.max(highest, r);
        System.out.println("info: ceiling: honest " + (int) honest + "/s, highest adaptive interval " + (int) highest + "/s, largest batch " + batch);
        check(batch == 2, "ceiling: adaptive sends 2 per transfer here (" + batch + ")");
        check(highest <= 1.7 * honest, "ceiling: paced to 1.5 times the honest rate, not the 2 times the device would take (" + (int) highest + " vs " + (int) honest + ")");
    }

    static int largestBatch;

    /** The rates of {@code n} calm pieces of 250 ms, each after a calm one; with {@code batch2} only pieces after Adaptive reached 2 per transfer or had 3 s of calm time to. Null: not enough in 100. */
    static double[] calmRates(UsbMidiSender s, int n, boolean batch2) throws Exception {
        double[] got = new double[n];
        boolean before = false;
        int have = 0, calmPieces = 0;
        for (int i = 0; i < 100 && have < n; i++) {
            BusyPc.pieceStart();
            boolean ready = !batch2 || s.adaptiveBatch() >= 2 || calmPieces >= 12;
            double r = rate(s, 250);
            largestBatch = Math.max(largestBatch, s.adaptiveBatch());
            boolean calm = BusyPc.pieceCalm();
            if (calm) calmPieces++;
            if (calm && before && ready) got[have++] = r;
            before = calm;
        }
        return have == n ? got : null;
    }

    static void testAdaptiveOverheadLimited() throws Exception {
        // A well-behaved device with a high cost per transfer (0.5 ms): honest sending shows about 2,000 messages per second.
        final FakeDevice d = new FakeDevice(200000, 64, 500000L, false, 1);
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.HONEST_MODE);
        final UsbMidiSender s = sender(d, mode);
        final boolean[] stop = { false };
        Thread feeder = new Thread(new Runnable() {
            @Override public void run() { byte[] b = notes(30, 0); while (!stop[0]) if (!s.send(b, 0, b.length)) break; }
        });
        feeder.start();
        Thread.sleep(300);
        double honest = rate(s, 700);
        mode.set(UsbSendMode.ADAPTIVE_MODE);
        // Sample while it measures and grows (the machine running the test is not quiet, so the numbers are read as bounds;
        // the exact convergence is checked on a virtual clock in UsbPacerHostTest).
        int batch = 1;
        double measured = 0, adaptive = 0;
        StringBuilder trail = new StringBuilder();
        for (int i = 0; i < 16; i++) {
            adaptive = rate(s, 250);
            batch = Math.max(batch, s.adaptiveBatch());
            trail.append(s.adaptiveBatch()).append('/').append((int) adaptive).append(' ');
            measured = Math.max(measured, s.adaptiveHonestRate());
        }
        stop[0] = true;
        s.close(500);
        feeder.join(3000);
        System.out.println("info: batch/rate per 250 ms: " + trail);
        System.out.println("info: honest " + (int) honest + "/s, adaptive last interval " + (int) adaptive + "/s, measured honest " + (int) measured + "/s, largest batch " + batch);
        timed(honest > 1800 && honest < 2400, "honest sends about 2,000 per second: " + (int) honest);
        timed(measured > 1000, "adaptive measured the honest rate: " + (int) measured);
        check(measured < 2600, "and not a higher one (a pause of the PC can only lower it): " + (int) measured);
        timed(batch >= 2, "adaptive used more than one message per transfer (" + batch + ")");
        timed(adaptive > 1.7 * honest, "P16: adaptive is clearly faster than honest, not just 1.5 times (" + (int) adaptive + " vs " + (int) honest + ")");
        check(d.lost == 0 && !s.isFailed(), "nothing lost by the device, no failure");
        check(s.packetsAccepted() >= s.packetsCompleted() && s.packetsWaiting() <= 4096 / 4 + 8, "lag is visible and bounded by the queue: " + s.packetsWaiting());
    }

    static void testAdaptiveWireSpeed() throws Exception {
        // A device at MIDI-cable speed (1,000 per second, small buffer, pushes back): nothing to gain, nothing lost.
        final FakeDevice d = new FakeDevice(1000, 8, 100000L, false, 1);
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.ADAPTIVE_MODE);
        final UsbMidiSender s = sender(d, mode);
        final boolean[] stop = { false };
        Thread feeder = new Thread(new Runnable() {
            @Override public void run() { byte[] b = notes(30, 0); while (!stop[0]) if (!s.send(b, 0, b.length)) break; }
        });
        feeder.start();
        Thread.sleep(800);
        double r = rate(s, 1500);
        int batch = s.adaptiveBatch();
        stop[0] = true;
        s.close(300);
        feeder.join(4000);
        timed(batch <= 2, "a device at cable speed stays at one message per transfer (2 at most: a trial of two may be running just now; the settled size is checked on a virtual clock in UsbPacerHostTest) (" + batch + ")");
        timed(r > 800 && r < 1150, "and runs at its own speed (800 to 1150 per second): " + (int) r + " per second");
        check(d.lost == 0 && !s.isFailed(), "nothing lost");
    }

    /** Runs a chip that drops what does not fit (a cheap cable at cable speed) for 2 s with the choice of the group its key belongs to; {@code untilLost}: ends at the first loss. */
    static FakeDevice runChip(String key, boolean untilLost) throws Exception {
        final FakeDevice d = new FakeDevice(1000, 8, 100000L, true, 1);
        final UsbMidiSender s = UsbMidiSender.withSource(d, 0, 32, 1000, 4096, 3000, null, UsbSendChoice.sourceFor(key));
        final boolean[] stop = { false };
        Thread feeder = new Thread(new Runnable() {
            @Override public void run() { byte[] b = notes(30, 0); while (!stop[0]) if (!s.send(b, 0, b.length)) break; }
        });
        feeder.start();
        if (!untilLost) Thread.sleep(2000);
        else for (int i = 0; i < 600 && d.lost == 0 && d.taken < 2000; i++) Thread.sleep(100);   // 2,000 messages: 2 s of this device; counted in messages, a pause of the PC changes nothing
        stop[0] = true;
        s.close(300);
        feeder.join(4000);
        return d;
    }

    static void testMarkedChipLosesNothing() throws Exception {
        // P16: Adaptive no longer stops at "cable speed" (a phone-bound USB device is also near 1,000/s with one message), so a chip that
        // drops what does not fit is not protected by Adaptive any more. The user marks that device; a marked device uses its own
        // choice (Honest by default) and loses nothing. The two groups hold their choices apart.
        String key = UsbSendChoice.key(0x1a86, 0x752d, "test cable", "");
        UsbSendChoice.setMarks(new java.util.ArrayList<String>());
        UsbSendChoice.NORMAL.set(UsbSendMode.ADAPTIVE_MODE);
        UsbSendChoice.MARKED.set(UsbSendMode.HONEST_MODE);
        FakeDevice unmarked = runChip(key, true);
        System.out.println("info: unmarked chip with Adaptive lost " + unmarked.lost);
        UsbSendChoice.setMarked(key, true);
        FakeDevice marked = runChip(key, false);
        check(marked.lost == 0, "a marked chip uses the marked choice (Honest): nothing lost (lost " + marked.lost + ")");
        check(unmarked.lost > 0, "an unmarked chip with Adaptive does lose (that is what the mark is for): " + unmarked.lost);
        UsbSendChoice.setMarks(new java.util.ArrayList<String>());
        UsbSendChoice.NORMAL.set(UsbSendMode.HONEST_MODE);
    }

    static void testAdaptiveSlowsDown() throws Exception {
        final FakeDevice d = new FakeDevice(200000, 64, 500000L, false, 1);
        AtomicReference<UsbSendMode> mode = new AtomicReference<UsbSendMode>(UsbSendMode.ADAPTIVE_MODE);
        final UsbMidiSender s = sender(d, mode);
        final boolean[] stop = { false };
        Thread feeder = new Thread(new Runnable() {
            @Override public void run() { byte[] b = notes(30, 0); while (!stop[0]) if (!s.send(b, 0, b.length)) break; }
        });
        feeder.start();
        int before = 1;
        // The limits are transfers, not seconds: a pause of the PC makes them come later and changes nothing else.
        for (int i = 0; i < 600 && before < 8 && s.completedTransfers() < 5000; i++) { Thread.sleep(100); before = Math.max(before, s.adaptiveBatch()); }
        Thread.sleep(300);   // two windows at the full size: it has settled there
        double fast = s.adaptiveHonestRate();
        d.overheadNs = 4000000L;   // the device becomes 8 times slower (it is now at 250 per second)
        double seenLow = 1e9;
        long atChange = s.completedTransfers();   // 750 transfers of 4 ms are 3 s
        for (int i = 0; i < 600 && seenLow >= 400 && s.completedTransfers() - atChange < 750; i++) { Thread.sleep(100); double h = s.adaptiveHonestRate(); if (h > 0) seenLow = Math.min(seenLow, h); }
        int after = s.adaptiveBatch();
        double r = rate(s, 1000);
        stop[0] = true;
        s.close(300);
        feeder.join(8000);
        check(before >= 2, "before: more than one per transfer (" + before + ")");
        timed(fast > 1000, "before: the honest rate is that of the fast device (" + (int) fast + ")");
        check(seenLow < 400, "a device that gets slower makes the adaptive mode measure again from one message per transfer: honest rate seen " + (int) seenLow + " (batch now " + after + ")");
        timed(r < 8 * 250 * 1.4, "and the rate follows the device (at most 8 per 4 ms): " + (int) r);
        check(d.lost == 0, "nothing lost");
    }

    static void testCounters() throws Exception {
        FakeDevice d = new FakeDevice(1e6, 256, 20000000L, false, 1);   // 20 ms per transfer
        final UsbMidiSender s = sender(d, null);
        s.send(notes(10, 0), 0, 30);
        check(s.packetsAccepted() == 10, "accepted counts at once");
        // Timing robustness: wait for the first transfer instead of a fixed 50 ms (a starved thread had done 0 by then).
        for (int w = 0; w < 100 && s.packetsCompleted() < 1; w++) Thread.sleep(10);
        long done, waiting;
        do { done = s.packetsCompleted(); waiting = s.packetsWaiting(); } while (done != s.packetsCompleted());   // one moment, not two
        timed(done < 10, "and not all at once: " + done + " done");
        check(done >= 1 && waiting == 10 - done, "completed lags behind (the lag in messages): " + done + " done");
        s.discardPending();
        check(s.packetsAccepted() - s.packetsCompleted() <= 1, "a reset takes the dropped messages off the count: waiting " + s.packetsWaiting());
        s.close(200);
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        testModeText();
        testHonestIsDefault();
        testLargePerTransfer();
        testInFlight();
        BusyPc.steady("large batches, the wait", UsbSendModesHostTest::testLargeWait);
        BusyPc.steadyIfFailed("the counters", UsbSendModesHostTest::testCounters);
        BusyPc.steadyIfFailed("adaptive at cable speed", UsbSendModesHostTest::testAdaptiveWireSpeed);
        BusyPc.steadyIfFailed("a marked chip", UsbSendModesHostTest::testMarkedChipLosesNothing);
        BusyPc.steadyIfFailed("adaptive against honest", UsbSendModesHostTest::testAdaptiveOverheadLimited);
        testAdaptiveCeiling();
        BusyPc.steadyIfFailed("a device that gets slower", UsbSendModesHostTest::testAdaptiveSlowsDown);
        System.exit(BusyPc.summary("UsbSendModesHostTest"));
    }
}
