package org.midibottleneck.player;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** (project decision of 12-23): the FM page's Statistics tab: groups of figures, read at every look. args: the player's sources. */
public final class FmStatsHostTest {
    private static int checks, failures;
    private static void check(boolean ok, String what) { checks++; if (!ok) { failures++; System.out.println("FAIL: " + what); } }
    private static void is(FmStats s, String key, String want) {
        final String v = s.figure(key).hidden ? "(hidden)" : s.figure(key).value;
        check(v.equals(want), key + ": " + v + ", wanted " + want);
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 1 || !new File(args[0], "FmSettingsActivity.java").isFile()) { System.out.println("ERROR: usage: FmStatsHostTest <player sources>"); System.exit(2); }
        final FmStats s = new FmStats();
        // nothing opened yet: every place is kept
        check(s.take(new String[] { "Sample rate: 48,000 Hz", "Voice limit: 64    Maximum: 65,535    Voices reserved: 0    Engine resets: 0",
            "Received: 0    Dropped: 0", "Queued: 0    Blocks carried over: 0", "Sound gaps: 0 (slow block 0, ran dry 0)    Slow blocks: 0" }, true), "the first reading is new");
        is(s, "Sample rate", "48,000 Hz"); is(s, "Played", "--"); is(s, "Most", "--"); is(s, "Sound gaps", "--"); is(s, "Too late", "0");
        is(s, "Automatic voice limit", "on"); is(s, "Cap", "--"); is(s, "Refused voice limit", "(hidden)");
        final String[] playing = { "Sample rate: 48,000 Hz", "Voice limit: 64    Maximum: 65,535    Voices reserved: 128    Engine resets: 1",
            "Refused voice limit: 9,000 (not enough memory)    Times: 2", "Received: 1,234 (nothing)    Dropped: 12 (3 too late)    Skipped at Stop: 7",
            "Queued: 5    Blocks carried over: 6", "Given to engine: 1,200    Refused: 8    Played: 1,190    Late: 9", "Voices playing: 33    Most: 64",
            "Automatic voice limit: on    Cap: 64    Allowed now: 40    Faded out: 2",
            "Sound output: AAudio    Rate: 44,100 Hz    Callback: 192 frames    Sound gaps: 11", "A sentence about the output.",
            "Sound gaps: 4 (slow block 1, ran dry 3)    Slow blocks: 10" };
        check(s.take(playing, true), "playing: a new reading");
        final String[][] want = { { "Maximum", "65,535" }, { "Voices reserved", "128" }, { "Engine resets", "1" }, { "Refused voice limit", "9,000 (not enough memory)" }, { "Times", "2" },
            { "Dropped", "12" }, { "Too late", "3" }, { "Skipped at Stop", "7" }, { "Queued", "5" }, { "Blocks carried over", "6" }, { "Given to engine", "1,200" }, { "Refused", "8" },
            { "Played", "1,190" }, { "Late", "9" }, { "Voices playing", "33" }, { "Most", "64" }, { "Cap", "64" }, { "Allowed now", "40" }, { "Faded out", "2" }, { "Sound output", "AAudio" },
            { "Rate", "44,100 Hz" }, { "Callback", "192 frames" }, { "Sound gaps", "4" }, { "slow block", "1" }, { "ran dry", "3" }, { "Slow blocks", "10" } };
        for (String[] w : want) is(s, w[0], w[1]);
        check(s.notes.equals("A sentence about the output."), "a sentence is no figure: " + s.notes);
        check(!s.take(playing.clone(), true), "the same reading changes nothing");
        // a look at which the output was busy, or stopped by Android, gives no count: the rows keep their place
        final String counted = playing[8];
        playing[8] = "Sound output: AAudio    Rate: 44,100 Hz    Callback: 192 frames";
        check(s.take(playing, true), "a reading without the count");
        is(s, "Sound gaps", "4"); is(s, "slow block", "1"); is(s, "ran dry", "3");
        playing[8] = "Sound output: Stopped by Android \u2014 retrying";
        check(s.take(playing, true), "a stopped output");
        is(s, "Sound gaps", "4"); is(s, "ran dry", "3");
        playing[8] = counted;
        check(s.take(playing, true), "the count is back");
        // a setting that is off, and an output that cannot count its gaps, have no such lines
        playing[8] = "Sound output: OpenSL ES    Rate: 48,000 Hz    Callback: 192 frames";
        check(s.take(playing, false), "another reading");
        is(s, "Automatic voice limit", "off"); is(s, "Cap", "(hidden)"); is(s, "Sound gaps", "(hidden)"); is(s, "ran dry", "(hidden)"); is(s, "Slow blocks", "10");
        // the page: at every look, not every half second
        final String page = new String(Files.readAllBytes(new File(args[0], "FmSettingsActivity.java").toPath()), StandardCharsets.UTF_8);
        final int from = page.indexOf("private boolean refreshFigures("), half = page.indexOf("if (!halfSecond) return", from), read = page.indexOf("FmMidiRoute.statistics()", from);
        check(from > 0 && read > from && read < half, "the statistics are read at every look, before the half-second part");
        check(page.indexOf("SynthRestore.saveFm(this)", from) > half, "saving keeps its half second");
        System.out.println("FmStatsHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
