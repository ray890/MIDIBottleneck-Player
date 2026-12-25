package org.midibottleneck.player.picker;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/** Sorting, filtering and the texts of a listing (plain Java, host-tested). */
public final class Entries {
    private Entries() { }

    public static final int BY_NAME = 0, BY_NEWEST = 1, BY_SIZE = 2;
    public static final String[] SORT_LABELS = { "Name", "Newest", "Size" };

    /** Keeps folders and the files {@code filter} accepts; names starting with a dot are dropped. */
    public static List<Entry> shown(List<Entry> all, NameFilter filter) {
        List<Entry> out = new ArrayList<Entry>(all.size());
        for (Entry e : all) {
            if (e.name.isEmpty() || e.name.charAt(0) == '.') continue;
            if (e.dir || filter == null || filter.accept(e.name)) out.add(e);
        }
        return out;
    }

    /** Folders first (always by name), then files by name, newest first, or largest first; ties by name. */
    public static void sort(List<Entry> list, final int by) {
        Collections.sort(list, new Comparator<Entry>() {
            @Override public int compare(Entry a, Entry b) {
                if (a.dir != b.dir) return a.dir ? -1 : 1;
                if (!a.dir) {
                    if (by == BY_NEWEST && a.modified != b.modified) return a.modified > b.modified ? -1 : 1;
                    if (by == BY_SIZE && a.size != b.size) return a.size > b.size ? -1 : 1;
                }
                return naturalCompare(a.name, b.name);
            }
        });
    }

    /** Case-insensitive, digit runs compared as numbers ("track2" before "track10"). */
    public static int naturalCompare(String a, String b) {
        int i = 0, j = 0;
        while (i < a.length() && j < b.length()) {
            char x = a.charAt(i), y = b.charAt(j);
            if (Character.isDigit(x) && Character.isDigit(y)) {
                int si = i, sj = j;
                while (si < a.length() && a.charAt(si) == '0') si++;
                while (sj < b.length() && b.charAt(sj) == '0') sj++;
                int ei = si, ej = sj;
                while (ei < a.length() && Character.isDigit(a.charAt(ei))) ei++;
                while (ej < b.length() && Character.isDigit(b.charAt(ej))) ej++;
                if (ei - si != ej - sj) return ei - si < ej - sj ? -1 : 1;
                int c = a.substring(si, ei).compareTo(b.substring(sj, ej));
                if (c != 0) return c < 0 ? -1 : 1;
                i = ei; j = ej;
            } else {
                char lx = Character.toLowerCase(x), ly = Character.toLowerCase(y);
                if (lx != ly) return lx < ly ? -1 : 1;
                i++; j++;
            }
        }
        int rest = (a.length() - i) - (b.length() - j);
        if (rest != 0) return rest < 0 ? -1 : 1;
        return a.compareTo(b);   // equal apart from case or leading zeros: a stable order
    }

    /** "84 KB", "61.2 MB", "1.4 GB"; sizes are counted in 1024s. */
    public static String sizeText(long bytes) {
        if (bytes < 0) return "";
        if (bytes < 1024) return bytes + " B";
        if (bytes < 1024L * 1024) return Math.max(1, Math.round(bytes / 1024.0)) + " KB";
        if (bytes < 1024L * 1024 * 1024) return String.format(Locale.US, "%.1f MB", bytes / (1024.0 * 1024));
        return String.format(Locale.US, "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    }

    /** "48 items", "1 item", or "" while the count is unknown. */
    public static String itemsText(int items) {
        if (items < 0) return "";
        return items == 1 ? "1 item" : items + " items";
    }

    /** "48.2 GB free of 128 GB", or "" when unknown. */
    public static String spaceText(Volume v) {
        if (v.freeBytes < 0 || v.totalBytes <= 0) return "";
        return sizeText(v.freeBytes).replace(".0 ", " ") + " free of " + sizeText(v.totalBytes).replace(".0 ", " ");
    }
}
