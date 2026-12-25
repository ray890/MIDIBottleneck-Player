package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

/**
 * The parts of the Track routing page as the shared core hands them over (a flat String[], PlayerBridge.PR_FIELDS texts per
 * row, from routing_part_rows in app/routing_plain_view.h), plus the pure arithmetic of the parts list: the two lines of a
 * part's card, which rows a filter shows, which row a vertical position falls in, and the colours of the rows and of the
 * result banner. Every word comes from the core; this class only joins them. No Android classes, so the host test runs it.
 */
final class LaneRows {
    static final int FIELDS = PlayerBridge.PR_FIELDS;
    static final int NORMAL = 0, UNRESOLVED = 1, OMITTED = 2, WARNING = 3;
    /** The page's filters, in the order of the core's RoutingFilter: All, Changed, Left out, Problems. */
    static final int SHOW_ALL = 0, SHOW_CHANGED = 1, SHOW_LEFT_OUT = 2, SHOW_PROBLEMS = 3;

    private final String[] flat;

    LaneRows(String[] flat) {
        this.flat = flat == null ? new String[0] : flat;
    }

    int count() { return flat.length / FIELDS; }

    private String field(int row, int k) {
        String s = flat[row * FIELDS + k];
        return s == null ? "" : s;
    }

    private static int number(String s, int fallback) {
        try { return Integer.parseInt(s.trim()); } catch (NumberFormatException e) { return fallback; }
    }

    /** "Melody · ch 1". */
    String part(int row) { return field(row, PlayerBridge.PR_PART); }
    String instrument(int row) { return field(row, PlayerBridge.PR_INSTRUMENT); }
    String instrumentTip(int row) { return field(row, PlayerBridge.PR_INSTRUMENT_TIP); }
    String notes(int row) { return field(row, PlayerBridge.PR_NOTES); }
    String notesTip(int row) { return field(row, PlayerBridge.PR_NOTES_TIP); }
    /** -1 (a channel that is not available), 0 Automatic, 1..16 Channel N. */
    int playsOnIndex(int row) { return number(field(row, PlayerBridge.PR_PLAYS_ON_INDEX), -1); }
    /** "Automatic (channel 4)", "Channel 4", ... */
    String playsOn(int row) { return field(row, PlayerBridge.PR_PLAYS_ON); }
    String what(int row) { return field(row, PlayerBridge.PR_WHAT); }
    String whatTip(int row) { return field(row, PlayerBridge.PR_WHAT_TIP); }
    int filters(int row) { return number(field(row, PlayerBridge.PR_FILTERS), 0); }

    /** NORMAL, UNRESOLVED, OMITTED or WARNING. */
    int style(int row) {
        String s = field(row, PlayerBridge.PR_STYLE);
        if (s.length() == 1) {
            int v = s.charAt(0) - '0';
            if (v >= NORMAL && v <= WARNING) return v;
        }
        return NORMAL;
    }

    /** "12,004 notes": the first part of the core's notes tip ("12,004 notes, 30,112 MIDI events"), else the bare count. */
    String notesWords(int row) {
        String tip = notesTip(row);
        int cut = tip.indexOf(", ");
        return cut > 0 ? tip.substring(0, cut) : tip.isEmpty() ? notes(row) : tip;
    }

    /** First line of the card: "Melody · ch 1 — Grand Piano, 12,004 notes" (the part is drawn bold). */
    String headline(int row) { return part(row) + " — " + instrument(row) + ", " + notesWords(row); }

    /** Second line: "Plays on: Automatic (channel 4) · Own channel" (playsOnWord is the core's column word "Plays on"). */
    String detail(int row, String playsOnWord) { return playsOnWord + ": " + playsOn(row) + " · " + what(row); }

    /** The whole card in words, for screen readers: both lines and the tips. */
    String describe(int row, String playsOnWord) {
        StringBuilder b = new StringBuilder(headline(row)).append(". ").append(detail(row, playsOnWord)).append('.');
        if (!instrumentTip(row).isEmpty()) b.append(' ').append(instrumentTip(row));
        if (!whatTip(row).isEmpty()) b.append(' ').append(whatTip(row));
        return b.toString();
    }

    /** Whether a row with these filter bits (PlayerBridge.FILTER_*) is shown under filter {@code show} (SHOW_*). */
    static boolean matches(int bits, int show) {
        switch (show) {
            case SHOW_CHANGED: return (bits & PlayerBridge.FILTER_CHANGED) != 0;
            case SHOW_LEFT_OUT: return (bits & PlayerBridge.FILTER_LEFT_OUT) != 0;
            case SHOW_PROBLEMS: return (bits & PlayerBridge.FILTER_PROBLEM) != 0;
            default: return true;
        }
    }

    /** The model rows shown under filter {@code show}, in order. */
    int[] visible(int show) {
        final int n = count();
        int[] tmp = new int[n];
        int k = 0;
        for (int i = 0; i < n; i++) if (matches(filters(i), show)) tmp[k++] = i;
        int[] out = new int[k];
        System.arraycopy(tmp, 0, out, 0, k);
        return out;
    }

    /** The row the arrow keys come to from {@code row}, or -1 when they leave the list. */
    static int keyStep(int row, int count, int step) {
        final int to = Math.max(-1, Math.min(row, count - 1)) + step;
        return to >= 0 && to < count ? to : -1;
    }

    /**
     * The row at vertical offset {@code y} when row i ends (exclusive) at {@code bottoms[i]}; -1 for a position above the
     * first row or below the last one.
     */
    static int rowAt(int[] bottoms, int count, int y) {
        if (count <= 0 || y < 0 || y >= bottoms[count - 1]) return -1;
        int lo = 0, hi = count - 1;
        while (lo < hi) {
            int mid = (lo + hi) >>> 1;
            if (y < bottoms[mid]) hi = mid; else lo = mid + 1;
        }
        return lo;
    }

    /**
     * The fill of a row: the desktop grid's colours (none, MistyRose, LightCoral, LemonChiffon) in light mode and dark
     * equivalents in dark mode. The text on a tinted row is the plain text colour (the secondary one is too faint there).
     */
    static int tint(Palette p, int style) {
        if (p.dark) {
            return style == UNRESOLVED ? 0xFF4A2A2A : style == OMITTED ? 0xFF5E2B2B : style == WARNING ? 0xFF4A4520 : p.tile;
        }
        return style == UNRESOLVED ? 0xFFFFE4E1 : style == OMITTED ? 0xFFF08080 : style == WARNING ? 0xFFFFFACD : p.tile;
    }

    /** The fill of the result banner for a PlayerBridge.BANNER_* state: grey, green, yellow, orange, red, red. */
    static int bannerFill(Palette p, int state) {
        final int[] light = { 0xFFECEFF1, 0xFFDFF3E0, 0xFFFFF6C2, 0xFFFFE2BF, 0xFFFFDCD8, 0xFFFFDCD8 };
        final int[] dark = { 0xFF2F3336, 0xFF1E3A22, 0xFF3D3815, 0xFF45300F, 0xFF4A2323, 0xFF4A2323 };
        final int i = state < 0 || state > 5 ? 0 : state;
        return p.dark ? dark[i] : light[i];
    }

    /** The banner's edge and the dot of the pinned one-line copy, in the same colour family, strong enough to see. */
    static int bannerEdge(Palette p, int state) {
        final int[] light = { 0xFF6B7378, 0xFF2E7D32, 0xFF8A6D00, 0xFFB45309, 0xFFC62828, 0xFFC62828 };
        final int[] dark = { 0xFF9AA4AA, 0xFF66BB6A, 0xFFE0C341, 0xFFFFA24D, 0xFFFF7A70, 0xFFFF7A70 };
        final int i = state < 0 || state > 5 ? 0 : state;
        return p.dark ? dark[i] : light[i];
    }
}
