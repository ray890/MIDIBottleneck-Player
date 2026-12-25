import org.midibottleneck.core.route.*;
import org.midibottleneck.hosttest.BusyPc;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.util.concurrent.Semaphore;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.locks.LockSupport;

import static org.midibottleneck.hosttest.BusyPc.check;
import static org.midibottleneck.hosttest.BusyPc.timed;

/**
 * a pause of our OWN program (frozen, swapped out, a long stop) must not be read as a USB device that stopped accepting
 * data. The sender's queue is full and send() waits for room; the program is then really suspended from outside (a helper PowerShell
 * calls NtSuspendProcess on this Java process) for longer than the sender's limit. Windows only. A pause that could not be made is
 * NOT RUN (exit 2), never a pass.
 */
public final class UsbPauseHostTest {
    static final int STUCK_MS = 1000;          // as the app uses (UsbMidiRoute.STUCK_MS)
    static final int PAUSE_MS = 2000;

    /** A device that takes a transfer only when the test lets it (a permit). */
    static final class Gate implements UsbTransport {
        final Semaphore permits = new Semaphore(0);
        @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) {
            permits.acquireUninterruptibly();
            return length;
        }
        @Override public void close() { }
    }

    /** The outside hand that suspends and resumes this process; started ahead so that the pause begins at once when asked. */
    static final class Pauser {
        private final Process p;
        private final PrintWriter in;
        private final BufferedReader out;

        Pauser() throws Exception {
            String script = "$ErrorActionPreference='Stop';Add-Type -Namespace Ut -Name Nt -MemberDefinition '[DllImport(\\\"ntdll.dll\\\")] public static extern int NtSuspendProcess(IntPtr h); [DllImport(\\\"ntdll.dll\\\")] public static extern int NtResumeProcess(IntPtr h);';"
                + "$j=Get-Process -Id " + ProcessHandle.current().pid() + ";$h=$j.Handle;'ready';"
                + "while($l=[Console]::In.ReadLine()){if([Ut.Nt]::NtSuspendProcess($h) -ne 0){'failed';continue};try{Start-Sleep -Milliseconds ([int]$l)}finally{[void][Ut.Nt]::NtResumeProcess($h)};'done'}";
            p = new ProcessBuilder("powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script).redirectErrorStream(true).start();
            in = new PrintWriter(p.getOutputStream(), true);
            out = new BufferedReader(new InputStreamReader(p.getInputStream()));
            String l = out.readLine();
            if (!"ready".equals(l)) throw new IllegalStateException("the pausing helper did not start: " + l);
        }

        /** Suspends this process for {@code ms}; returns after it was resumed, with the longest stop a 5 ms ticker saw. */
        long pause(int ms) throws Exception {
            final AtomicLong worst = new AtomicLong();
            Thread tick = new Thread(() -> {
                long t = System.nanoTime();
                while (!Thread.currentThread().isInterrupted()) {
                    try { Thread.sleep(5); } catch (InterruptedException e) { return; }
                    long n = System.nanoTime();
                    worst.accumulateAndGet((n - t) / 1000000L, Math::max);
                    t = n;
                }
            });
            tick.start();
            Thread.sleep(20);
            in.println(ms);
            String l = out.readLine();
            Thread.sleep(20);
            tick.interrupt();
            tick.join();
            if (!"done".equals(l)) throw new IllegalStateException("the pausing helper failed: " + l);
            return worst.get();
        }

        void end() { in.close(); p.destroy(); }
    }

    static final byte[] BURST = new byte[3 * 100];
    static {
        for (int i = 0; i < 100; i++) { BURST[i * 3] = (byte) 0x90; BURST[i * 3 + 1] = 60; BURST[i * 3 + 2] = 100; }
    }

    static UsbMidiSender sender(Gate g) {
        return new UsbMidiSender(g, 0, 32, 1000, 64, STUCK_MS, new UsbMidiSender.Events() {
            @Override public void onFailed(String message) { }
        });
    }

    static Thread sending(final UsbMidiSender s, final boolean[] result) {
        Thread t = new Thread(() -> result[0] = s.send(BURST, 0, BURST.length));
        t.setDaemon(true);
        t.start();
        return t;
    }

    /**
     * What Android (Linux) does by itself after a stop: a timed wait ends at its original time, so it is over as soon as the program runs
     * again. Windows' waits do not count the time the process was suspended (measured: the report came 763 ms after the resume, not at
     * once), so the waiting thread is woken here to look at the clock, which is what makes the case the player would meet on a phone.
     */
    static void lookAtTheClock(Thread t) throws InterruptedException {
        LockSupport.unpark(t);
        Thread.sleep(10);
    }

    /** The program is paused while send() waits for room; the device is fine and takes data right after. */
    static void testPauseIsNotARefusingDevice(Pauser pauser) throws Exception {
        Gate g = new Gate();
        UsbMidiSender s = sender(g);
        boolean[] ok = { false };
        Thread t = sending(s, ok);
        Thread.sleep(200);
        check(t.isAlive() && !s.isFailed(), "send() is waiting for room before the pause");
        long stopped = pauser.pause(PAUSE_MS);
        if (stopped < PAUSE_MS - 100) throw new IllegalStateException("the program was stopped for only " + stopped + " ms");
        lookAtTheClock(t);
        Thread.sleep(100);                      // the device takes data 0.1 s after the program runs again
        g.permits.release(1000);
        t.join(10000);
        check(!t.isAlive() && ok[0], "a " + PAUSE_MS + " ms pause of our program: send() goes on and returns true");
        check(!s.isFailed(), "and no failure is reported: " + s.failure());
        s.close(200);
    }

    /** The device really refuses and the program is paused too: still reported, soon after the program runs again. */
    static void testRefusingDeviceAfterPause(Pauser pauser) throws Exception {
        Gate g = new Gate();
        UsbMidiSender s = sender(g);
        boolean[] ok = { true };
        Thread t = sending(s, ok);
        Thread.sleep(200);
        long stopped = pauser.pause(PAUSE_MS);
        if (stopped < PAUSE_MS - 100) throw new IllegalStateException("the program was stopped for only " + stopped + " ms");
        lookAtTheClock(t);
        long ms = runningUntilEnd(t, 10000);
        check(!t.isAlive() && !ok[0] && s.isFailed() && s.failure().startsWith("The USB MIDI device stopped accepting data."),
            "a device that refuses is reported after a pause too: " + s.failure());
        check(ms < STUCK_MS + 500, "within the limit after the program runs again (" + ms + " ms of running time)");
        g.permits.release(1000);
        s.close(200);
    }

    /** Waits for {@code t} to end; returns how long the program RAN meanwhile (a stop counts as 20 ms at most), so a busy PC cannot fail it. */
    static long runningUntilEnd(Thread t, long maxMs) throws InterruptedException {
        long ran = 0, last = System.nanoTime();
        while (t.isAlive() && ran < maxMs * 1000000L) {
            t.join(5);
            long now = System.nanoTime();
            ran += Math.min(now - last, 20000000L);
            last = now;
        }
        return ran / 1000000L;
    }

    /** No pause: the report comes after the limit, neither sooner nor later. */
    static void testRefusingDeviceTime() throws Exception {
        Gate g = new Gate();
        UsbMidiSender s = sender(g);
        long t0 = System.nanoTime();
        boolean ok = s.send(BURST, 0, BURST.length);
        long ms = (System.nanoTime() - t0) / 1000000L;
        check(!ok && s.isFailed() && s.failure().startsWith("The USB MIDI device stopped accepting data."), "refusing device reported: " + s.failure());
        timed(ms >= STUCK_MS - 20 && ms < STUCK_MS + 100, "a refusing device is reported after " + STUCK_MS + " ms (" + ms + " ms)");
        g.permits.release(1000);
        s.close(200);
    }

    public static void main(String[] args) throws Exception {
        BusyPc.start();
        BusyPc.steady("testRefusingDeviceTime", UsbPauseHostTest::testRefusingDeviceTime);
        try {
            Pauser pauser = new Pauser();
            try {
                testPauseIsNotARefusingDevice(pauser);
                testRefusingDeviceAfterPause(pauser);
            } finally {
                pauser.end();
            }
        } catch (Exception e) {
            System.out.println("NOT RUN: the pause tests: " + e.getMessage());
            BusyPc.summary("UsbPauseHostTest");
            System.exit(BusyPc.failures > 0 ? 1 : 2);
        }
        System.exit(BusyPc.summary("UsbPauseHostTest"));
    }
}
