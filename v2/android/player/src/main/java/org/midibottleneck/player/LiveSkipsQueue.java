package org.midibottleneck.player;

/**
 * the switch "Live notes skip the song's queue" (on by default; remembered). Keeps the saved value and hands it to
 * the built-in synth at start and whenever it changes. Plain Java so a host test can check both values reach the synth.
 */
final class LiveSkipsQueue {
    interface Store { boolean read(boolean fallback); void write(boolean value); }
    interface Synth { void setLiveSkipsQueue(boolean skip); }
    /** the player's shared engine core, which shares the song's engine with MIDI In while off. */
    interface Engine { void setLiveSkipsQueue(boolean skip); }

    static final String KEY = "liveSkipsQueue";
    static final boolean DEFAULT = true;
    /** The one line under the switch when the output is not the built-in synth. */
    static final String ONE_QUEUE_NOTE = "On: this output has only one queue, so live notes join it. Off: while a song plays, they join the song's queue.";
    /** The line under the switch while the output is the built-in synth. */
    /** With the BASSMIDI Synth app the player sends live notes on the app's own live port; this switch does not change that. */
    static final String COMPANION_NOTE = "On: live notes go to the MIDIBottleneck Synth app's live port. Off: while a song plays, they join the song's queue.";
    static final String BUILT_IN_NOTE = "On: keys skip the built-in synth's fixed delay. Off: while a song plays, they join the song's queue.";

    private final Store store;
    private final Synth synth;
    private final Engine engine;
    private int value = -1;   // -1 = not read yet

    LiveSkipsQueue(Store store, Synth synth, Engine engine) { this.store = store; this.synth = synth; this.engine = engine; }

    boolean on() {
        if (value < 0) value = store.read(DEFAULT) ? 1 : 0;
        return value == 1;
    }

    /** The user changed the switch: remember it and apply it. */
    void set(boolean on) {
        value = on ? 1 : 0;
        store.write(on);
        synth.setLiveSkipsQueue(on);
        engine.setLiveSkipsQueue(on);
    }

    /** At start (and cheaply at every refresh): puts the synth in step with the saved value. */
    void apply() { synth.setLiveSkipsQueue(on()); engine.setLiveSkipsQueue(on()); }

    static String note(boolean builtInOutput, boolean companionOutput) {
        if (builtInOutput) return BUILT_IN_NOTE;
        return companionOutput ? COMPANION_NOTE : ONE_QUEUE_NOTE;
    }
}
