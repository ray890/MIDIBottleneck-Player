package org.midibottleneck.player.picker;

import java.util.ArrayList;
import java.util.List;

/** The path above a folder as tappable parts: "Internal storage > Music > MIDI" (plain Java, host-tested). */
public final class Crumbs {
    private Crumbs() { }

    public static final class Crumb {
        public final String label, path;
        Crumb(String label, String path) { this.label = label; this.path = path; }
    }

    /** The volume that holds {@code path} (the deepest root when roots nest), or null. */
    public static Volume volumeOf(List<Volume> volumes, String path) {
        Volume best = null;
        for (Volume v : volumes) if (v.contains(path) && (best == null || v.root.length() > best.root.length())) best = v;
        return best;
    }

    /** First part is the volume's own name, then one part per folder; a path on no known volume gives its plain segments. */
    public static List<Crumb> of(List<Volume> volumes, String path) {
        List<Crumb> out = new ArrayList<Crumb>();
        if (path == null || path.isEmpty()) return out;
        Volume v = volumeOf(volumes, path);
        String root = v != null ? stripSlash(v.root) : "";
        String base = root;
        if (v != null) out.add(new Crumb(v.label, v.root));
        String rest = path.substring(Math.min(path.length(), root.length()));
        for (String seg : rest.split("/")) {
            if (seg.isEmpty()) continue;
            base = base + "/" + seg;
            out.add(new Crumb(seg, base));
        }
        return out;
    }

    /** The folder one level up, or null at a volume's root (or when the volume is unknown and the path is a top folder). */
    public static String parent(List<Volume> volumes, String path) {
        Volume v = volumeOf(volumes, path);
        if (v != null && stripSlash(v.root).equals(stripSlash(path))) return null;
        int cut = stripSlash(path).lastIndexOf('/');
        if (cut <= 0) return null;
        return path.substring(0, cut);
    }

    /** "Classical > Organ": the folders between {@code root} and the folder holding {@code file} (the root's own name when it is the same folder). */
    public static String relativeFolders(String root, String file, String rootName) {
        String dir = file.substring(0, Math.max(0, file.lastIndexOf('/')));
        String r = stripSlash(root);
        if (dir.length() <= r.length() || !dir.startsWith(r)) return rootName;
        StringBuilder sb = new StringBuilder();
        for (String seg : dir.substring(r.length()).split("/")) {
            if (seg.isEmpty()) continue;
            if (sb.length() > 0) sb.append(" \u203A ");
            sb.append(seg);
        }
        return sb.length() == 0 ? rootName : sb.toString();
    }

    /** The path as one line for a list row: "Internal storage > Music > MIDI". */
    public static String line(List<Volume> volumes, String path) {
        StringBuilder sb = new StringBuilder();
        for (Crumb c : of(volumes, path)) {
            if (sb.length() > 0) sb.append(" \u203A ");
            sb.append(c.label);
        }
        return sb.toString();
    }

    public static String stripSlash(String p) { return p.length() > 1 && p.endsWith("/") ? p.substring(0, p.length() - 1) : p; }
}
