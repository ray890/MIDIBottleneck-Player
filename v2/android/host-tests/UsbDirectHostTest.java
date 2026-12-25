import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.route.UsbConnections;
import org.midibottleneck.core.route.UsbInTransport;
import org.midibottleneck.core.route.UsbMidiPacketParser;
import org.midibottleneck.core.route.UsbMidiPackets;
import org.midibottleneck.core.route.UsbMidiReader;
import org.midibottleneck.core.route.UsbMidiSender;
import org.midibottleneck.core.route.UsbSendMode;
import org.midibottleneck.core.route.UsbSendStats;
import org.midibottleneck.core.route.UsbTransport;
import org.midibottleneck.core.route.UsbUnplugCheck;

import java.io.ByteArrayOutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Random;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

/**
 * on a plain JVM: (1) the unplug rule of the USB sender (a failed transfer is asked about before the failure is
 * visible), (2) the direct USB input (USB-MIDI packet parser, reader thread, shared connection), (3) the sending modes lose
 * nothing (every byte stream through every mode comes out of a fake device exactly as it went in, tails and partial
 * packets included), (4) the "Messages per transfer" figure.
 */
public final class UsbDirectHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    static boolean waitFor(java.util.concurrent.Callable<Boolean> c, long ms) throws Exception { return UsbSendModesHostTest.waitFor(c, ms); }

    // ------------------------------------------------------------------------------------ (2) the packet parser

    static byte[] bytes(int... v) {
        byte[] b = new byte[v.length];
        for (int i = 0; i < v.length; i++) b[i] = (byte) v[i];
        return b;
    }

    static byte[] parse(UsbMidiPacketParser p, byte[] in) {
        byte[] out = new byte[UsbMidiPacketParser.maxOutput(in.length)];
        int n = p.parse(in, 0, in.length, out, 0);
        return java.util.Arrays.copyOf(out, n);
    }

    static void testParser() {
        UsbMidiPacketParser p = new UsbMidiPacketParser();
        check(java.util.Arrays.equals(parse(p, bytes(0x09, 0x90, 60, 100)), bytes(0x90, 60, 100)), "note on");
        check(java.util.Arrays.equals(parse(p, bytes(0x08, 0x80, 60, 0)), bytes(0x80, 60, 0)), "note off");
        check(java.util.Arrays.equals(parse(p, bytes(0x0C, 0xC1, 5, 0)), bytes(0xC1, 5)), "program change has two bytes");
        check(java.util.Arrays.equals(parse(p, bytes(0x0D, 0xD2, 40, 0)), bytes(0xD2, 40)), "channel pressure has two bytes");
        check(java.util.Arrays.equals(parse(p, bytes(0x0E, 0xE0, 1, 64)), bytes(0xE0, 1, 64)), "pitch bend");
        check(java.util.Arrays.equals(parse(p, bytes(0x0B, 0xB0, 64, 127)), bytes(0xB0, 64, 127)), "controller");
        check(java.util.Arrays.equals(parse(p, bytes(0x0F, 0xF8, 0, 0)), bytes(0xF8)), "clock is one byte");
        check(java.util.Arrays.equals(parse(p, bytes(0x02, 0xF1, 0x10, 0)), bytes(0xF1, 0x10)), "quarter frame, two bytes");
        check(java.util.Arrays.equals(parse(p, bytes(0x03, 0xF2, 1, 2)), bytes(0xF2, 1, 2)), "song position, three bytes");
        check(java.util.Arrays.equals(parse(p, bytes(0x05, 0xF6, 0, 0)), bytes(0xF6)), "tune request, one byte");
        check(java.util.Arrays.equals(parse(p, bytes(0x04, 0xF0, 1, 2, 0x06, 3, 0xF7, 0x00, 0x05, 0xF7, 0, 0, 0x07, 4, 5, 0xF7)),
            bytes(0xF0, 1, 2, 3, 0xF7, 0xF7, 4, 5, 0xF7)), "SysEx pieces: continue (3), end with two, end with one, end with three");
        check(parse(p, bytes(0, 0, 0, 0, 0x10, 0, 0, 0)).length == 0, "padding and reserved codes give nothing");
        check(p.skipped() >= 2, "and are counted, not hidden (" + p.skipped() + ")");
        // the cable number does not matter, all cables merge
        check(java.util.Arrays.equals(parse(p, bytes(0x19, 0x90, 61, 90, 0x29, 0x90, 62, 90)), bytes(0x90, 61, 90, 0x90, 62, 90)), "cables merge");
        // a device that leaves the code at 0 but sends a status byte
        long r0 = p.repaired();
        check(java.util.Arrays.equals(parse(p, bytes(0x00, 0x90, 60, 100)), bytes(0x90, 60, 100)) && p.repaired() == r0 + 1, "code 0 with a status byte is read by the status");
        check(java.util.Arrays.equals(parse(p, bytes(0x00, 0xC0, 7, 0)), bytes(0xC0, 7)), "code 0 program change by its status");
        // loose bytes between transfers
        UsbMidiPacketParser q = new UsbMidiPacketParser();
        byte[] a = parse(q, bytes(0x09, 0x90, 60));
        byte[] b = parse(q, bytes(100, 0x08, 0x80, 60, 0));
        check(a.length == 0 && java.util.Arrays.equals(b, bytes(0x90, 60, 100, 0x80, 60, 0)), "a packet split across two transfers is joined");
    }

    /** Valid messages without running status: the encoder and the parser must give back exactly the same bytes. */
    static void testParserRoundTrip() {
        Random rnd = new Random(7);
        for (int round = 0; round < 300; round++) {
            ByteArrayOutputStream src = new ByteArrayOutputStream();
            int messages = 1 + rnd.nextInt(40);
            for (int m = 0; m < messages; m++) {
                int kind = rnd.nextInt(10);
                if (kind < 5) { src.write(0x90 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
                else if (kind == 5) { src.write(0xC0 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); }
                else if (kind == 6) { src.write(0xE0 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
                else if (kind == 7) { src.write(0xF8 + rnd.nextInt(8) % 7); }
                else if (kind == 8) { src.write(0xF1); src.write(rnd.nextInt(128)); }
                else {
                    src.write(0xF0);
                    int n = rnd.nextInt(12);
                    for (int i = 0; i < n; i++) src.write(rnd.nextInt(128));
                    src.write(0xF7);
                }
            }
            byte[] in = src.toByteArray();
            UsbMidiPackets enc = new UsbMidiPackets(rnd.nextInt(16));
            byte[] packets = new byte[UsbMidiPackets.maxOutput(in.length)];
            int n = enc.encode(in, 0, in.length, packets, 0);
            UsbMidiPacketParser dec = new UsbMidiPacketParser();
            // fed in pieces of random size (a bulk transfer is at most 32 bytes; also odd sizes to test the carry)
            ByteArrayOutputStream got = new ByteArrayOutputStream();
            int pos = 0;
            while (pos < n) {
                int len = Math.min(n - pos, 1 + rnd.nextInt(33));
                byte[] piece = java.util.Arrays.copyOfRange(packets, pos, pos + len);
                byte[] out = parse(dec, piece);
                got.write(out, 0, out.length);
                pos += len;
            }
            if (!java.util.Arrays.equals(got.toByteArray(), in)) { check(false, "round trip round " + round); return; }
        }
        check(true, "300 random streams: parser(encoder(x)) == x, split anywhere");
    }

    // ------------------------------------------------------------------------------------- (2) the reader thread

    static final class FakeIn implements UsbInTransport {
        final java.util.concurrent.LinkedBlockingQueue<byte[]> data = new java.util.concurrent.LinkedBlockingQueue<byte[]>();
        volatile boolean failFast;      // reads fail at once (an error, not a timeout)
        volatile boolean gone;          // the system no longer lists the device
        final AtomicInteger calls = new AtomicInteger();

        @Override public int bulkIn(byte[] buf, int off, int len, int timeoutMs) {
            calls.incrementAndGet();
            if (failFast) return -1;
            try {
                byte[] d = data.poll(timeoutMs, java.util.concurrent.TimeUnit.MILLISECONDS);
                if (d == null) return -1;     // a timeout looks like an error to Android
                System.arraycopy(d, 0, buf, off, d.length);
                return d.length;
            } catch (InterruptedException e) {
                return -1;
            }
        }

        @Override public boolean deviceGone() { return gone; }
    }

    static void testReader() throws Exception {
        final FakeIn in = new FakeIn();
        final ByteArrayOutputStream got = new ByteArrayOutputStream();
        final List<String> lost = new ArrayList<String>();
        UsbMidiReader r = new UsbMidiReader(in, 32, "USB2.0-MIDI", new UsbMidiReader.Sink() {
            @Override public void bytes(byte[] d, int o, int n) { synchronized (got) { got.write(d, o, n); } }
        }, new UsbMidiReader.Events() {
            @Override public void onLost(String m, boolean unplugged) { synchronized (lost) { lost.add(m + "|" + unplugged); } }
        });
        r.start();
        in.data.add(bytes(0x09, 0x90, 60, 100, 0x08, 0x80, 60, 0));
        check(waitFor(() -> { synchronized (got) { return got.size() == 6; } }, 1000), "two packets arrive as six MIDI bytes");
        Thread.sleep(150);   // several timeouts with nothing to read: these are not errors
        check(r.errors() == 0 && lost.isEmpty() && r.isRunning(), "waiting for data is not an error (errors " + r.errors() + ")");
        in.data.add(bytes(0x0B, 0xB0, 1, 2));
        check(waitFor(() -> { synchronized (got) { return got.size() == 9; } }, 1000), "data after a quiet time still arrives");
        r.close();
        int before;
        synchronized (got) { before = got.size(); }
        in.data.add(bytes(0x09, 0x90, 1, 1));
        Thread.sleep(200);
        synchronized (got) { check(got.size() == before, "nothing is delivered after close"); }
        check(!r.isRunning(), "the thread ended");

        // unplug: reads fail at once and the system no longer lists the device
        final FakeIn dead = new FakeIn();
        final List<String> lost2 = new ArrayList<String>();
        UsbMidiReader r2 = new UsbMidiReader(dead, 32, "USB2.0-MIDI", (d, o, n) -> { }, (m, u) -> { synchronized (lost2) { lost2.add(m + "|" + u); } });
        r2.start();
        dead.failFast = true;
        Thread.sleep(60);
        timed(lost2.isEmpty(), "a failing read alone is not yet an unplug");
        dead.gone = true;
        check(waitFor(() -> { synchronized (lost2) { return lost2.size() == 1; } }, 1000), "an unplug is reported once");
        check(lost2.get(0).endsWith("|true") && lost2.get(0).contains("was unplugged"), "with the plain sentence and unplugged = true: " + lost2);
        r2.close();

        // a failing cable: the device stays listed; the failure is reported after about half a second
        final FakeIn bad = new FakeIn();
        final List<String> lost3 = new ArrayList<String>();
        UsbMidiReader r3 = new UsbMidiReader(bad, 32, "Cable", (d, o, n) -> { }, (m, u) -> { synchronized (lost3) { lost3.add(m + "|" + u); } });
        long t0 = System.nanoTime();
        r3.start();
        bad.failFast = true;
        check(waitFor(() -> { synchronized (lost3) { return lost3.size() == 1; } }, 3000), "a failing cable is reported");
        long ms = (System.nanoTime() - t0) / 1000000L;
        timed(lost3.get(0).endsWith("|false") && lost3.get(0).contains("stopped answering") && ms >= 300 && ms < 2500, "after a few hundred ms, not an unplug (" + ms + " ms): " + lost3);
        r3.close();
    }

    // ----------------------------------------------------------------------------------- shared connection

    static final class FakeLink implements UsbConnections.Link {
        final List<String> log = new ArrayList<String>();
        boolean claimOk = true;
        public boolean claim(Object i) { log.add("claim " + i); return claimOk; }
        public void release(Object i) { log.add("release " + i); }
        public void close() { log.add("close"); }
    }

    static void testConnections() {
        UsbConnections table = new UsbConnections();
        final FakeLink link = new FakeLink();
        final AtomicInteger opens = new AtomicInteger();
        UsbConnections.Opener opener = () -> { opens.incrementAndGet(); return link; };
        UsbConnections.Result out = table.acquire(7, opener, "if1");
        UsbConnections.Result in = table.acquire(7, opener, "if1");
        check(out.lease != null && in.lease != null && out.lease.link() == in.lease.link(), "output and input share one connection");
        check(opens.get() == 1 && link.log.size() == 1 && link.log.get(0).equals("claim if1"), "opened once, claimed once: " + link.log);
        out.lease.release();
        check(link.log.size() == 1, "the first to let go leaves it open: " + link.log);
        out.lease.release();
        check(link.log.size() == 1, "a second release of the same lease does nothing");
        in.lease.release();
        check(link.log.equals(java.util.Arrays.asList("claim if1", "release if1", "close")) && table.openDevices() == 0, "the last releases the interface, then closes: " + link.log);
        UsbConnections.Result again = table.acquire(7, opener, "if1");
        check(again.lease != null && opens.get() == 2, "a later user opens it afresh");
        again.lease.release();

        FakeLink refuse = new FakeLink();
        refuse.claimOk = false;
        UsbConnections.Result bad = table.acquire(8, () -> refuse, "if1");
        check(bad.lease == null && bad.failure == UsbConnections.CLAIM_FAILED && refuse.log.contains("close") && table.openDevices() == 0, "a refused claim closes the connection again: " + refuse.log);
        UsbConnections.Result none = table.acquire(9, () -> null, "if1");
        check(none.lease == null && none.failure == UsbConnections.OPEN_FAILED, "a device that cannot be opened");

        FakeLink two = new FakeLink();
        UsbConnections.Result a = table.acquire(10, () -> two, "ifA");
        UsbConnections.Result b = table.acquire(10, () -> two, "ifB");
        a.lease.release();
        check(two.log.contains("release ifA") && !two.log.contains("close"), "two interfaces: each released when its last user lets go");
        b.lease.release();
        check(two.log.get(two.log.size() - 1).equals("close"), "and the connection closes last");
    }

    static void testUnplugCheck() {
        final long t0 = System.nanoTime();
        boolean gone = UsbUnplugCheck.await(() -> false, () -> (System.nanoTime() - t0) < 120000000L, 1000);
        timed(gone, "the device drops out of the system's list after 120 ms: unplugged");
        final AtomicBoolean notice = new AtomicBoolean();
        new Thread(() -> { try { Thread.sleep(80); } catch (InterruptedException ignored) { } notice.set(true); }).start();
        timed(UsbUnplugCheck.await(notice::get, () -> true, 1000), "the detach notice alone is enough");
        long t1 = System.nanoTime();
        boolean cable = UsbUnplugCheck.await(() -> false, () -> true, 150);
        long ms = (System.nanoTime() - t1) / 1000000L;
        timed(!cable && ms >= 140 && ms < 600, "a device that stays: not unplugged after the grace (" + ms + " ms)");
        check(!UsbUnplugCheck.await(() -> false, () -> true, 0), "grace 0 looks once");
    }

    // ------------------------------------------------------------------------ (1) the unplug rule of the sender

    /** A pipe that fails the next transfer fast, as an unplugged device does. */
    static final class DyingPipe implements UsbTransport {
        volatile boolean dead;
        volatile int delayMs = 4;
        final List<Integer> sizes = java.util.Collections.synchronizedList(new ArrayList<Integer>());
        @Override public int bulkOut(byte[] d, int o, int l, int timeoutMs) {
            if (dead) { try { Thread.sleep(delayMs); } catch (InterruptedException ignored) { } return -1; }
            sizes.add(l);
            try { Thread.sleep(1); } catch (InterruptedException ignored) { }
            return l;
        }
        @Override public void close() { }
    }

    static byte[] notes(int count, int first) {
        byte[] b = new byte[count * 3];
        for (int i = 0; i < count; i++) { b[i * 3] = (byte) 0x90; b[i * 3 + 1] = (byte) ((first + i) & 0x7F); b[i * 3 + 2] = 100; }
        return b;
    }

    static void testSenderUnplug() throws Exception {
        // Real unplug: the failed transfer comes first, the system's sign 150 ms later. The player must hear "unplugged" BEFORE
        // the failure reaches the caller of send().
        final DyingPipe pipe = new DyingPipe();
        final long[] askedAt = { 0 }, answeredAt = { 0 };
        final AtomicReference<Long> graceSeen = new AtomicReference<Long>();
        final List<String> events = java.util.Collections.synchronizedList(new ArrayList<String>());
        final long[] deadAt = { 0 };
        UsbMidiSender s = new UsbMidiSender(pipe, 0, 32, 1000, 4096, 3000, new UsbMidiSender.Events() {
            @Override public void onFailed(String m) { events.add("failed"); }
            @Override public String deviceUnplugged(long graceMs) {
                graceSeen.set(graceMs);
                askedAt[0] = System.nanoTime();
                boolean gone = UsbUnplugCheck.await(() -> false, () -> (System.nanoTime() - deadAt[0]) < 150000000L, graceMs);
                answeredAt[0] = System.nanoTime();
                if (!gone) return null;
                events.add("unplugged");
                return "The USB MIDI device \"X\" was unplugged. Choose the output again.";
            }
        }, null);
        s.send(notes(5, 0), 0, 15);
        Thread.sleep(40);
        deadAt[0] = System.nanoTime();
        pipe.dead = true;
        long firstRefusal = 0;
        long end = System.nanoTime() + 3000000000L;
        while (System.nanoTime() < end) {
            if (!s.send(notes(10, 0), 0, 30)) { firstRefusal = System.nanoTime(); break; }
            Thread.sleep(1);
        }
        check(firstRefusal != 0, "after the failure send() refuses");
        timed(events.size() >= 1 && events.get(0).equals("unplugged"), "the unplug was told first: " + events);
        check(answeredAt[0] != 0 && answeredAt[0] <= firstRefusal, "and before the caller saw the failure");
        timed(graceSeen.get() != null && graceSeen.get() == UsbMidiSender.UNPLUG_GRACE_MS, "asked with the normal grace");
        timed(s.wasUnplugged() && s.failure().startsWith("The USB MIDI device \"X\" was unplugged.") && s.failure().contains("\n\nDetails: "), "plain sentence, then Details: " + s.failure());
        check(waitFor(() -> events.contains("failed"), 1000), "the failure is still reported once");
        s.close(50);

        // A failing cable: still listed, so after the grace it is the real error, not an unplug.
        final DyingPipe pipe2 = new DyingPipe();
        final long[] asked = { 0 };
        UsbMidiSender s2 = new UsbMidiSender(pipe2, 0, 32, 1000, 4096, 3000, new UsbMidiSender.Events() {
            @Override public void onFailed(String m) { }
            @Override public String deviceUnplugged(long graceMs) {
                asked[0] = System.nanoTime();
                return UsbUnplugCheck.await(() -> false, () -> true, graceMs) ? "unplugged" : null;
            }
        }, null);
        pipe2.dead = true;
        long t0 = System.nanoTime();
        s2.send(notes(2, 0), 0, 6);
        check(waitFor(() -> s2.isFailed(), 3000), "a failing cable fails");
        long ms = (System.nanoTime() - t0) / 1000000L;
        timed(!s2.wasUnplugged() && s2.failure().contains("It is still connected") && ms >= 400, "after the grace (" + ms + " ms), as a cable problem: " + s2.failure());
        s2.close(50);

        // No events object (old callers): the old sentence.
        final DyingPipe pipe3 = new DyingPipe();
        pipe3.dead = true;
        UsbMidiSender s3 = new UsbMidiSender(pipe3, 0, 32, 1000, 4096, 3000, null, null);
        s3.send(notes(1, 0), 0, 3);
        check(waitFor(() -> s3.isFailed(), 2000) && s3.failure().startsWith("The USB MIDI device did not accept the data."), "without events: the old sentence");
        s3.close(50);
    }

    // ---------------------------------------------------------------- (3) the sending modes lose nothing

    /** A random stream of valid messages (no running status), as bytes. */
    static byte[] stream(Random rnd, int messages) {
        ByteArrayOutputStream src = new ByteArrayOutputStream();
        for (int m = 0; m < messages; m++) {
            int kind = rnd.nextInt(12);
            if (kind < 6) { src.write(0x90 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
            else if (kind < 8) { src.write(0x80 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
            else if (kind == 8) { src.write(0xC0 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); }
            else if (kind == 9) { src.write(0xB0 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
            else if (kind == 10) { src.write(0xE0 | rnd.nextInt(16)); src.write(rnd.nextInt(128)); src.write(rnd.nextInt(128)); }
            else {
                src.write(0xF0);
                int n = rnd.nextInt(10);
                for (int i = 0; i < n; i++) src.write(rnd.nextInt(128));
                src.write(0xF7);
            }
        }
        return src.toByteArray();
    }

    /** Feeds {@code in} to the sender in writes of random size (cut at message boundaries, as the engine does), with random pauses. */
    static void feedInWrites(UsbMidiSender s, byte[] in, Random rnd) throws Exception {
        int pos = 0;
        while (pos < in.length) {
            int end = Math.min(in.length, pos + 1 + rnd.nextInt(60));   // cut anywhere, also inside a message or a SysEx: the encoder keeps its state
            if (!s.send(in, pos, end - pos)) throw new IllegalStateException("send refused: " + s.failure());
            pos = end;
            if (rnd.nextInt(6) == 0) Thread.sleep(rnd.nextInt(4));
        }
    }

    static void testNothingLostInAnyMode() throws Exception {
        UsbSendMode[] modes = {
            UsbSendMode.HONEST_MODE, UsbSendMode.ADAPTIVE_MODE, UsbSendMode.large(1, 0, 1), UsbSendMode.large(8, 0, 1), UsbSendMode.large(8, 3, 1),
            UsbSendMode.large(5, 10, 1), UsbSendMode.large(8, 0, 4), UsbSendMode.large(3, 2, 8), UsbSendMode.large(64, 0, 1), UsbSendMode.CLASSIC_MODE };
        int total = 0;
        for (UsbSendMode m : modes) {
            for (int variant = 0; variant < 3; variant++) {
                Random rnd = new Random(31 * variant + m.hashCode());
                byte[] in = stream(rnd, 150 + rnd.nextInt(150));
                // variant 0: a device with a cost per transfer (the queue backs up); 1: an instant device (queue mostly empty, partial
                // packets); 2: slow device and a live change of the mode in the middle
                UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(variant == 1 ? 1e7 : 3000, variant == 1 ? 4096 : 256,
                    variant == 1 ? 0 : 300000L, false, m.inFlight > 1 ? 4 : 1);
                AtomicReference<UsbSendMode> ref = new AtomicReference<UsbSendMode>(m);
                UsbMidiSender s = new UsbMidiSender(d, 0, 32, 1000, 4096, 20000, null, ref);
                UsbMidiPackets enc = new UsbMidiPackets(0);
                byte[] expectPackets = new byte[UsbMidiPackets.maxOutput(in.length)];
                int expectLen = enc.encode(in, 0, in.length, expectPackets, 0);
                if (variant == 2) {
                    int cut = in.length / 3;
                    feedInWrites(s, java.util.Arrays.copyOfRange(in, 0, cut), rnd);
                    ref.set(UsbSendMode.large(2, 0, 1));
                    feedInWrites(s, java.util.Arrays.copyOfRange(in, cut, in.length), rnd);
                } else {
                    feedInWrites(s, in, rnd);
                }
                final int expectPacketsCount = expectLen / 4;
                boolean all = waitFor(() -> s.packetsCompleted() == expectPacketsCount, 20000);
                byte[] got = d.log.toByteArray();
                boolean same = all && got.length == expectLen && java.util.Arrays.equals(got, java.util.Arrays.copyOf(expectPackets, expectLen));
                UsbMidiPacketParser dec = new UsbMidiPacketParser();
                byte[] back = parse(dec, got);
                boolean sameBytes = java.util.Arrays.equals(back, in);
                check(same && sameBytes && d.lost == 0 && !s.isFailed(), m.describe() + " variant " + variant + ": " + (all ? "" : "NOT all completed ")
                    + got.length + " of " + expectLen + " bytes, decoded equal = " + sameBytes);
                s.close(200);
                total++;
            }
        }
        check(total == modes.length * 3, modes.length * 3 + " runs");
    }

    /** A last single message after a pause must not stay behind in a half empty transfer ("dropped tail"). */
    static void testTailIsSent() throws Exception {
        for (int perTransfer = 2; perTransfer <= 8; perTransfer += 3) {
            for (int wait = 0; wait <= 10; wait += 5) {
                UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 256, 100000L, false, 1);
                UsbMidiSender s = new UsbMidiSender(d, 0, 32, 1000, 4096, 3000, null, new AtomicReference<UsbSendMode>(UsbSendMode.large(perTransfer, wait, 1)));
                byte[] n = notes(perTransfer * 3 + 1, 0);   // one more than whole transfers
                s.send(n, 0, n.length);
                final int total = perTransfer * 3 + 1;
                check(waitFor(() -> s.packetsCompleted() == total, 2000), "per " + perTransfer + " wait " + wait + ": the last odd message is sent (" + s.packetsCompleted() + " of " + total + ")");
                s.close(100);
            }
        }
        // close() with a partly filled batch waiting for company: drained, not dropped
        UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 256, 100000L, false, 1);
        UsbMidiSender s = new UsbMidiSender(d, 0, 32, 1000, 4096, 3000, null, new AtomicReference<UsbSendMode>(UsbSendMode.large(8, 10, 1)));
        s.send(notes(3, 0), 0, 9);
        s.close(300);
        Thread.sleep(50);
        check(d.taken == 3, "close with a batch still filling: the 3 messages were sent first (" + d.taken + ")");
    }

    /**
     * The model of the cheap CH345 cable (the suspected cause of "Large batches skip events even without lag"): a chip that
     * takes a whole transfer into its buffer but forwards only the first message of every USB packet. Our sender hands over
     * every message; the loss is in the model device, and it shows in no counter of ours (the transfer completes).
     */
    static void testChipThatReadsOneMessagePerPacket() throws Exception {
        for (int per : new int[] { 1, 8 }) {
            final int perTransfer = per;
            final AtomicInteger forwarded = new AtomicInteger();
            UsbTransport chip = new UsbTransport() {
                @Override public int bulkOut(byte[] data, int off, int len, int timeoutMs) {
                    forwarded.incrementAndGet();   // one message forwarded per transfer, whatever it carried
                    UsbSendModesHostTest.spinUntil(System.nanoTime() + 400000L);
                    return len;
                }
                @Override public void close() { }
            };
            UsbMidiSender s = new UsbMidiSender(chip, 0, 32, 1000, 4096, 5000, null, new AtomicReference<UsbSendMode>(UsbSendMode.large(perTransfer, 0, 1)));
            byte[] n = notes(200, 0);
            s.send(n, 0, n.length);
            check(waitFor(() -> s.packetsCompleted() == 200, 5000), "model chip, " + per + " per transfer: the player completed all 200 messages, no lag, no error");
            if (per == 1) check(forwarded.get() == 200, "with one message per transfer the chip forwards every message (" + forwarded.get() + ")");
            else check(forwarded.get() < 200, "with batches this chip would forward only " + forwarded.get() + " of 200, and nothing on our side shows it");
            s.close(100);
        }
    }

    // ------------------------------------------------------------------------------------ (4) the figure

    static void testStats() throws Exception {
        UsbSendStats.Meter m = new UsbSendStats.Meter();
        UsbSendStats s0 = m.update(0, 0, 0);
        check(s0.transfers == 0 && s0.text().equals("none yet"), "before the first transfer: " + s0.text());
        UsbSendStats s1 = m.update(500000000L, 10, 10);
        check(s1.overall == 1.0 && s1.text().equals("1.0 now, 1.0 overall"), "one message per transfer: " + s1.text());
        UsbSendStats s2 = m.update(1100000000L, 20, 20);
        UsbSendStats s3 = m.update(2300000000L, 120, 20 + 800);   // the setting changed: 8 per transfer from here on
        check(Math.abs(s3.recent - 8.0) < 1e-9 || s3.recent > 4.0, "the recent figure follows a change at once: " + s3.text());
        UsbSendStats s4 = m.update(4500000000L, 220, 20 + 1600);
        check(Math.abs(s4.recent - 8.0) < 1e-9 && s4.overall > 7.0 && s4.overall < 8.0, "later: 8.0 now, overall in between: " + s4.text());
        check(UsbSendStats.format(7.95).equals("8.0") && UsbSendStats.format(0.04).equals("0.0") && UsbSendStats.format(12.34).equals("12.3"), "one decimal, a dot");
        UsbSendStats s5 = m.update(5000000000L, 0, 0);   // counters restarted: a new device
        check(s5.transfers == 0, "a restart of the counters starts over");

        // through a real sender: eight per transfer shows as about 8
        UsbSendModesHostTest.FakeDevice d = new UsbSendModesHostTest.FakeDevice(1e6, 256, 2000000L, false, 1);
        UsbMidiSender s = new UsbMidiSender(d, 0, 32, 1000, 4096, 3000, null, new AtomicReference<UsbSendMode>(UsbSendMode.large(8, 0, 1)));
        byte[] n = notes(160, 0);
        s.send(n, 0, n.length);
        check(waitFor(() -> s.packetsCompleted() == 160, 5000), "160 messages through");
        UsbSendStats st = s.sendStats();
        check(st.messages == 160 && st.transfers == s.completedTransfers() && st.overall > 6.0 && st.overall <= 8.0, "the sender's own figure is real: " + st.text());
        s.close(100);
        UsbSendModesHostTest.FakeDevice d1 = new UsbSendModesHostTest.FakeDevice(1e6, 256, 100000L, false, 1);
        UsbMidiSender h = new UsbMidiSender(d1, 0, 32, 1000, 4096, 3000, null, null);
        h.send(n, 0, n.length);
        check(waitFor(() -> h.packetsCompleted() == 160, 5000) && h.sendStats().overall == 1.0, "honest: exactly 1.0 per transfer");
        h.close(100);
    }

    static void testUsbHint() {
        org.midibottleneck.core.route.FakeMidiRoute fake = new org.midibottleneck.core.route.FakeMidiRoute();
        org.midibottleneck.player.RouteCatalog catalog = new org.midibottleneck.player.RouteCatalog(new org.midibottleneck.core.route.MidiRoute[] { fake });
        String[] names = catalog.list(0);
        org.midibottleneck.player.RouteCatalog.Target t = catalog.resolve(1);
        check(names.length == 2 && t != null && catalog.isUsbDevice(t), "a listed USB device of Android's service is a USB device (the hint applies)");
        check(!catalog.isUsbDevice(null) && !fake.isUsbDevice("BASSMIDI Synth"), "an app's virtual device and None are not (no hint)");
    }

    /** a device that answers with empty packets while nothing is played stays connected, and its next note arrives. */
    static void testEmptyPackets() throws Exception {
        final java.util.concurrent.atomic.AtomicInteger reads = new java.util.concurrent.atomic.AtomicInteger();
        final java.util.concurrent.CountDownLatch note = new java.util.concurrent.CountDownLatch(1);
        final List<String> lost = java.util.Collections.synchronizedList(new ArrayList<String>());
        UsbMidiReader r = new UsbMidiReader(new UsbInTransport() {
            @Override public int bulkIn(byte[] buf, int off, int len, int timeoutMs) {
                int n = reads.incrementAndGet();
                if (n != 60) return 0;
                buf[off] = 0x09; buf[off + 1] = (byte) 0x90; buf[off + 2] = 60; buf[off + 3] = 100;
                return 4;
            }
            @Override public boolean deviceGone() { return false; }
        }, 64, "Empty", new UsbMidiReader.Sink() {
            @Override public void bytes(byte[] d, int off, int len) { note.countDown(); }
        }, new UsbMidiReader.Events() {
            @Override public void onLost(String message, boolean unplugged) { lost.add(message); }
        });
        r.start();
        boolean came = note.await(10, java.util.concurrent.TimeUnit.SECONDS);
        r.close();
        check(came && lost.isEmpty(), "empty packets are not failures: the note after 59 of them arrived " + came + ", lost " + lost);
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        testUsbHint();
        testParser();
        testParserRoundTrip();
        BusyPc.steady("the input reader", UsbDirectHostTest::testReader);
        testConnections();
        BusyPc.steady("the unplug check", UsbDirectHostTest::testUnplugCheck);
        testStats();
        testEmptyPackets();
        BusyPc.steady("an unplug while sending", UsbDirectHostTest::testSenderUnplug);
        testTailIsSent();
        testChipThatReadsOneMessagePerPacket();
        testNothingLostInAnyMode();
        System.exit(BusyPc.summary("UsbDirectHostTest"));
    }
}
