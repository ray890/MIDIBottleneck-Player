package org.midibottleneck.player;

import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.SystemClock;
import android.util.Log;
import android.view.Choreographer;

import org.midibottleneck.core.PlayerBridge;

/**
 * A screen beside the main screen (Channels, Analysis, the playback bar's pages: FM settings, the synth settings, Track
 * routing) under the shared drawing rule. step 6 of adaptdraw-design-1207.md.
 *
 * Source: project decision of 12-07, and "We are always supposed to use a shared adaptive drawing mechanism for UI elements
 * throughout MIDIBottleneck."
 *
 * While the screen shows movement it is refreshed once per display frame, and less often when that costs too much: the
 * frames go through the ONE pacer of the process (PlayerHost.pacer, the same PlayerBridge.RefreshPacing object the main
 * screen uses; only one screen is in front at a time), which gives the whole cost of each update (this callback, then
 * the frame's measure, layout and draw up to the end marker, and Android's drawing thread) to the shared adapter and
 * skips frames by the tier's rate. One frame callback is armed at a time, armed again after the update. A screen that
 * shows nothing moving rests: no frame callback; it is started again by an event ({@link #follow}) or, where the screen
 * had a timer for that before, by its slow look every {@code restMs}. A screen that is not in front is not drawn.
 */
final class LiveFrames {
    /** One refresh of the screen's live figures; true while the screen shows movement (it keeps following the display). */
    interface Screen { boolean update(); }

    private final PlayerHost host;
    private final String name;
    private final long restMs;
    private final Screen screen;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean on, armed, inUpdate, active, restPosted;
    private PlayerBridge.RefreshPacing pacer;
    // the latest run, for the log line and the device test
    private long runStartMs, runFrames, runUpdates;

    /** {@code restMs}: the slow look while resting (0: none, the screen calls {@link #follow} on its events). */
    LiveFrames(PlayerHost host, String name, long restMs, Screen screen) {
        this.host = host;
        this.name = name;
        this.restMs = restMs;
        this.screen = screen;
    }

    /** The screen came to the front (onResume). It starts by following the display; the first update tells whether it stays. */
    void start() {
        pacer = host.pacer();
        on = true;
        follow();
    }

    /** The screen left the front (onPause): nothing is drawn or looked at any more. */
    void stop() {
        on = false;
        Choreographer.getInstance().removeFrameCallback(frame);
        handler.removeCallbacks(restLook);
        armed = false;
        restPosted = false;
        endRun();
    }

    boolean running() { return on; }

    /** Something moves now (playing started, a request is settling): follow the display. Does nothing while already following. */
    void follow() {
        if (!on || armed || inUpdate) return;
        if (restPosted) { handler.removeCallbacks(restLook); restPosted = false; }
        if (!active) {
            active = true;
            pacer.restart();
            pacer.resetCounters();
            runStartMs = SystemClock.uptimeMillis();
            runFrames = 0;
            runUpdates = 0;
        }
        armed = true;
        Choreographer.getInstance().postFrameCallback(frame);
    }

    private final Choreographer.FrameCallback frame = new Choreographer.FrameCallback() {
        @Override public void doFrame(long frameTimeNanos) {
            armed = false;
            if (!on) { endRun(); return; }
            runFrames++;
            boolean keep = true;
            if (pacer.onFrame(frameTimeNanos)) {
                runUpdates++;
                final long start = System.nanoTime();
                pacer.updateStarted(start);
                inUpdate = true;
                try { keep = screen.update(); } finally { inUpdate = false; }
                // The rule gets the whole cost of the update (as on the main screen): the frame's measure, layout
                // and draw run after this callback, and a message at the front of the main queue runs right after them.
                final PlayerBridge b = host.bridge();
                pacer.callbackDone(System.nanoTime(), 0, frameTimeNanos, b == null ? 0 : b.n[PlayerBridge.N_CURRENT_LAG_US]);
                final Message marker = Message.obtain(handler, frameEnd);
                marker.setAsynchronous(true);
                handler.sendMessageAtFrontOfQueue(marker);
            }
            if (!on) { endRun(); return; }   // the update closed the screen
            if (keep) follow(); else rest();
        }
    };

    private final Runnable frameEnd = new Runnable() {
        @Override public void run() { if (pacer != null) pacer.frameDrawn(System.nanoTime()); }
    };

    private void rest() {
        endRun();
        if (restMs <= 0 || restPosted) return;
        restPosted = true;
        handler.postDelayed(restLook, restMs);
    }

    /** The slow look of a resting screen: it shows what there is and starts following the display when something moved. */
    private final Runnable restLook = new Runnable() {
        @Override public void run() {
            restPosted = false;
            if (!on || armed) return;
            boolean keep;
            inUpdate = true;
            try { keep = screen.update(); } finally { inUpdate = false; }
            if (!on) return;
            if (keep) follow(); else rest();
        }
    };

    /** The run of display-paced updates ended: one line of counters goes to the log (the device test reads it). */
    private void endRun() {
        if (!active) return;
        active = false;
        final long ms = Math.max(1, SystemClock.uptimeMillis() - runStartMs);
        lastRunLine = name + ": followed the display for " + ms + " ms, " + runFrames + " frames, " + runUpdates + " updates = "
                + (runUpdates * 1000 / ms) + "/s; " + pacer.summary();
        Log.i("MIDIBN-live", lastRunLine);
    }

    /** The log line of the latest finished run of any such screen ("" before the first). */
    static String lastRunLine = "";

    /**
     * The processor time of the interface thread (the calling thread) and of Android's drawing thread, for the whole cost
     * of an update (PlayerBridge.RefreshPacing, item 4). The drawing thread is found by its name, "RenderThread",
     * among this process's own threads and read from its kernel stat line; not found or not readable counts 0.
     */
    static PlayerBridge.RefreshPacing.ThreadTimes threadTimes() {
        long ticks = 100;
        try { ticks = android.system.Os.sysconf(android.system.OsConstants._SC_CLK_TCK); } catch (RuntimeException ignored) { }
        final org.midibottleneck.core.ThreadCpu drawing =
                new org.midibottleneck.core.ThreadCpu(new java.io.File("/proc/self/task"), "RenderThread", ticks, true);
        return new PlayerBridge.RefreshPacing.ThreadTimes() {
            @Override public long interfaceThreadNs() {
                try { return android.os.Debug.threadCpuTimeNanos(); } catch (RuntimeException e) { return -1; }
            }
            @Override public long drawingThreadNs() { return drawing.cpuNs(); }
        };
    }
}
