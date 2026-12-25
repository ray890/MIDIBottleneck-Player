package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;

/**
 * The lines of the FM page's sound list, as in the Windows FM window (fill_sound_set in fm_settings_page.inc): the General MIDI sets, the
 * user's file, "From a file...", a divider, the voices that are not General MIDI. No Android class: FmBankFileHostTest runs it.
 */
final class FmSoundList {
    static final String DIVIDER = "------ Not General MIDI (no drum channel) ------";   // kDivider, fm_settings_page.inc
    static final String OPEN = "From a file...", FILE_MARK = " (file)";
    /** What a line is when it is not one of the synth's own sets (0 and up: its place in FmMidiRoute.soundChoices()). */
    static final int IS_DIVIDER = -1, IS_OPEN = -2, IS_FILE = -3;

    final List<String> lines = new ArrayList<String>();
    final List<Integer> kinds = new ArrayList<Integer>();
    int selected = -1;
    private int shown = -1;   // the line picked last; -1 = none since the list was filled

    void add(String line, int kind, boolean inForce) {
        if (inForce) selected = lines.size();
        lines.add(line);
        kinds.add(kind);
    }

    /** After the last General MIDI set; fileName "" = none was ever chosen. A file of DX7 voices is no General MIDI set: {@link #addDx7File}. */
    void addFile(String fileName, boolean dx7, boolean inForce) {
        if (!fileName.isEmpty() && !dx7) add(fileName + FILE_MARK, IS_FILE, inForce);
        add(OPEN, IS_OPEN, false);
        add(DIVIDER, IS_DIVIDER, false);
    }

    /** the list's last line, when the user's file holds DX7 voices. */
    void addDx7File(String fileName, boolean dx7, boolean inForce) {
        if (!fileName.isEmpty() && dx7) add(fileName + FILE_MARK, IS_FILE, inForce);
    }

    /** the one set a new installation plays: "(default)" also stood at the default voices of the mode that is not the default. */
    static boolean isDefault(boolean generalMidi, int value, int defaultMode, int rowDefault) { return generalMidi == (defaultMode != 0) && value == rowDefault; }

    /** The user's file is the set in force. fileChoice: FmMidiRoute.fileChoice(). */
    static boolean fileInForce(boolean generalMidi, int fileChoice) { return fileChoice == 2 || (generalMidi && fileChoice == 1); }

    /**
     * Android tells the page the list's line also when nobody picked one, and late: after the file picker it named the earlier set when
     * the file already played, which put that set back. Only a line other than the one the list shows is a pick.
     */
    boolean isPick(int line) {
        if (line == (shown >= 0 ? shown : Math.max(0, selected))) return false;
        shown = line;
        return true;
    }

    /** The list shows the set in force again ("From a file..." is no set). */
    void back() { shown = -1; }

    int kind(int line) { return line >= 0 && line < kinds.size() ? kinds.get(line) : IS_DIVIDER; }

    /** The line under the list: the format and what the file lacks, or why it does not play. */
    static String about(String format, String[] notes, String error) {
        if (!error.isEmpty() || format.isEmpty()) return error;
        final StringBuilder s = new StringBuilder(format).append('.');
        for (String n : notes) s.append(' ').append(n);
        return s.toString();
    }
}
