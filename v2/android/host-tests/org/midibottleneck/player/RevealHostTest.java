package org.midibottleneck.player;

/** what "Show details" and a group's heading open is scrolled into view. */
public final class RevealHostTest {
    private static int checks, failures;

    private static void check(int got, int want, String what) {
        checks++;
        if (got != want) { failures++; System.out.println("FAIL " + what + ": " + got + ", wanted " + want); }
    }

    public static void main(String[] args) {
        // the page shows 1000 to 3000
        check(Reveal.by(1500, 2500, 1000, 2000, 20), 0, "all of it is on the screen: the page stays");
        check(Reveal.by(1500, 3300, 1000, 2000, 20), 320, "a little below the edge: scrolled just that far");
        check(Reveal.by(2800, 3800, 1000, 2000, 20), 820, "opened wholly below the edge (the button at the page's end)");
        check(Reveal.by(2800, 9000, 1000, 2000, 20), 1780, "longer than the screen: what was tapped stays on the screen");
        check(Reveal.by(1005, 9000, 1000, 2000, 20), 0, "tapped at the very top: the page stays");
        System.out.println("RevealHostTest: " + checks + " checks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
