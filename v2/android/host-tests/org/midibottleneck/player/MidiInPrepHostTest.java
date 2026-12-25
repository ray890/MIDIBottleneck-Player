package org.midibottleneck.player;

import org.midibottleneck.hosttest.BusyPc;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * MIDI In opens Android's devices off the calling thread, each call with a time limit. Fake devices that never
 * answer (the USB2.0-MIDI cable whose Android MIDI service hung the app) must give the plain sentence, never block the
 * caller, never be asked twice while a call is stuck. Plain Java, no Android classes.
 */
public final class MidiInPrepHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    /** Devices by name: "good" answers, "hangDevice" never returns from openDevice, "hangPort" never returns from openOutputPort. */
    static final class Fake implements MidiInPrep.Backend {
        final CountDownLatch never = new CountDownLatch(1);
        final List<String> closed = new ArrayList<String>();
        final List<Long> connected = new ArrayList<Long>();
        final List<String> closeThreads = new ArrayList<String>();
        final AtomicInteger openDeviceCalls = new AtomicInteger();

        @Override public Object openDevice(String name) throws Exception {
            openDeviceCalls.incrementAndGet();
            if (name.startsWith("hangDevice")) { never.await(); return "device:" + name; }
            if (name.startsWith("refuse")) return null;
            return "device:" + name;
        }

        @Override public Object openPort(Object device) throws Exception {
            if (device.toString().contains("hangPort")) { never.await(); return "port:" + device; }
            if (device.toString().contains("busy")) return null;
            return "port:" + device;
        }

        @Override public synchronized void connect(Object port, long token) { connected.add(token); }

        @Override public void disconnect(Object port) { }

        @Override public synchronized void closeQuietly(Object device, Object port) {
            closed.add(device + "/" + port);
            closeThreads.add(Thread.currentThread().getName());
        }
    }

    static void testNeverAnswers() throws Exception {
        Fake fake = new Fake();
        MidiInPrep prep = new MidiInPrep(fake, 300);
        final CountDownLatch done = new CountDownLatch(1);
        long t0 = System.nanoTime();
        prep.prepare(Arrays.asList("hangDevice USB2.0-MIDI"), new MidiInPrep.Done() { @Override public void done() { done.countDown(); } });
        long returned = (System.nanoTime() - t0) / 1000000L;
        timed(returned < 100, "prepare returns at once even though the device never answers (" + returned + " ms)");
        BusyPc.within(done, 3000, "the prepare finishes by itself after the time limit");
        String p = prep.problemOf("hangDevice USB2.0-MIDI");
        check(p != null && p.startsWith("The MIDI input did not answer."), "plain sentence first: " + p);
        check(p != null && p.contains("Details:") && p.contains("hangDevice USB2.0-MIDI") && p.contains("openDevice"), "Details name the input and the call: " + p);
        t0 = System.nanoTime();
        String again = prep.take("hangDevice USB2.0-MIDI", 7);
        long took = (System.nanoTime() - t0) / 1000000L;
        timed(took < 50, "the core's open (UI thread) gets the sentence at once (" + took + " ms)");
        check(again != null && again.startsWith("The MIDI input did not answer."), "the core's open gets the sentence: " + again);
        // A second try while the first call is still stuck is not started again.
        final CountDownLatch done2 = new CountDownLatch(1);
        int before = fake.openDeviceCalls.get();
        prep.prepare(Arrays.asList("hangDevice USB2.0-MIDI"), new MidiInPrep.Done() { @Override public void done() { done2.countDown(); } });
        BusyPc.within(done2, 1000, "second prepare answers quickly");
        check(fake.openDeviceCalls.get() == before, "a call that is still stuck is not repeated");
        String p2 = prep.problemOf("hangDevice USB2.0-MIDI");
        check(p2 != null && p2.contains("still not returned"), "says the earlier request has not returned: " + p2);
        fake.never.countDown();   // let the stuck call return late: the device nobody wants is closed again
        BusyPc.until(() -> { synchronized (fake) { return fake.closed.contains("device:hangDevice USB2.0-MIDI/null"); } }, 200, "a late success is closed within 200 ms");
        synchronized (fake) { check(fake.closed.contains("device:hangDevice USB2.0-MIDI/null"), "a late success is closed again: " + fake.closed); }
    }

    static void testPortNeverAnswers() throws Exception {
        Fake fake = new Fake();
        MidiInPrep prep = new MidiInPrep(fake, 300);
        final CountDownLatch done = new CountDownLatch(1);
        prep.prepare(Arrays.asList("hangPort cable"), new MidiInPrep.Done() { @Override public void done() { done.countDown(); } });
        BusyPc.within(done, 3000, "finishes");
        String p = prep.problemOf("hangPort cable");
        check(p != null && p.startsWith("The MIDI input did not answer.") && p.contains("openOutputPort"), "the port call is named: " + p);
        fake.never.countDown();
        BusyPc.until(() -> { synchronized (fake) { return !fake.closed.isEmpty(); } }, 200, "the late device is closed within 200 ms");
        synchronized (fake) { check(!fake.closed.isEmpty(), "the late device and port are closed"); }
    }

    static void testGoodAndBad() throws Exception {
        Fake fake = new Fake();
        MidiInPrep prep = new MidiInPrep(fake, 300);
        final CountDownLatch done = new CountDownLatch(1);
        prep.prepare(Arrays.asList("keyboard", "hangDevice cable", "refuse x", "busy y"), new MidiInPrep.Done() { @Override public void done() { done.countDown(); } });
        BusyPc.within(done, 4000, "finishes");
        check(prep.problemOf("keyboard") == null, "the good input is ready");
        check(prep.problemOf("hangDevice cable") != null, "the hanging input failed");
        check(prep.problemOf("refuse x").contains("could not be opened"), "a refusal is its own sentence");
        check(prep.problemOf("busy y").contains("busy"), "a busy port is its own sentence");
        long t0 = System.nanoTime();
        String r = prep.take("keyboard", 11);
        check(r == null && fake.connected.contains(11L), "take connects an open input and returns at once");
        timed((System.nanoTime() - t0) / 1000000L < 50, "take does not wait");
        check(!prep.busy(), "nothing is busy afterwards");
        prep.release(11);
        BusyPc.until(() -> { synchronized (fake) { return fake.closed.contains("device:keyboard/port:device:keyboard"); } }, 150, "release closes within 150 ms");
        synchronized (fake) {
            check(fake.closed.contains("device:keyboard/port:device:keyboard"), "release closes the port and the device");
            check(!fake.closeThreads.get(0).equals(Thread.currentThread().getName()), "and does it off the calling thread");
        }
    }

    static void testTakeWithoutPrepare() throws Exception {
        Fake fake = new Fake();
        MidiInPrep prep = new MidiInPrep(fake, 300);
        long t0 = System.nanoTime();
        String r = prep.take("hangDevice cable", 5);   // the core asks although nothing was prepared: it must not block on the hang
        long took = (System.nanoTime() - t0) / 1000000L;
        timed(took < 50, "an unprepared input never makes the caller wait (" + took + " ms)");
        check(r != null && r.contains("still opening"), "it says so in plain words: " + r);
        BusyPc.until(() -> { String p = prep.problemOf("hangDevice cable"); return p != null && p.startsWith("The MIDI input did not answer."); }, 700, "the background try ends within 700 ms");
        String later = prep.problemOf("hangDevice cable");
        check(later != null && later.startsWith("The MIDI input did not answer."), "and the background try ends with the did-not-answer sentence");
        fake.never.countDown();
    }

    static void testSameDeviceRule() {
        check(MidiInModel.sameDevice("USB2.0-MIDI", "", "USB2.0-MIDI (direct USB)", ""), "same cable by name");
        check(MidiInModel.sameDevice("usb2.0-midi", "", "USB2.0-MIDI (direct USB)", ""), "case does not matter");
        check(MidiInModel.sameDevice("Anything", "1a86:752d", "Other (direct USB)", "1a86:752d"), "same vendor and product wins over names");
        check(!MidiInModel.sameDevice("Same", "1a86:752d", "Same (direct USB)", "0001:0002"), "different vendor/product is another device");
        check(!MidiInModel.sameDevice("Casio USB-MIDI", "", "USB2.0-MIDI (direct USB)", ""), "another device by name");
        check(!MidiInModel.sameDevice("", "", "USB2.0-MIDI (direct USB)", ""), "no name, no match");
        check("1a86:752d".equals(MidiInModel.usbKeyOf("1a86:752d:ABC")) && MidiInModel.usbKeyOf("").isEmpty(), "usb key of an identity");
        check(MidiInModel.tickedNames(new String[] {"1A", "0B", "1C"}).equals(Arrays.asList("A", "C")), "ticked names");
        check(MidiInModel.ROW_OPENING.startsWith("MIDI In:"), "the row says opening");
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        BusyPc.steadyIfFailed("testNeverAnswers", MidiInPrepHostTest::testNeverAnswers);
        BusyPc.steadyIfFailed("testPortNeverAnswers", MidiInPrepHostTest::testPortNeverAnswers);
        BusyPc.steadyIfFailed("testGoodAndBad", MidiInPrepHostTest::testGoodAndBad);
        BusyPc.steadyIfFailed("testTakeWithoutPrepare", MidiInPrepHostTest::testTakeWithoutPrepare);
        testSameDeviceRule();
        System.exit(BusyPc.summary("MidiInPrepHostTest"));
    }
}
