package org.midibottleneck.player;

/**
 * What the main screen's "Pages" sheet lists (design option F): the six pages and the playback options (six switches and the USB sending entry). Plain Java
 * (no Android classes) so that a host test can check that nothing the old top-right menu had is missing: Analysis, Channels,
 * Track routing, Synth settings, Help, About, and the seven check boxes (the six toggles of the desktop player's system menu
 * plus the Android-only USB sending entry). The sheet itself is {@link PagesSheet}.
 */
final class PagesModel {
    private PagesModel() { }

    /** P16: the first row of the sheet (before the pages): it opens the file chooser, like the Setup tab's button. */
    static final String OPEN_MIDI = "Open MIDI...";
    static final String OPEN_MIDI_DESCRIPTION = "Open MIDI. Opens the file chooser, like the Open MIDI button on the Setup tab.";

    /** the row under it, only while the loaded file offers several songs; it opens {@link SongListDialog}. */
    static String songsText(String title, int count) { return title + " (" + String.format(java.util.Locale.US, "%,d", count) + ")"; }
    /** What a screen reader says for the first row: its name while it opens the chooser, else the row's own text ("Cancel loading"), so a tap never does something else than was said. */
    static String openDescription(String text) { return OPEN_MIDI.equals(text) ? OPEN_MIDI_DESCRIPTION : text; }
    /** The spoken texts of the rows that open a dialog begin with the row's text, so the value is heard too (only the name was). */
    static String allowanceDescription(String text) { return text + ". Opens a dialog to type or choose how late a message may become before the song waits."; }
    static String midiInDescription(String text) { return text + ". Opens a dialog to choose input devices and play live from them."; }
    static String usbDescription(String text) { return text + ". Opens a dialog with the ways of sending to a USB MIDI device."; }
    static String songsDescription(String title, int count) { return songsText(title, count) + ". Opens the list, where you can choose another song to load."; }

    /** Whether the line the user tapped is still that song: another file may have been loaded while the list was open. */
    static boolean isListedSong(String[] songs, int index, String name) { return index >= 0 && index < songs.length && songs[index].equals(name); }

    static final int ANALYSIS = 0, CHANNELS = 1, ROUTING = 2, HELP = 3, ABOUT = 4;
    /** P16: the "Synth settings" entry is gone (it opened a copy of the synth tab, which is one tap away); the id is kept unused. */
    static final int SYNTH = 99;

    /** Which player state makes a page available (the same rules as the entries of the old menu). */
    static final int ALWAYS = 0, NEEDS_SEEK = 1, NEEDS_SONG = 2, NEEDS_ROUTING = 3;

    static final class Page {
        final int id, need;
        final String label;
        final String description;      // what a screen reader says
        final String whyNot;           // the toast when the page is greyed out; null for pages that are always available
        Page(int id, String label, String description, int need, String whyNot) {
            this.id = id; this.label = label; this.description = description; this.need = need; this.whyNot = whyNot;
        }
    }

    static final Page[] PAGES = {
        new Page(ANALYSIS, "Analysis", "Analysis page", NEEDS_SEEK, "Load a file first."),
        new Page(CHANNELS, "Channels", "Channels page", NEEDS_SONG, "Load a file first."),
        new Page(ROUTING, "Track routing", "Track routing page", NEEDS_ROUTING, "Load a file and stop playback first."),
        new Page(HELP, "Help", "Help page", ALWAYS, null),
        new Page(ABOUT, "About", "About and licences page", ALWAYS, null),
    };

    /** The six toggles of the core, in the order of {@code Remembered.state(b, i)}, then the Android-only USB sending entry. */
    static final String[] TOGGLE_TEXT = { "Apply queue limit without slowdown", org.midibottleneck.words.UiWords.QUEUE_AGE_LIMIT_OPTION,
            org.midibottleneck.words.UiWords.CHASE_MIDI_STATE, org.midibottleneck.words.UiWords.PRESERVE_PLAYBACK_QUEUE, "Output-paced timeline",
            org.midibottleneck.words.UiWords.SCALE_NOTE_INTERVAL };
    /** The seventh entry is not a switch: one row "USB sending: Honest" that opens the {@link UsbSendDialog}. */
    /** the output option that lists the companion's ports one by one (its row is under "USB sending"). */
    static final String BASS_PORTS_TEXT = "Show individual MIDIBottleneck Synth ports";
    static final String BASS_PORTS_DESCRIPTION = "Show individual MIDIBottleneck Synth ports. Off: the Output list has one MIDIBottleneck Synth entry and the ports are handled automatically. On: the Output list shows each port of the MIDIBottleneck Synth app.";
    static String usbText(String modeLabel) { return "USB sending: " + modeLabel; }
    /** the row under "Output-paced timeline" (opens {@link OutputPacedDialog}); the toggle index it follows. */
    static final int PACED_TOGGLE = 4;
    static String allowanceText(long us) { return "Output-paced timeline allowance: " + org.midibottleneck.words.CommonValues.allowanceText(us); }
    static final int TOGGLES = 6;
    static final int OPTION_COUNT = TOGGLES + 1;
    static final int USB = TOGGLES;        // the index of the USB sending entry among the options

    static String optionText(int index, String usbModeLabel) { return index < TOGGLES ? TOGGLE_TEXT[index] : usbText(usbModeLabel); }

    /** True when the page can be opened now. */
    static boolean available(Page p, boolean seekEnabled, boolean hasSong, boolean routingAvailable) {
        switch (p.need) {
            case NEEDS_SEEK: return seekEnabled;
            case NEEDS_SONG: return hasSong;
            case NEEDS_ROUTING: return routingAvailable;
            default: return true;
        }
    }
}
