package org.midibottleneck.player;

/**
 * The colours of the Analysis graph by role ({@link GraphOps}.C_*): the desktop window's (v1) colours. The graph is a dark
 * panel in the light and the dark theme alike, as on the desktop, because the shared legend names the colours ("White dots:
 * playback timeline", "Blue: source MIDI", "Amber: projected gate output", ...) and those words must stay true; the page
 * around the panel follows {@link Palette}. Pure Java, so the host test checks that every text and line stays readable on
 * the panel. Colours are 0xAARRGGBB.
 */
final class GraphColors {
    private static final int[] COLORS = new int[GraphOps.C_COUNT];

    private static void set(int role, int rgb) { COLORS[role] = 0xFF000000 | rgb; }

    static {
        set(GraphOps.C_BACKGROUND, 0x181B20);
        set(GraphOps.C_FOREGROUND, 0xDCDCDC);
        set(GraphOps.C_SILVER, 0xC0C0C0);
        set(GraphOps.C_GRID, 0x414B56);
        set(GraphOps.C_EVENTS, 0x3FBEFF);
        set(GraphOps.C_BYTES, 0xFFAE42);
        set(GraphOps.C_GATE, 0xFFBE5C);
        set(GraphOps.C_CAPACITY, 0x6EDC82);
        set(GraphOps.C_OVERFLOW, 0xEB4141);
        set(GraphOps.C_TICK, 0x9BA5AF);
        set(GraphOps.C_CLUSTER, 0xC35ADC);
        set(GraphOps.C_PRESSURE_LOW, 0x4B9660);
        set(GraphOps.C_PRESSURE_MEDIUM, 0xE6AA2D);
        set(GraphOps.C_PRESSURE_HIGH, 0xE64141);
        set(GraphOps.C_PRESSURE_OVER, 0x9B4BBE);
        set(GraphOps.C_PLAYBACK_MARKER, 0xCDE1FF);
        set(GraphOps.C_OUTPUT_MARKER, 0x82E6B9);
        set(GraphOps.C_OVERLAY_BACKGROUND, 0x0C0F13);
        set(GraphOps.C_OVERLAY_OUTLINE, 0xBEC3CA);
        set(GraphOps.C_OVERLAY_TEXT, 0xF5F5F5);
        set(GraphOps.C_PIN, 0xFFFFFF);
        set(GraphOps.C_HOVER, 0xF5D764);
        set(GraphOps.C_TIP_BACKGROUND, 0x282C32);
        set(GraphOps.C_TIP_TEXT, 0xFFFFFF);
    }

    private GraphColors() { }

    /** The colour of every role (a copy). */
    static int[] colors() { return COLORS.clone(); }

    /** The same colour with its alpha multiplied by {@code alpha} (0..255). */
    static int withAlpha(int color, int alpha) {
        int a = Math.round(((color >>> 24) & 0xFF) * (alpha / 255f));
        return (a << 24) | (color & 0xFFFFFF);
    }
}
