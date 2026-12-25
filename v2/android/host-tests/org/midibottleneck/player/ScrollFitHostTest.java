package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/** the opening scroll of Track routing. Plain main. Argument 0: the player source folder. */
public final class ScrollFitHostTest {
    private static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) throws Exception {
        check(ScrollFit.extraScroll(1500, 1700, 0, 1800, 2400) == 0, "a box already whole in view needs no scroll");
        check(ScrollFit.extraScroll(1700, 1900, 0, 1800, 2400) == 100, "a box half cut moves by the cut part (100 px)");
        check(ScrollFit.extraScroll(1700, 1900, 50, 1800, 2400) == 50, "the part already scrolled is counted");
        check(ScrollFit.extraScroll(1700, 2100, 0, 1800, 2400) == 300, "a box cut by 300 px moves by 300");
        check(ScrollFit.extraScroll(1700, 3000, 0, 1800, 4000) == 1200, "a box taller than the area: moves until its bottom shows, never past its own top");
        check(ScrollFit.extraScroll(1700, 1900, 0, 1800, 1850) == 50, "never past the end of the content");
        check(ScrollFit.extraScroll(1700, 1900, 0, 1800, 1800) == 0, "content that fits does not scroll");
        // a choice list that scrolls opens with the row above the chosen one in sight
        check(ScrollFit.belowRowAbove(192, 192, 800) == 192, "room for both: the row above shows whole");
        check(ScrollFit.belowRowAbove(192, 300, 400) == 100, "no room for both: the chosen row whole, the lower part of the row above");
        check(ScrollFit.belowRowAbove(192, 400, 400) == 0 && ScrollFit.belowRowAbove(192, 500, 400) == 0, "a chosen row as high as the list or higher begins at the top");
        String ui = new String(Files.readAllBytes(Paths.get(args[0] + "/Ui.java")), StandardCharsets.UTF_8);
        check(ui.contains("setSelectionFromTop(chosen, ScrollFit.belowRowAbove("), "the choice windows open that way");
        String src = new String(Files.readAllBytes(Paths.get(args[0] + "/TrackRoutingActivity.java")), StandardCharsets.UTF_8);
        check(src.contains("ScrollFit.extraScroll("), "Track routing applies the opening scroll");
        check(src.contains("openingFit = false"), "a touch on the page ends the opening scroll");
        System.out.println(checks + " checks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
