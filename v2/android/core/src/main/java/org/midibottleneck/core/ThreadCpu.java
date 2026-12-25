package org.midibottleneck.core;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

/**
 * Processor time of another thread of this process, read from the kernel's per-thread files (design step 5 of
 * internal design notes, "Whole cost on Android": "drawing-thread part = RenderThread CPU
 * time read twice a second from /proc/self/task/&lt;tid&gt;/stat (0 if not found)"). Source: project decision of 12-07 (the project's request list
 * to "should the adaptive drawing rule also count the work of Android's own drawing thread, or only our interface
 * thread?": "1. Yes".
 *
 * Plain Java (no Android classes), so the host tests run it against a folder of made-up files. Nothing here throws: a thread
 * that is not found, a file that cannot be read or a line that does not parse gives -1, which the caller counts as 0.
 *
 * {@link #cpuNs()} is one small read (the thread's stat line); the caller makes it about twice a second. Finding the thread
 * by name reads one small file per thread of the process (a few milliseconds with a hundred threads), so it runs on a short
 * background thread, started by a reading that has no thread yet: at most {@link #MAX_FINDS} times in a row, one reading in
 * {@link #FIND_EVERY} (the drawing thread starts with the first drawn frame, a moment after the screen opens; a phone that
 * hides it is not searched for ever).
 */
public final class ThreadCpu {
    static final int MAX_FINDS = 6, FIND_EVERY = 4;

    private final File taskDir;
    private final String name;
    private final long tickNs;
    private final boolean background;
    private volatile int tid;             // 0 = not known
    private volatile boolean finding;
    private int finds, readingsSinceFind = FIND_EVERY;
    private final byte[] buffer = new byte[512];

    /**
     * @param taskDir the folder of this process's threads ("/proc/self/task")
     * @param name the thread's name as the kernel shows it ("RenderThread")
     * @param ticksPerSecond the kernel's clock ticks per second (sysconf(_SC_CLK_TCK); 100 when unknown)
     * @param background true: look for the thread on a background thread (the app); false: at once (tests)
     */
    public ThreadCpu(File taskDir, String name, long ticksPerSecond, boolean background) {
        this.taskDir = taskDir;
        this.name = name;
        this.tickNs = 1000000000L / (ticksPerSecond > 0 ? ticksPerSecond : 100);
        this.background = background;
    }

    /** The thread's processor time so far in nanoseconds (user plus system), or -1 when it is not found or not readable. */
    public long cpuNs() {
        int t = tid;
        if (t == 0) {
            look();
            t = tid;
            if (t == 0) return -1;
        }
        final long ticks = parseStatTicks(read(new File(taskDir, t + "/stat")));
        if (ticks < 0) { tid = 0; finds = 0; readingsSinceFind = FIND_EVERY; return -1; }   // the thread ended: look again
        return ticks * tickNs;
    }

    /** The thread's id, 0 while not found (for the log). */
    public int tid() { return tid; }

    private void look() {
        if (finding || finds >= MAX_FINDS || ++readingsSinceFind < FIND_EVERY) return;
        readingsSinceFind = 0;
        finds++;
        if (!background) { tid = findThread(taskDir, name); return; }
        finding = true;
        try {
            final Thread th = new Thread(new Runnable() {
                @Override public void run() {
                    try { tid = findThread(taskDir, name); } catch (RuntimeException ignored) { } finally { finding = false; }
                }
            }, "midibn-find-thread");
            th.setDaemon(true);
            th.setPriority(Thread.MIN_PRIORITY);
            th.start();
        } catch (RuntimeException | Error e) {
            finding = false;
        }
    }

    /** The id of the first thread under {@code taskDir} whose name is {@code name}, or 0. */
    public static int findThread(File taskDir, String name) {
        try {
            final String[] ids = taskDir.list();
            if (ids == null) return 0;
            final byte[] buf = new byte[64];
            for (String id : ids) {
                final int n = readInto(new File(taskDir, id + "/comm"), buf);
                if (n <= 0) continue;
                if (new String(buf, 0, n, "ISO-8859-1").trim().equals(name)) {
                    try { return Integer.parseInt(id); } catch (NumberFormatException ignored) { }
                }
            }
        } catch (RuntimeException | IOException ignored) { }
        return 0;
    }

    /**
     * User plus system time in clock ticks from a thread's stat line ("tid (name) S ppid ... utime stime ...": fields 14 and
     * 15, counted after the closing bracket of the name, which may itself hold spaces or brackets), or -1.
     */
    public static long parseStatTicks(String stat) {
        if (stat == null) return -1;
        int p = stat.lastIndexOf(')');
        if (p < 0) return -1;
        final int length = stat.length();
        long user = -1;
        // after the bracket: field 3 (state) is the first; fields 14 and 15 are the 12th and 13th
        for (int field = 3; field <= 15; field++) {
            p++;
            while (p < length && stat.charAt(p) == ' ') p++;
            final int start = p;
            while (p < length && stat.charAt(p) > ' ') p++;
            if (p == start) return -1;
            if (field < 14) continue;
            long v = 0;
            for (int i = start; i < p; i++) {
                final char c = stat.charAt(i);
                if (c < '0' || c > '9' || v > Long.MAX_VALUE / 20) return -1;
                v = v * 10 + (c - '0');
            }
            if (field == 14) user = v; else return user + v;
        }
        return -1;
    }

    private String read(File file) {
        try {
            final int n = readInto(file, buffer);
            return n <= 0 ? null : new String(buffer, 0, n, "ISO-8859-1");
        } catch (RuntimeException | IOException e) {
            return null;
        }
    }

    private static int readInto(File file, byte[] buf) throws IOException {
        FileInputStream in = null;
        try {
            in = new FileInputStream(file);
            int n = 0;
            while (n < buf.length) {
                final int r = in.read(buf, n, buf.length - n);
                if (r <= 0) break;
                n += r;
            }
            return n;
        } catch (IOException | RuntimeException e) {
            return -1;
        } finally {
            if (in != null) try { in.close(); } catch (IOException ignored) { }
        }
    }
}
