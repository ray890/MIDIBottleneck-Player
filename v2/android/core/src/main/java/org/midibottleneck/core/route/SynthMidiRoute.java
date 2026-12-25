package org.midibottleneck.core.route;

/**
 * The built-in software synthesizer (Sonivox, Android's own synthesizer; Apache 2.0) as a route with one device,
 * "Built-in synth (Sonivox)". It needs no MIDI hardware and no permission. Like the native route, the Java side only
 * opens and attaches it: the sound is made in C++ (platform/android/synth), which plays through AAudio or OpenSL ES (the "Sound output" setting), and every
 * send below goes to the same C++ output the engine uses (BatchingOutput), so batching, SysEx, reset and panic are the
 * shared code. Works on every build (Android 6 and newer); there is no Android class in this file.
 */
public final class SynthMidiRoute implements MidiRoute {
    /** Name of the one device, as shown in the output list. */
    public static final String DEVICE_NAME = "Built-in synth (Sonivox)";

    private volatile boolean attached;
    private volatile String error;

    @Override public String name() { return "Built-in synthesizer (Sonivox)"; }

    /** A software synth inside the app: listed beside the preferred hardware route, never instead of it. */
    @Override public boolean isHardware() { return false; }

    @Override public boolean isAvailable() { return RouteNative.nativeAvailable(); }

    @Override public String[] listDevices() { return new String[] {DEVICE_NAME}; }

    @Override public RouteDevice[] describeDevices() {
        return new RouteDevice[] {new RouteDevice(0, 0, DEVICE_NAME, "Sonic Network / Android Open Source Project",
            "Sonivox EAS", "Software", 0, "", 1)};
    }

    /** Starts the synthesizer and its audio and attaches it to the engine. Quick, but call it off the UI thread anyway. */
    @Override public String open(int index) {
        close();
        if (index != 0) return fail("No such MIDI device.");
        if (!isAvailable()) return fail("The built-in synthesizer needs the native library, which is not loaded.");
        RouteNative.claim(this);   // closes any other open route: the engine has one output
        error = null;
        String problem = nativeAttach(FmMidiRoute.deferStartWait());   // the same wait as FM
        if (problem != null) {
            RouteNative.release(this);
            return fail(problem);
        }
        attached = true;
        announceSession();   // equalizer apps: the output has started
        return null;
    }

    @Override public void close() {
        if (attached) {
            attached = false;
            RouteNative.detach();   // closes the output: audio stops, the synthesizer is released
            announceSession();      // equalizer apps: the output has stopped
        }
        RouteNative.release(this);
    }

    @Override public boolean isOpen() { return attached; }

    /** Latency and counters of the open synthesizer as one sentence (dropped messages, slow buffers); null when closed. */
    public String status() { return attached && RouteNative.nativeAvailable() ? nativeStatus() : null; }

    private String fail(String text) {
        error = text;
        return text;
    }

    private boolean result(String problem) {
        if (problem == null) return true;
        error = problem;
        return false;
    }

    @Override public boolean sendShort(int packed) { return attached && result(RouteNative.sendShort(packed)); }

    @Override public boolean sendLong(byte[] data, int offset, int length) {
        return attached && result(RouteNative.sendLong(data, offset, length));
    }

    @Override public void beginBatch() { if (attached) RouteNative.beginBatch(); }

    @Override public void endBatch() { if (attached) RouteNative.endBatch(); }

    @Override public void panic() { if (attached) result(RouteNative.panic()); }

    @Override public void discardPending() { if (attached) result(RouteNative.reset()); }

    @Override public String lastError() { return error; }

    // ---- Synth settings --------------------------------------------------------------------------------------------
    // The settings belong to the process, not to this object: they can be changed while the synth is closed and apply when it
    // opens, and while it plays the audio thread applies them before its next buffer (the Java side never calls Sonivox).
    // The player app saves them (SynthRestore). Without the native library the setters do nothing and the getters give the defaults.

    /** Number of reverb presets of Sonivox, and their names (index = the value of {@link #setReverbPreset}). */
    public static final String[] REVERB_PRESETS = {"Large hall", "Hall", "Chamber", "Room"};
    /** Highest volume, in percent (100 is the synth's normal level; above 100 amplifies and may distort). Below 100 the volume
     *  is applied before Sonivox saturates its mix, so a lower volume gives loud passages headroom against clipping. */
    public static final int VOLUME_MAX = 200;

    /** The current settings: volume %, voice limit, reverb on (0/1), reverb preset, reverb amount %, build maximum of voices,
     *  sound buffer (1, 2 or 4), sound output (0 Automatic, 1 AAudio, 2 OpenSL ES), output limiter on (0/1),
     *  output mode (0 default of the output, 1 low delay with effects, 2 lowest delay (no effects); see {@link #setOutputMode}),
     *  stop cut (1 Cut at once, the default; 0 Let notes fade out; see {@link #setStopCut}). */
    public static int[] settings() {
        final long t0 = System.nanoTime();
        int[] values = RouteNative.nativeAvailable() ? nativeGetSettings() : null;
        readNs += System.nanoTime() - t0;
        return values != null && values.length >= 11 ? values : new int[] {100, DEFAULT_VOICES, 0, 1, 85, DEFAULT_VOICES, 1, 0, 0, 0, 1, 0, 0};
    }

    /** Output limiter (default on): when on, loud audio is limited at Sonivox's final 16-bit step instead of clipped. */
    public static void setLimiterOn(boolean on) { if (RouteNative.nativeAvailable()) nativeSetLimiterOn(on); }

    /** "Keep up under heavy load" (on by default): lets the synth cut short, a few at a time, voices that are already fading out when the phone cannot keep up with real time. */
    public static void setOverloadReliefOn(boolean on) { if (RouteNative.nativeAvailable()) nativeSetOverloadReliefOn(on); }

    /** "Stop and jump": true = Cut at once (default; every sounding note ends at once with a 5.8 ms fade, no click), false = Let notes fade out (each note ends with its own release). Read by the audio thread at every block. */
    public static void setStopCut(boolean cut) { if (RouteNative.nativeAvailable()) nativeSetStopCut(cut); }

    /** "Automatic voice limit" (project decision of 12-10; off by default; settings()[16]): while the phone cannot keep up, the voice limit in
     *  force is lowered for a while (the oldest notes end) and raised again slowly, never above the Voice limit; every Stop, jump and
     *  new song starts again from the Voice limit. Read by the audio thread at every block. */
    public static void setAutoVoices(boolean on) { if (RouteNative.nativeAvailable()) nativeSetAutoVoices(on); }

    /** "Automatic" beside Sound buffer (off by default): raises the Sound buffer by itself when the sound keeps breaking up. */
    public static void setAutoBuffer(boolean on) { if (RouteNative.nativeAvailable()) nativeSetAutoBuffer(on); }

    /** Moves when the Sound buffer was raised by itself: settings()[6] then holds the new value to save. */
    public static int autoBufferRaises() { return RouteNative.nativeAvailable() ? nativeAutoBufferRaises() : 0; }

    /** "Faster release fade" (PERFORMANCE; off by default; settings()[12]): released notes fade out 4 times faster. Read by the synth at every audio block. */
    public static void setFastRelease(boolean on) { if (RouteNative.nativeAvailable()) nativeSetFastRelease(on); }
    /** "Catch up evenly when behind" (provisional name; off by default; settings()[13]): the evenly-later catch-up in % per second (0 = off; the box sets 25). Read by the synth at every audio block. */
    public static void setSmoothCatchup(int pct) { if (RouteNative.nativeAvailable()) nativeSetSmoothCatchup(pct); }
    /** "Mono (faster)" and "16,000 Hz (faster, duller)" (provisional names; settings()[14], [15] = what plays):
     *  -1 automatic, 0 off, 1 on. Another Sonivox build restarts the open synth at once (its notes stop). Null on success, else one sentence. */
    public static String setSpeed(int mono, int rate16k) {
        if (!RouteNative.nativeAvailable()) return null;
        final String problem = nativeSetSpeed(mono, rate16k);
        announceSession();   // another build restarts the output, which has a new session: equalizer apps lost the sound
        return problem;
    }
    /** true when the loaded DLS bank must be loaded again for the Sonivox build now chosen (until then the built-in sounds play). */
    public static boolean bankNeedsReload() { return RouteNative.nativeAvailable() && nativeBankNeedsReload(); }

    /** "Voices per key": how many voices one key (channel and note) may use at once. 2 = Sonivox's own limit (default), 1 = a repeated key cuts the previous one, 0 = no limit; clamped to 0..65535. Applied by the synth between audio blocks, for notes that start afterwards. */
    public static void setSameKeyLimit(int limit) { if (RouteNative.nativeAvailable()) nativeSetSameKeyLimit(limit); }

    /** The "Voices per key" in force (0 = no limit, the default, when the native synth is not available). */
    public static int sameKeyLimit() { return RouteNative.nativeAvailable() ? nativeGetSameKeyLimit() : 0; }

    /**
     * (debug builds): the values of the "Test switches (experimental)" screen. Each is -1 (not set in the app: the adb
     * property debug.midibn.* applies, or the default) or the value: waitLimit 0/1 (the old 2, counting the mixing time, is the setting "Keep each audio block on time" now and counts as off here), renderWait 0/1, offs 0/1, stuck 0/1/2, target 30..95,
     * waitFloor 1/2/4/8 (messages every block always lets through under "Keep each audio block on time"; adb property debug.midibn.wait_floor),
     * the Drop modes' dropMixLimit of an earlier change is retired; its rule is the setting "Keep each audio block on time").
     * The synth reads them within about 3 seconds, also during playback.
     */
    public static void setTestSwitches(int waitLimit, int renderWait, int offs, int stuck, int target, int waitFloor) {
        if (RouteNative.nativeAvailable()) nativeSetTestSwitches(waitLimit, renderWait, offs, stuck, target, waitFloor);
    }

    /** "Keep each audio block on time" (with every "When full" choice): each audio block hands messages over only while
     *  the hand-over time so far plus the previous block's measured mixing time still fits in the block. Read by the audio thread at
     *  every block, so it takes effect at once, also while playing. Shown in {@link #eventBuffer()} at position 9. */
    public static void setKeepBlockOnTime(boolean on) { if (RouteNative.nativeAvailable()) nativeSetKeepBlockOnTime(on); }

    /** "Per-block time limit in Wait" (ADVANCED, off by default): with When full = Wait and "Keep each audio block on time" off, each
     *  block stops handing messages over at the Drop choices' time limit; the rest waits for the next block. Read at every block. */
    public static void setWaitBlockLimit(boolean on) { if (RouteNative.nativeAvailable()) nativeSetWaitBlockLimit(on); }

    /** "Cheaper voice cutting when behind" (ADVANCED, on by default): while every voice is busy and the synth is behind, the voice to
     *  cut is chosen by the cheaper rule; off = Sonivox's own rule always. Read at every block. */
    public static void setCheapStealWhenBehind(boolean on) { if (RouteNative.nativeAvailable()) nativeSetCheapStealWhenBehind(on); }

    /** "Voice cutting" (ADVANCED): which sounding note is cut when every voice is busy: 0 Least audible (the default),
     *  1 Sonivox original, 2 Oldest note, 3 Quietest; any other value is held to 0..3. Read at every block. */
    public static void setStealRule(int rule) { if (RouteNative.nativeAvailable()) nativeSetStealRule(rule); }

    // ---- the synth event buffer (the messages wait here before the synth takes them). Take effect at once.
    /** The size range of the event buffer and its default (messages). Sizes 1 and 2 hold one waiting message; size 1 waits in Wait like size 2. */
    public static final int EVBUF_MIN = 1, EVBUF_MAX = Integer.MAX_VALUE, EVBUF_DEFAULT = 4096;   // the native side cuts a size to what the memory allows (warn at 1/8, refuse above 1/4)
    /** When full: the numbers of the native side. The panel lists them as Drop newest events, Drop oldest events (the default), Drop newest notes, Drop oldest notes, Wait so nothing is missed. */
    public static final int FULL_DROP_NEWEST = 0, FULL_WAIT = 1, FULL_DROP_OLDEST = 2, FULL_KEEP_NOTE_OFFS = 3, FULL_DROP_OLDEST_NOTES = 4;
    /** Take events: immediately, once per audio block, steadily (every step). */
    public static final int INTAKE_IMMEDIATELY = 0, INTAKE_PER_BLOCK = 1, INTAKE_STEADY = 2;
    public static final int TIMING_EVEN = 0, TIMING_BURSTS = 1;
    /** Wait limits the panel lists in milliseconds (the default is 2000); "No limit" is stored as 0 and "Custom..." is any value from WAIT_LIMIT_MIN_MS to WAIT_LIMIT_MAX_MS. */
    public static final int[] WAIT_LIMITS_MS = {500, 1000, 2000, 5000, 10000};
    public static final int WAIT_LIMIT_MIN_MS = 50, WAIT_LIMIT_MAX_MS = 10000, WAIT_LIMIT_DEFAULT_MS = 2000;
    public static final int STEP_MIN_US = 500, STEP_MAX_US = 50000, STEP_DEFAULT_US = 1000;
    /** All event buffer choices except the size at once. */
    public static void setEventBufferChoices(int whenFull, int waitLimitMs, int intake, int stepUs, int timing) {
        if (RouteNative.nativeAvailable()) nativeSetEventBufferSettings(whenFull, waitLimitMs, intake, Math.max(STEP_MIN_US, Math.min(STEP_MAX_US, stepUs)), timing);
    }

    /** Messages that can wait for the synth (1 to {@link #EVBUF_MAX}). */
    public static void setEventBufferSize(int size) { if (RouteNative.nativeAvailable()) nativeSetEventBufferSize(Math.max(EVBUF_MIN, Math.min(EVBUF_MAX, size))); }
    /** When the buffer is full: true = wait (the player slows down, nothing is missed), false = drop (the default: keep time, skip and count). */
    public static void setEventBufferWait(boolean wait) { if (RouteNative.nativeAvailable()) nativeSetEventBufferWait(wait); }
    /** Stop: a player thread waiting for room in the event buffer (Wait) is released at once (otherwise only the 2 s limit or closing ends the wait). */
    public static void releaseWaitingSenders() { if (RouteNative.nativeAvailable()) nativeReleaseWaitingSenders(); }
    /** Who empties the buffer: true = the audio thread once per audio buffer, false = a separate event thread (the default). */
    public static void setEventBufferSameThread(boolean same) { if (RouteNative.nativeAvailable()) nativeSetEventBufferSameThread(same); }
    /** Imitate OmniMIDI's timing: the two sides look again about every millisecond instead of waking each other at once (off by default). */
    public static void setEventBufferOmniTiming(boolean on) { if (RouteNative.nativeAvailable()) nativeSetEventBufferOmniTiming(on); }
    /** {size, waits when full (0/1), the audio thread empties it (0/1), OmniMIDI-like timing (0/1)}: the values set now (the defaults without the native library). */
    public static int[] eventBuffer() {
        final long t0 = System.nanoTime();
        int[] v = RouteNative.nativeAvailable() ? nativeGetEventBuffer() : null;
        readNs += System.nanoTime() - t0;
        if (v != null && v.length >= 10) return v;
        if (v != null && v.length == 9) { int[] w = java.util.Arrays.copyOf(v, 10); return w; }   // an older library: keep-block off
        return new int[] {EVBUF_DEFAULT, 0, 0, 0, FULL_DROP_NEWEST, 2000, INTAKE_IMMEDIATELY, STEP_DEFAULT_US, TIMING_EVEN, 0};
    }

    /** The "Sound buffer" choices: the multiple of the normal buffer (index = position in {@link #BUFFER_NAMES}). */
    public static final int[] BUFFER_SCALES = {1, 2, 4};
    public static final String[] BUFFER_NAMES = {"Normal", "Larger", "Largest"};
    /** The "Sound output" choices (index = the value of {@link #setSoundOutput}). */
    public static final String[] OUTPUT_NAMES = {"Automatic", "AAudio", "OpenSL ES"};

    private static final Object BATCH_LOCK = new Object();
    private static int batchDepth;
    private static boolean batchPending;

    /** Runs the changes; however many of them would restart the audio output, it restarts once, after the last. */
    public static void restartOnce(Runnable changes) {
        synchronized (BATCH_LOCK) { batchDepth++; }
        try { changes.run(); }
        finally {
            boolean apply;
            synchronized (BATCH_LOCK) { batchDepth--; apply = batchDepth == 0 && batchPending; if (apply) batchPending = false; }
            if (apply) applyOutputSettings();
        }
    }

    /** Sound buffer: 1 (Normal), 2 (Larger) or 4 (Largest) times the normal buffer. A running synth restarts its audio output. */
    public static void setBufferScale(int scale) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetBufferScale(scale);
        applyOutputSettings();
    }

    /** Sound output: 0 Automatic, 1 AAudio, 2 OpenSL ES. A running synth restarts its audio output. */
    public static void setSoundOutput(int output) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetSoundOutput(output);
        applyOutputSettings();
    }

    /** The "Mode" of the sound output: {@link #MODE_DEFAULT} (the default of the chosen output: with effects on both outputs since 2026-11-17;
     *  before that OpenSL ES had none), {@link #MODE_WITH_EFFECTS} (low delay with effects) or {@link #MODE_NO_EFFECTS}
     *  (lowest delay, no effects). A running synth restarts its audio output. */
    public static final int MODE_DEFAULT = 0, MODE_WITH_EFFECTS = 1, MODE_NO_EFFECTS = 2;
    public static void setOutputMode(int mode) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetOutputMode(mode);
        applyOutputSettings();
    }

    // ---- audio session (equalizer apps) --------------------------------------------------------------------------------
    // An equalizer app attaches to an app's audio through the id of its audio session. The player announces the id when the
    // synth's sound output starts and withdraws it when it stops, by calling the listener; the player app turns that into the
    // two system broadcasts (OPEN_AUDIO_EFFECT_CONTROL_SESSION and CLOSE_...). Only AAudio gives an id (Android 9 and newer);
    // OpenSL ES has no call to read it, so there the id is 0 and nothing is announced.

    /** Told when the session id of the synth's output changes; 0 means none. Called on whatever thread changed the output. */
    public interface SessionListener {
        void audioSessionChanged(int oldSession, int newSession);
    }

    private static final Object OUTPUT_LOCK = new Object();
    private static volatile SessionListener sessionListener;
    private static final SessionAnnouncer ANNOUNCER = new SessionAnnouncer(new SessionAnnouncer.IdSource() {
        @Override public int sessionId() { return nativeSessionId(); }   // (0 after a close: RouteNative.detach has released the target)
    });

    public static void setSessionListener(SessionListener listener) { sessionListener = listener; }

    private static void announceSession() { ANNOUNCER.announce(sessionListener); }

    /**
     * Starts the audio output again with the current "Sound output" and "Sound buffer", when a synth is playing and they differ from
     * what runs (on a short helper thread: starting the output takes a moment). The synthesizer is not reset, so no note is left stuck;
     * the sound pauses for a moment. A failure is kept for {@link #outputProblem()}.
     */
    public static void applyOutputSettings() {
        if (!RouteNative.nativeAvailable()) return;
        synchronized (BATCH_LOCK) { if (batchDepth > 0) { batchPending = true; return; } }   // inside restartOnce: one restart at the end
        Thread t = new Thread(new Runnable() {
            @Override public void run() {
                synchronized (OUTPUT_LOCK) {
                    nativeApplyOutput();   // (a failure is kept by the native side: outputProblem())
                }
                announceSession();
            }
        }, "synth-output");
        t.setDaemon(true);
        t.start();
    }

    /** A sentence when the last restart of the audio output failed (null when it worked or nothing was changed). */
    public static String outputProblem() { return RouteNative.nativeAvailable() ? nativeOutputProblem() : null; }

    /** true when the synth ended in a failed restart: it is not tried again by itself, the output must be opened again. */
    public static boolean outputEnded() { return RouteNative.nativeAvailable() && nativeOutputEnded(); }

    /** such an output counts as lost, so the next Play opens it again (it counted as open, and only another output helped). */
    @Override public boolean isLost() { return attached && outputEnded(); }

    /** A sentence about the audio output now running, e.g. that AAudio could not be started and OpenSL ES is used; null if none. */
    public static String outputNote() { return RouteNative.nativeAvailable() ? nativeOutputNote() : null; }

    /** The audio session id of the output now playing; 0 when none (OpenSL ES, Android 8.1, or the synth is closed). */
    public static int sessionId() { return RouteNative.nativeAvailable() ? nativeSessionId() : 0; }

    /** The most voices this build of the synthesizer can play (the compiled MAX_SYNTH_VOICES, read from native code). */
    public static int maxVoices() { return RouteNative.nativeAvailable() ? nativeMaxVoices() : DEFAULT_VOICES; }

    /** The voice limit the synth starts with (SynthSettings::kDefaultVoices in sonivox_synth.h; DD-648). */
    public static final int DEFAULT_VOICES = 512;

    /** Master volume in percent, 0 (silent) to {@link #VOLUME_MAX}. */
    public static void setVolume(int percent) { if (RouteNative.nativeAvailable()) nativeSetVolume(percent); }

    /** Voice limit (polyphony), 1 up to the build maximum. */
    public static void setVoiceLimit(int voices) { if (RouteNative.nativeAvailable()) nativeSetVoiceLimit(voices); }

    public static void setReverbOn(boolean on) { if (RouteNative.nativeAvailable()) nativeSetReverbOn(on); }

    /** Index into {@link #REVERB_PRESETS}. */
    public static void setReverbPreset(int preset) { if (RouteNative.nativeAvailable()) nativeSetReverbPreset(preset); }

    /** How much reverb is mixed in, 0 to 100 percent. */
    public static void setReverbAmount(int percent) { if (RouteNative.nativeAvailable()) nativeSetReverbAmount(percent); }

    /** Back to the defaults (volume 100 %, 512 voices, reverb off, preset Hall, amount 85 %, Normal sound buffer, Automatic sound output). */
    public static void resetSettings() { if (RouteNative.nativeAvailable()) { nativeResetSettings(); applyOutputSettings(); } }

    /** Status of whichever synth is playing now (any instance); null when the synth is not open. */
    public static String liveStatus() { return RouteNative.nativeAvailable() ? nativeStatus() : null; }

    /**
     * Level meter of the synth that is playing now: {peak in percent of full scale (falls back quickly), number of buffers
     * that had clipped samples so far, number of clipped samples so far}. A sample is clipped when it sits at the 16-bit limit,
     * which is where Sonivox saturates its mix. Null when the synth is not open.
     */
    public static int[] meter() { final long t0 = System.nanoTime(); try { return RouteNative.nativeAvailable() ? nativeMeter() : null; } finally { readNs += System.nanoTime() - t0; } }

    /** Positions in the array {@link #statistics()} returns. Times are microseconds, sizes bytes, {@code STAT_PEAK} 0 to 32768. */
    public static final int STAT_VOICES = 0, STAT_VOICE_LIMIT = 1, STAT_MAX_VOICES = 2, STAT_SAMPLE_RATE = 3, STAT_BUFFER_FRAMES = 4,
            STAT_BUFFER_COUNT = 5, STAT_QUEUE_TENTHS_MS = 6, STAT_RING_CAPACITY = 7, STAT_RING_PENDING = 8, STAT_DROPPED_WRITES = 9,
            STAT_DROPPED_BYTES = 10, STAT_DROPPED_STOPPED = 11, STAT_DISCARDED_BYTES = 12, STAT_BYTES_IN = 13, STAT_BYTES_RENDERED = 14,
            STAT_BLOCKS = 15, STAT_SLOW_BUFFERS = 16, STAT_BUFFERS = 17, STAT_RENDER_US = 18, STAT_MAX_RENDER_US = 19,
            STAT_DRAIN_US = 20, STAT_MAX_DRAIN_US = 21, STAT_MIX_US = 22, STAT_ERRORS = 23, STAT_PEAK = 24, STAT_CLIP_BUFFERS = 25,
            STAT_CLIP_SAMPLES = 26, STAT_CLIP_LEVEL_MILLI = 27, STAT_LIBRARY_VERSION = 28,
            STAT_SINK_KIND = 29,          // 0 unknown, 1 OpenSL ES, 2 AAudio
            STAT_SESSION_ID = 30,         // audio session id of the output (equalizer apps); 0 = none
            STAT_CALLBACK_FRAMES = 31,    // frames the system asks for per callback or buffer; 0 = unknown
            STAT_QUEUE_FRAMES = 32,       // frames queued between the player and the speaker; 0 = unknown
            STAT_UNDERRUNS = 33,          // under-runs the system counted; -1 = this output cannot count them
            STAT_SOUND_OUTPUT = 34,       // the "Sound output" setting in use (0 Automatic, 1 AAudio, 2 OpenSL ES)
            STAT_BUFFER_SCALE = 35,       // the "Sound buffer" in use (1 Normal, 2 Larger, 4 Largest)
            STAT_LIMITER_ON = 36,         // the output limiter is on (0/1)
            STAT_LIMITED_BLOCKS = 37,     // 128-frame blocks in which the limiter held the level down
            STAT_NOTES_STOLEN = 38,       // notes that took over a sounding voice (voice limit reached)
            STAT_NOTES_DROPPED = 39,      // notes that could not start at all
            STAT_DLS_MISSING = 40,        // program changes whose instrument is not in the loaded sound bank (built-in sound used)
            STAT_BANK_FALLBACKS = 41,     // program changes whose bank or variation was missing (the basic sound is used)
            STAT_NO_INSTRUMENT = 42,      // program changes for which no sound exists (program 0 is used)
            STAT_PEAK_VOICES = 43,        // most voices sounding after any block
            STAT_TIMED_EVENTS = 44,       // events are applied at their place in the audio (0/1)
            STAT_EVENT_DELAY_US = 45,     // the fixed delay events get, microseconds
            STAT_LATE_EVENTS = 46,        // events that reached the audio thread more than a block after their place
            STAT_LATE_MAX_US = 47,        // the worst of those, microseconds
            STAT_GOVERNOR_ON = 48,        // the overload relief is part of this synth (0/1)
            STAT_GOVERNOR_ACTIVE = 49,    // the synth is overloaded right now and voices in their release are being shed (0/1)
            STAT_VOICES_SHED = 50,        // voices in their release that were muted early to keep up with real time
            STAT_GOVERNOR_BUFFERS = 51,   // audio buffers during which the overload relief was active
            //
            STAT_DELAY_BUFFERS = 52,      // file playback's fixed delay in use, in audio buffers (0 = none; live MIDI In never waits)
            STAT_NATIVE_RATE = 53,        // the output was asked to run at the phone's own rate, converted from 22,050 Hz (0/1)
            STAT_STREAM_RATE = 54,        // the rate the system stream really runs at, Hz (0 = unknown)
            STAT_LOW_LATENCY = 55,        // the system granted its low-latency path (0/1; AAudio only)
            STAT_OUT_LATENCY_US = 56,     // measured delay from a buffer handed over to the speaker (AAudio timestamp); -1 = not measurable
            STAT_MIDI_IN_NOTES = 57,      // MIDI In notes whose latency was measured (0 = none: the next four are not valid)
            STAT_MIDI_IN_LAST_US = 58,    // measured MIDI In latency of the last note (arrival in the player to the speaker)
            STAT_MIDI_IN_AVERAGE_US = 59,
            STAT_MIDI_IN_BEST_US = 60,
            STAT_MIDI_IN_WORST_US = 61,
            STAT_MIDI_IN_ENGINE_US = 62,  // last note's stages: arrival -> sent by the live engine,
            STAT_MIDI_IN_BLOCK_US = 63,   //   -> the audio callback that played it,
            STAT_MIDI_IN_SPEAKER_US = 64, //   -> the speaker (STAT_OUT_LATENCY_US at that moment)
            // the synth event buffer (times in microseconds)
            STAT_EVBUF_SIZE = 65,         // the size in force (messages)
            STAT_EVBUF_FILL = 66,         // messages waiting now
            STAT_EVBUF_PEAK = 67,         // most messages waiting at once
            STAT_EVBUF_QUEUED = 68,       // messages accepted
            STAT_EVBUF_WAITED = 69,       // of those, how many had to wait (Wait mode)
            STAT_EVBUF_WAIT_US = 70,      // total time the player waited
            STAT_EVBUF_WAIT_MAX_US = 71,  // longest single wait
            STAT_EVBUF_DROPPED = 72,      // refused because the buffer was full (Drop mode)
            STAT_EVBUF_TIMED_OUT = 73,    // refused after waiting the 2 s limit (Wait mode)
            STAT_EVBUF_OTHER = 74,        // refused for another reason (wait cut short by Stop or close, message unusable)
            STAT_EVBUF_DELIVERED = 75,    // handed on to the synth
            STAT_EVBUF_WAIT_MODE = 76,    // 1 = waits when full, 0 = drops
            STAT_EVBUF_SAME_THREAD = 77,  // 1 = the audio thread empties it, 0 = a separate event thread
            STAT_EVBUF_OMNI = 78,         // 1 = hand-over like OmniMIDI (look again about every millisecond)
            //
            STAT_EVBUF_WHEN_FULL = 79,    // 0 drop newest events, 1 wait, 2 drop oldest events, 3 drop newest notes, 4 drop oldest notes
            STAT_EVBUF_WAIT_LIMIT_MS = 80, // 0 = no limit
            STAT_EVBUF_INTAKE = 81,       // 0 immediately, 1 once per audio block, 2 steadily
            STAT_EVBUF_STEP_US = 82,
            STAT_EVBUF_TIMING = 83,       // 0 Even, 1 Bursts
            STAT_EVBUF_DROPPED_OLDEST = 84,
            STAT_EVBUF_KEPT_RELEASES = 85, // note-offs let in through the reserve
            STAT_EVBUF_SYNTH_HOLDS = 86,  // times the synth's own queue was full and the message stayed in the buffer (nothing lost)
            // the synth's own (internal) queue, in messages
            STAT_QUEUE_LIMIT = 87,        // the size in force
            STAT_QUEUE_WANTED = 88,       // the size set; differs from STAT_QUEUE_LIMIT while it is not applied yet (0 = none set)
            STAT_QUEUE_PENDING = 89,      // messages waiting in it now
            STAT_QUEUE_PEAK = 90,         // most messages waiting in it at once
            STAT_QUEUE_DROP_FULL = 91,    // dropped because it was full: all (+0), of which note-ons (+1), of which releases (+2)
            STAT_QUEUE_DROP_OLDEST = 94,  // oldest dropped beyond its size: all, note-ons, releases (same order)
            STAT_QUEUE_DROP_LATE = 97,    // dropped for being too late (the lateness limit): all, note-ons, releases
            STAT_LATE_DROP_MS = 100,      // the lateness limit in force, milliseconds (0 = off)
            //
            STAT_OUTPUT_MODE = 101,       // the "Mode" setting used: 0 default of the output, 1 low delay with effects, 2 lowest delay (no effects)
            STAT_EFFECTS_GRANTED = 102,   // what the system says: 1 effects can apply, 0 skipped, -1 not known
            STAT_DIRECT_LANE = 103,       // AAudio direct (mmap) lane: 1 in use, 0 not, -1 not known
            STAT_OUTPUT_LOST = 104,       // 1 = the system ended the sound output and it is not back yet
            STAT_NO_OUTPUT_DROPS = 105,   // messages dropped in a Drop mode because there was no sound output (not counted as queue full)
            // the experimental render wait (a test switch, not a user setting): how often and how long it held the player
            // (only the status line at the top of the synth tab reads them: "Synth busy")
            STAT_RW_HOLDS = 106,
            STAT_RW_HELD_US = 107,
            // "Why the sound gapped": sound gaps (under-runs of the output) by reason, then the newest reason
            // (0 none yet, 1 slow block, 2 too little prepared, 3 the output ran dry). The Sonivox sound is made inside the output's own
            // callback, so only reasons 1 and 3 occur there.
            STAT_GAPS_SLOW = 108,
            STAT_GAPS_DRY = 109,
            STAT_LAST_GAP_REASON = 110,
            // the longest render call as thousandths of that call's own length (the output may ask for 128 frames per call whatever
            // the Sound buffer, so the longest time alone cannot be compared with one configured buffer)
            STAT_MAX_RENDER_PERMILLE = 111,
            // "Automatic voice limit": the user's own Voice limit (STAT_VOICE_LIMIT is the limit in force, lower while the
            // automatic limit has lowered it), the box on (0/1), and the times it lowered the limit since the synth opened
            STAT_USER_VOICE_LIMIT = 112,
            STAT_AUTO_VOICES_ON = 113,
            STAT_AUTO_VOICE_LOWERED = 114,
            // how late the sound is now (the worst of about the last half second), microseconds
            STAT_LATE_NOW_US = 115,
            STAT_COUNT = 116;

    /** The synth's own queue size in messages (1 to 400,000; 0 = the size the synth was made with). Applied at once, keeping the waiting messages. */
    public static final int QUEUE_MIN = 1, QUEUE_MAX = 400000, QUEUE_DEFAULT = 6000;
    public static void setQueueMessages(int messages) { if (RouteNative.nativeAvailable()) nativeSetQueueMessages(messages <= 0 ? 0 : Math.max(QUEUE_MIN, Math.min(QUEUE_MAX, messages))); }
    /** Prototype, not a user setting: the lateness limit in milliseconds (0 = off) of the Drop modes. */
    public static void setLateDropMs(int ms) { if (RouteNative.nativeAvailable()) nativeSetLateDropMs(Math.max(0, Math.min(10000, ms))); }

    /** File playback's fixed delay in the built-in synth, in audio buffers. Live MIDI In never waits for it. */
    public static final int DELAY_BUFFERS_DEFAULT = 1, DELAY_BUFFERS_MAX = 4;

    /**
     * File playback's fixed delay: 0 (none: each chunk plays at the start of the next buffer, notes may be up to one buffer
     * uneven), 1 (default: one buffer, every note at its exact place) up to {@link #DELAY_BUFFERS_MAX} (more margin for a phone
     * whose audio callbacks come irregularly). A running synth restarts its audio output when the value changes.
     */
    public static void setEventDelayBuffers(int buffers) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetEventDelayBuffers(buffers);
        applyOutputSettings();
    }

    /** P16: the AAudio queue in milliseconds used while playing live (0 = the normal queue of the sound buffer). A running synth restarts its audio output when it changes. */
    public static void setLiveQueueMs(int ms) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetLiveQueueMs(ms);
        applyOutputSettings();
    }

    /** true (default) = keys played on MIDI In skip the song's queue; false = they join it. Applied at once; the audio output is not restarted. */
    public static void setLiveSkipsQueue(boolean skip) {
        if (!RouteNative.nativeAvailable()) return;
        nativeSetLiveSkipsQueue(skip);
    }

    public static int liveQueueMs() { return RouteNative.nativeAvailable() ? nativeLiveQueueMs() : 0; }

    /** The fixed delay in buffers that the next start of the audio output uses. */
    public static int eventDelayBuffers() { final long t0 = System.nanoTime(); try { return RouteNative.nativeAvailable() ? nativeEventDelayBuffers() : DELAY_BUFFERS_DEFAULT; } finally { readNs += System.nanoTime() - t0; } }

    /** Counters and settings of the synth that is playing now (see the STAT_ positions); null when the synth is not open. */
    public static long[] statistics() { final long t0 = System.nanoTime(); try { return RouteNative.nativeAvailable() ? nativeStatistics() : null; } finally { readNs += System.nanoTime() - t0; } }

    private static long readNs;   // diagnostics: time the native reads above took since takeReadNs()
    /** The time the native statistics, meter, settings and event-buffer reads took since the last call, then cleared (diagnostics; the main thread). */
    public static long takeReadNs() { long v = readNs; readNs = 0; return v; }

    /**
     * The tap on the CLIP light: sets the volume so the highest clipped level just fits and starts the clip counters again.
     * Returns the new volume in percent, -1 when nothing had clipped (the counters are cleared, the volume is unchanged), or
     * -2 when the synth is not open. The caller saves the settings ({@code SynthRestore.save}) when it gets a volume back.
     */
    public static int fixClipping() { return RouteNative.nativeAvailable() ? nativeClipFix() : -2; }

    /**
     * the player's statistics reset (Reset statistics, a new playback, a seek): the synth starts its two worst-call
     * figures ({@link #STAT_MAX_RENDER_US}, {@link #STAT_MAX_RENDER_PERMILLE}) again from zero, so they are the worst since
     * then. Nothing else is touched. True when a synth was open and did so.
     */
    public static boolean restartWorstRender() { return RouteNative.nativeAvailable() && nativeRestartWorstRender(); }

    // ---- DLS sound bank ---------------------------------------------------------------------------------------------
    // Not remembered: the bank is held in memory by the native settings and is gone when the app's process ends. Loading reads
    // the file on the calling thread (call it off the UI thread) and hands the finished bank to the audio thread, which
    // installs it before its next buffer; the audio is never paused and Sonivox is never touched from this thread.

    /** Returned by {@link #loadDls} when the descriptor cannot be read at an offset (a pipe): copy the document to a file first. */
    public static final String DLS_NOT_SEEKABLE = "NOT_SEEKABLE";
    /** Largest bank accepted, in bytes (the native loader checks the same limit). */
    public static final long DLS_MAX_BYTES = 192L * 1024 * 1024;

    /**
     * Loads a DLS sound bank from an open, seekable file descriptor (read at offsets; not closed here). Returns null on success,
     * {@link #DLS_NOT_SEEKABLE}, or one plain sentence saying why not (not a DLS file, unsupported, too large); the previously
     * loaded bank stays in use after a failure. {@code displayName} is what {@link #dlsName()} reports.
     */
    public static String loadDls(int fd, String displayName) { return loadDls(fd, displayName, null); }

    /** how to load again the bank that is in use now. Called on the thread that called loadDls, at most once. */
    public interface OldBank {
        /** Loads it with {@link #loadDls(int, String)}; true when that worked. */
        boolean reload();
    }

    /**
     * as {@link #loadDls(int, String)}, but a bank that does not fit whole in memory beside the loaded one is
     * loaded after letting that one go (the built-in sounds play meanwhile). If it still cannot be loaded, {@code old} brings the
     * previous bank back; if that fails too, the built-in sounds stay. The returned text then says which of the two happened.
     * {@code old} null: the loaded bank is never let go first.
     */
    public static String loadDls(int fd, String displayName, OldBank old) {
        if (!RouteNative.nativeAvailable()) return "The built-in synthesizer is not available in this build.";
        return nativeLoadDls(fd, displayName, old);
    }

    /** Back to Sonivox's built-in sounds. */
    public static void useBuiltInSounds() { if (RouteNative.nativeAvailable()) nativeUseBuiltInSounds(); }

    /** plain words about a partial soundfont load (the instruments left out because the whole soundfont did not fit in memory), or null. */
    public static String dlsNotice() { return RouteNative.nativeAvailable() ? nativeDlsNotice() : null; }

    /** File name of the loaded DLS bank, or null when the built-in sounds are in use. */
    public static String dlsName() { return RouteNative.nativeAvailable() ? nativeDlsName() : null; }

    private static native String nativeDlsNotice();
    private static native String nativeAttach(boolean deferStartWait);
    private static native String nativeStatus();
    private static native int nativeMaxVoices();
    private static native int[] nativeGetSettings();
    private static native void nativeSetVolume(int percent);
    private static native void nativeSetVoiceLimit(int voices);
    private static native void nativeSetReverbOn(boolean on);
    private static native void nativeSetReverbPreset(int preset);
    private static native void nativeSetReverbAmount(int percent);
    private static native void nativeResetSettings();
    private static native void nativeSetBufferScale(int scale);
    private static native void nativeSetSoundOutput(int output);
    private static native void nativeSetOutputMode(int mode);
    private static native void nativeSetLimiterOn(boolean on);
    private static native void nativeSetOverloadReliefOn(boolean on);
    private static native void nativeSetStopCut(boolean cut);
    private static native void nativeSetAutoVoices(boolean on);
    private static native void nativeSetAutoBuffer(boolean on);
    private static native int nativeAutoBufferRaises();
    private static native void nativeSetFastRelease(boolean on);
    private static native void nativeSetSmoothCatchup(int pct);
    private static native String nativeSetSpeed(int mono, int rate16k);
    private static native boolean nativeBankNeedsReload();
    private static native void nativeSetSameKeyLimit(int limit);   //
    private static native int nativeGetSameKeyLimit();
    private static native void nativeSetTestSwitches(int waitLimit, int renderWait, int offs, int stuck, int target, int waitFloor);
    private static native void nativeSetKeepBlockOnTime(boolean on);
    private static native void nativeSetWaitBlockLimit(boolean on);   //
    private static native void nativeSetCheapStealWhenBehind(boolean on);   //
    private static native void nativeSetStealRule(int rule);   //
    private static native void nativeSetQueueMessages(int messages);
    private static native void nativeSetLateDropMs(int ms);
    private static native void nativeSetEventBufferSize(int size);
    private static native void nativeSetEventBufferSettings(int whenFull, int waitLimitMs, int intake, int stepUs, int timing);
    private static native void nativeSetEventBufferWait(boolean wait);
    private static native void nativeReleaseWaitingSenders();
    private static native void nativeSetEventBufferSameThread(boolean same);
    private static native void nativeSetEventBufferOmniTiming(boolean on);
    private static native int[] nativeGetEventBuffer();
    private static native String nativeApplyOutput();
    private static native int nativeSessionId();
    private static native String nativeOutputNote();
    private static native String nativeOutputProblem();
    private static native boolean nativeOutputEnded();
    private static native String nativeLoadDls(int fd, String name, OldBank old);
    private static native void nativeUseBuiltInSounds();
    private static native String nativeDlsName();
    private static native int[] nativeMeter();
    private static native long[] nativeStatistics();
    private static native int nativeClipFix();
    private static native boolean nativeRestartWorstRender();
    private static native void nativeSetEventDelayBuffers(int buffers);
    private static native int nativeEventDelayBuffers();
    private static native void nativeSetLiveQueueMs(int ms);
    private static native int nativeLiveQueueMs();
    private static native void nativeSetLiveSkipsQueue(boolean skip);
}
