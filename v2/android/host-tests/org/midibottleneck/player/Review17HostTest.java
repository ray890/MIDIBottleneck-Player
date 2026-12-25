package org.midibottleneck.player;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * what a reading of the smaller player classes found. Argument 1: the player's Java folder (org/midibottleneck/player),
 * for the checks that only a phone could run otherwise; those look at the source text. Exit 1: a check failed, 2: the folder is missing.
 */
public final class Review17HostTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String source(File dir, String name) throws Exception {
        return new String(Files.readAllBytes(new File(dir, name + ".java").toPath()), StandardCharsets.UTF_8).replace("\r", "");
    }

    public static void main(String[] args) throws Exception {
        final File dir = args.length > 0 ? new File(args[0]) : null;
        if (dir == null || !new File(dir, "LaneListView.java").isFile()) { System.out.println("ERROR: the player's Java folder is missing"); System.exit(2); }

        // a peak just under or over full scale
        for (double d : new double[] { -0.049, -0.02, -0.0001, 0, 0.02, 0.049 }) {
            final String s = LevelText.peak(Math.pow(10, d / 20));
            check(s.equals("0.0 dB"), "PEAK at " + d + " dB: " + s);
        }
        check(LevelText.peak(Math.pow(10, -0.06 / 20)).equals("-0.1 dB") && LevelText.peak(Math.pow(10, 0.06 / 20)).equals("+0.1 dB"), "PEAK a tenth away keeps its sign");

        // the synth reopened after a reset: what it counted before the first look belongs to this run
        final SynthStatsReset r = new SynthStatsReset();
        long[] a = new long[org.midibottleneck.core.route.SynthMidiRoute.STAT_COUNT];
        final int buffers = org.midibottleneck.core.route.SynthMidiRoute.STAT_BUFFERS, errors = org.midibottleneck.core.route.SynthMidiRoute.STAT_ERRORS;
        a[buffers] = 5000; a[errors] = 7;
        r.apply(a);
        r.reset();
        check(r.apply(a)[errors] == 0, "errors from before the reset are not shown");
        long[] b = a.clone();
        b[buffers] = 40; b[errors] = 3;
        check(r.apply(b)[errors] == 3 && r.apply(b)[buffers] == 40, "a reopened synth's first errors are shown: " + r.apply(b)[errors]);
        b[errors] = 4;
        check(r.apply(b)[errors] == 4, "and go on counting: " + r.apply(b)[errors]);

        // MIDI In: the device by its name
        final String[] now = { "0Keys (2)", "1Keys", "0Pads" };
        check(MidiInDuplicates.placeOf(now, "Keys") == 1 && MidiInDuplicates.placeOf(now, "Pads") == 2, "a device is found where it stands now");
        check(MidiInDuplicates.placeOf(now, "Gone") == -1 && MidiInDuplicates.placeOf(null, "Keys") == -1 && MidiInDuplicates.placeOf(new String[] { "" }, "") == -1, "a device that has gone");
        final String midi = source(dir, "MidiInDialog");
        check(midi.contains("MidiInDuplicates.placeOf(now, name)") && !midi.contains("liveToggle(index)"), "the MIDI In dialog looks the device up by its name");
        check(midi.indexOf("rememberPlaces();\n        box.removeAllViews();") > 0 && midi.contains("returnPlaces(opening);"), "the MIDI In dialog keeps the place of the keyboard and the screen reader");

        // the parts list: arrow keys and the screen reader
        check(LaneRows.keyStep(0, 3, 1) == 1 && LaneRows.keyStep(2, 3, -1) == 1, "the arrow keys go from row to row");
        check(LaneRows.keyStep(2, 3, 1) == -1 && LaneRows.keyStep(0, 3, -1) == -1 && LaneRows.keyStep(0, 0, 1) == -1, "past the ends the keys leave the list");
        check(LaneRows.keyStep(9, 3, -1) == 1, "a place from a longer list is brought into this one");
        final String lanes = source(dir, "LaneListView");
        check(lanes.contains("getAccessibilityNodeProvider()") && lanes.contains("rows.describe(shown[id], playsOnWord)") && lanes.contains("onKeyUp("), "the parts list has its rows for screen readers and keys");

        // Android 6 and 7: a clickable text is not reached by keys unless it says so
        check(source(dir, "ChannelPresetDialogs").contains("row.setFocusable(true)"), "the preset list's rows can be reached by keys");
        check(source(dir, "AnalysisZoomBar").contains("void drawableStateChanged()"), "the zoom buttons are drawn again when pressed");

        System.out.println("Review17HostTest: " + (checks - failures) + " of " + checks + " checks passed");
        if (failures > 0) System.exit(1);
    }
}
