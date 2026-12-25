package org.midibottleneck.player;

/**
 * the plain-Java part of the queue pressure meter of the main screen. The queue pressure meter keeps the Windows meter's rule
 * and colours ({@link MeterColors}, light mode exactly {@code pressure_color} of frontends/win32/controls.cpp); every text colour
 * passes 4.5:1 in both modes. Run: java -cp OUT org.midibottleneck.player.MeterHostTest
 */
public final class MeterHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) {
        // ---- the pressure rule is the Windows one
        check(MeterColors.level(0.0, false) == MeterColors.OK && MeterColors.level(0.6499, false) == MeterColors.OK, "below 65 % is green");
        check(MeterColors.level(0.65, false) == MeterColors.WATCH && MeterColors.level(0.8999, false) == MeterColors.WATCH, "65 % to 90 % is amber");
        check(MeterColors.level(0.9, false) == MeterColors.HIGH && MeterColors.level(1.0, false) == MeterColors.HIGH, "90 % to 100 % is red");
        check(MeterColors.level(1.0001, false) == MeterColors.OVER, "above 100 % is purple");
        check(MeterColors.level(0.1, true) == MeterColors.HIGH, "the overflow pulse makes it red");
        check(MeterColors.level(1.5, true) == MeterColors.OVER, "above 100 % stays purple while the pulse shows");
        check(MeterColors.ratio(30, 40) == 0.75 && MeterColors.ratio(5, 0) == 5.0 && MeterColors.ratio(-3, 10) == 0.0, "ratio = occupied / max(1, limit), never negative");

        // ---- the light colours are the Windows ones (RGB values of pressure_color and the bar's grey)
        check(MeterColors.fill(false, MeterColors.OK) == rgb(65, 165, 90), "light green is RGB(65,165,90)");
        check(MeterColors.fill(false, MeterColors.WATCH) == rgb(215, 155, 35), "light amber is RGB(215,155,35)");
        check(MeterColors.fill(false, MeterColors.HIGH) == rgb(210, 70, 70), "light red is RGB(210,70,70)");
        check(MeterColors.fill(false, MeterColors.OVER) == rgb(155, 75, 190), "light purple is RGB(155,75,190)");
        check(MeterColors.track(false) == rgb(225, 228, 232) && MeterColors.outline(false) == rgb(155, 160, 166), "light track and outline are the Windows greys");

        // ---- contrast: the four text colours on the surface in both modes, and through Palette.pairs()
        for (boolean dark : new boolean[] { false, true }) {
            Palette p = Palette.of(dark);
            for (int level = 0; level < MeterColors.LEVELS; level++) {
                double r = Palette.contrast(MeterColors.text(dark, level), p.surface);
                check(r >= 4.5, (dark ? "dark" : "light") + " pressure text level " + level + " on surface is " + r);
                // the bar itself must be told apart from the empty track and from the surface (graphics need 1.5:1 here, a thin
                // outline carries the shape)
                check(Palette.contrast(MeterColors.fill(dark, level), MeterColors.track(dark)) >= 1.5,
                        (dark ? "dark" : "light") + " bar level " + level + " differs from the track");
            }
            int found = 0;
            for (Palette.Pair pair : p.pairs()) if (pair.name.startsWith("queue pressure text")) found++;
            check(found == MeterColors.LEVELS, "Palette.pairs() lists the four pressure text colours (" + (dark ? "dark" : "light") + ")");
            check(MeterColors.levelColors(dark).length == MeterColors.levelStops().length, "level bar colours and stops match");
        }

        // ---- Level with the limiter on goes to rest when a song ends by itself
        final ClipLight li = new ClipLight();
        li.step(0, 1000);
        int lit = li.step(5, 1100);
        check(ClipLight.limitNow(lit, 0.9, 20.5) == 20.5, "the limiter works: Level shows how much");
        lit = li.step(5, 1600);
        check(ClipLight.limitNow(lit, 0.4, 20.5) == 20.5, "the light is still lit and sound rings: the figure stays with the light");
        check(ClipLight.limitNow(lit, 0, 20.5) == 0, "nothing sounds: Level rests at once, the light still lit or not");
        lit = li.step(5, 2200);
        check(ClipLight.limitNow(lit, 0.4, 20.5) == 0, "the light is out: Level shows the real level, not the highest since the start");

        System.out.println("MeterHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }

    private static int rgb(int r, int g, int b) { return 0xFF000000 | (r << 16) | (g << 8) | b; }
}
