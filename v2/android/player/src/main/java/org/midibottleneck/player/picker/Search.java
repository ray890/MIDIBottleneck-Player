package org.midibottleneck.player.picker;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** File-name search: the matching rule and the walk through a folder and everything below it (plain Java, host-tested). */
public final class Search {
    private Search() { }

    /**
     * Where {@code query} (trimmed, any case) first occurs in {@code name}, or -1. An empty query matches nothing. Letters are
     * compared one by one, so the place found is always {@link #length} letters long in the name itself (a whole name
     * put into small letters can grow, "\u0130" becomes two, and marking the place then ended the app).
     */
    public static int find(String name, String query) {
        if (query == null) return -1;
        String q = query.trim();
        if (q.isEmpty()) return -1;
        for (int at = 0, last = name.length() - q.length(); at <= last; at++) if (name.regionMatches(true, at, q, 0, q.length())) return at;
        return -1;
    }

    public static int length(String query) { return query == null ? 0 : query.trim().length(); }

    /** Receives what the walk finds; called from the walking thread. */
    public interface Listener {
        void found(Entry file, String rootPath);
        /** Called now and then: files whose names were looked at, found so far, folder being read, folders skipped (unreadable). */
        void progress(int looked, int found, String folder, int skipped);
    }

    /** Stops a walk from another thread. */
    public static final class Stop {
        private volatile boolean stopped;
        public void stop() { stopped = true; }
        public boolean isStopped() { return stopped; }
    }

    public static final class Result {
        public int looked, found, skipped, folders;
        public boolean stopped, capped;
    }

    public static final int MAX_DEPTH = 40;

    /**
     * Looks at the names of the files below each root (depth first, a folder before the next), reports every file whose name
     * holds the query, and stops at {@code maxFound} results or when {@code stop} is set. A folder that cannot be read is
     * skipped and counted; a folder reached twice (a link back up) is read once.
     */
    public static Result walk(Backend backend, List<String> roots, String query, NameFilter filter, int maxFound, Stop stop, Listener l) {
        Result r = new Result();
        Set<String> seen = new HashSet<String>();
        long lastReport = 0;
        for (String root : roots) {
            ArrayDeque<String> pending = new ArrayDeque<String>();
            ArrayDeque<Integer> depths = new ArrayDeque<Integer>();
            pending.push(root);
            depths.push(0);
            while (!pending.isEmpty()) {
                if (stop.isStopped()) { r.stopped = true; return r; }
                String dir = pending.pop();
                int depth = depths.pop();
                if (!seen.add(backend.identity(dir))) continue;
                List<Entry> entries;
                try {
                    entries = backend.list(dir, filter);
                } catch (IOException | RuntimeException e) {
                    r.skipped++;
                    continue;
                }
                if (stop.isStopped()) { r.stopped = true; return r; }   // stopped while the folder was read (a big one takes seconds)
                r.folders++;
                for (Entry e : entries) {
                    if (e.dir) {
                        if (depth < MAX_DEPTH) { pending.push(e.path); depths.push(depth + 1); }
                        continue;
                    }
                    r.looked++;
                    if (find(e.name, query) >= 0) {
                        r.found++;
                        l.found(e, root);
                        if (r.found >= maxFound) { r.capped = true; l.progress(r.looked, r.found, dir, r.skipped); return r; }
                    }
                }
                long now = System.nanoTime();
                if (now - lastReport > 100_000_000L) { lastReport = now; l.progress(r.looked, r.found, dir, r.skipped); }
            }
        }
        l.progress(r.looked, r.found, "", r.skipped);
        return r;
    }
}
