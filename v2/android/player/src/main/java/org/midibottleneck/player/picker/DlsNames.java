package org.midibottleneck.player.picker;

import java.util.Locale;

/** The DLS variant of the picker: which names it shows and the prefix that keeps its remembered lists apart from the MIDI picker's. */
public final class DlsNames implements NameFilter {
    private DlsNames() { }

    /** Added in front of every PickerStore key of the DLS picker (its own recent files, Faves, last folder and switch). */
    public static final String KEY_PREFIX = "dls.";

    public static final NameFilter FILTER = new DlsNames();

    /** True for a name ending in ".dls" in any letter case. */
    public static boolean isDls(String name) {
        return name != null && name.toLowerCase(Locale.ROOT).endsWith(".dls");
    }

    /** True for a name ending in ".sf2" in any letter case (SF2 soundfonts are converted for the built-in synth). */
    public static boolean isSf2(String name) {
        return name != null && name.toLowerCase(Locale.ROOT).endsWith(".sf2");
    }

    @Override public boolean accept(String fileName) { return isDls(fileName) || isSf2(fileName); }
}
