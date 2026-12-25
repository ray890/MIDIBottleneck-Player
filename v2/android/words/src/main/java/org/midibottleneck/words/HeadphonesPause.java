package org.midibottleneck.words;

/**
 * "Pause when headphones are pulled out": the Player's switch, its words and when it acts (the Synth app has none and plays
 * whatever it is sent). On until the user switches it off. Android tells an app that plays sound just before the sound moves
 * from the headphones to the speaker
 * (ACTION_AUDIO_BECOMING_NOISY; wired, USB and Bluetooth headphones). Plain Java, tested on the PC (HeadphonesPauseHostTest).
 */
public final class HeadphonesPause {
    private HeadphonesPause() { }

    public static final String TEXT = "Pause when headphones are pulled out";
    /** What the switch says to a screen reader. */
    public static final String PLAYER_DESCRIPTION = TEXT + ". On: a song that this phone plays with a built-in synth or with the MIDIBottleneck Synth app pauses when wired or Bluetooth headphones are disconnected, instead of going on through the speaker. Songs sent to a MIDI device or to another app are not paused.";

    /** The stored choice; nothing stored = on. */
    public static boolean on(Boolean stored) { return !Boolean.FALSE.equals(stored); }

    /** The player: the sound of the selected output comes from this phone (a built-in synth, or our Synth app), not from a USB, Bluetooth or other app's MIDI port. */
    public static boolean soundHere(boolean builtInSynth, boolean synthApp) { return builtInSynth || synthApp; }

    /** The player: pause only a playing song whose sound comes from this phone. */
    public static boolean pausesSong(boolean on, boolean soundHere, boolean playing) { return on && soundHere && playing; }
}
