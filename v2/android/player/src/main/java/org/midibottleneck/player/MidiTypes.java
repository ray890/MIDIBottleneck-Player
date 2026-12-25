package org.midibottleneck.player;

/**
 * The file types the player asks for and reads (plain Java, host-tested). {@link FilePicker} builds the Android intents
 * from these.
 */
final class MidiTypes {
    private MidiTypes() { }

    /** The one type named on the "Open MIDI..." request; apps that offer any file (the system file picker) answer it too. */
    static final String PRIMARY_TYPE = "audio/midi";

    /** MIME types that providers use for MIDI files (sent as the list of types "Open MIDI..." accepts). */
    static final String[] TYPES = {
        "audio/midi", "audio/x-midi", "audio/mid", "audio/x-mid", "audio/sp-midi", "audio/rmf", "audio/x-rmf",
        "application/x-midi", "application/midi", "audio/x-karaoke", "audio/kar", "audio/rmi", "audio/x-rmi"
    };

    /** File name extensions the player reads (lower case, with the dot): .rmi is RIFF MIDI (RMID). */
    static final String[] EXTENSIONS = { ".mid", ".midi", ".rmi", ".kar", ".smf", ".zip" };

    /** The title of the app chooser of "Open MIDI...". */
    static final String CHOOSER_TITLE = "Open a MIDI file with";

    static boolean hasMidiExtension(String name) {
        if (name == null) return false;
        String n = name.toLowerCase(java.util.Locale.ROOT);
        for (String e : EXTENSIONS) if (n.endsWith(e)) return true;
        return false;
    }
}
