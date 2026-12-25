package org.midibottleneck.hosttest;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;

/**
 * Keeps wall-clock host tests independent of the PC's own pauses (before that, this class only guessed after a
 * failure whether the PC was busy). The USB sender tests run real threads against a fake device that waits in real time.
 *
 * Two things of the PC, not of the player, made them fail now and then:
 *  - Windows ends a short wait only at its next timer tick, 15.6 ms apart, so a wait of 0.2 ms took 15.6 ms and a sender that paces its
 *    transfers crawled. {@link #start} asks for ticks 1 ms apart for this process (a thread sleeping for a time that is not a multiple of
 *    10 ms does that in Java 17; the option ForceTimeHighResolution, used before, does the opposite: it keeps every wait at 15.6 ms).
 *  - The PC stops the program for a moment. {@link #steady} measures that and repeats a test in which it happened.
 *  - the PC leaves one thread without a processor while the others run, the watching thread too. A test names the threads its
 *    timed checks depend on ({@link #watch}): one that is ready to run and gets no processor time counts as a pause of that length. A
 *    thread that sleeps, waits or is blocked never does, so a missing wake-up or a deadlock stays a FAIL.
 *
 * A test has two kinds of checks. {@link #check}: true however long anything takes (nothing lost, right order); it counts in every
 * run. {@link #timed}: compares with the clock; a failure counts only in a run without a
 * pause (and a pass too, unless a pause could only have made the check fail: {@link #steadyIfFailed}). No limit is wider for a busy PC. What
 * can be counted in transfers or looks instead of seconds is a {@link #check}, because then a real fault is a FAIL on a busy PC too.
 * When {@link #TRIES} runs were all disturbed the timed checks are NOT RUN and the test exits 2, never 0 and never FAIL.
 */
public final class BusyPc {
    /** A pause of this many ms or more disturbs a run. */
    static final long PAUSE_MS = 25;
    /** So does this much time lost in total by the fake device's waits (many short pauses). */
    static final long LOST_MS = 50;
    static final int TRIES = 20;

    public static int checks, failures, notRun, repeats;
    /** After a wait that missed its limit, {@link #within}, {@link #until} and {@link #join} wait on this long, so the checks after them do not fail for the same reason. */
    static final long BACKSTOP_MS = 30000;
    private static volatile long worstNs, lostNs;
    private static long pieceWorstNs, pieceLostNs;
    private static volatile boolean started;
    private static boolean inSteady;
    private static int heldChecks;
    private static final List<String> timedFails = new ArrayList<String>();
    private static int timedCount;

    private BusyPc() { }

    public interface Test { void run() throws Exception; }

    /** Finer timer and the watching thread; call once at the start of main. */
    public static synchronized void start() throws InterruptedException {
        if (started) return;
        started = true;
        daemon(new Runnable() { @Override public void run() { while (true) try { Thread.sleep(3600001L); } catch (InterruptedException e) { return; } } });
        daemon(new Runnable() {
            @Override public void run() {
                while (true) {
                    long t0 = System.nanoTime();
                    try { Thread.sleep(1); } catch (InterruptedException e) { return; }
                    paused(System.nanoTime() - t0 - 1000000L);
                    lookAtWatched();
                }
            }
        });
        Thread.sleep(50);
    }

    private static void daemon(Runnable r) {
        Thread t = new Thread(r);
        t.setDaemon(true);
        t.start();
    }

    /** Per watched thread: when it was first seen ready without progress, its processor time and its number of waits then. */
    private static final java.util.Map<Thread, long[]> watched = new java.util.HashMap<Thread, long[]>();

    /** The timed checks of the running test depend on these threads getting a processor; forgotten when the run ends. */
    public static void watch(Thread... threads) {
        synchronized (watched) { for (Thread t : threads) if (t != null && !watched.containsKey(t)) watched.put(t, new long[] { 0, -1, -1 }); }
    }

    private static void lookAtWatched() {
        synchronized (watched) {
            if (watched.isEmpty()) return;
            final java.lang.management.ThreadMXBean mx = java.lang.management.ManagementFactory.getThreadMXBean();
            for (java.util.Iterator<java.util.Map.Entry<Thread, long[]>> it = watched.entrySet().iterator(); it.hasNext(); ) {
                final java.util.Map.Entry<Thread, long[]> e = it.next();
                final long[] s = e.getValue();
                final long now = System.nanoTime();
                final java.lang.management.ThreadInfo i = mx.getThreadInfo(e.getKey().getId());
                if (i == null) { if (e.getKey().getState() == Thread.State.TERMINATED) it.remove(); continue; }
                final long cpu = mx.getThreadCpuTime(e.getKey().getId()), waits = i.getWaitedCount() + i.getBlockedCount();
                if (i.getThreadState() != Thread.State.RUNNABLE) { s[1] = -1; continue; }
                if (cpu != s[1] || waits != s[2]) { s[0] = now; s[1] = cpu; s[2] = waits; }
                else paused(now - s[0]);
            }
        }
    }

    private static synchronized void paused(long ns) { if (ns > worstNs) worstNs = ns; if (ns > pieceWorstNs) pieceWorstNs = ns; }

    /** The fake device woke {@code ns} after the moment it had to: only the PC can do that. */
    public static synchronized void late(long ns) { paused(ns); lostNs += ns; pieceLostNs += ns; }

    /** Time the fake device lost so far in this run by waking late: the PC's time, not the sender's. */
    public static synchronized long lostNs() { return lostNs; }

    /** For a long measurement made of short pieces: a piece begins. With {@link #pieceCalm} each piece is judged by itself, outside {@link #steady}. */
    public static synchronized void pieceStart() { pieceWorstNs = 0; pieceLostNs = 0; }

    /** Did the PC leave the program alone since {@link #pieceStart}: no pause of 10 ms, less than 15 ms lost in all? */
    public static boolean pieceCalm() throws InterruptedException {
        Thread.sleep(3);   // the watching thread reports a pause that has just ended
        synchronized (BusyPc.class) { return pieceWorstNs < 10000000L && pieceLostNs < 15000000L; }
    }

    /** {@code n} checks could not be made because too few pieces were calm. */
    public static void couldNotRun(int n, String what) { checks += n; notRun += n; System.out.println("NOT RUN: " + what); }

    /** Holds in every run, however slow the PC is. */
    public static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
        if (inSteady) heldChecks++; else checks++;
    }

    /** Compares with the clock: only inside {@link #steady}, see the class comment. */
    public static void timed(boolean ok, String what) {
        if (!inSteady) throw new IllegalStateException("timed check outside steady(): " + what);
        timedCount++;
        if (!ok) timedFails.add(what);
    }

    /** A timed check that {@code latch} opens within {@code ms}. */
    public static void within(CountDownLatch latch, long ms, String what) throws InterruptedException {
        boolean in = latch.await(ms, TimeUnit.MILLISECONDS);
        if (!in) latch.await(BACKSTOP_MS, TimeUnit.MILLISECONDS);
        timed(in, what);
    }

    /** A timed check that {@code done} becomes true within {@code ms} (looked at every 2 ms). */
    public static void until(BooleanSupplier done, long ms, String what) throws InterruptedException {
        long t0 = System.nanoTime();
        while (!done.getAsBoolean() && System.nanoTime() - t0 < ms * 1000000L) Thread.sleep(2);
        boolean in = done.getAsBoolean();
        while (!done.getAsBoolean() && System.nanoTime() - t0 < (ms + BACKSTOP_MS) * 1000000L) Thread.sleep(2);
        timed(in, what);
    }

    /** A timed check that {@code t} ends within {@code ms}. */
    public static void join(Thread t, long ms, String what) throws InterruptedException {
        t.join(ms);
        boolean in = !t.isAlive();
        if (!in) t.join(BACKSTOP_MS);
        timed(in, what);
    }

    /** Runs {@code test}, and again when the PC paused during it, at most {@link #TRIES} times. The first undisturbed run is judged. For checks a pause could make pass wrongly. */
    public static void steady(String name, Test test) throws Exception { steady(name, test, false); }

    /**
     * For a test whose timed checks a pause can only make fail, never pass (upper limits such as "returns within 100 ms", or rates from
     * which {@link #lostNs} was taken out): a run in which all of them hold counts even when the PC paused.
     */
    public static void steadyIfFailed(String name, Test test) throws Exception { steady(name, test, true); }

    private static void steady(String name, Test test, boolean pauseOnlyHurts) throws Exception {
        if (!started) throw new IllegalStateException("BusyPc.start() first");
        for (int n = 1; ; n++) {
            synchronized (BusyPc.class) { worstNs = 0; lostNs = 0; }
            timedFails.clear(); timedCount = 0; heldChecks = 0;
            int f0 = failures;
            inSteady = true;
            try { test.run(); Thread.sleep(3); } finally { inSteady = false; synchronized (watched) { watched.clear(); } }   // 3 ms: the watching thread reports a pause that has just ended
            long worst, lost;
            synchronized (BusyPc.class) { worst = worstNs / 1000000L; lost = lostNs / 1000000L; }
            boolean disturbed = (worst >= PAUSE_MS || lost >= LOST_MS) && !(pauseOnlyHurts && timedFails.isEmpty());
            boolean last = !disturbed || n == TRIES || failures > f0;
            if (last) {
                checks += heldChecks + timedCount;
                if (disturbed && timedCount > 0) { notRun += timedCount; System.out.println("NOT RUN: " + timedCount + " timed checks of " + name + " (run " + n + ": the PC paused the program for " + worst + " ms, " + lost + " ms lost in all)"); }
                else for (String w : timedFails) { failures++; System.out.println("FAIL: " + w); }
                return;
            }
            repeats++;
            System.out.println("info: " + name + " run again, the PC paused the program for " + worst + " ms (" + lost + " ms lost in all)" + (timedFails.isEmpty() ? "" : "; not counted: " + timedFails.get(0)));
        }
    }

    /** Prints the summary line and returns the exit code: 1 a check failed, 2 some could not run, 0 all passed. */
    public static int summary(String name) {
        System.out.println(name + ": " + checks + " checks, " + failures + " failures" + (notRun > 0 ? ", " + notRun + " NOT RUN (the PC paused the program in every run)" : "")
            + (repeats > 0 ? " (" + repeats + " disturbed runs repeated)" : ""));
        return failures > 0 ? 1 : notRun > 0 ? 2 : 0;
    }
}
