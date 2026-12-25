package org.midibottleneck.player.picker;

import java.util.ArrayList;
import java.util.List;

/**
 * What the picker remembers (plain Java over a {@link TextStore}, host-tested): the recent files (newest first, at most
 * {@link #RECENT_MAX}), the last folder, the Faves (bookmarked folders, in the user's order) and the switch "Remember recent
 * files" (default on). Nothing is ever reopened by itself. Every value is read back tolerantly: a damaged line is skipped
 * and the other lines stay. Keys: picker.recent, picker.faves, picker.last, picker.remember.
 */
public final class PickerStore {
    public static final int RECENT_MAX = 50;
    public static final String KEY_RECENT = "picker.recent", KEY_FAVES = "picker.faves", KEY_LAST = "picker.last", KEY_REMEMBER = "picker.remember";

    /** A place a path lives on, kept so that it can be named while the disk is not connected. */
    public static final class Place {
        public final String label, root;
        public final int kind;
        public Place(String label, String root, int kind) { this.label = label; this.root = root; this.kind = kind; }
        public Volume asVolume() { return new Volume(label, root, kind, -1, -1); }
    }

    public static final class Recent {
        public final String path, name;
        public final long size, opened;
        public final Place place;
        public Recent(String path, String name, long size, long opened, Place place) {
            this.path = path; this.name = name; this.size = size; this.opened = opened; this.place = place;
        }
    }

    public static final class Fave {
        public final String path, name;
        public final Place place;
        public Fave(String path, String name, Place place) { this.path = path; this.name = name; this.place = place; }
    }

    private final TextStore store;
    private final String prefix;

    public PickerStore(TextStore store) { this(store, ""); }

    /** Keys all start with keyPrefix (the DLS picker passes DlsNames.KEY_PREFIX); empty = the MIDI picker. */
    public PickerStore(TextStore store, String keyPrefix) { this.store = store; this.prefix = keyPrefix == null ? "" : keyPrefix; }

    // ---- the switch

    public boolean remember() { return !"0".equals(read(KEY_REMEMBER)); }

    /** Turning it off also empties the recent list (nothing stays behind that the user chose not to keep). */
    public void setRemember(boolean on) {
        write(KEY_REMEMBER, on ? "1" : "0");
        if (!on) clearRecent();
    }

    // ---- recent files

    public List<Recent> recent() {
        List<Recent> out = new ArrayList<Recent>();
        String text = read(KEY_RECENT);
        if (text == null || text.isEmpty()) return out;
        for (String line : text.split("\n", -1)) {
            String[] f = split(line, 7);
            if (f == null || f[0].isEmpty()) continue;
            long size = number(f[2]), opened = number(f[3]);
            if (opened < 0) continue;
            Recent r = new Recent(f[0], f[1].isEmpty() ? nameOf(f[0]) : f[1], size, opened, new Place(f[4], f[5], kind(f[6])));
            if (indexOfPath(out, r.path) < 0 && out.size() < RECENT_MAX) out.add(r);
        }
        return out;
    }

    /** Puts a file first (moving it up when listed), cuts the list at {@link #RECENT_MAX}. Does nothing while "Remember recent files" is off. */
    public void addRecent(Recent r) {
        if (!remember()) return;
        List<Recent> list = recent();
        int at = indexOfPath(list, r.path);
        if (at >= 0) list.remove(at);
        list.add(0, r);
        while (list.size() > RECENT_MAX) list.remove(list.size() - 1);
        writeRecent(list);
    }

    public void removeRecent(String path) {
        List<Recent> list = recent();
        int at = indexOfPath(list, path);
        if (at >= 0) { list.remove(at); writeRecent(list); }
    }

    public void clearRecent() { write(KEY_RECENT, ""); }

    private void writeRecent(List<Recent> list) {
        StringBuilder sb = new StringBuilder();
        for (Recent r : list) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(esc(r.path)).append('\t').append(esc(r.name)).append('\t').append(r.size).append('\t').append(r.opened).append('\t')
              .append(esc(r.place.label)).append('\t').append(esc(r.place.root)).append('\t').append(r.place.kind);
        }
        write(KEY_RECENT, sb.toString());
    }

    private static int indexOfPath(List<Recent> list, String path) {
        for (int i = 0; i < list.size(); i++) if (list.get(i).path.equals(path)) return i;
        return -1;
    }

    // ---- last folder

    /** The folder of the file opened last, or "" when none. */
    public String lastFolder() { String s = read(KEY_LAST); return s == null ? "" : s; }

    public void setLastFolder(String path) { write(KEY_LAST, path == null ? "" : path); }

    // ---- Faves

    public List<Fave> faves() {
        List<Fave> out = new ArrayList<Fave>();
        String text = read(KEY_FAVES);
        if (text == null || text.isEmpty()) return out;
        for (String line : text.split("\n", -1)) {
            String[] f = split(line, 5);
            if (f == null || f[0].isEmpty() || faveIndex(out, f[0]) >= 0) continue;
            out.add(new Fave(f[0], f[1].isEmpty() ? nameOf(f[0]) : f[1], new Place(f[2], f[3], kind(f[4]))));
        }
        return out;
    }

    public boolean isFave(String path) { return faveIndex(faves(), path) >= 0; }

    /** Adds the folder at the end, or removes it when it is listed. Returns true when it is a Fave afterwards. */
    public boolean toggleFave(Fave f) {
        List<Fave> list = faves();
        int at = faveIndex(list, f.path);
        if (at >= 0) list.remove(at); else list.add(f);
        writeFaves(list);
        return at < 0;
    }

    public void removeFave(String path) {
        List<Fave> list = faves();
        int at = faveIndex(list, path);
        if (at >= 0) { list.remove(at); writeFaves(list); }
    }

    /** Moves a Fave up (-1) or down (+1) one place; false at the ends. */
    public boolean moveFave(String path, int delta) {
        List<Fave> list = faves();
        int at = faveIndex(list, path), to = at + delta;
        if (at < 0 || to < 0 || to >= list.size()) return false;
        Fave f = list.remove(at);
        list.add(to, f);
        writeFaves(list);
        return true;
    }

    private void writeFaves(List<Fave> list) {
        StringBuilder sb = new StringBuilder();
        for (Fave f : list) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(esc(f.path)).append('\t').append(esc(f.name)).append('\t').append(esc(f.place.label)).append('\t')
              .append(esc(f.place.root)).append('\t').append(f.place.kind);
        }
        write(KEY_FAVES, sb.toString());
    }

    private static int faveIndex(List<Fave> list, String path) {
        for (int i = 0; i < list.size(); i++) if (list.get(i).path.equals(path)) return i;
        return -1;
    }

    // ---- text form

    public static String nameOf(String path) {
        String p = Crumbs.stripSlash(path);
        int cut = p.lastIndexOf('/');
        return cut < 0 ? p : p.substring(cut + 1);
    }

    private static int kind(String s) {
        long k = number(s);
        return k == Volume.SD ? Volume.SD : k == Volume.USB ? Volume.USB : Volume.INTERNAL;
    }

    private static long number(String s) {
        try { return Long.parseLong(s.trim()); } catch (NumberFormatException e) { return -1; }
    }

    /** Splits a stored line on tabs into exactly {@code parts} pieces (unescaped); null when the line is damaged. */
    private static String[] split(String line, int parts) {
        String[] raw = line.split("\t", -1);
        if (raw.length != parts) return null;
        String[] out = new String[parts];
        for (int i = 0; i < parts; i++) out[i] = unesc(raw[i]);
        return out;
    }

    private String read(String key) {
        try { return store.get(prefix + key); } catch (RuntimeException e) { return null; }
    }

    private void write(String key, String value) {
        try { store.put(prefix + key, value); } catch (RuntimeException ignored) { }
    }

    private static String esc(String s) {
        return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r");
    }

    private static String unesc(String s) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) {
                char n = s.charAt(++i);
                sb.append(n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n);
            } else {
                sb.append(c);
            }
        }
        return sb.toString();
    }
}
