package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * the display hold for fast-changing values, the figures of the Setup tab's PLAYBACK STATISTICS box, the activity
 * mark of a channel number, the synth tab's title, and source checks that the normal app has no layout test any more and that the
 * stable value text is used. Plain main, no library. Argument 0: MainActivity.java, 1: ChannelGridView.java, 2: Look.java.
 */
public final class StableTextHostTest {
    private static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String read(String path) throws Exception { return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8); }

    public static void main(String[] args) throws Exception {
        // ---- a row of boxes that does not fit gives every box at least its widest word (the Output box was a sliver)
        {
            final int[] fit = FairShare.widths(new int[] { 100, 50 }, new int[] { 60, 40 }, 200);
            final int[] tight = FairShare.widths(new int[] { 300, 150 }, new int[] { 200, 120 }, 400);
            final int[] tiny = FairShare.widths(new int[] { 300, 200 }, new int[] { 250, 200 }, 300);   // 250 : 200 of 300 = 166 + 133
            check(fit == null, "a row that fits is left as it was");
            check(tight != null && tight[1] >= 120 && tight[0] >= 200 && tight[0] + tight[1] <= 400 && tight[0] + tight[1] >= 398, "a tight row: each box at least its widest word, the row filled");
            check(tiny != null && tiny[0] + tiny[1] <= 300 && tiny[1] >= 130, "a very narrow row: the widest words are scaled down together, the last box keeps its share");
        }
        // ---- DisplayHold: at most one change per hold time, the newest value always comes out, nothing is invented
        DisplayHold h = new DisplayHold(100);
        check("1".equals(h.offer("1", 1000)), "the first value shows at once");
        check(h.offer("2", 1010) == null && "2".equals(h.pending()), "a change inside the hold waits");
        check(h.offer("3", 1050) == null && "3".equals(h.pending()), "the newest waiting value replaces the older one");
        check(h.waitMillis(1050) == 50, "it tells how long to wait (50 ms left)");
        check("3".equals(h.offer(h.pending(), 1100)), "after the hold the newest value is shown, not the one skipped");
        check(h.pending() == null && "3".equals(h.shown()), "nothing is left waiting");
        check(h.offer("3", 1110) == null && h.pending() == null, "the same value changes nothing");
        h.offer("4", 1120);
        check(h.offer("3", 1130) == null && h.pending() == null, "going back to the shown value cancels the waiting one");
        check("9".equals(h.force("9", 1131)) && "9".equals(h.shown()), "force shows a value at once (a state change must not wait)");
        check("x".equals(h.offer("x", 5000)), "a value after a long quiet time shows at once");
        check("y".equals(h.offer("y", 10)), "a clock that went backwards does not freeze the picture");
        // a run of 1000 values, one per millisecond: at most 1 change per 100 ms, and the very last value is shown after the hold
        DisplayHold run = new DisplayHold(100);
        int shownChanges = 0;
        String last = null;
        for (int t = 0; t < 1000; t++) {
            String s = run.offer(Integer.toString(t), 20000 + t);
            if (s != null) { shownChanges++; last = s; }
        }
        check(shownChanges <= 11 && shownChanges >= 9, "1000 values in one second change the picture about 10 times (" + shownChanges + ")");
        String tail = run.offer(run.pending(), 20999 + 100);
        check(tail != null && "999".equals(tail) && "999".equals(run.shown()), "the last value of a run is always shown (" + tail + ")");

        // ---- PlaybackSummary
        check("1,006.4 events/s".equals(PlaybackSummary.unit("1,006.4 events/sec")), "events/sec becomes events/s");
        check("2,005 events/s".equals(PlaybackSummary.unit("2,005 events/s")), "events/s stays");
        check("".equals(PlaybackSummary.unit(null)), "no text, no value");
        String[] v = PlaybackSummary.of("1,006.4 events/sec", "186,202 / 186,222", "37,926.401 ms / 38,000.000 ms", "93,583 / 7");
        check("1,006.4 events/s".equals(v[0]) && "186,202".equals(v[1]) && "37,926.401 ms".equals(v[2]) && "7".equals(v[3]),
                "output rate, queue now, current lag and events dropped come straight from the tile texts");
        String[] none = PlaybackSummary.of("", "", "", "");
        check(none[0].isEmpty() && none[1].isEmpty() && none[2].isEmpty() && none[3].isEmpty(), "empty tiles give empty values, nothing invented");
        check(PlaybackSummary.CAPTIONS.length == 4 && PlaybackSummary.LONGEST.length == 4, "four figures, each with a reserved width");

        // ---- ChannelActivityMark
        check(ChannelActivityMark.polyphony("3") == 3 && ChannelActivityMark.polyphony("1,024") == 1024, "polyphony is read from the cell text");
        check(ChannelActivityMark.polyphony("") == 0 && ChannelActivityMark.polyphony(null) == 0 && ChannelActivityMark.polyphony("-") == 0
                && ChannelActivityMark.polyphony("off") == 0, "no number, no activity");
        check(ChannelActivityMark.alpha(true, 100, 0) == 255, "full while sounding");
        check(ChannelActivityMark.alpha(false, 100, 0) == 0, "never sounded: no mark");
        check(ChannelActivityMark.alpha(false, 1000, 1000) == 255, "it starts fading from full");
        int mid = ChannelActivityMark.alpha(false, 1000 + ChannelActivityMark.FADE_MS / 2, 1000);
        check(mid > 100 && mid < 160, "half way through the fade it is about half (" + mid + ")");
        check(ChannelActivityMark.alpha(false, 1000 + ChannelActivityMark.FADE_MS, 1000) == 0, "gone after the fade time");

        // ---- the synth tab title
        check("Synth".equals(TabModel.synthTitle(false, false)) && TabModel.synthGreyed(false, false), "no synth selected: greyed SYNTH");
        check("Sonivox".equals(TabModel.synthTitle(true, false)) && !TabModel.synthGreyed(true, false), "Sonivox selected: SONIVOX");
        check("BASSMIDI".equals(TabModel.synthTitle(false, true)) && !TabModel.synthGreyed(false, true), "BASSMIDI selected: BASSMIDI");
        check("Synth".equals(TabModel.LABELS[TabModel.SONIVOX]), "the tab starts as Synth");

        // ---- sources
        if (args.length >= 3) {
            String main = read(args[0]), grid = read(args[1]), look = read(args[2]);
            check(!main.contains("toggleStatDebug") && !main.contains("statDebug") && !main.contains("Layout test"),
                    "the normal app has no layout test (a long press on a statistic does nothing)");
            check(!main.contains("setOnLongClickListener(new View.OnLongClickListener() {\n            @Override public boolean onLongClick(View v) { toggle"), "no long press on the tiles");
            check(main.contains("new StableValueText(") && main.contains("PlaybackSummary.of(") && main.contains("showWrapped(t[STAT_TEXT[i]], true)"),
                    "values use the stable text and one unit");
            check(main.contains("sectionCaption(\"Processing model\")") && main.contains("\"Playback statistics\""), "Setup has the PROCESSING MODEL header and the PLAYBACK STATISTICS box");
            check(main.contains("TabModel.synthTitle(") && main.contains("tabs.setLabel("), "the synth tab is named from the output");
            check(!main.contains("events/sec"), "the main screen never spells events/sec");
            check(grid.contains("ChannelActivityMark.alpha(") && grid.contains("ChannelActivityMark.polyphony("), "the Channels table draws the activity mark");
            check(look.contains("state_enabled, android.R.attr.state_checked"), "a locked switch still draws its track in the on and the off state");
        }

        System.out.println("StableTextHostTest: " + checks + " checks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
