package org.midibottleneck.core.route;

/**
 * The built-in FM synthesizer ("Built-in synth (FM)") as a route with one device. Like {@link SynthMidiRoute} it needs no
 * MIDI hardware and no permission, only opens and attaches the C++ output (platform/android/synth/fm_route_target), and every send
 * goes to the shared BatchingOutput. The sound is made in C++ (the same FM engine as the Windows and Linux players, FmCore), which
 * plays through AAudio or OpenSL ES. Works on every build (Android 6 and newer).
 *
 * The settings belong to the process, not to this object: they can be read and set while the route is closed and apply when it
 * opens. The rows (labels, ranges, defaults, list options, groups) and the sound sets come from the native table
 * (fm_rows(), fm_sound_choices()), so the page never repeats them. {@link #revision()} moves at every change: the app saves then.
 * Without the native library the setters do nothing and the readers give empty tables.
 */
public final class FmMidiRoute implements MidiRoute {
    /** Name of the one device, as the output list shows it. */
    public static final String DEVICE_NAME = "Built-in synth (FM)";

    // row kinds of nativeRows()
    public static final int KIND_TICK = 0, KIND_NUMBER = 1, KIND_LIST = 2;

    // setting ids of the player's own rows (fm_core.h)
    public static final int ID_VOLUME = 0xF001, ID_DELAY_MS = 0xF002, ID_BUFFER_MS = 0xF003, ID_PART_BANK = 0xF004,
        ID_RATE_HZ = 0xF005, ID_EXACT_TIMING = 0xF006, ID_GM_MODE = 0x0C00, ID_GM_BANK = 0x0C04, ID_VOICES = 0x0400;

    private volatile boolean attached;
    private volatile String error;

    @Override public String name() { return "Built-in synthesizer (FM)"; }

    @Override public boolean isHardware() { return false; }

    @Override public boolean isAvailable() { return RouteNative.nativeAvailable(); }

    @Override public String[] listDevices() { return new String[] {DEVICE_NAME}; }

    @Override public RouteDevice[] describeDevices() {
        return new RouteDevice[] {new RouteDevice(0, 0, DEVICE_NAME, "MIDIBottleneck", "FM synthesizer", "Software", 0, "", 1)};
    }

    /**
     * true while a live output change opens outputs (the UI thread waits for that open). The FM output then does not
     * wait in its open for the phone's sound output to start (up to ~0.6 s on the Sony): the first message sent waits instead, on
     * the player's thread. Play opens on the output opener's worker thread and keeps the wait in the open.
     */
    private static volatile boolean deferStartWait;
    public static void setDeferStartWait(boolean on) { deferStartWait = on; }
    static boolean deferStartWait() { return deferStartWait; }   // Sonivox waits the same way

    @Override public String open(int index) {
        close();
        if (index != 0) return fail("No such MIDI device.");
        if (!isAvailable()) return fail("The built-in synthesizer needs the native library, which is not loaded.");
        RouteNative.claim(this);   // closes any other open route: the engine has one output
        error = null;
        String problem = nativeAttach(deferStartWait);
        if (problem != null) {
            RouteNative.release(this);
            return fail(problem);
        }
        attached = true;
        return null;
    }

    @Override public void close() {
        if (attached) {
            attached = false;
            RouteNative.detach();   // closes the output: audio stops
        }
        RouteNative.release(this);
    }

    @Override public boolean isOpen() { return attached; }

    /** What FM runs on as one sentence (rate, sound output); null when it is not open. */
    public String status() { return attached && RouteNative.nativeAvailable() ? nativeStatus() : null; }

    /** Like {@link #status()} for any caller: null unless FM is open. */
    public static String liveStatus() { return RouteNative.nativeAvailable() ? nativeStatus() : null; }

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

    // ---- the rows ----------------------------------------------------------------------------------------------------

    /** One adjustable setting, as the native table describes it. */
    public static final class Row {
        public final int id, kind, lo, hi, def, group;
        public final String label;
        public final int[] optionValues;
        public final String[] optionTexts;

        Row(int id, int kind, int lo, int hi, int def, int group, String label, int[] optionValues, String[] optionTexts) {
            this.id = id; this.kind = kind; this.lo = lo; this.hi = hi; this.def = def; this.group = group; this.label = label;
            this.optionValues = optionValues; this.optionTexts = optionTexts;
        }

        /** Position of a list value among the options, or -1. */
        public int optionIndex(int value) {
            for (int i = 0; i < optionValues.length; i++) if (optionValues[i] == value) return i;
            return -1;
        }
    }

    /** One sound set of the Sound tab: the mode it needs (true = General MIDI), the row and value that choose it, its label. */
    public static final class SoundChoice {
        public final boolean generalMidi;
        public final int row, value;
        public final String label;

        SoundChoice(boolean generalMidi, int row, int value, String label) {
            this.generalMidi = generalMidi; this.row = row; this.value = value; this.label = label;
        }
    }

    private static Row[] rowCache;
    private static String[] groupCache;
    private static SoundChoice[] soundCache;

    /** Every row of the native table, in its order (empty without the native library). */
    public static synchronized Row[] rows() {
        if (rowCache != null) return rowCache;
        if (!RouteNative.nativeAvailable()) return new Row[0];
        int[] r = nativeRows();
        String[] labels = nativeRowLabels();
        int[] optionValues = nativeOptionValues();
        String[] optionTexts = nativeOptionTexts();
        Row[] out = new Row[r.length / 7];
        int opt = 0;
        for (int i = 0; i < out.length; i++) {
            int n = r[i * 7 + 6];
            int[] v = new int[n];
            String[] t = new String[n];
            for (int k = 0; k < n; k++) { v[k] = optionValues[opt + k]; t[k] = optionTexts[opt + k]; }
            opt += n;
            out[i] = new Row(r[i * 7], r[i * 7 + 1], r[i * 7 + 2], r[i * 7 + 3], r[i * 7 + 4], r[i * 7 + 5], labels[i], v, t);
        }
        rowCache = out;
        return out;
    }

    /** The row with this setting id, or null. */
    public static Row row(int id) {
        for (Row r : rows()) if (r.id == id) return r;
        return null;
    }

    /** Names of the row groups (the Row.group index). */
    public static synchronized String[] groupNames() {
        if (groupCache == null) groupCache = RouteNative.nativeAvailable() ? nativeGroupNames() : new String[0];
        return groupCache;
    }

    /** The sound sets in the Sound tab's order: every General MIDI set, then every other one. */
    public static synchronized SoundChoice[] soundChoices() {
        if (soundCache != null) return soundCache;
        if (!RouteNative.nativeAvailable()) return new SoundChoice[0];
        int[] c = nativeSoundChoices();
        String[] labels = nativeSoundChoiceLabels();
        SoundChoice[] out = new SoundChoice[c.length / 3];
        for (int i = 0; i < out.length; i++) out[i] = new SoundChoice(c[i * 3] != 0, c[i * 3 + 1], c[i * 3 + 2], labels[i]);
        soundCache = out;
        return out;
    }

    // ---- settings ----------------------------------------------------------------------------------------------------

    public static int get(int id) { return RouteNative.nativeAvailable() ? nativeGetSetting(id) : 0; }
    public static void set(int id, int value) { if (RouteNative.nativeAvailable()) nativeSetSetting(id, value); }
    /** Every row back to its default. */
    public static void resetSettings() { if (RouteNative.nativeAvailable()) nativeResetSettings(); }
    /** Sends General MIDI System On (all 16 channels back to their starting values); needs the route open. */
    public static void gmReset() { if (RouteNative.nativeAvailable()) nativeGmReset(); }
    /** "Automatic" beside Sound buffer (off by default); a raise moves {@link #revision()}. */
    public static void setAutoBuffer(boolean on) { if (RouteNative.nativeAvailable()) nativeSetAutoBuffer(on); }

    /** Moves at every settings change (the app saves when it differs from the last one it saw). */
    public static int revision() { return RouteNative.nativeAvailable() ? nativeRevision() : 0; }
    /** The sample rate in force (after a refused change this differs from the setting). */
    public static int sampleRate() { return RouteNative.nativeAvailable() ? nativeSampleRate() : 0; }
    /** A sentence about the audio output or the last refused rate change; null when there is nothing to say. */
    public static String outputNote() { return RouteNative.nativeAvailable() ? nativeOutputNote() : null; }
    /** In force, refused at, refused count, restored count, the engine's maximum, the pool (6 ints). */
    public static int[] voiceInfo() { return RouteNative.nativeAvailable() ? nativeVoiceInfo() : new int[6]; }

    // ---- a bank of FM sounds from a file ---------------------------------------------------------------

    /** The user's file: remembered also while another set plays. */
    public static final class BankFile {
        public final String path, name, format, error;   // path "" = none was ever chosen; error: why the file in force does not play
        public final boolean dx7;                        // DX7 voices (a .syx file): not General MIDI
        public final String[] notes;                     // what the file lacks

        BankFile(String[] v) {
            path = v[0]; name = v[1]; format = v[2]; error = v[3];
            dx7 = !v[4].isEmpty();
            notes = java.util.Arrays.copyOfRange(v, 5, v.length);
        }
    }

    public static BankFile bankFile() { return new BankFile(RouteNative.nativeAvailable() ? nativeBankFile() : new String[] {"", "", "", "", ""}); }
    /** 0 = another set, 1 = the file as the General MIDI set (it plays while General MIDI is on), 2 = the file's DX7 voices play. */
    public static int fileChoice() { return RouteNative.nativeAvailable() ? nativeFileChoice() : 0; }
    /** Plays this file from now on, General MIDI on (off for DX7 voices): null; or one sentence why not, and nothing changed. Reads the file: not the interface thread. */
    public static String loadBankFile(String path) {
        return RouteNative.nativeAvailable() ? nativeLoadBankFile(utf8(path)) : "The built-in synthesizer needs the native library, which is not loaded.";
    }
    /** The remembered file at the start, before the saved settings; it is read once {@link #ID_GM_BANK} has {@link #setFromFile()}. */
    public static void restoreBankFile(String path) { if (RouteNative.nativeAvailable()) nativeRestoreBankFile(utf8(path)); }
    /** A file with more bytes is no bank of FM sounds. */
    public static int bankFileMax() { return RouteNative.nativeAvailable() ? nativeBankFileMax() : 0; }
    /** The value of {@link #ID_GM_BANK} that stands for the file (not among its options). */
    public static int setFromFile() { return RouteNative.nativeAvailable() ? nativeSetFromFile() : -1; }
    private static byte[] utf8(String s) { return s.getBytes(java.nio.charset.StandardCharsets.UTF_8); }

    // ---- statistics --------------------------------------------------------------------------------------------------

    /** The statistics as lines of text (empty while nothing runs). */
    public static String[] statistics() { return RouteNative.nativeAvailable() ? nativeStatistics() : new String[0]; }
    public static void resetCounters() { if (RouteNative.nativeAvailable()) nativeResetCounters(); }
    /** running (0/1), busy percent, voices, peak, limit, in force, fresh (7 ints; all zero while closed); fresh is 1 when a block was timed since the last call. */
    public static int[] load() { return RouteNative.nativeAvailable() ? nativeLoad() : new int[7]; }
    /** The level meter measures from here on (false: no more); switching it on starts its peak and count again. */
    public static void meterWatch(boolean on) { if (RouteNative.nativeAvailable()) nativeMeterWatch(on); }
    public static void meterReset() { if (RouteNative.nativeAvailable()) nativeMeterReset(); }
    /** running (0/1), limiter acts (0/1), level, highest level (1 &lt;&lt; 24 = 0 dB), blocks above 0 dB. The UI thread only. */
    public static int[] meter() { return RouteNative.nativeAvailable() ? nativeMeter() : new int[5]; }
    /** dropped (late-skipped), in, blocks, slow blocks. */
    public static int[] counts() { return RouteNative.nativeAvailable() ? nativeCounts() : new int[4]; }

    // ---- native (fm_jni.cpp) -----------------------------------------------------------------------------------------
    private static native String nativeAttach(boolean deferStartWait);
    private static native String nativeStatus();
    private static native String nativeOutputNote();
    private static native int nativeGetSetting(int id);
    private static native void nativeSetSetting(int id, int value);
    private static native void nativeResetSettings();
    private static native void nativeGmReset();
    private static native int nativeRevision();
    private static native void nativeSetAutoBuffer(boolean on);
    private static native int[] nativeRows();
    private static native String[] nativeRowLabels();
    private static native int[] nativeOptionValues();
    private static native String[] nativeOptionTexts();
    private static native String[] nativeGroupNames();
    private static native int[] nativeSoundChoices();
    private static native String[] nativeSoundChoiceLabels();
    private static native String nativeLoadBankFile(byte[] path);
    private static native void nativeRestoreBankFile(byte[] path);
    private static native String[] nativeBankFile();
    private static native int nativeBankFileMax();
    private static native int nativeFileChoice();
    private static native int nativeSetFromFile();
    private static native int[] nativeVoiceInfo();
    private static native int nativeSampleRate();
    private static native String nativeRateNote();
    private static native String[] nativeStatistics();
    private static native void nativeResetCounters();
    private static native int[] nativeLoad();
    private static native void nativeMeterWatch(boolean on);
    private static native void nativeMeterReset();
    private static native int[] nativeMeter();
    private static native int[] nativeCounts();
}
