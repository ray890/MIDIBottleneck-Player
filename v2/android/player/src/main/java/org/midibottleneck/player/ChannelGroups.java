package org.midibottleneck.player;

/**
 * Which columns of the Channels table show at once. A phone in portrait has room for about five columns, so the 15 value
 * columns are offered in groups (Mix, Sound, Activity) and as All; the Ch column is always there. A group that is narrower than
 * the screen is stretched to fill it, so a group never leaves a gap; one that is wider scrolls sideways. Nothing is removed: the
 * All group shows every column of the desktop window. Column numbers are the core's: 0 Ch, 1 Polyphony, 2 Peak polyphony,
 * 3 Sent, 4 Dropped, 5 Override filtered, 6 Bank MSB, 7 Bank LSB, 8 Program, 9 Volume, 10 Expr, 11 Pan, 12 Sustain, 13 Pitch bend,
 * 14 Aftertouch, 15 Position. Pure Java, host-tested.
 */
final class ChannelGroups {
    private ChannelGroups() { }

    static final int MIX = 0, SOUND = 1, ACTIVITY = 2, ALL = 3, COUNT = 4;
    static final String[] NAMES = { "Mix", "Sound", "Activity", "All" };

    private static final int[][] COLUMNS = {
        { 0, 9, 10, 11, 12, 13, 14 },
        { 0, 6, 7, 8 },
        { 0, 1, 2, 3, 4, 5, 15 },
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    };

    /** The column numbers of a group, the Ch column first. */
    static int[] columns(int group) { return COLUMNS[group < 0 || group >= COUNT ? ALL : group].clone(); }

    /** The group a page opens with: the whole table where the width allows (landscape), the mixer columns in portrait. */
    static int auto(boolean landscape) { return landscape ? ALL : MIX; }

    /**
     * The width of each shown column: its natural width, and when the shown columns together are narrower than the viewport the
     * surplus is shared by the value columns in proportion to their width (the Ch column keeps its own).
     */
    static int[] fit(int[] natural, int[] ids, int viewport) {
        final int[] out = new int[ids.length];
        int total = 0, valueTotal = 0;
        for (int i = 0; i < ids.length; i++) {
            out[i] = natural[ids[i]];
            total += out[i];
            if (ids[i] != 0) valueTotal += out[i];
        }
        final int extra = viewport - total;
        if (extra <= 0 || valueTotal <= 0) return out;
        int given = 0, last = -1;
        for (int i = 0; i < ids.length; i++) {
            if (ids[i] == 0) continue;
            final int add = (int) ((long) extra * out[i] / valueTotal);
            out[i] += add;
            given += add;
            last = i;
        }
        if (last >= 0) out[last] += extra - given;   // rounding leftovers
        return out;
    }

    /** The position of a column number inside the shown columns, or -1. */
    static int indexOf(int[] ids, int column) {
        for (int i = 0; i < ids.length; i++) if (ids[i] == column) return i;
        return -1;
    }

    /** The first of Mix, Sound, Activity that shows a column (All for the rest): where to switch to reach a hidden column. */
    static int groupOf(int column) {
        for (int g = 0; g < ALL; g++) if (indexOf(COLUMNS[g], column) >= 0) return g;
        return ALL;
    }
}
