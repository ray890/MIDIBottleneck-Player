package org.midibottleneck.player;

/**
 * The colours of the two meters of the main screen, pure Java (no Android classes) so the host tests can check them: the
 * queue pressure bar, which keeps the Windows version's colours exactly (green below 65 %, amber from 65 %, red from 90 % or
 * while the overflow pulse shows, purple above 100 %; see {@code pressure_color} in frontends/win32/controls.cpp), and the
 * level bar of the built-in synth (green, then amber, then red towards the top).
 *
 * Light mode uses the Windows fills as they are. The Windows text is drawn in the fill colour, which is too pale for
 * 4.5:1 on white, so the text takes a darker shade of the same colour. Dark mode lightens both so they read on the dark
 * surface. {@link Palette#pairs()} lists the text pairs, so the contrast test covers them in both modes.
 */
final class MeterColors {
    private MeterColors() { }

    /** Pressure levels, as the Windows meter's four colours. */
    static final int OK = 0, WATCH = 1, HIGH = 2, OVER = 3;
    static final int LEVELS = 4;

    private static final int[] FILL_LIGHT = { 0xFF41A55A, 0xFFD79B23, 0xFFD24646, 0xFF9B4BBE };   // RGB(65,165,90) (215,155,35) (210,70,70) (155,75,190)
    private static final int[] TEXT_LIGHT = { 0xFF1F6B34, 0xFF7A5200, 0xFFA52A2A, 0xFF7A2F96 };
    private static final int[] FILL_DARK = { 0xFF6FCB86, 0xFFEBB955, 0xFFEF8383, 0xFFC38CDB };
    private static final int[] TEXT_DARK = FILL_DARK;

    /** The level of the pressure {@code ratio} (occupied / limit); the same rule as the Windows meter. */
    static int level(double ratio, boolean overflowPulse) {
        if (ratio > 1.0) return OVER;
        if (overflowPulse || ratio >= 0.9) return HIGH;
        return ratio >= 0.65 ? WATCH : OK;
    }

    /** occupied / max(1, limit), never negative. */
    static double ratio(long occupied, long limit) {
        return Math.max(0, occupied) / (double) Math.max(1, limit);
    }

    static int fill(boolean dark, int level) { return (dark ? FILL_DARK : FILL_LIGHT)[level]; }

    /** The colour of the text that goes with a level (4.5:1 against the surface in both modes). */
    static int text(boolean dark, int level) { return (dark ? TEXT_DARK : TEXT_LIGHT)[level]; }

    /** Empty part of the pressure bar: the Windows light grey RGB(225,228,232), and a dark grey in dark mode. */
    static int track(boolean dark) { return dark ? 0xFF3A424B : 0xFFE1E4E8; }

    /** Outline of the pressure bar: the Windows RGB(155,160,166), a lighter grey in dark mode. */
    static int outline(boolean dark) { return dark ? 0xFF7B858F : 0xFF9BA0A6; }

    /** Colours of the level bar (same fills as the pressure bar): green, then amber, then red. */
    static int[] levelColors(boolean dark) { return new int[] { fill(dark, OK), fill(dark, OK), fill(dark, WATCH), fill(dark, HIGH) }; }

    /** Where they sit: green up to 30 %, amber at 65 %, red from 92 % (P15: the colours start to change sooner than the first design's 60 / 85 %, so a moderate level already shows amber). */
    static float[] levelStops() { return new float[] { 0f, 0.3f, 0.65f, 0.92f }; }
}
