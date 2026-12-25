package org.midibottleneck.player;

import org.midibottleneck.core.route.DeviceSlot;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Step 1.1: the player must never leave a connection to Android's MIDI service open (the BASSMIDI companion
 * showed four of them after a few attempts, and an input port can be held by one client at a time, so the leak ended every
 * later open with -10000). A fake device manager counts opens and closes; the tests fail when one connection is forgotten.
 * Also: MidiInKeeper (the reconnect rule) and the never-empty failure sentence. Plain Java, no Android classes.
 */
public final class CompanionLinkHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** The system's MIDI service as one client sees it: every open adds a connection, every close removes one. */
    static final class FakeManager implements DeviceSlot.Closer<FakeManager.Device> {
        final AtomicInteger opened = new AtomicInteger(), closed = new AtomicInteger(), peak = new AtomicInteger();
        final AtomicInteger live = new AtomicInteger();

        final class Device { boolean closedAlready; }

        Device open() {
            int n = live.incrementAndGet();
            opened.incrementAndGet();
            if (n > peak.get()) peak.set(n);
            return new Device();
        }

        @Override public void close(Device d) {
            synchronized (d) {
                if (d.closedAlready) return;   // closing twice does nothing, like MidiDevice.close
                d.closedAlready = true;
            }
            closed.incrementAndGet();
            live.decrementAndGet();
        }
    }

    static void slotNeverHoldsTwo() {
        FakeManager m = new FakeManager();
        DeviceSlot<FakeManager.Device> slot = new DeviceSlot<FakeManager.Device>(m);
        for (int i = 0; i < 50; i++) slot.set(m.open());       // 50 reopens without an explicit close in between
        check(m.live.get() == 1, "slot: only the last of 50 reopened devices stays open (live=" + m.live.get() + ")");
        check(m.peak.get() <= 2, "slot: never more than the new and the old one at the same moment (peak=" + m.peak.get() + ")");
        slot.clear();
        slot.clear();
        check(m.live.get() == 0 && m.opened.get() == m.closed.get(), "slot: every open was closed (" + m.opened + "/" + m.closed + ")");
    }

    static void lateAnswerIsClosed() throws Exception {
        FakeManager m = new FakeManager();
        final DeviceSlot.OpenAttempt<FakeManager.Device> a = new DeviceSlot.OpenAttempt<FakeManager.Device>(m);
        FakeManager.Device d = a.await(50, TimeUnit.MILLISECONDS);     // nobody answers in time
        check(d == null && !a.answered(), "attempt: no answer in time gives null and 'not answered'");
        a.deliver(m.open());                                           // the system answers late
        check(m.live.get() == 0 && m.closed.get() == 1, "attempt: a late device is closed at once, not forgotten");
        // answer in time
        final DeviceSlot.OpenAttempt<FakeManager.Device> b = new DeviceSlot.OpenAttempt<FakeManager.Device>(m);
        b.deliver(m.open());
        FakeManager.Device got = b.await(50, TimeUnit.MILLISECONDS);
        check(got != null && m.live.get() == 1, "attempt: an answer in time is kept");
        m.close(got);
        // the system says "cannot open"
        final DeviceSlot.OpenAttempt<FakeManager.Device> c = new DeviceSlot.OpenAttempt<FakeManager.Device>(m);
        c.deliver(null);
        check(c.await(50, TimeUnit.MILLISECONDS) == null && c.answered(), "attempt: 'cannot open' is an answer, not a timeout");
        // answered on another thread while the caller waits
        final DeviceSlot.OpenAttempt<FakeManager.Device> e = new DeviceSlot.OpenAttempt<FakeManager.Device>(m);
        final CountDownLatch go = new CountDownLatch(1);
        Thread t = new Thread(new Runnable() { @Override public void run() { try { go.await(); } catch (InterruptedException x) { } e.deliver(m_open(m)); } });
        t.start();
        go.countDown();
        FakeManager.Device late = e.await(30, TimeUnit.SECONDS);
        check(late != null, "attempt: answer from another thread arrives");
        m.close(late);
        check(m.live.get() == 0, "attempt: nothing left open (live=" + m.live.get() + ")");
    }

    static FakeManager.Device m_open(FakeManager m) { return m.open(); }

    /** The whole route life as AndroidMidiHost runs it: open, attach fails or works, close, reopen, give up waiting ... */
    static void hostLifeKeepsOneConnection() throws Exception {
        FakeManager m = new FakeManager();
        DeviceSlot<FakeManager.Device> slot = new DeviceSlot<FakeManager.Device>(m);
        for (int round = 0; round < 200; round++) {
            slot.clear();                                              // AndroidMidiHost.open starts with closeDevice()
            DeviceSlot.OpenAttempt<FakeManager.Device> a = new DeviceSlot.OpenAttempt<FakeManager.Device>(m);
            FakeManager.Device d = m.open();
            if (round % 5 == 0) {                                      // the system is slow: the wait ends first, the device comes later
                a.await(1, TimeUnit.MILLISECONDS);
                a.deliver(d);
            } else {
                a.deliver(d);
                FakeManager.Device got = a.await(10, TimeUnit.MILLISECONDS);
                if (round % 3 == 0) { m.close(got); continue; }        // attach failed: the host closes the device
                slot.set(got);
            }
        }
        slot.clear();
        check(m.opened.get() == 200 && m.closed.get() == 200 && m.live.get() == 0,
            "host life: 200 opens, 200 closes, none left (opened=" + m.opened + " closed=" + m.closed + " live=" + m.live + ")");
        check(m.peak.get() <= 1, "host life: never more than one connection at a time (peak=" + m.peak.get() + ")");
    }

    /** MidiInPrep (MIDI In and the companion status link) against the same fake: open, fail, release, repeat. */
    static void prepKeepsNoConnection() throws Exception {
        final FakeManager m = new FakeManager();
        final AtomicInteger portsOpen = new AtomicInteger();
        final MidiInPrep prep = new MidiInPrep(new MidiInPrep.Backend() {
            @Override public Object openDevice(String name) { return name.startsWith("refuse") ? null : m.open(); }
            @Override public Object openPort(Object device) { portsOpen.incrementAndGet(); return "port"; }
            @Override public void connect(Object port, long token) { }
            @Override public void disconnect(Object port) { }
            @Override public void closeQuietly(Object device, Object port) {
                if (port != null) portsOpen.decrementAndGet();
                if (device != null) m.close((FakeManager.Device) device);
            }
        }, 500);
        long token = 0;
        for (int i = 0; i < 40; i++) {
            final CountDownLatch done = new CountDownLatch(1);
            java.util.List<String> names = new java.util.ArrayList<String>();
            names.add(i % 4 == 3 ? "refuse-me" : "in" + i);
            prep.prepare(names, new MidiInPrep.Done() { @Override public void done() { done.countDown(); } });
            done.await(2, TimeUnit.SECONDS);
            if (prep.problemOf(names.get(0)) == null) {
                prep.take(names.get(0), ++token);
                prep.release(token);
            } else {
                prep.releaseIdle();
            }
        }
        prep.releaseAll();
        for (int i = 0; i < 100 && (m.live.get() != 0 || portsOpen.get() != 0); i++) Thread.sleep(20);   // the closes run on their own threads
        check(m.live.get() == 0 && m.opened.get() == m.closed.get(), "MidiInPrep: every opened device was closed (opened=" + m.opened + " closed=" + m.closed + ")");
        check(portsOpen.get() == 0, "MidiInPrep: every opened port was closed (" + portsOpen.get() + " left)");
    }

    static void keeper() {
        MidiInKeeper k = new MidiInKeeper();
        long t = 10_000;
        // MIDI In on, stopped, the device is open: nothing to do
        check(k.onRefresh(true, false, true, true, true, t) == MidiInKeeper.Step.NONE, "keeper: healthy output, no action");
        // the device went away: reconnect, but not twice within 2 s
        check(k.onRefresh(true, false, true, true, false, t) == MidiInKeeper.Step.RECONNECT, "keeper: lost output -> reconnect");
        check(k.onRefresh(false, true, true, true, false, t + 10) == MidiInKeeper.Step.NONE, "keeper: while the switch-on runs nothing more");
        check(k.onRefresh(true, false, true, true, false, t + 500) == MidiInKeeper.Step.NONE, "keeper: not again within the pause");
        check(k.onRefresh(true, false, true, true, false, t + 2100) == MidiInKeeper.Step.RECONNECT, "keeper: second attempt after the pause");
        check(k.onRefresh(true, false, true, true, false, t + 4300) == MidiInKeeper.Step.RECONNECT, "keeper: third attempt");
        check(k.onRefresh(true, false, true, true, false, t + 6500) == MidiInKeeper.Step.GIVE_UP, "keeper: gives up after three, MIDI In is shown off with the reason");
        check(MidiInKeeper.GAVE_UP.contains("Details:") && !MidiInKeeper.GAVE_UP.startsWith("Details"), "keeper: plain sentence first, detail below");
        // recovered: the count starts again
        check(k.onRefresh(true, false, true, true, true, t + 7000) == MidiInKeeper.Step.NONE && k.attempts() == 0, "keeper: a ready output clears the count");
        // a reconnect turns MIDI In off for an instant: the count is kept
        MidiInKeeper k2 = new MidiInKeeper();
        k2.onRefresh(true, false, true, true, false, 100_000);
        k2.onRefresh(false, false, true, true, false, 100_001);            // refresh inside midiInTurnOff
        check(k2.attempts() == 1, "keeper: the count survives the off-and-on of a reconnect");
        // no action when a song plays, when the output is None, or when MIDI In is off
        check(new MidiInKeeper().onRefresh(true, false, false, true, false, 5) == MidiInKeeper.Step.NONE, "keeper: a song is playing, the core handles it");
        check(new MidiInKeeper().onRefresh(true, false, true, false, false, 5) == MidiInKeeper.Step.NONE, "keeper: output None or built-in synth");
        check(new MidiInKeeper().onRefresh(false, false, true, true, false, 5) == MidiInKeeper.Step.NONE, "keeper: MIDI In is off, nothing to keep");
    }

    static void sentences() {
        check(!MidiInPrep.withReason(null, "USB2.0-MIDI (direct USB)").trim().isEmpty(), "sentence: null reason still gives text");
        check(MidiInPrep.withReason("  ", "x").contains("Details:") && !MidiInPrep.withReason("", "x").startsWith("Details"), "sentence: blank reason gives plain text first, details below");
        check(MidiInPrep.withReason("Allow it first.", "x").equals("Allow it first."), "sentence: a real reason is kept as it is");
    }

    public static void main(String[] args) throws Exception {
        slotNeverHoldsTwo();
        lateAnswerIsClosed();
        hostLifeKeepsOneConnection();
        prepKeepsNoConnection();
        keeper();
        sentences();
        System.out.println(failures == 0 ? "RESULT: PASS (" + checks + " checks)" : "RESULT: FAIL (" + failures + " of " + checks + ")");
        System.exit(failures == 0 ? 0 : 1);
    }
}
