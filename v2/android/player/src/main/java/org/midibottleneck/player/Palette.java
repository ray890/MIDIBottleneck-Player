package org.midibottleneck.player;

/**
 * The colours of the player in one place, light and dark. Pure Java (no Android classes) so that the host tests can
 * compute the WCAG contrast of every text/background pair ({@link #pairs()}) and compare the theme-level colours with
 * {@code res/values/colors.xml} and {@code res/values-night/colors.xml}. Colours are 0xAARRGGBB ints.
 *
 * Roles: {@code background} the window, {@code surface} cards, menu, transport bar, {@code tile} the statistics cells,
 * {@code tonal} the fill of secondary buttons, {@code accent} primary buttons / checked controls / slider, {@code bar} the top
 * bar (also under the status bar), {@code inputBorder} the outline of fields and spinners (3:1 against the surface).
 */
public final class Palette {
    public final boolean dark;
    public final int background, surface, tile, tonal, tonalPressed;
    public final int text, textSecondary, disabledText, disabledFill;
    public final int accent, accentPressed, onAccent, accentText;
    public final int bar, onBar, onBarSecondary;
    public final int inputBorder, outline, track, warn, onBarError;

    /** the colour of the value text of a setting that is set to something extreme (orange; see ExtremeValues). */
    public int extreme() { return org.midibottleneck.words.ExtremeValues.colour(dark); }

    /**
     * the amber of a Bluetooth device being connected from the Output list (the Output box, its open list
     * and the top bar's output name). Light: dark amber #8A6500 (a yellow-brown, hue about 44 degrees; the extreme orange #9C4400
     * is about 26 degrees and redder); dark: soft yellow #F2C94C (the extreme orange there is #FFA040).
     */
    /**
     * "slightly more contrasting background colours between the interactive and non-interactive boxes"):
     * the hairline round a box that can be changed: the accent faded into the tonal fill, 3:1 or more against the page (WCAG
     * non-text contrast) in both themes. Figures keep the flat tile.
     */
    public int editOutline() {
        final double share = dark ? 0.45 : 0.7;
        int out = 0xFF000000;
        for (int sh = 0; sh <= 16; sh += 8) out |= ((int) Math.round(((accent >> sh) & 0xFF) * share + ((tonal >> sh) & 0xFF) * (1 - share)) & 0xFF) << sh;
        return out;
    }

    public int connecting() { return dark ? 0xFFF2C94C : 0xFF8A6500; }

    /** The same amber on the top bar: light yellow #FFDE8A on the light theme's teal bar, #F2C94C on the dark bar. */
    public int onBarConnecting() { return dark ? 0xFFF2C94C : 0xFFFFDE8A; }

    /** The colour of the value a number box shows: the extreme colour when {@code isExtreme}, otherwise the usual accent text. */
    public int numberValueText(boolean isExtreme) { return isExtreme ? extreme() : accentText; }

    /** The colour of the value a drop-down box shows: normal text while the box can be used, the disabled colour while it is turned off. */
    public int shownValueText(boolean boxEnabled) { return boxEnabled ? text : disabledText; }

    private Palette(boolean dark, int background, int surface, int tile, int tonal, int tonalPressed, int text, int textSecondary,
                    int disabledText, int disabledFill, int accent, int accentPressed, int onAccent, int accentText,
                    int bar, int onBar, int onBarSecondary, int inputBorder, int outline, int track, int warn, int onBarError) {
        this.dark = dark;
        this.background = background; this.surface = surface; this.tile = tile; this.tonal = tonal; this.tonalPressed = tonalPressed;
        this.text = text; this.textSecondary = textSecondary; this.disabledText = disabledText; this.disabledFill = disabledFill;
        this.accent = accent; this.accentPressed = accentPressed; this.onAccent = onAccent; this.accentText = accentText;
        this.bar = bar; this.onBar = onBar; this.onBarSecondary = onBarSecondary; this.inputBorder = inputBorder; this.outline = outline; this.track = track; this.warn = warn; this.onBarError = onBarError;
    }

    // Design option F ("Pro console"): a teal accent. Dark is F's own set; light keeps the same roles with a
    // deep teal that stays at 4.5:1 or better on white, on the light tonal fill and on the page background. In light mode the
    // top bar is the deep teal (white text); in dark mode it is the surface colour, so the bar and the tab strip read as one.
    private static final Palette LIGHT = new Palette(false,
            0xFFEEF3F4, 0xFFFFFFFF, 0xFFF0F4F5, 0xFFD7ECF0, 0xFFC2E0E6,
            0xFF1B1F24, 0xFF4A5560, 0xFF7D8791, 0xFFE9EDF1,
            0xFF00677A, 0xFF004D5C, 0xFFFFFFFF, 0xFF00677A,
            0xFF00677A, 0xFFFFFFFF, 0xFFCDE8EE,
            0xFF76828F, 0xFFD0DADD, 0xFFC5D3D8, 0xFFB3261E, 0xFFFFD2CE);

    private static final Palette DARK = new Palette(true,
            0xFF101214, 0xFF181B1E, 0xFF1E2226, 0xFF272C31, 0xFF343A41,
            0xFFE7ECF2, 0xFF9EA8B2, 0xFF6B7580, 0xFF1B1F23,
            0xFF4DD0E1, 0xFF80DEEA, 0xFF00252B, 0xFF4DD0E1,
            0xFF181B1E, 0xFFE7ECF2, 0xFF9EA8B2,
            0xFF7B858F, 0xFF2D3238, 0xFF3A424B, 0xFFFF8B80, 0xFFFF8B80);

    public static Palette light() { return LIGHT; }
    public static Palette dark() { return DARK; }
    public static Palette of(boolean dark) { return dark ? DARK : LIGHT; }

    /** One text/background (or control/background) combination that must keep a minimum contrast ratio. */
    public static final class Pair {
        public final String name;
        public final int fg, bg;
        public final double min;
        Pair(String name, int fg, int bg, double min) { this.name = name; this.fg = fg; this.bg = bg; this.min = min; }
        public double ratio() { return contrast(fg, bg); }
    }

    /** Text pairs need 4.5:1 (WCAG AA); controls and field outlines need 3:1 (WCAG 1.4.11). Disabled text is exempt. */
    public Pair[] pairs() {
        // the queue pressure meter's text, one pair per level (the bar's own colours are the Windows ones, see MeterColors)
        String[] levelNames = { "ok (green)", "watch (amber)", "high (red)", "over (purple)" };
        Pair[] meter = new Pair[MeterColors.LEVELS];
        for (int i = 0; i < meter.length; i++)
            meter[i] = new Pair("queue pressure text, " + levelNames[i] + ", on surface", MeterColors.text(dark, i), surface, 4.5);
        Pair[] base = basePairs();
        Pair[] all = new Pair[base.length + meter.length];
        System.arraycopy(base, 0, all, 0, base.length);
        System.arraycopy(meter, 0, all, base.length, meter.length);
        return all;
    }

    private Pair[] basePairs() {
        return new Pair[] {
            new Pair("text on background", text, background, 4.5),
            new Pair("text on surface", text, surface, 4.5),
            new Pair("text on tile", text, tile, 4.5),
            new Pair("secondary text on background", textSecondary, background, 4.5),
            new Pair("secondary text on surface", textSecondary, surface, 4.5),
            new Pair("secondary text on tile", textSecondary, tile, 4.5),
            new Pair("heading (accent text) on surface", accentText, surface, 4.5),
            new Pair("heading (accent text) on background", accentText, background, 4.5),
            new Pair("primary button text on accent", onAccent, accent, 4.5),
            new Pair("primary button text on accent, pressed", onAccent, accentPressed, 4.5),
            new Pair("secondary button text on tonal", accentText, tonal, 4.5),
            new Pair("secondary button text on tonal, pressed", accentText, tonalPressed, 4.5),
            new Pair("text on tonal (theme button text)", text, tonal, 4.5),
            new Pair("top bar text on bar", onBar, bar, 4.5),
            new Pair("top bar secondary text (file and output line) on bar", onBarSecondary, bar, 4.5),
            new Pair("heading (accent text) on tile", accentText, tile, 4.5),
            new Pair("tab text (selected, accent) on surface", accentText, surface, 4.5),
            new Pair("tab text (not selected) on surface", textSecondary, surface, 4.5),
            new Pair("switch on: knob on accent track", onAccent, accent, 3.0),
            new Pair("warning text on surface", warn, surface, 4.5),
            new Pair("red \"(unplugged)\" output name in the top bar on bar", onBarError, bar, 4.5),
            new Pair("warning text on tile (a problem value in the synth statistics)", warn, tile, 4.5),
            // the amber Output entry is drawn on the box (surface; tile while pressed) and in its open list (the red
            // entry is the warning colour, checked on surface and tile above)
            new Pair("amber \"connecting\" Output entry on surface", connecting(), surface, 4.5),
            new Pair("amber \"connecting\" Output entry on the pressed box (tile)", connecting(), tile, 4.5),
            new Pair("amber \"connecting\" Output entry on background", connecting(), background, 4.5),
            new Pair("amber \"connecting\" output name in the top bar on bar", onBarConnecting(), bar, 4.5),
            // an extreme value is drawn on the editable box's fill (tonal, tonalPressed while touched); also on the page and the surface
            new Pair("extreme value (orange) on tonal (editable box)", extreme(), tonal, 4.5),
            new Pair("extreme value (orange) on tonal, pressed", extreme(), tonalPressed, 4.5),
            new Pair("extreme value (orange) on surface", extreme(), surface, 4.5),
            new Pair("extreme value (orange) on background", extreme(), background, 4.5),
            new Pair("field outline on surface", inputBorder, surface, 3.0),
            new Pair("accent control on surface", accent, surface, 3.0),
            new Pair("secondary text (unchecked box) on surface", textSecondary, surface, 3.0),
            new Pair("editable box outline on background (P21-SVXLAYOUT)", editOutline(), background, 3.0),
            new Pair("editable box outline on tile (beside a figure)", editOutline(), tile, 2.5),
        };
    }

    // ---- WCAG 2.x contrast
    private static double channel(int c) {
        double s = c / 255.0;
        return s <= 0.03928 ? s / 12.92 : Math.pow((s + 0.055) / 1.055, 2.4);
    }

    public static double luminance(int argb) {
        return 0.2126 * channel((argb >> 16) & 0xFF) + 0.7152 * channel((argb >> 8) & 0xFF) + 0.0722 * channel(argb & 0xFF);
    }

    public static double contrast(int a, int b) {
        double la = luminance(a), lb = luminance(b);
        double hi = Math.max(la, lb), lo = Math.min(la, lb);
        return (hi + 0.05) / (lo + 0.05);
    }
}
