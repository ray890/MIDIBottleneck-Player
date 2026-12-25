package org.midibottleneck.core.route;

/**
 * What the Player says when the device it was sending to stops taking messages. No error code goes on the screen. The
 * MIDIBottleneck Synth app is not a cable: it has its own sentence.
 */
public final class LostMessages {
    private LostMessages() { }

    /** The Synth app closed or stopped answering during playback; Play opens it again. */
    public static final String COMPANION = "The connection to MIDIBottleneck Synth was lost. Press Play to continue.";

    public static String writeFailed(boolean companion) {
        return companion ? COMPANION : "The MIDI device did not accept the messages. It may have been unplugged. Choose the output again.";
    }
}
