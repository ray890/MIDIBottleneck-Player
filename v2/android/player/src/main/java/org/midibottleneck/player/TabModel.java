package org.midibottleneck.player;

/**
 * The three tabs of the main screen (design option F, with the follow-ups of an earlier change): Setup (the file, the MIDI output and
 * the processing model with its queue), Live (the statistics, and below them, for the built-in synth only, its level and a
 * short summary) and Sonivox (the link to Synth settings and the synth statistics). Plain Java so that a host test can check
 * it. The selected tab is kept for the run of the app only (a static field), never written to the preferences: a new run
 * starts on Setup, a rotation or a trip to another page comes back to the same tab.
 */
final class TabModel {
    private TabModel() { }

    static final int SETUP = 0, LIVE = 1, SONIVOX = 2;
    /** The third tab's name is "Synth" until a synth is the output (then {@link #synthTitle} names it). */
    static final String[] LABELS = { "Setup", "Live", "Synth" };

    /**
     * The title of the synth tab: "Sonivox" or "BASSMIDI" for the synth that is the selected output, otherwise "Synth", which
     * the tab strip shows greyed (see {@link #synthGreyed}). The rule may also offer as SynthTab.titleFor.
     */
    static String synthTitle(boolean sonivoxSelected, boolean bassmidiSelected) {
        return sonivoxSelected ? "Sonivox" : bassmidiSelected ? "BASSMIDI" : "Synth";
    }

    /** True when no synth is the selected output: the tab title is greyed. */
    static boolean synthGreyed(boolean sonivoxSelected, boolean bassmidiSelected) {
        return !sonivoxSelected && !bassmidiSelected;
    }

    private static int selected = SETUP;

    static int selected() { return selected; }

    /** Selects a tab; an index outside 0..2 is ignored. Returns true when the selection changed. */
    static boolean select(int index) {
        if (index < 0 || index >= LABELS.length || index == selected) return false;
        selected = index;
        return true;
    }

    /** Back to the first tab (a new run; used by the tests). */
    static void reset() { selected = SETUP; }
}
