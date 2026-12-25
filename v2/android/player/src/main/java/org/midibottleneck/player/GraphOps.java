package org.midibottleneck.player;

/**
 * The drawing steps of the Analysis graph as the native code hands them over (one int[] per frame, texts in a String[]).
 * The same steps the Windows and Linux windows draw. No Android classes, so the host test runs it. Keep the constants in step
 * with enum GraphOp and enum GraphColor in player_jni.cpp (the host test compares them).
 *
 * Steps (ints after the code):
 *   FILL x y w h color alpha          STROKE_RECT x y w h color alpha (a one-pixel outline, half a pixel inside)
 *   LINE x0 y0 x1 y1 color alpha dash width10 (dash 0 solid, 1 dashed, 2 dotted, 3 dash-dot; width in tenths of a pixel)
 *   POLY x0 color width10 count y...  (one point per pixel column from x0)
 *   DIAMOND cx cy r color alpha       TEXT x y w h color flags alpha textIndex (flags: align 0 left, 1 centre, 2 right; +4 shortens)
 */
final class GraphOps {
    static final int FILL = 0, STROKE_RECT = 1, LINE = 2, POLY = 3, DIAMOND = 4, TEXT = 5;

    static final int C_BACKGROUND = 0, C_FOREGROUND = 1, C_SILVER = 2, C_GRID = 3, C_EVENTS = 4, C_BYTES = 5, C_GATE = 6,
            C_CAPACITY = 7, C_OVERFLOW = 8, C_TICK = 9, C_CLUSTER = 10, C_PRESSURE_LOW = 11, C_PRESSURE_MEDIUM = 12,
            C_PRESSURE_HIGH = 13, C_PRESSURE_OVER = 14, C_PLAYBACK_MARKER = 15, C_OUTPUT_MARKER = 16, C_OVERLAY_BACKGROUND = 17,
            C_OVERLAY_OUTLINE = 18, C_OVERLAY_TEXT = 19, C_PIN = 20, C_HOVER = 21, C_TIP_BACKGROUND = 22, C_TIP_TEXT = 23,
            C_COUNT = 24;

    static final int ALIGN_LEFT = 0, ALIGN_CENTER = 1, ALIGN_RIGHT = 2, SHORTEN = 4;

    private GraphOps() { }

    /**
     * The width in device pixels of the graph's solid series line, as the core makes it (player_jni.cpp analysis_static_ops:
     * 1.5 canonical pixels, rounded up, at least one pixel). The dotted, dashed and cursor lines are drawn as wide.
     */
    static float seriesWidth(float density) {
        final int p3 = Math.round(3 * density);
        return Math.max(1, p3 / 2 + p3 % 2);
    }

    /**
     * The stroke width in device pixels of a LINE step. The pin, the playback and output markers (dotted, dash-dot) and the
     * capacity line (dashed) are as thick as the solid series line, never thinner than the step asks. Every other line
     * (grid, ticks, hover) keeps its own width.
     */
    static float lineWidth(int color, int width10, float density) {
        final float own = width10 / 10f;
        if (color == C_PIN || color == C_PLAYBACK_MARKER || color == C_OUTPUT_MARKER || color == C_CAPACITY)
            return Math.max(own, seriesWidth(density));
        return own;
    }

    /**
     * The on/off lengths (device pixels) of a dash kind (0 solid = null, 1 dashed, 2 dotted, 3 dash-dot). A hairline keeps
     * the desktop's patterns; anything thicker gets dots as wide as the line, so "dotted" and "dash-dot" still read as dots.
     */
    static float[] dash(int kind, float density, float width) {
        final boolean thick = width > 1.5f;
        switch (kind) {
            case 1: return new float[] { 5 * density, 3 * density };
            case 2: return thick ? new float[] { width, width * 1.2f } : new float[] { density, 2 * density };
            case 3: return thick ? new float[] { 5 * density, 2 * density, width, 2 * density }
                    : new float[] { 5 * density, 2 * density, density, 2 * density };
            default: return null;
        }
    }

    /** The number of ints of the step that starts at {@code at} (code included), or -1 when the code is unknown or the step is cut off. */
    static int length(int[] ops, int at) {
        if (at < 0 || at >= ops.length) return -1;
        int n;
        switch (ops[at]) {
            case FILL: case STROKE_RECT: n = 7; break;
            case LINE: n = 9; break;
            case POLY:
                if (at + 4 >= ops.length) return -1;
                n = 5 + Math.max(0, ops[at + 4]);
                break;
            case DIAMOND: n = 6; break;
            case TEXT: n = 9; break;
            default: return -1;
        }
        return at + n <= ops.length ? n : -1;
    }

    /** True when every step of the frame is complete and every text step points into {@code textCount} texts. */
    static boolean valid(int[] ops, int textCount) {
        int at = 0;
        while (at < ops.length) {
            int n = length(ops, at);
            if (n < 0) return false;
            if (ops[at] == TEXT && (ops[at + 8] < 0 || ops[at + 8] >= textCount)) return false;
            at += n;
        }
        return true;
    }
}
