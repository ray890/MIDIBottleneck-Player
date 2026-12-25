package org.midibottleneck.player;

/**
 * The colours of the touch Channels page that {@link Palette} has no role for: the visible grid (cell lines and the strong lines
 * under the headings and beside the Ch column), the zebra band, the heading fill, the forced-value wash, the quiet fill of a
 * channel that is off, and the sheet's handle. Palette.java belongs to another helper in this run, so the roles live in this
 * small class; {@link #pairs} lists what must keep its contrast (grid lines 3:1 against every fill they are drawn on, text 4.5:1)
 * and the host test checks every pair in light and dark. Pure Java; colours are 0xAARRGGBB.
 */
final class ChannelPalette {
    private ChannelPalette() { }

    // light
    private static final int L_BAND = 0xFFE9F0F2, L_OFF = 0xFFD9DFE4, L_HEADER = 0xFFD2E7ED, L_FORCED_FILL = 0xFFDCE9FB, L_LINE = 0xFF6A7983,
            L_STRONG = 0xFF3B4750, L_FORCED = 0xFF0C3D84, L_HISTORICAL = 0xFF525C67, L_OFF_TEXT = 0xFF414C56, L_HANDLE = 0xFF76828F;
    // dark
    private static final int D_BAND = 0xFF20252A, D_OFF = 0xFF0B0D0F, D_HEADER = 0xFF27363F, D_FORCED_FILL = 0xFF182B49, D_LINE = 0xFF72808B,
            D_STRONG = 0xFFB4C0CA, D_FORCED = 0xFF9EC6FF, D_HISTORICAL = 0xFFAAB5C0, D_OFF_TEXT = 0xFF9EA8B2, D_HANDLE = 0xFF7B858F;

    /** Fill of an enabled channel's row: the page surface; odd rows (1, 3, ...) take the band. */
    static int rowFill(Palette p, int row, boolean enabled) {
        if (!enabled) return p.dark ? D_OFF : L_OFF;
        return (row & 1) == 1 ? (p.dark ? D_BAND : L_BAND) : p.surface;
    }

    /** Text colour of a cell by the core's kind (ChannelColors.NORMAL, FORCED, HISTORICAL) on a row that is on or off. */
    static int text(Palette p, int style, boolean enabled) {
        switch (ChannelColors.color(style)) {
            case ChannelColors.FORCED: return p.dark ? D_FORCED : L_FORCED;
            case ChannelColors.HISTORICAL: return p.dark ? D_HISTORICAL : L_HISTORICAL;
            default: return enabled ? p.text : (p.dark ? D_OFF_TEXT : L_OFF_TEXT);
        }
    }

    /** The wash behind a forced value (a second cue besides blue bold); 0 when the cell is not forced. */
    static int cellWash(Palette p, int style) {
        return ChannelColors.color(style) == ChannelColors.FORCED ? (p.dark ? D_FORCED_FILL : L_FORCED_FILL) : 0;
    }

    /** The accent bar at the left edge of a forced cell. */
    static int forcedBar(Palette p) { return p.dark ? D_FORCED : L_FORCED; }

    static int headerFill(Palette p) { return p.dark ? D_HEADER : L_HEADER; }
    static int headerText(Palette p) { return p.dark ? p.text : p.text; }
    /** Thin line between cells (1 dp). */
    static int gridLine(Palette p) { return p.dark ? D_LINE : L_LINE; }
    /** Strong line under the headings, beside the Ch column and around the table (2 dp). */
    static int gridStrong(Palette p) { return p.dark ? D_STRONG : L_STRONG; }
    static int sheetHandle(Palette p) { return p.dark ? D_HANDLE : L_HANDLE; }

    /** {name, foreground, background, minimum ratio x 10}. Grid lines 3:1, text 4.5:1. */
    static Object[][] pairs(Palette p) {
        final int[] fills = { rowFill(p, 0, true), rowFill(p, 1, true), rowFill(p, 0, false) };
        final String[] fillNames = { "even row", "band row", "off row" };
        java.util.ArrayList<Object[]> out = new java.util.ArrayList<Object[]>();
        for (int i = 0; i < fills.length; i++) {
            out.add(new Object[] { "grid line on " + fillNames[i], gridLine(p), fills[i], 30 });
            out.add(new Object[] { "strong line on " + fillNames[i], gridStrong(p), fills[i], 30 });
            out.add(new Object[] { "historical text on " + fillNames[i], text(p, ChannelColors.HISTORICAL, true), fills[i], 45 });
            out.add(new Object[] { "forced text on " + fillNames[i], text(p, ChannelColors.FORCED, true), fills[i], 45 });
        }
        out.add(new Object[] { "text on even row", text(p, ChannelColors.NORMAL, true), fills[0], 45 });
        out.add(new Object[] { "text on band row", text(p, ChannelColors.NORMAL, true), fills[1], 45 });
        out.add(new Object[] { "text on off row", text(p, ChannelColors.NORMAL, false), fills[2], 45 });
        final int wash = cellWash(p, ChannelColors.FORCED);
        out.add(new Object[] { "forced text on its wash", text(p, ChannelColors.FORCED, true), wash, 45 });
        out.add(new Object[] { "grid line on the forced wash", gridLine(p), wash, 30 });
        out.add(new Object[] { "forced bar on the forced wash", forcedBar(p), wash, 30 });
        out.add(new Object[] { "heading text on heading fill", headerText(p), headerFill(p), 45 });
        out.add(new Object[] { "accent text on heading fill", p.accentText, headerFill(p), 45 });
        out.add(new Object[] { "strong line on heading fill", gridStrong(p), headerFill(p), 30 });
        out.add(new Object[] { "grid line on heading fill", gridLine(p), headerFill(p), 30 });
        out.add(new Object[] { "sheet handle on sheet", sheetHandle(p), p.surface, 30 });
        out.add(new Object[] { "strong line on the page background", gridStrong(p), p.background, 30 });
        return out.toArray(new Object[0][]);
    }
}
