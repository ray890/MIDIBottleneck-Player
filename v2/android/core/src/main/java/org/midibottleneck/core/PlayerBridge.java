package org.midibottleneck.core;



/**
 * The player's bridge to the portable core (work item U13). Owns one native PlayerController (the app layer that does
 * all the thinking). The native side is v2/android/core/src/main/cpp/player_jni.cpp.
 *
 * Threading: call everything from the Android main thread, except {@link #onNativeWake()}, which the native engine
 * and loader call from their own threads; it only forwards to {@link WakeListener#onWake()} (which must post to the
 * main thread and call {@link #pump()} there).
 *
 * A refresh is ONE call: {@link #snapshot()} refreshes the controller and fills {@link #n} (numbers, index N_*) and
 * {@link #t} (texts, index T_*) in one native call. Keep the constants in step with player_jni.cpp.
 */
public final class PlayerBridge {
    public interface WakeListener {
        /** Any thread. Ask the main thread to call {@link PlayerBridge#pump()} and refresh the screen. */
        void onWake();
    }

    /**
     * The output devices as the native player sees them: a numbered list of routes, each with its devices. The native
     * side calls this (C++ class JavaCatalog in player_jni.cpp) to list and to open; it never calls it per message,
     * the messages go from C++ straight into the open route. The native device id is (route << 16) | device index.
     * {@link #open} may block for seconds (Android opens devices asynchronously). The methods run on the thread of the
     * caller (the main thread) and must not throw.
     */
    public interface OutputCatalog {
        /** Number of routes, in list order. */
        int routeCount();

        /** Fresh reading of the device names of one route. */
        String[] list(int route);

        /**
         * Opens device {@code index} of {@code route} so that the route's native output is attached for the engine.
         * {@code name} is the name the device had in the list: when the list changed, the device is found again by name.
         * Returns null on success, else a plain sentence.
         */
        String open(int route, int index, String name);

        /** Closes the open device of that route, if any. */
        void close(int route);

        /**
         * Asked by the core on the main thread when playback stopped with an output failure while a device was selected:
         * true = the device was unplugged (not a failing cable), so the core carries on on None without an error message
         * The answer may wait a few hundred milliseconds for the system to report the removal.
         */
        default boolean outputUnplugged() { return false; }
    }

    /**
     * MIDI In (post-2.0): the input devices (android.media.midi output ports of devices). The native side (C++ classes
     * JavaInputCatalog / JavaMidiInput in player_jni.cpp) calls these on the main thread and never per message; a device
     * delivers its raw MIDI bytes by calling {@link #inputData} with the token {@link #open} was given (any thread).
     */
    public interface InputCatalog {
        /** Fresh reading of the names of the input devices. */
        String[] list();

        /** Opens input {@code index} (found again by {@code name} when the list changed). Null on success, else a plain sentence. */
        String open(int index, String name, long token);

        /** Stops the device with that token delivering; no {@link #inputData} call for it may follow once this returns. */
        void close(long token);
    }

    /** Raw MIDI bytes from an input device (any thread): messages, running status and SysEx pieces are cut in native code. */
    public static void inputData(long token, byte[] data, int offset, int count) { if (NativeCore.load() == null) nativeInputData(token, data, offset, count); }

    /** The device with that token went away or failed; {@code message} is a plain sentence. */
    public static void inputLost(long token, String message) { if (NativeCore.load() == null) nativeInputLost(token, message); }

    private static native void nativeInputData(long token, byte[] data, int offset, int count);
    private static native void nativeInputLost(long token, String message);

    // ---- MIDI In choices (the controller owns them; the screen only shows and forwards)
    public boolean liveAvailable() { return handle != 0 && nativeLiveAvailable(handle); }
    /** One entry per input device: "1" or "0" (ticked) followed by the name. */
    public String[] liveItems() { return handle == 0 ? new String[0] : nativeLiveItems(handle); }
    public void liveToggle(int index) { if (handle != 0) nativeLiveToggle(handle, index); }
    public boolean liveOn() { return handle != 0 && nativeLiveOn(handle); }
    public void liveSetOn(boolean on) { if (handle != 0) nativeLiveSetOn(handle, on); }
    /** "Live notes skip the song's queue"; false = MIDI In shares the song's engine. */
    public void setLiveSkipsQueue(boolean skip) { if (handle != 0) nativeSetLiveSkipsQueue(handle, skip); }
    /** The same-device question, or null when input and output are different devices. */
    public String liveFeedback() { return handle == 0 ? null : nativeLiveFeedback(handle); }
    /** {figures line, tooltip}; both empty while MIDI In is off. */
    public String[] liveText() { return handle == 0 ? new String[] { "", "" } : nativeLiveText(handle); }
    private native boolean nativeLiveAvailable(long handle);
    private native String[] nativeLiveItems(long handle);
    private native void nativeLiveToggle(long handle, int index);
    private native boolean nativeLiveOn(long handle);
    private native void nativeLiveSetOn(long handle, boolean on);
    private native void nativeSetLiveSkipsQueue(long handle, boolean skip);
    private native String nativeLiveFeedback(long handle);
    private native String[] nativeLiveText(long handle);

    // ---- numbers (long[]), same order as enum Num in player_jni.cpp
    public static final int N_LOADING = 0, N_LOAD_OVERALL = 1, N_LOAD_STAGE = 2, N_OUTPUT_SELECTED = 3, N_OUTPUT_ENABLED = 4,
            N_QUEUE_CHECKED = 5, N_QUEUE_ENABLED = 6, N_QUEUE_VALUE = 7, N_QUEUE_MIN = 8, N_QUEUE_MAX = 9,
            N_QUEUE_VALUE_ENABLED = 10, N_OVERFLOW_SELECTED = 11, N_OVERFLOW_ENABLED = 12, N_RATE_CHOICE = 13,
            N_RATE_FORWARD = 14, N_PROC_VALUE = 15, N_PROC_MIN = 16, N_PROC_MAX = 17, N_PROC_ENABLED = 18,
            N_PROC_VISIBLE = 19, N_UNIT_VISIBLE = 20, N_DIN_VISIBLE = 21, N_DIN_ENABLED = 22, N_SLIDER_VALUE = 23,
            N_SLIDER_ENABLED = 24, N_PLAY_ENABLED = 25, N_STOP_ENABLED = 26, N_SEEK_ENABLED = 27, N_POSITION_US = 28,
            N_DURATION_US = 29, N_QUEUE_LIMITED = 30, N_VIRTUAL_QUEUE = 31, N_AGE_PRESSURE = 32, N_OCCUPIED = 33,
            N_LIMIT = 34, N_OVERFLOW_PULSE = 35, N_NEEDS_REFRESH = 36, N_HAS_SONG = 37, N_STATE = 38,
            N_ROUTING_AVAILABLE = 39, N_APPLY_QUEUE_CHECKED = 40, N_APPLY_QUEUE_ENABLED = 41, N_QUEUE_AGE_CHECKED = 42,
            N_QUEUE_AGE_ENABLED = 43, N_CHASE_CHECKED = 44, N_CHASE_ENABLED = 45, N_PRESERVE_CHECKED = 46,
            N_PRESERVE_ENABLED = 47, N_PACED_CHECKED = 48, N_PACED_ENABLED = 49, N_SCALE_CHECKED = 50,
            N_SCALE_ENABLED = 51, N_CURRENT_LAG_US = 52, N_TEMPO_VALUE = 53,
            N_QUEUE_COMMON = 54, N_QUEUE_COMMON_DEFAULT = 55, N_PROC_COMMON = 56, N_PROC_COMMON_DEFAULT = 57, N_PROC_DECIMALS = 58,
            N_PACED_ALLOWANCE_US = 59, N_LISTED_SONGS = 60, N_STAT_RESTARTS = 61, N_COUNT = 62;

    // ---- texts (String[]), same order as enum Text in player_jni.cpp
    public static final int T_OPEN = 0, T_FILE = 1, T_FILE_INFO = 2, T_LOAD_STATUS = 3, T_STATE = 4, T_OUTPUT_ITEMS = 5,
            T_OVERFLOW_ITEMS = 6, T_QUEUE_CHECK = 7, T_EVENTS_LABEL = 8, T_OVERFLOW_LABEL = 9, T_RATE_LABEL = 10,
            T_SERVICE_LABEL = 11, T_SERVICE_UNIT = 12, T_PLAY = 13,
            // The statistics cells, with the wording and order of the desktop Analysis window's Playback statistics (state,
            // timeline / output, queue now / maximum, events sent / dropped, output rate, effective speed, lag current /
            // maximum), then the maximum rate (not in the Analysis list; the main window's own cell).
            T_STAT_PLAYBACK = 14, T_STAT_TIMELINE = 15, T_STAT_QUEUE = 16, T_STAT_EVENTS = 17, T_STAT_OUTPUT_RATE = 18,
            T_STAT_SPEED = 19, T_STAT_LAG = 20, T_STAT_MAX_RATE = 21, STAT_CELLS = 8,
            T_PRESSURE = 22, T_PRESSURE_TIP = 23, T_RATE_ITEMS = 24, T_RATE_TIP = 25, T_QUEUE_TIP = 26,
            T_OVERFLOW_TIP = 27, T_SLIDER_TIP = 28, T_PLAY_TIP = 29, T_FILE_TIP = 30, T_NO_SONG = 31, T_TEMPO_READOUT = 32, T_TEMPO_TIP = 33, T_COUNT = 34;
    /** Tempo scale range in percent (the controller clamps to the same limits). */
    public static final int TEMPO_MIN = 10, TEMPO_MAX = 400;

    /** Engine state values in {@code n[N_STATE]}. */
    public static final int STATE_STOPPED = 0, STATE_PLAYING = 1, STATE_PAUSED = 2;

    // ---- action numbers for nativeAction (keep in step with the switch in player_jni.cpp)
    private static final int A_PLAY = 0, A_STOP = 1, A_SEEK_BY = 2, A_SEEK_TO = 3, A_DRAGGING = 4, A_OUTPUT = 5,
            A_RATE = 6, A_QUEUE_CHECK = 7, A_QUEUE_VALUE = 8, A_OVERFLOW = 9, A_PROC_VALUE = 10, A_SLIDER = 11,
            A_DIN = 12, A_RESET_STATS = 13, A_APPLY_QUEUE = 14, A_QUEUE_AGE = 15, A_CHASE = 16, A_PRESERVE = 17,
            A_PACED = 18, A_SCALE_INTERVAL = 19, A_REFRESH_DEVICES = 20, A_TEMPO = 21, A_PACED_ALLOWANCE = 22,
            A_QUEUE_DRAG = 23, A_QUEUE_DRAG_END = 24;

    /**
     * where the time of one UI update goes. {@link #begin} starts an update, each {@link #mark} gives the time since
     * the previous mark (or the start) to a part, {@link #add} gives a part a time measured elsewhere (a part whose name starts
     * with "(" lies inside the others), {@link #end} adds the update to the running mean and maximum. The clock is passed in so
     * the arithmetic can be tested.
     */
    public static final class UpdateParts {
        private final String[] names;
        private final long[] cur, sum, max;
        private long mark, updates;

        public UpdateParts(String... names) {
            this.names = names.clone();
            cur = new long[names.length]; sum = new long[names.length]; max = new long[names.length];
        }
        public void begin(long nowNs) { mark = nowNs; java.util.Arrays.fill(cur, 0); }
        public void mark(int part, long nowNs) { cur[part] += nowNs - mark; mark = nowNs; }
        public void add(int part, long ns) { cur[part] += ns; }
        /** The clock value of the latest {@link #begin} or {@link #mark}. */
        public long markNs() { return mark; }
        public void end() {
            for (int i = 0; i < cur.length; i++) { sum[i] += cur[i]; if (cur[i] > max[i]) max[i] = cur[i]; }
            updates++;
        }
        public void reset() { java.util.Arrays.fill(sum, 0); java.util.Arrays.fill(max, 0); java.util.Arrays.fill(cur, 0); updates = 0; }
        public long updates() { return updates; }
        public long meanNs(int part) { return updates == 0 ? 0 : sum[part] / updates; }
        public long maxNs(int part) { return max[part]; }
        /** "name mean/max" in milliseconds for every part, for the MIDIBN-pace log line. */
        public String summary() {
            StringBuilder b = new StringBuilder("parts per update (ms mean/max):");
            for (int i = 0; i < names.length; i++)
                b.append(i == 0 ? " " : ", ").append(names[i]).append(' ').append(ms(meanNs(i))).append('/').append(ms(max[i]));
            return b.toString();
        }
        private static String ms(long ns) { long h = ns / 10000; return (h / 100) + "." + (h % 100 < 10 ? "0" : "") + (h % 100); }
    }

    /**
     * The adaptive refresh of the live display. Since an earlier change (step 4 of
     * internal design notes) this class is a thin shell: the rule, its numbers and every
     * decision are the shared C++ ones (core/include/midibn/app/display_adapter.h and display_tier.h), reached through three
     * JNI calls ({@link Rule}; player_jni.cpp "the shared display adapter"). Source: project decision of 12-07
     * Before, this was a Java copy of the rule that had drifted (budget 25 % where the shared rule has 50 %, and more).
     *
     * What stays in Java is the measuring and the counters, as before:
     * <ol>
     * <li>One callback is armed at a time and re-armed only after the previous update finished (the update runs inside the
     * callback, on the main thread). Display frames that pass while an update runs are skipped, never queued.</li>
     * <li>The screen's rate is measured from the callback times (smoothed, 7/8 old + 1/8 new) and reported to the shared
     * rule, which rebuilds its ladder when the rate differs by more than 15 %; a gap of 1.5 frames or more is counted as
     * late frames, and when the previous callback ran an update the gap beyond one frame (at most 3 frames, so one stall is
     * not read as a sustained load) is given to the rule as cost of the updates.</li>
     * <li>The time of the update itself (host.refresh()), split into the statistics block and the rest.</li>
     * <li> (design step 5; project decision of 12-07, to "should the adaptive drawing rule also count the
     * work of Android's own drawing thread, or only our interface thread?": "1. Yes"): the cost given to the rule is the
     * whole cost of an update. Interface thread: from the start of the update in the frame callback
     * ({@link #updateStarted}) to an end marker the screen posts at the front of the main queue, which runs right after the
     * frame's measure, layout and draw ({@link #frameDrawn}); measured as the thread's processor time
     * ({@link ThreadTimes#interfaceThreadNs}), because Android's drawing thread can only be measured that way, the two are
     * added against one budget, and time the interface thread spends waiting for the drawing thread or the screen is not
     * work (by the clock it would be counted twice, or step the display down on a phone that is merely waiting for its
     * screen). The clock is used where the phone gives no thread time. Drawing thread: its processor time
     * ({@link ThreadTimes#drawingThreadNs}), read once per half-second window, at the update the rule says closes the
     * window ({@link #STATE_WINDOW}), inside the measured part of that update (so the read itself is counted); a reading
     * that is missing counts 0.</li>
     * </ol>
     * The shared rule decides from that: the ladder (tier 0 the screen's rate, tier 1 half the statistics cells per update,
     * then at most 60, 30, 15, 10 updates per second, kept by an accumulating deadline), the budget by processor count
     * (10 %, 15 %, 50 % with 3 or more), the half-second windows, the steps down and up, and "a new run of live updates
     * starts at the top tier with 3 or more processors". The adapter's options on Android are its defaults (the accumulating
     * deadline, the screen's rate reported by the frontend, the shared new-run rule) with the clock in nanoseconds.
     */
    public static final class RefreshPacing {
        /**
         * The shared rule as this shell sees it. Every call returns the rule's state packed in a long: bits 0-7 the tier,
         * bit 8 statistics in two halves, bit 9 (frame only) an update is to run on this frame, bit 10 (frame only) the
         * update of this frame closes the rule's measuring window, bits 16-31 updates per second at the tier, bits 32-47
         * the budget in thousandths. Keep in step with DisplayPacingShell (core/include/midibn/app/display_pacing_shell.h).
         */
        public interface Rule {
            /** The state now (before the first frame: tier 0, the reported screen's rate). */
            long state();
            /** A new run of live updates starts at {@code nowNs}. */
            long beginRun(long nowNs);
            /** A display frame: {@code overrunNs} is the late-frame cost measured since the last update, {@code screenHz} the measured screen's rate. */
            long frame(long nowNs, long overrunNs, int screenHz);
            /**
             * One update finished: its cost outside and inside the statistics block, the playback worker's current lag, and
             * the drawing thread's processor time since the last update that closed a window (0 on the others).
             */
            long endUpdate(long nowNs, long movingNs, long statisticsNs, long lagUs, long drawingThreadNs);
        }

        /**
         * Where the processor time of the two threads comes from (the screen gives Android's; the host test a made-up one).
         * Both are totals so far in nanoseconds; a negative value means "not known".
         */
        public interface ThreadTimes {
            /** Processor time the calling thread (the interface thread) has used. */
            long interfaceThreadNs();
            /** Processor time Android's drawing thread (RenderThread) has used; one small file read, asked about twice a second. */
            long drawingThreadNs();
        }

        public static final long STATE_HALF = 1L << 8, STATE_RUN = 1L << 9, STATE_WINDOW = 1L << 10;
        public static int stateTier(long state) { return (int) (state & 0xFF); }
        public static int stateRate(long state) { return (int) ((state >>> 16) & 0xFFFF); }
        public static int stateBudgetPermille(long state) { return (int) ((state >>> 32) & 0xFFFF); }

        /** The C++ DisplayAdapter (one per RefreshPacing; freed with it). */
        private static final class NativeRule implements Rule {
            private long handle;
            NativeRule(int processors, int screenHz) { handle = nativePacingCreate(processors, screenHz); }
            @Override public long state() { return nativePacingState(handle); }
            @Override public long beginRun(long nowNs) { return nativePacingBeginRun(handle, nowNs); }
            @Override public long frame(long nowNs, long overrunNs, int screenHz) { return nativePacingFrame(handle, nowNs, overrunNs, screenHz); }
            @Override public long endUpdate(long nowNs, long movingNs, long statisticsNs, long lagUs, long drawingThreadNs) {
                return nativePacingEndUpdate(handle, nowNs, movingNs, statisticsNs, lagUs, drawingThreadNs);
            }
            @Override protected void finalize() throws Throwable {
                try { if (handle != 0) { nativePacingDestroy(handle); handle = 0; } } finally { super.finalize(); }
            }
        }

        private static final long MAX_OVERRUN_FRAMES = 3;

        private final Rule rule;
        private long state;                 // the rule's latest answer (see Rule)
        private long frameNs;
        private long lastFrameNs;
        private boolean lastWasUpdate, newRun;
        private boolean lastCpuTimed;      // the last update's cost was read from the thread's processor time (its draw is already counted; a late frame's overrun is not added again)
        private long pendingOverrunNs;      // measured, not yet given to the rule
        // diagnostics (never shown by default)
        private long framesSeen, updatesRun, capSkipped, lateFrames, tierChanges, refreshNsTotal, refreshNsMax, overrunNsTotal;
        private int maxTier;
        private boolean countersFresh;      // resetCounters ran and no run has begun since
        // the whole cost of an update (see the class comment, item 4)
        private ThreadTimes times;
        private boolean windowEnds;         // the rule's answer to the last frame: its update closes the measuring window
        private boolean updateOpen, callbackClosed;
        private long openWallNs, openCpuNs, openCallbackNs, openStatisticsNs, openFrameNs, openLagUs;
        private long drawingLastNs = -1;    // the drawing thread's total at the last reading; -1 = no usable reading
        // diagnostics of the whole cost
        private long wholeNsTotal, wholeNsMax, drawingNsTotal, drawingReadings, drawingMissing, clockTimed, firstFrameNs, latestFrameNs;
        private long drawingSpanNs, drawingUpdates, drawingMarkNs, drawingMarkUpdates;

        /** The shared rule in the native library. */
        public RefreshPacing(int processors, double displayHz) {
            this(new NativeRule(processors, Math.round((float) usableHz(displayHz))), displayHz);
        }

        /** The same shell over another rule (the host test's fake, which records the calls). */
        public RefreshPacing(Rule rule, double displayHz) {
            this.rule = rule;
            toldHz = usableHz(displayHz);
            frameNs = Math.round(1e9 / toldHz);
            state = rule.state();
        }

        /**
         * the screen's own rate, told again whenever the display changes. The smoothing in onFrame() never follows a jump to
         * another rate: after 120 to 60 Hz every frame counted as a late one (a cost the updates did not have), after 60 to 120 Hz the rate
         * stayed at 60. The same rate again changes nothing.
         */
        public void displayHz(double hz) {
            if (!(hz >= 24 && hz <= 500) || Math.abs(hz - toldHz) < 1) return;
            toldHz = hz;
            frameNs = Math.round(1e9 / hz);
            lastFrameNs = 0;   // the interval across the change belongs to neither rate
        }
        private double toldHz;

        private static double usableHz(double displayHz) { return displayHz >= 24 && displayHz <= 500 ? displayHz : 60; }

        private void took(long newState) {
            final int before = stateTier(state), now = stateTier(newState);
            state = newState;
            if (now != before) { tierChanges++; if (now > maxTier) maxTier = now; }
        }

        /**
         * A new run of live updates (playback or loading started): told to the shared rule on the run's first frame (it needs
         * the frame time). The measuring window starts afresh; with 3 or more processors the run starts at the top tier, with
         * 1 or 2 the tier is kept (the shared rule; before an earlier change Android always kept the tier).
         */
        public void restart() {
            lastFrameNs = 0; lastWasUpdate = false; lastCpuTimed = false; pendingOverrunNs = 0;
            newRun = true;
        }

        /**
         * A display frame arrived ({@code frameTimeNs}, the Choreographer frame time). Returns true when an update is to
         * run on this frame, false when the frame is skipped (the tier's rate cap).
         */
        public boolean onFrame(long frameTimeNs) {
            framesSeen++;
            if (firstFrameNs == 0) firstFrameNs = frameTimeNs;
            latestFrameNs = frameTimeNs;
            if (updateOpen) {   // the end marker of the last update never ran (it runs before the next frame): count what is known
                if (callbackClosed) { lastCpuTimed = false; finish(openCallbackNs, Math.min(openStatisticsNs, openCallbackNs), windowEnds ? readDrawing() : 0); }
                updateOpen = false;
            }
            if (newRun) {
                newRun = false;
                took(rule.beginRun(frameTimeNs));
                // (seen on the Sony 12-07: "tier 2 (highest 3, changes 3)" after Stop then Play): the counters were
                // zeroed while the tier was still the last run's, so "highest" kept that tier and the rule's step back to the
                // top was counted as a change of the new run. The run's counters start from the tier the run starts at.
                if (countersFresh) { countersFresh = false; maxTier = tier(); tierChanges = 0; }
                drawingLastNs = times == null ? -1 : times.drawingThreadNs();   // what the drawing thread did before the run is not the run's
                drawingMarkNs = frameTimeNs;
                drawingMarkUpdates = updatesRun;
            }
            if (lastFrameNs != 0) {
                final long interval = frameTimeNs - lastFrameNs;
                if (interval * 2 > frameNs && interval * 2 < frameNs * 3) {
                    frameNs = (frameNs * 7 + interval) / 8;
                } else if (interval * 2 >= frameNs * 3) {
                    lateFrames += Math.max(0, Math.round((double) interval / frameNs) - 1);
                    // One long stall (a garbage collection, a busy moment of another app) is not a sustained cost of the
                    // updates: each late frame counts at most MAX_OVERRUN_FRAMES frames.
                    if (lastWasUpdate) {
                        final long overrun = Math.min(interval - frameNs, frameNs * MAX_OVERRUN_FRAMES);
                        if (!lastCpuTimed) pendingOverrunNs += overrun;   // a CPU-timed update already counts its whole draw; waiting for the RenderThread or GPU is no cost
                        overrunNsTotal += overrun;
                    }
                }
            }
            lastFrameNs = frameTimeNs;
            final long answer = rule.frame(frameTimeNs, pendingOverrunNs, nativeHz());
            pendingOverrunNs = 0;
            took(answer);
            final boolean run = (answer & STATE_RUN) != 0;
            windowEnds = run && (answer & STATE_WINDOW) != 0;
            if (!run) capSkipped++;
            lastWasUpdate = run;
            return run;
        }

        /** True when the statistics cells are drawn in two halves (tier 1 and up). */
        public boolean halfStatistics() { return (state & STATE_HALF) != 0; }

        public int tier() { return stateTier(state); }

        /** Times per second each statistics cell is redrawn at the current tier (half the updates when the cells are drawn in two halves). */
        public int cellRate() { return halfStatistics() ? tierRate() / 2 : tierRate(); }

        /** Updates per second the current tier delivers on this screen (the shared rule's figure). */
        public int tierRate() { return stateRate(state); }

        /** The screen's rate as measured from the frame times. */
        public int nativeHz() { return (int) Math.round(1e9 / frameNs); }

        /** The rule's budget: the share of one processor the live updates may cost, interface thread and drawing thread together (1.0 with 3 or more processors). */
        public double budget() { return stateBudgetPermille(state) / 1000.0; }

        /**
         * One update finished. {@code movingNs} is everything but the statistics block, {@code statisticsNs} the statistics
         * block, {@code nowNs} the frame time, {@code currentLagUs} the playback worker's current lag.
         */
        public void onUpdateDone(long movingNs, long statisticsNs, long nowNs, long currentLagUs) {
            updateOpen = false;
            lastCpuTimed = false;
            openCallbackNs = movingNs + statisticsNs;
            openFrameNs = nowNs;
            openLagUs = currentLagUs;
            finish(openCallbackNs, statisticsNs, 0);
        }

        /** The source of the two threads' processor time (none: the interface thread is timed by the clock, the drawing thread counts 0). */
        public void setThreadTimes(ThreadTimes times) { this.times = times; drawingLastNs = -1; }

        /**
         * the whole cost, in three calls per update. First: the update starts in the frame callback
         * ({@code wallNs}: System.nanoTime()).
         */
        public void updateStarted(long wallNs) {
            updateOpen = true;
            callbackClosed = false;
            openWallNs = wallNs;
            openCpuNs = times == null ? -1 : times.interfaceThreadNs();
        }

        /**
         * Second: the update's own code (host.refresh()) returned at {@code wallNs}; {@code statisticsNs} is the part it spent
         * in the statistics block, {@code frameTimeNs} the frame time, {@code currentLagUs} the playback worker's current lag.
         * The screen then posts its end marker at the front of the main queue.
         */
        public void callbackDone(long wallNs, long statisticsNs, long frameTimeNs, long currentLagUs) {
            if (!updateOpen) return;
            callbackClosed = true;
            openCallbackNs = Math.max(0, wallNs - openWallNs);
            openStatisticsNs = Math.max(0, statisticsNs);
            openFrameNs = frameTimeNs;
            openLagUs = currentLagUs;
        }

        /**
         * Third: the end marker ran at {@code wallNs}: the frame's measure, layout and draw are over. The whole cost of the
         * update goes to the rule; when this update closes the rule's window, the drawing thread's time since the last
         * window goes with it (read first, so the read is part of the measured cost).
         */
        public void frameDrawn(long wallNs) {
            if (!updateOpen || !callbackClosed) return;
            updateOpen = false;
            long drawing = 0;
            if (windowEnds) drawing = readDrawing();
            final long cpuNow = openCpuNs < 0 || times == null ? -1 : times.interfaceThreadNs();
            long whole;
            if (cpuNow >= openCpuNs && openCpuNs >= 0) { whole = cpuNow - openCpuNs; lastCpuTimed = true; }
            else { whole = Math.max(openCallbackNs, wallNs - openWallNs); clockTimed++; lastCpuTimed = false; }
            finish(whole, Math.min(openStatisticsNs, whole), drawing);
        }

        /** The drawing thread's time since the last reading (0 when unknown); also the summary's bookkeeping. */
        private long readDrawing() {
            long drawing = 0;
            final long total = times == null ? -1 : times.drawingThreadNs();
            drawingReadings++;
            if (total < 0) drawingMissing++;
            else if (drawingLastNs >= 0 && total > drawingLastNs) drawing = total - drawingLastNs;
            drawingLastNs = total;
            // for the summary: the time and the updates the readings cover (the run's last part-window has no reading)
            drawingSpanNs += Math.max(0, openFrameNs - drawingMarkNs);
            drawingUpdates += Math.max(0, updatesRun + 1 - drawingMarkUpdates);
            drawingMarkNs = openFrameNs;
            drawingMarkUpdates = updatesRun + 1;
            return drawing;
        }

        private void finish(long wholeNs, long statisticsNs, long drawingNs) {
            updatesRun++;
            refreshNsTotal += openCallbackNs;
            if (openCallbackNs > refreshNsMax) refreshNsMax = openCallbackNs;
            wholeNsTotal += wholeNs;
            if (wholeNs > wholeNsMax) wholeNsMax = wholeNs;
            drawingNsTotal += drawingNs;
            took(rule.endUpdate(openFrameNs, wholeNs - statisticsNs, statisticsNs, openLagUs, drawingNs));
        }

        /**
         * The whole cost in plain words (added to the end of {@link #summary}, whose older fields keep their place and
         * meaning): the interface thread's time per update including the frame's drawing, the drawing thread's share of a
         * processor, and the two together, which is what the rule compares with its budget.
         */
        private String wholeSummary() {
            final long span = latestFrameNs - firstFrameNs;
            final long mean = updatesRun == 0 ? 0 : wholeNsTotal / updatesRun;
            final long drawingMean = drawingUpdates == 0 ? 0 : drawingNsTotal / drawingUpdates;
            final double interfaceShare = span <= 0 ? 0 : 100.0 * (wholeNsTotal + overrunNsTotal) / span;
            final double drawingShare = drawingSpanNs <= 0 ? 0 : 100.0 * drawingNsTotal / drawingSpanNs;
            final String drawing = drawingReadings == 0 ? "drawing thread not read yet"
                    : drawingMissing == drawingReadings ? "drawing thread not readable (counted 0)"
                    : "drawing thread " + percent(drawingNsTotal, drawingSpanNs) + " % of a processor ("
                            + String.format(java.util.Locale.US, "%.2f", drawingMean / 1e6) + " ms per update, "
                            + (drawingReadings - drawingMissing) + " of " + drawingReadings + " readings)";
            return ", interface thread " + String.format(java.util.Locale.US, "%.2f", mean / 1e6)
                    + " ms per update including drawing (max " + String.format(java.util.Locale.US, "%.2f", wholeNsMax / 1e6)
                    + " ms, " + percent(wholeNsTotal, span) + " % of a processor"
                    + (clockTimed > 0 ? ", " + clockTimed + " timed by the clock" : "") + "), " + drawing
                    + ", whole cost " + Math.round(interfaceShare + drawingShare) + " %";
        }

        private static long percent(long ns, long spanNs) { return spanNs <= 0 ? 0 : Math.round(100.0 * ns / spanNs); }

        /** One line of counters for a debug read-out (frames seen, updates run, frames skipped by the cap, late frames, cost). */
        public String summary() {
            final long mean = updatesRun == 0 ? 0 : refreshNsTotal / updatesRun;
            return "frames " + framesSeen + ", updates " + updatesRun + ", skipped by rate cap " + capSkipped
                    + ", late frames " + lateFrames + ", update cost mean " + String.format(java.util.Locale.US, "%.2f", mean / 1e6)
                    + " ms, max " + String.format(java.util.Locale.US, "%.2f", refreshNsMax / 1e6)
                    + " ms, overrun " + String.format(java.util.Locale.US, "%.0f", overrunNsTotal / 1e6)
                    + " ms, screen " + nativeHz() + " Hz, tier " + tier() + " (highest " + maxTier + ", changes " + tierChanges
                    + "), budget " + String.format(java.util.Locale.US, "%.0f", budget() * 100) + " %" + wholeSummary();
        }

        /** Zeroes the diagnostics (a new file or a manual reset); the tier stays. */
        public void resetCounters() {
            framesSeen = updatesRun = capSkipped = lateFrames = tierChanges = refreshNsTotal = refreshNsMax = overrunNsTotal = 0;
            wholeNsTotal = wholeNsMax = drawingNsTotal = drawingReadings = drawingMissing = clockTimed = firstFrameNs = latestFrameNs = 0;
            drawingSpanNs = drawingUpdates = drawingMarkUpdates = 0;
            drawingMarkNs = lastFrameNs;
            maxTier = tier();
            countersFresh = true;
        }
    }

    // The shared display adapter behind RefreshPacing (player_jni.cpp; the returned long is described at RefreshPacing.Rule).
    private static native long nativePacingCreate(int processors, int screenHz);
    private static native void nativePacingDestroy(long pacing);
    private static native long nativePacingState(long pacing);
    private static native long nativePacingBeginRun(long pacing, long nowNs);
    private static native long nativePacingFrame(long pacing, long nowNs, long overrunNs, int screenHz);
    private static native long nativePacingEndUpdate(long pacing, long nowNs, long movingNs, long statisticsNs, long lagUs, long drawingThreadNs);

    /** The latest snapshot (valid after {@link #snapshot()}). */
    public final long[] n = new long[N_COUNT];
    public final String[] t = new String[T_COUNT];

    private final WakeListener listener;
    private long handle;

    /** Creates the controller. {@code catalog} lists and opens the output devices (null: only "None"). */
    public PlayerBridge(OutputCatalog catalog, WakeListener listener) { this(catalog, null, listener); }

    /** {@code inputs} may be null: then the player offers no MIDI In. */
    public PlayerBridge(OutputCatalog catalog, InputCatalog inputs, WakeListener listener) {
        this.listener = listener;
        String error = NativeCore.load();
        if (error != null) throw new IllegalStateException(error);
        handle = nativeCreate(catalog, inputs);
        for (int i = 0; i < T_COUNT; i++) t[i] = "";
    }

    /** Called by the native code from any thread. */
    @SuppressWarnings("unused")
    private void onNativeWake() {
        if (listener != null) listener.onWake();
    }

    // ---- lifecycle and events
    public void pump() { if (handle != 0) nativePump(handle); }

    /** Stops the engine; false when it could not stop safely (a message is queued). Call before {@link #destroy()}. */
    public boolean shutdown() { return handle == 0 || nativeShutdown(handle); }

    public void destroy() {
        if (handle != 0) { long h = handle; handle = 0; nativeDestroy(h); }
    }

    /**
     * Opens a file by a descriptor from ContentResolver (detach it from its ParcelFileDescriptor first: the bridge owns
     * it from now on and closes it).
     */
    public void openFile(int detachedFd, String displayName) { nativeOpenFile(handle, detachedFd, displayName); }

    public void cancelLoad() { nativeCancelLoad(handle); }

    // ---- the songs to choose from in the loaded file (a zip with several MIDI files, or a MIDI file with several
    // songs). n[N_LISTED_SONGS] is their number, 0 while there is nothing to choose.
    /** "Songs in this zip" or "Songs in this file". */
    public String listedSongsTitle() { return handle == 0 ? "" : nativeListedSongsTitle(handle); }
    /** The songs' names in order; empty when there is no list. */
    public String[] listedSongs() {
        String[] all = handle == 0 ? null : nativeListedSongs(handle);
        return all == null ? new String[0] : java.util.Arrays.copyOfRange(all, 1, all.length);
    }
    /** The loaded one, or -1. */
    public int listedSongIndex() { return handle == 0 ? -1 : nativeListedSongIndex(handle); }
    /** Loads song {@code index} of the list, like opening a file. When {@link #songFileIsStream()}, call {@link #renewSongFile} first. */
    public void openListedSong(int index) { if (handle != 0) nativeOpenListedSong(handle, index); }
    /** True when the loaded file came as a stream, which can be read only once. */
    public boolean songFileIsStream() { return handle != 0 && nativeSongFileIsStream(handle); }
    /** The same file opened again; the bridge owns the detached descriptor from now on. */
    public void renewSongFile(int detachedFd) { nativeRenewSongFile(handle, detachedFd); }

    /** One refresh: refreshes the controller and fills {@link #n} and {@link #t}. */
    private long snapshotNs;   // diagnostics: time the native statistics call took since takeSnapshotNs()
    public void snapshot() {
        if (handle == 0) return;
        final long start = System.nanoTime();
        nativeSnapshot(handle, n, t);
        snapshotNs += System.nanoTime() - start;
    }
    /** The time {@link #snapshot} took since the last call, then cleared (main thread). */
    public long takeSnapshotNs() { long v = snapshotNs; snapshotNs = 0; return v; }

    /** {title, heading, text} when the controller wants a large-file decision, else null. */
    public String[] largeFileDecision() { return nativeLargeFileDecision(handle); }

    public void answerLargeFile(boolean accepted) { nativeAnswerLargeFile(handle, accepted); }

    /** Queued messages as {kind, title, text} triples; kind "0" information, "1" warning, "2" error. */
    public String[] takeMessages() { return nativeTakeMessages(handle); }

    // ---- actions (all go to the controller)
    public void play() { nativeAction(handle, A_PLAY, 0); }
    public void stop() { nativeAction(handle, A_STOP, 0); }
    public void seekByMicros(long delta) { nativeAction(handle, A_SEEK_BY, delta); }
    public void seekToMicros(long target) { nativeAction(handle, A_SEEK_TO, target); }
    public void setTimelineDragging(boolean dragging) { nativeAction(handle, A_DRAGGING, dragging ? 1 : 0); }
    public void selectOutput(int index) { nativeAction(handle, A_OUTPUT, index); }
    public void selectRateChoice(int choice) { nativeAction(handle, A_RATE, choice); }
    public void setQueueLimitChecked(boolean on) { nativeAction(handle, A_QUEUE_CHECK, on ? 1 : 0); }
    public void setQueueValue(long value) { nativeAction(handle, A_QUEUE_VALUE, value); }
    /** a sideways drag's step (a change that restarts playback waits for endQueueDrag) and the drag's end. */
    public void dragQueueValue(long value) { nativeAction(handle, A_QUEUE_DRAG, value); }
    public void endQueueDrag() { nativeAction(handle, A_QUEUE_DRAG_END, 0); }
    public void setOverflow(int index) { nativeAction(handle, A_OVERFLOW, index); }
    public void setProcessingValue(long value) { nativeAction(handle, A_PROC_VALUE, value); }
    public void setSlider(int value) { nativeAction(handle, A_SLIDER, value); }
    /** Tempo scale in percent, 10..400 (100 = as written). Session-only: the player starts at 100 every time. */
    public void setTempoPercent(int percent) { nativeAction(handle, A_TEMPO, percent); }
    public void dinPreset() { nativeAction(handle, A_DIN, 0); }
    public void resetStatistics() { nativeAction(handle, A_RESET_STATS, 0); }
    public void toggleApplyQueueLimitWithoutSlowdown() { nativeAction(handle, A_APPLY_QUEUE, 0); }
    public void toggleQueueAgeLimit() { nativeAction(handle, A_QUEUE_AGE, 0); }
    public void toggleStateChase() { nativeAction(handle, A_CHASE, 0); }
    /**
     * call when the selected output reports that it is ready to take notes (the BASSMIDI companion has
     * loaded its soundfont). The core sends that output the neutral baseline and the chase of the current position:
     * at once while playing, on resume while paused, at the next Play while stopped. Not tied to the "Chase MIDI state"
     * option: a device that has never seen the song's earlier events always gets the right instruments.
     */
    public void outputReady() { if (handle != 0) nativeOutputReady(handle); }
    public void togglePreservePauseSeek() { nativeAction(handle, A_PRESERVE, 0); }
    public void toggleOutputPacedTimeline() { nativeAction(handle, A_PACED, 0); }
    /** the Output-paced timeline allowance in microseconds (0 = None, up to 1,000,000); read back in {@code n[N_PACED_ALLOWANCE_US]}. */
    public void setOutputPacedAllowanceUs(long microseconds) { nativeAction(handle, A_PACED_ALLOWANCE, microseconds); }
    public void toggleScaleNoteIntervalByTraffic() { nativeAction(handle, A_SCALE_INTERVAL, 0); }
    /** Reads the output device list again (stopped only); the file and options stay, a vanished output becomes None with a warning message. */
    public void refreshDevices() { nativeAction(handle, A_REFRESH_DEVICES, 0); }

    // ---- Track routing page. The model behind it is the shared RoutingDialogModel (the desktop Track routing window's);
    // the planner runs on a native worker thread, so the page calls routingPoll() while routingN[R_PENDING] is 1.
    public static final int R_TIER = 0, R_CAPACITY = 1, R_PERCUSSION = 2, R_USABLE_MASK = 3, R_USED_MASK = 4, R_SELECTED = 5,
            R_DEST_ENABLED = 6, R_DEST_INDEX = 7, R_APPLY_ENABLED = 8, R_LOSSY_VISIBLE = 9, R_LOSSY_CHECKED = 10,
            R_ORIGINAL_ENABLED = 11, R_STATUS_ERROR = 12, R_PENDING = 13, R_ROW_COUNT = 14, R_PLAN_SERIAL = 15, R_STALE = 16,
            R_COUNT = 17;
    /** Texts of the page (routingTexts()): index of the first destination item (0 = Automatic suggestion, 1..16 = Output channel N). */
    public static final int RT_INTRO = 0, RT_TIER = 1, RT_PERCUSSION = 4, RT_LANES = 6, RT_PREVIEW = 7, RT_LANE_CAPTION = 8,
            RT_CORRECTION_HELP = 9, RT_CONFIRM = 10, RT_DESTINATION = 11, RT_COUNT = 28;
    /** Fields per lane row in routingRows(): lane, patch, events / notes, destination, status, style digit, patch description. */
    public static final int ROW_FIELDS = 7;
    private static final int S_TIER = 0, S_CAPACITY = 1, S_PERCUSSION = 2, S_USABLE = 3, S_SELECT = 4, S_DESTINATION = 5, S_CONFIRM = 6;

    /** Numbers of the routing page, filled by {@link #routingState()} (index R_*). */
    public final long[] routingN = new long[R_COUNT];
    /** Texts of the routing page: 0 the status line, 1 the plan preview. */
    public final String[] routingT = new String[2];

    /** Opens the page's session for the loaded song (stopped only). False when Track routing is not available now. */
    public boolean routingOpen() { return handle != 0 && nativeRoutingOpen(handle); }
    public boolean routingActive() { return handle != 0 && nativeRoutingActive(handle); }
    public void routingClose() { if (handle != 0) nativeRoutingClose(handle); }
    /** Takes over a finished plan; true when rows and preview changed. */
    public boolean routingPoll() { return handle != 0 && nativeRoutingPoll(handle); }
    public void routingState() { if (handle != 0) nativeRoutingState(handle, routingN, routingT); }
    public String[] routingRows() { return handle == 0 ? new String[0] : nativeRoutingRows(handle); }
    public static String[] routingTexts() { return NativeCore.load() == null ? nativeRoutingTexts() : new String[RT_COUNT]; }
    public void routingSetTier(int index) { nativeRoutingSet(handle, S_TIER, index, 0); }
    public void routingSetCapacity(int value) { nativeRoutingSet(handle, S_CAPACITY, value, 0); }
    public void routingSetPercussion(int index) { nativeRoutingSet(handle, S_PERCUSSION, index, 0); }
    public void routingSetUsable(int channel, boolean usable) { nativeRoutingSet(handle, S_USABLE, channel, usable ? 1 : 0); }
    public void routingSelectRow(int row) { nativeRoutingSet(handle, S_SELECT, row, 0); }
    /** 0 = Automatic suggestion, 1..16 = Output channel 1..16, for the selected lane. */
    public void routingSetDestination(int comboIndex) { nativeRoutingSet(handle, S_DESTINATION, comboIndex, 0); }
    public void routingSetConfirmed(boolean checked) { nativeRoutingSet(handle, S_CONFIRM, checked ? 1 : 0, 0); }
    /** Apply. Null: nothing done (Apply is not enabled); "": applied; else the plain error sentence with "Details:" below. */
    public String routingApply() { return nativeRoutingFinish(handle, false); }
    /** "Use original routing". Same result values as {@link #routingApply()}. */
    public String routingUseOriginal() { return nativeRoutingFinish(handle, true); }

    // ---- routing plain: the redesigned page's plain words (the shared app/routing_plain_view.h, as on
    // Windows and Linux). Every JNI declaration of the redesign is in this block.
    /** routingPlain(): banner state (BANNER_*), headline, text, intro, channels line, tick box text ("" = hidden), the line
     *  above Apply ("" while the tick box shows), 4 filter labels "All (N)"..., then PF_FIELDS texts per fix button. */
    public static final int PT_STATE = 0, PT_HEADLINE = 1, PT_TEXT = 2, PT_INTRO = 3, PT_CHANNELS = 4, PT_CONFIRM = 5,
            PT_APPLY_NOTE = 6, PT_FILTER = 7, PT_COUNT = 11;
    /** Per fix button after PT_COUNT: kind (FIX_*), value (FIX_USE_CHANNELS: the number), label. */
    public static final int PF_KIND = 0, PF_VALUE = 1, PF_LABEL = 2, PF_FIELDS = 3;
    /** Banner states (colour: grey, green, yellow, orange, red, red). */
    public static final int BANNER_CALCULATING = 0, BANNER_FITS_EXACT = 1, BANNER_FITS_CHANGED = 2, BANNER_FITS_LOSSY = 3,
            BANNER_CANNOT_FIT = 4, BANNER_FAILED = 5;
    /** Fix kinds; FIX_OPEN_MORE_CHOICES and FIX_SHOW_PROBLEMS are the page's own (routingFix returns false for them). */
    public static final int FIX_ALLOW_SIMILAR = 0, FIX_FIT_AT_ANY_COST = 1, FIX_OPEN_MORE_CHOICES = 2, FIX_TURN_CHANNEL_10_ON = 3,
            FIX_UNTICK_KEEP_DRUMS = 4, FIX_SHOW_PROBLEMS = 5, FIX_RESET_MANUAL = 6, FIX_USE_CHANNELS = 7;
    /** routingPartRows(): PR_FIELDS texts per row; row i is the model's row i. */
    public static final int PR_PART = 0, PR_INSTRUMENT = 1, PR_INSTRUMENT_TIP = 2, PR_NOTES = 3, PR_NOTES_TIP = 4,
            PR_PLAYS_ON_INDEX = 5, PR_PLAYS_ON = 6, PR_WHAT = 7, PR_WHAT_TIP = 8, PR_STYLE = 9, PR_FILTERS = 10, PR_FIELDS = 11;
    /** Filter bits of PR_FILTERS. */
    public static final int FILTER_CHANGED = 1, FILTER_LEFT_OUT = 2, FILTER_PROBLEM = 4;
    /** routingWords(): the fixed words of the page. */
    public static final int RW_CHANNELS_QUESTION = 0, RW_CHANNELS_LABEL = 1, RW_KEEP_DRUMS = 2, RW_MORE_CHOICES = 3,
            RW_USABLE_LABEL = 4, RW_FIT_QUESTION = 5, RW_FIT_CHOICE = 6, RW_FIT_EXPLANATION = 9, RW_PARTS_HEADING = 12,
            RW_COLUMN = 13, RW_FILTER = 18, RW_DETAILS = 22, RW_APPLY = 23, RW_CANCEL = 24, RW_TURN_OFF = 25,
            RW_TURN_OFF_TIP = 26, RW_PLAYS_ON = 27, RW_COUNT = 44;
    private static final int S_RESET_MANUAL = 7, S_ROW_DESTINATION = 8;

    /** The banner and the lines around it; elapsedSeconds: how long the plan has been calculating (shown while pending). */
    public String[] routingPlain(long elapsedSeconds) { return handle == 0 ? new String[0] : nativeRoutingPlain(handle, elapsedSeconds); }
    public String[] routingPartRows() { return handle == 0 ? new String[0] : nativeRoutingPartRows(handle); }
    public static String[] routingWords() { return NativeCore.load() == null ? nativeRoutingWords() : new String[RW_COUNT]; }
    /** A banner fix button. True when it changed the settings (a new plan starts; poll as usual). */
    public boolean routingFix(int kind, int value) { return handle != 0 && nativeRoutingFix(handle, kind, value); }
    /** A row's "Plays on" choice: 0 = Automatic, 1..16 = Channel N. */
    public void routingSetRowDestination(int row, int comboIndex) { nativeRoutingSet(handle, S_ROW_DESTINATION, row, comboIndex); }
    /** Every hand-set part back to Automatic. */
    public void routingResetManual() { nativeRoutingSet(handle, S_RESET_MANUAL, 0, 0); }

    // ---- Analysis page. The model behind it is the shared AnalysisWindowModel (the desktop Analysis window's); its worker
    // thread calls onAnalysisWake() when it has something, the page then calls analysisRefresh() on the main thread.
    public static final int Y_ATTACHED = 0, Y_ATTACH_REV = 1, Y_TITLE_REV = 2, Y_SUMMARY_REV = 3, Y_INSPECTION_REV = 4,
            Y_BUSY_REV = 5, Y_RESOLUTION_REV = 6, Y_STATIC_REV = 7, Y_STATUS_VISIBLE = 8, Y_PROGRESS_VISIBLE = 9,
            Y_PROGRESS_PERMILLE = 10, Y_CANCEL_VISIBLE = 11, Y_SEEK_ENABLED = 12, Y_CUSTOM_PENDING = 13, Y_FOLLOW = 14,
            Y_STATS_VISIBLE = 15, Y_EVENT_COUNTS = 16, Y_OVERRIDES = 17, Y_RES_SELECTED = 18, Y_NEXT_WAKE = 19,
            Y_NEEDS_DYNAMIC = 20, Y_REPAINT = 21, Y_STALE = 22, Y_CUSTOM_US = 23, Y_COUNT = 24;
    /**
     * Texts of the page, filled by {@link #analysisState()} (index YT_*). YT_INSPECTION is the plain text (for the screen reader);
     * YT_INSPECTION_TABLE is the same facts as table lines: "label" TAB "value" per cell, a note (full-width line) starts with
     * U+0001, every line ends with a line feed, empty when there is no table (see AnalysisInspectionTable).
     */
    public static final int YT_TITLE = 0, YT_INSPECTION = 1, YT_STATUS = 2, YT_RES_TIP = 3, YT_HINT = 4, YT_INSPECTION_TABLE = 5, YT_COUNT = 6;
    /** Fixed texts (analysisTexts()): the custom-resolution prompt (title, label, note, invalid title) and the placeholder. */
    public static final int YF_CUSTOM_TITLE = 0, YF_CUSTOM_LABEL = 1, YF_CUSTOM_NOTE = 2, YF_INVALID_TITLE = 3, YF_PLACEHOLDER = 4,
            YF_COUNT = 5;
    /** Pointer events for {@link #analysisPointer}. */
    public static final int P_DOWN = 0, P_MOVE = 1, P_UP = 2, P_DOUBLE = 3, P_WHEEL = 4, P_LEAVE = 5;
    private static final int Z_CANCEL = 0, Z_RESOLUTION = 1, Z_CANCEL_CUSTOM = 2, Z_FOLLOW = 3, Z_RESET_ZOOM = 4, Z_STATS = 5,
            Z_COUNTS = 6, Z_OVERRIDES = 7, Z_SEEK_PIN = 8;

    /** Measures text in the graph's font: the width in pixels. The native layout (plot rectangle, tick labels) depends on it. */
    public interface TextMeasurer {
        int width(String text);
    }

    /** The worker thread of the Analysis model has a result or a due timer. Any thread: post to the main thread. */
    public interface AnalysisWake {
        void onAnalysisWake();
    }

    private volatile AnalysisWake analysisWake;

    @SuppressWarnings("unused")
    private void onAnalysisWake() {
        AnalysisWake w = analysisWake;
        if (w != null) w.onAnalysisWake();
    }

    public final long[] analysisN = new long[Y_COUNT];
    public final String[] analysisT = new String[YT_COUNT];

    /** Starts the model for the loaded song (or the "No MIDI file" state). Replaces an older session. */
    public boolean analysisOpen(AnalysisWake wake, TextMeasurer measurer, float scale, int textHeight, int width, int height) {
        analysisWake = wake;
        return handle != 0 && nativeAnalysisOpen(handle, measurer, scale, textHeight, width, height);
    }
    public boolean analysisActive() { return handle != 0 && nativeAnalysisActive(handle); }
    public void analysisClose() { analysisWake = null; if (handle != 0) nativeAnalysisClose(handle); }
    public void analysisSetWake(AnalysisWake wake) { analysisWake = wake; }
    /** The graph's view: its font measurer, the scale (device pixels per canonical pixel) and the text height in pixels. */
    public void analysisBindView(TextMeasurer measurer, float scale, int textHeight) {
        if (handle != 0) nativeAnalysisBindView(handle, measurer, scale, textHeight);
    }
    /** The main window refreshed: follow the player, then take finished work and due timers. */
    public void analysisRefresh() { if (handle != 0) nativeAnalysisRefresh(handle); }
    public void analysisState() { if (handle != 0) nativeAnalysisState(handle, analysisN, analysisT); }
    public void analysisSetSize(int width, int height) { if (handle != 0) nativeAnalysisSize(handle, width, height); }
    public void analysisPointer(int kind, int x, int y, int delta) { if (handle != 0) nativeAnalysisPointer(handle, kind, x, y, delta); }
    /** The graph's 16 ms step; true when it must repaint. */
    public boolean analysisDynamicStep() { return handle != 0 && nativeAnalysisStep(handle); }
    /**
     * The graph drawing as numbers: the static frame (changes with data, view, size) or the dynamic frame (markers, pin,
     * hover, tip). Layout of the numbers: see GraphOps; the texts of text items go to {@code texts[0]}.
     */
    public int[] analysisFrame(boolean dynamic, String[][] texts) {
        return handle == 0 ? new int[0] : nativeAnalysisFrame(handle, dynamic, texts);
    }
    public String[] analysisResolutionItems() { return handle == 0 ? new String[0] : nativeAnalysisResolution(handle); }
    /** Pairs of (start, length) UTF-16 offsets of the report's section headings in {@link #analysisRawSummary()}. */
    public int[] analysisHeadings() { return handle == 0 ? new int[0] : nativeAnalysisHeadings(handle); }
    /** The report text as the core made it (line ends CR LF; the offsets of {@link #analysisHeadings()} refer to it). */
    public String analysisRawSummary() { return handle == 0 ? "" : nativeAnalysisRawSummary(handle); }
    public static String[] analysisTexts() { return NativeCore.load() == null ? nativeAnalysisTexts() : new String[YF_COUNT]; }
    /** The graph's hover text at a point: the full Playback statistics over the overlay, else the usage hint (YT_HINT). */
    public String analysisTooltip(int x, int y) { return handle == 0 ? "" : nativeAnalysisTooltip(handle, x, y); }
    public void analysisCancel() { nativeAnalysisAction(handle, Z_CANCEL, 0); }
    public void analysisSelectResolution(int index) { nativeAnalysisAction(handle, Z_RESOLUTION, index); }
    public void analysisCancelCustom() { nativeAnalysisAction(handle, Z_CANCEL_CUSTOM, 0); }
    /** 0 Off, 1 Playback timeline, 2 MIDI output. */
    public void analysisSetFollow(int target) { nativeAnalysisAction(handle, Z_FOLLOW, target); }
    public void analysisResetZoom() { nativeAnalysisAction(handle, Z_RESET_ZOOM, 0); }
    public void analysisSetStatsVisible(boolean on) { nativeAnalysisAction(handle, Z_STATS, on ? 1 : 0); }
    public void analysisSetEventCounts(boolean on) { nativeAnalysisAction(handle, Z_COUNTS, on ? 1 : 0); }
    public void analysisSetOverrides(boolean on) { nativeAnalysisAction(handle, Z_OVERRIDES, on ? 1 : 0); }
    public void analysisSeekToPin() { nativeAnalysisAction(handle, Z_SEEK_PIN, 0); }
    /** The typed interval in milliseconds (decimal text). Null: accepted; else the plain sentence for the dialog. */
    public String analysisApplyCustom(String milliseconds) {
        return handle == 0 ? "No MIDI file is available." : nativeAnalysisCustom(handle, milliseconds);
    }

    private native boolean nativeAnalysisOpen(long handle, TextMeasurer measurer, float scale, int textHeight, int width, int height);
    private native boolean nativeAnalysisActive(long handle);
    private native void nativeAnalysisClose(long handle);
    private native void nativeAnalysisBindView(long handle, TextMeasurer measurer, float scale, int textHeight);
    private native void nativeAnalysisRefresh(long handle);
    private native void nativeAnalysisState(long handle, long[] numbers, String[] texts);
    private native void nativeAnalysisSize(long handle, int width, int height);
    private native void nativeAnalysisPointer(long handle, int kind, int x, int y, int delta);
    private native boolean nativeAnalysisStep(long handle);
    private native int[] nativeAnalysisFrame(long handle, boolean dynamic, String[][] texts);
    private native String[] nativeAnalysisResolution(long handle);
    private native int[] nativeAnalysisHeadings(long handle);
    private native String nativeAnalysisRawSummary(long handle);
    private native String nativeAnalysisTooltip(long handle, int x, int y);
    private native void nativeAnalysisAction(long handle, int what, int value);
    private native String nativeAnalysisCustom(long handle, String milliseconds);
    private static native String[] nativeAnalysisTexts();

    // ---- Channels page. The model behind it is the shared ChannelSession and ChannelGridModel (the desktop Channels window's).
    // The page calls channelsRefresh() when the player refreshed, when the engine completed a request (onChannelsWake) and
    // from a short timer while channelsN[CN_FOLLOW_UP] is 1.
    /** Numbers of the page, filled by {@link #channelsState()} (index CN_*; keep in step with enum ChannelsNum). */
    public static final int CN_DETACHED = 0, CN_VIEW_REV = 1, CN_FOLLOW_UP = 2, CN_HAS_SNAPSHOT = 3, CN_ED_OPEN = 4, CN_ED_CHANNEL = 5,
            CN_ED_COLUMN = 6, CN_ED_FORCED = 7, CN_ED_HISTORICAL = 8, CN_ED_TYPING = 9, CN_ED_BOLD = 10, CN_ED_SCRUBBING = 11,
            CN_ED_MIN = 12, CN_ED_MAX = 13, CN_ED_COARSE_PX = 14, CN_ED_FINE_PX = 15, CN_ED_TOGGLE = 16, CN_ED_VALUE = 17,
            CN_ED_OFFSET = 18, CN_ED_ENABLED = 19, CN_SEL_MASK = 20, CN_SEL_PARTIAL = 21, CN_SONG_ON = 22, CN_COUNT = 23;
    /** Texts of the page (index CT_*; enum ChannelsText). */
    public static final int CT_TITLE = 0, CT_DETACHED = 1, CT_ED_FLAT = 2, CT_ED_TOOLTIP = 3, CT_ED_ERROR = 4, CT_ED_TYPING = 5,
            CT_ED_CELL_TIP = 6, CT_COUNT = 7;
    /** Editor operations of {@link #channelsEditor} (enum ChannelsEditorOp). */
    public static final int ED_SCRUB_DOWN = 0, ED_SCRUB_MOVE = 1, ED_SCRUB_UP = 2, ED_STEP = 3, ED_BEGIN_TYPING = 4, ED_COMMIT = 5,
            ED_ABANDON = 6, ED_ADJUST = 7, ED_AUTO = 8, ED_CLOSE = 9;
    /** Keys of {@link #channelsNavigate} (enum ChannelNavKey of the shared code). */
    public static final int NAV_LEFT = 0, NAV_RIGHT = 1, NAV_UP = 2, NAV_DOWN = 3, NAV_HOME = 4, NAV_END = 5, NAV_CTRL_HOME = 6,
            NAV_CTRL_END = 7, NAV_PAGE_UP = 8, NAV_PAGE_DOWN = 9;
    /** Fields per column in {@link #channelsColumns()}: caption, tooltip, canonical width, "1" when the column is an editable attribute. */
    public static final int COLUMN_FIELDS = 4;
    /** Length of the style array of {@link #channelsCells}: 256 cell styles, 16 channel-enabled flags, 16 changed-cell masks. */
    public static final int CELL_STYLES = 288;

    /** The engine completed a request of the Channels page. Any thread: post to the main thread. */
    public interface ChannelsWake {
        void onChannelsWake();
    }

    private volatile ChannelsWake channelsWake;

    @SuppressWarnings("unused")
    private void onChannelsWake() {
        ChannelsWake w = channelsWake;
        if (w != null) w.onChannelsWake();
    }

    public final long[] channelsN = new long[CN_COUNT];
    public final String[] channelsT = new String[CT_COUNT];

    /** Starts the page's session for the loaded song (monitoring on). False when no file is loaded. */
    public boolean channelsOpen(ChannelsWake wake) {
        channelsWake = wake;
        return handle != 0 && nativeChannelsOpen(handle);
    }
    public boolean channelsActive() { return handle != 0 && nativeChannelsActive(handle); }
    public void channelsClose() { channelsWake = null; if (handle != 0) nativeChannelsClose(handle); }
    public void channelsSetWake(ChannelsWake wake) { channelsWake = wake; }
    public void channelsRefresh(boolean followUpTick) { if (handle != 0) nativeChannelsRefresh(handle, followUpTick); }
    public void channelsState() { if (handle != 0) nativeChannelsState(handle, channelsN, channelsT); }
    /** Fills {@code styles} (see {@link #CELL_STYLES}) and returns the text of the changed cells at row * 16 + column (null elsewhere). */
    public String[] channelsCells(int[] styles) { return handle == 0 ? new String[256] : nativeChannelsCells(handle, styles); }
    public String channelsCellTooltip(int row, int column) { return handle == 0 ? "" : nativeChannelsCellTooltip(handle, row, column); }
    public static String[] channelsColumns() { return NativeCore.load() == null ? nativeChannelsColumns() : new String[16 * COLUMN_FIELDS]; }
    public static String channelsExplanation() { return NativeCore.load() == null ? nativeChannelsExplanation() : ""; }
    /** Tips and status lines to show, groups of five: kind ("0" tip under a cell, "1" status), channel, column, text, milliseconds. */
    public String[] channelsFeedback() { return handle == 0 ? new String[0] : nativeChannelsFeedback(handle); }
    /** A tap (kind 0) or long press (kind 1) on a cell; true when the editor opened. */
    public boolean channelsCell(int row, int column, int kind) { return handle != 0 && nativeChannelsCell(handle, row, column, kind); }
    /** One operation on the open editor (ED_*); returns an error sentence (empty: none) or, for ED_BEGIN_TYPING and ED_ADJUST, the text. */
    public String channelsEditor(int what, int a, int b, String text) { return handle == 0 ? "" : nativeChannelsEditor(handle, what, a, b, text); }
    /** The cell reached from (row, column) by a key (NAV_*), as row * 16 + column. */
    public static int channelsNavigate(int row, int column, int key, int pageRows) {
        return NativeCore.load() == null ? nativeChannelsNavigate(row, column, key, pageRows) : row * 16 + column;
    }

    /** A tap on a column heading (the Ch heading selects all channels, or clears the selection when all are selected). */
    public void channelsHeader(int column) { if (handle != 0) nativeChannelsHeader(handle, column); }
    /** Clears the selected channels; false when none was selected. */
    public boolean channelsClearSelection() { return handle != 0 && nativeChannelsClearSelection(handle); }
    public void channelsSongValues(boolean on) { if (handle != 0) nativeChannelsSongValues(handle, on); }
    /** a page built again for a running session (rotation, theme switch) takes every cell again, not only the changed ones. */
    public void channelsMarkAllChanged() { if (handle != 0) nativeChannelsMarkAllChanged(handle); }
    /** Names of the built-in presets (index = the number given to {@link #channelsApplyPreset}). */
    public static String[] channelsBuiltinPresets() { return NativeCore.load() == null ? nativeChannelsBuiltinPresets() : new String[0]; }
    /** Applies built-in preset {@code builtin} (0 or more) or, when it is -1, the stored {@code line}; mode 0 releases other forced values first, 1 adds on top. Returns an error sentence (empty: none). */
    public String channelsApplyPreset(int builtin, String line, int mode) { return handle == 0 ? "" : nativeChannelsApplyPreset(handle, builtin, line == null ? "" : line, mode); }
    /** The stored line of the current forced values (the selected channels when some are selected, else all 16). */
    public String channelsCapturePreset(String name) { return handle == 0 ? "" : nativeChannelsCapturePreset(handle, name); }
    /** The name inside a stored preset line; empty when the line is not a well-formed preset. */
    public static String channelsPresetName(String line) { return NativeCore.load() == null ? nativeChannelsPresetName(line) : ""; }
    /** The stored line under another name; empty when the line or the name is unusable. */
    public static String channelsRenamePreset(String line, String name) { return NativeCore.load() == null ? nativeChannelsRenamePreset(line, name) : ""; }
    /** The text of a preset file (what the Windows player's Export writes) for the stored lines. */
    public static String channelsExportPresets(String[] lines) { return NativeCore.load() == null ? nativeChannelsExportPresets(lines) : ""; }
    /** The presets of a preset file text: element 0 is the number of unreadable lines (as text), the others are stored lines. */
    public static String[] channelsImportPresets(String text) { return NativeCore.load() == null ? nativeChannelsImportPresets(text) : new String[] {"0"}; }
    public static String channelsCleanPresetName(String name) { return NativeCore.load() == null ? nativeChannelsCleanPresetName(name) : name; }

    /** What the user changed on a channel (row 0 to 15), or on all of them (-1): forced and adjusted values, Transpose, Velocity; not whether it is off. */
    public int channelsChanges(int row) { return handle == 0 ? 0 : nativeChannelsChanges(handle, row); }
    /** Undoes all that {@link #channelsChanges} counts, on the selected channels too when this one is selected. */
    public void channelsUndoChanges(int row) { if (handle != 0) nativeChannelsUndoChanges(handle, row); }

    // ---- "Adjust channels" (channels_adjust.h); in a mask of channels bit 0 is channel 1
    /** What {@link #channelsAdjust} writes for each of the five numbers (Transpose, Scale, Shift, Minimum, Maximum), after numbers[0]. */
    public static final int ADJ_MIXED = 0, ADJ_VALUE = 1, ADJ_MIN = 2, ADJ_MAX = 3, ADJ_UNCHANGED = 4, ADJ_FIELDS = 5;
    public static final int ADJ_VALUES = 6, ADJ_NUMBERS = 5;
    /** numbers[0]: 1 when they can be changed now; then ADJ_FIELDS per number. The result: their texts, empty while the channels differ. */
    public String[] channelsAdjust(int channels, int value, int[] numbers) {
        if (handle != 0) return nativeChannelsAdjust(handle, channels, value, numbers);
        numbers[0] = 0;
        return new String[] { "", "", "", "", "" };
    }
    /** Sets one number on exactly these channels, heard at once; an error sentence or empty. */
    public String channelsAdjustSet(int channels, int value, int number, int n) { return handle == 0 ? "" : nativeChannelsAdjustSet(handle, channels, value, number, n); }
    /** As typed; a text that is no number within the limits changes nothing and gives the sentence that says so. */
    public String channelsAdjustType(int channels, int value, int number, String text) { return handle == 0 ? "" : nativeChannelsAdjustType(handle, channels, value, number, text); }
    /** The common values of one number: value and label in turn. */
    public String[] channelsAdjustCommon(int channels, int value, int number) { return handle == 0 ? new String[0] : nativeChannelsAdjustCommon(handle, channels, value, number); }
    /** The names of the ADJ_VALUES values, then of the ADJ_NUMBERS numbers. */
    public static String[] channelsAdjustNames() { return NativeCore.load() == null ? nativeChannelsAdjustNames() : new String[0]; }
    /** The value a column of the table shows, or -1. */
    public static int channelsAdjustColumn(int column) { return NativeCore.load() == null ? nativeChannelsAdjustColumn(column) : -1; }

    private native int nativeChannelsChanges(long handle, int row);
    private native void nativeChannelsUndoChanges(long handle, int row);
    private native String[] nativeChannelsAdjust(long handle, int channels, int value, int[] numbers);
    private native String nativeChannelsAdjustSet(long handle, int channels, int value, int number, int n);
    private native String nativeChannelsAdjustType(long handle, int channels, int value, int number, String text);
    private native String[] nativeChannelsAdjustCommon(long handle, int channels, int value, int number);
    private static native String[] nativeChannelsAdjustNames();
    private static native int nativeChannelsAdjustColumn(int column);
    private native void nativeChannelsHeader(long handle, int column);
    private native boolean nativeChannelsClearSelection(long handle);
    private native void nativeChannelsSongValues(long handle, boolean on);
    private native void nativeChannelsMarkAllChanged(long handle);
    private static native String[] nativeChannelsBuiltinPresets();
    private native String nativeChannelsApplyPreset(long handle, int builtin, String line, int mode);
    private native String nativeChannelsCapturePreset(long handle, String name);
    private static native String nativeChannelsPresetName(String line);
    private static native String nativeChannelsRenamePreset(String line, String name);
    private static native String nativeChannelsExportPresets(String[] lines);
    private static native String[] nativeChannelsImportPresets(String text);
    private static native String nativeChannelsCleanPresetName(String name);
    private native boolean nativeChannelsOpen(long handle);
    private native boolean nativeChannelsActive(long handle);
    private native void nativeChannelsClose(long handle);
    private native void nativeChannelsRefresh(long handle, boolean followUp);
    private native void nativeChannelsState(long handle, long[] numbers, String[] texts);
    private native String[] nativeChannelsCells(long handle, int[] styles);
    private native String nativeChannelsCellTooltip(long handle, int row, int column);
    private static native String[] nativeChannelsColumns();
    private static native String nativeChannelsExplanation();
    private native String[] nativeChannelsFeedback(long handle);
    private native boolean nativeChannelsCell(long handle, int row, int column, int kind);
    private native String nativeChannelsEditor(long handle, int what, int a, int b, String text);
    private static native int nativeChannelsNavigate(int row, int column, int key, int pageRows);

    // ---- Help (static)
    public static int helpTopicCount() { return NativeCore.load() == null ? nativeHelpTopicCount() : 0; }
    public static String helpTitle(int topic) { return NativeCore.load() == null ? nativeHelpTitle(topic) : ""; }
    /** The shared Help markup of one topic (see core/include/midibn/app/help_text.h). */
    public static String helpText(int topic) { return NativeCore.load() == null ? nativeHelpText(topic) : ""; }

    private native boolean nativeRoutingOpen(long handle);
    private native boolean nativeRoutingActive(long handle);
    private native void nativeRoutingClose(long handle);
    private native boolean nativeRoutingPoll(long handle);
    private native void nativeRoutingSet(long handle, int what, int a, int b);
    private native void nativeRoutingState(long handle, long[] numbers, String[] texts);
    private native String[] nativeRoutingRows(long handle);
    private native String nativeRoutingFinish(long handle, boolean useOriginal);
    private static native String[] nativeRoutingTexts();
    private native String[] nativeRoutingPlain(long handle, long elapsedSeconds);
    private native String[] nativeRoutingPartRows(long handle);
    private native boolean nativeRoutingFix(long handle, int kind, int value);
    private static native String[] nativeRoutingWords();
    private native long nativeCreate(OutputCatalog catalog, InputCatalog inputs);
    private native void nativeDestroy(long handle);
    private native boolean nativeShutdown(long handle);
    private native void nativeOutputReady(long handle);
    private native void nativePump(long handle);
    private native void nativeOpenFile(long handle, int fd, String name);
    private native void nativeCancelLoad(long handle);
    private native String[] nativeListedSongs(long handle);
    private native String nativeListedSongsTitle(long handle);
    private native int nativeListedSongIndex(long handle);
    private native void nativeOpenListedSong(long handle, int index);
    private native boolean nativeSongFileIsStream(long handle);
    private native void nativeRenewSongFile(long handle, int fd);
    private native String[] nativeLargeFileDecision(long handle);
    private native void nativeAnswerLargeFile(long handle, boolean accepted);
    private native String[] nativeTakeMessages(long handle);
    private native void nativeAction(long handle, int action, long argument);
    private native void nativeSnapshot(long handle, long[] numbers, String[] texts);
    private static native int nativeHelpTopicCount();
    private static native String nativeHelpTitle(int topic);
    private static native String nativeHelpText(int topic);
}
