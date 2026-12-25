package org.midibottleneck.player;

/**
 * "Low latency while playing live": while MIDI In is on and the built-in synth (Sonivox) is the output, the
 * synth uses the lowest-latency settings that measured, and the user's own settings come back when MIDI In
 * stops, the switch is turned off or the output is no longer the built-in synth.
 *
 * <b>What "lowest latency" is here.</b> The smallest of the three sound buffer choices (Normal), the fixed delay of file
 * playback at 0 buffers (live notes never wait for it; it only matters for a file played at the same time) and AAudio where the
 * phone has it (Android 8.1 and newer). A smaller queue (16 ms) is a separate sub-option, "Smaller sound queue while playing live"
 * (smallQueueWanted below), used only with AAudio.
 *
 * <b>The user's saved settings are never overwritten.</b> The three values the user had are held here while the low-latency
 * values run. {@link #valuesToSave} gives them back to the code that writes the remembered synth settings, so a change of
 * another setting (volume, reverb, ...) made on the synth tab meanwhile does not store the low-latency values. A change of
 * one of the three by the user themselves while it is active is their new choice: {@link #userChanged} records it as the value
 * to restore. Plain Java (no Android classes); the host test drives it with a fake synth.
 */
final class LowLatencyLive {
    /** The synth side, as the code that applies the settings sees it. Setters restart the synth's audio output, so they are called only for a value that really differs. */
    interface Synth {
        int soundBuffer();            // 1 Normal, 2 Larger, 4 Largest
        int soundOutput();            // SynthTab.AAUDIO / OPENSL (0 = Automatic, from an older version)
        int fixedDelay();             // audio buffers, 0..4
        void setSoundBuffer(int scale);
        void setSoundOutput(int output);
        int soundMode();              // the stored Mode: 0 not chosen, 1 low delay with effects, 2 lowest delay (no effects)
        void setSoundMode(int mode);
        void setFixedDelay(int buffers);
        int liveQueueMs();            // P16: the AAudio queue in ms while live (0 = the normal queue)
        void setLiveQueueMs(int ms);
        /** false while the low-latency values are in force: "Automatic" beside Sound buffer must not raise the buffer then. */
        default void allowAutoBuffer(boolean allowed) { }
        /** Runs the changes so that the audio output restarts once at the end, however many setters they call. */
        default void batch(Runnable changes) { changes.run(); }
    }

    /** The values used while it is active. */
    static final int LOW_BUFFER = 1, LOW_DELAY = 0;
    /** P16: the smaller queue of the option "Smaller sound queue while playing live" (measured in prompt 015: 16 ms gave 40 ms in total instead of 56 ms; 8 ms gave 32 ms). */
    static final int SMALL_QUEUE_MS = 16;

    /** Which of the three the user changed (for {@link #userChanged}). */
    static final int BUFFER = 0, OUTPUT = 1, DELAY = 2, MODE = 3;

    private final Synth synth;
    private final int sdk;
    private boolean active;
    private int savedBuffer, savedOutput, savedDelay, savedMode;

    LowLatencyLive(Synth synth, int sdk) {
        this.synth = synth;
        this.sdk = sdk;
    }

    /** True while the low-latency values are in force. */
    boolean active() { return active; }

    /** The wanted state: the switch is on, MIDI In is on and the built-in synth is the output. */
    static boolean wanted(boolean switchOn, boolean midiInOn, boolean builtInSynthOutput) {
        return switchOn && midiInOn && builtInSynthOutput;
    }

    /** Brings the synth in step with the wanted state; call it whenever one of the three inputs may have changed (it does nothing when nothing changed). */
    void update(boolean switchOn, boolean midiInOn, boolean builtInSynthOutput) { update(switchOn, midiInOn, builtInSynthOutput, false); }

    /**
     * As above, with the option "Smaller sound queue while playing live" (P16; the player's switch is on by default since 2026-11-03): while the low-latency values are
     * in force it also shortens the AAudio queue to {@link #SMALL_QUEUE_MS}; it follows the option while active, and the normal
     * queue (0) comes back with everything else. The queue is not one of the user's saved settings, so nothing is saved for it.
     */
    void update(boolean switchOn, boolean midiInOn, boolean builtInSynthOutput, boolean smallQueue) {
        final boolean want = wanted(switchOn, midiInOn, builtInSynthOutput);
        smallQueueWanted = smallQueue;
        if (want == active) {
            if (active) setQueueIfDifferent(smallQueue ? SMALL_QUEUE_MS : 0);   // the option may have been flipped while active
            return;
        }
        synth.batch(new Runnable() { @Override public void run() { switchTo(want); } });   // one restart of the audio output, however many setters run
    }

    private void switchTo(boolean want) {
        if (want && !active) {
            synth.allowAutoBuffer(false);   // first: a raise after the next line would be lost
            savedBuffer = synth.soundBuffer();
            savedOutput = synth.soundOutput();
            savedDelay = synth.fixedDelay();
            savedMode = synth.soundMode();
            active = true;
            applyLow();
        } else if (!want && active) {
            active = false;
            setIfDifferent(savedBuffer, savedOutput, savedDelay, 0);
            if (synth.soundMode() != savedMode) synth.setSoundMode(savedMode);
            synth.allowAutoBuffer(true);    // last: with the user's own buffer back
        }
    }

    private boolean smallQueueWanted;

    private void applyLow() {
        int output = SynthTab.aaudioAvailable(sdk) ? SynthTab.AAUDIO : synth.soundOutput();   // below Android 8.1 the output stays as it is (OpenSL ES)
        setIfDifferent(LOW_BUFFER, output, LOW_DELAY, smallQueueWanted ? SMALL_QUEUE_MS : 0);
        pinMode();
    }

    /** Decided 2026-11-09: live playing keeps the effects state that was in effect. If no Mode was chosen the Mode follows the
     *  output's default, so it is pinned to the default of the user's own output while the output is switched (since 2026-11-17 both outputs default to with effects); a chosen Mode simply applies. */
    private void pinMode() {
        int own = SynthTab.defaultMode(SynthTab.effectiveOutput(savedOutput, sdk)), live = SynthTab.defaultMode(SynthTab.effectiveOutput(synth.soundOutput(), sdk));
        int want = savedMode != 0 ? savedMode : (own == live ? 0 : own);   // not chosen: pinned only where the output switch would change the default
        if (synth.soundMode() != want) synth.setSoundMode(want);
    }

    /** The Mode to write as remembered: the user's own (0 = not chosen) while active, else the live one. */
    int modeToSave() { return active ? savedMode : synth.soundMode(); }

    private void setIfDifferent(int buffer, int output, int delay, int queueMs) {
        if (synth.soundBuffer() != buffer) synth.setSoundBuffer(buffer);
        if (synth.soundOutput() != output) synth.setSoundOutput(output);
        if (synth.fixedDelay() != delay) synth.setFixedDelay(delay);
        setQueueIfDifferent(queueMs);
    }

    private void setQueueIfDifferent(int queueMs) {
        if (synth.liveQueueMs() != queueMs) synth.setLiveQueueMs(queueMs);
    }

    /**
     * The user changed one of the three on the synth tab while this is active: that is their new own setting, so it is what
     * comes back later. When not active nothing is recorded (the normal save writes it).
     */
    void userChanged(int which, int value) {
        if (!active) return;
        if (which == BUFFER) savedBuffer = value;
        else if (which == OUTPUT) { savedOutput = value; pinMode(); }
        else if (which == MODE) savedMode = value;
        else if (which == DELAY) savedDelay = value;
    }

    /**
     * The user reset the synth settings while this is active: the synth now has the starting values; they become the values to
     * come back to, and the low-latency values are put in force again.
     */
    void afterReset() {
        if (!active) return;
        savedBuffer = synth.soundBuffer();
        savedOutput = synth.soundOutput();
        savedDelay = synth.fixedDelay();
        savedMode = synth.soundMode();
        applyLow();
    }

    /** What to write as the remembered sound buffer, sound output and fixed delay: the user's own values while active, else the live ones. */
    int[] valuesToSave() {
        return active ? new int[] { savedBuffer, savedOutput, savedDelay }
                      : new int[] { synth.soundBuffer(), synth.soundOutput(), synth.fixedDelay() };
    }
}
