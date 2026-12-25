package org.midibottleneck.player;

/**
 * Keeps MIDI In honest and alive (Step 1.1). While MIDI In is on and nothing plays, the output device can be
 * closed behind its back (the player was put in the background and released the idle device, Android's MIDI service dropped
 * the connection, the other app took the device). The core then reports "No MIDI output device is open." and the switch stayed
 * on although nothing played. This decides, at each screen refresh, whether the player should open the output again and
 * start MIDI In afresh (the same steps as turning it off and on), and when it should give up and show the real state.
 *
 * Plain Java (host-tested): the caller gives the facts and the time, and does what the answer says.
 */
final class MidiInKeeper {
    enum Step { NONE, RECONNECT, GIVE_UP }

    /** Shortest time between two reconnect attempts (ms). */
    static final long RETRY_MS = 2000;
    /** Attempts in a row (without the output being ready in between) before MIDI In is turned off with an explanation. */
    static final int MAX_ATTEMPTS = 3;

    /** The sentence shown when the attempts did not bring the output back. */
    static final String GAVE_UP = "MIDI In was turned off because the MIDI output could not be opened again. "
        + "Turn MIDI In on again when the output is available.\n\nDetails: the player tried to reconnect "
        + MAX_ATTEMPTS + " times.";

    private long lastAttempt = Long.MIN_VALUE / 4;
    private int attempts;

    /**
     * @param midiInOn      the core says MIDI In is on
     * @param opening       a switch-on is already running
     * @param stopped       no song is playing or paused (while a song plays the core handles an output failure itself)
     * @param outputDevice  the selected output is a device (not None, not the built-in synth)
     * @param outputReady   that device is open and usable now
     * @param nowMs         a monotonic clock
     */
    Step onRefresh(boolean midiInOn, boolean opening, boolean stopped, boolean outputDevice, boolean outputReady, long nowMs) {
        if (opening) return Step.NONE;
        // The count is kept while MIDI In is off for an instant (a reconnect turns it off and on again); it ends when the output is
        // ready again, when a song plays or the output is not a device, and when the user acts ({@link #reset}).
        if (!outputDevice || !stopped) { attempts = 0; return Step.NONE; }
        if (outputReady) { if (midiInOn) attempts = 0; return Step.NONE; }
        if (!midiInOn) return Step.NONE;
        if (nowMs - lastAttempt < RETRY_MS) return Step.NONE;
        if (attempts >= MAX_ATTEMPTS) { attempts = 0; return Step.GIVE_UP; }
        attempts++;
        lastAttempt = nowMs;
        return Step.RECONNECT;
    }

    /** Forgets the attempts (the user turned MIDI In off or on, or picked another output). */
    void reset() { attempts = 0; }

    int attempts() { return attempts; }
}
