package org.midibottleneck.player.picker;

import java.util.ArrayList;
import java.util.List;

/**
 * One search of the file page: its stop switch, what it found and has not handed over yet, and its figures (plain Java,
 * host-tested). Every search has its own object, so one that was stopped and still finishes the folder it was reading can
 * neither put its files into the next search's list nor write "Stopped" over the next one's figures (it did both
 * while the user went on typing).
 */
public final class SearchRun {
    public final String query;
    private final Search.Stop stop = new Search.Stop();
    private final List<Entry> files = new ArrayList<Entry>();
    private final List<String> roots = new ArrayList<String>();
    private int looked, found, skipped;
    private boolean done, capped, stopped;

    public SearchRun(String query) { this.query = query == null ? "" : query; }

    /** What was found since the last look, and the figures at this moment. */
    public static final class News {
        public final List<Entry> files = new ArrayList<Entry>();
        public final List<String> roots = new ArrayList<String>();
        public int looked, found, skipped;
        public boolean done, capped, stopped;
    }

    public void stop() { stop.stop(); }

    /** The walk itself (its own thread); {@code changed} is called whenever there is something new to show, and once at the end. */
    public void walk(Backend backend, List<String> places, NameFilter filter, int maxFound, final Runnable changed) {
        Search.Result r = Search.walk(backend, places, query, filter, maxFound, stop, new Search.Listener() {
            @Override public void found(Entry file, String rootPath) {
                synchronized (SearchRun.this) { files.add(file); roots.add(rootPath); }
                changed.run();
            }
            @Override public void progress(int nowLooked, int nowFound, String folder, int nowSkipped) {
                synchronized (SearchRun.this) { looked = nowLooked; found = nowFound; skipped = nowSkipped; }
                changed.run();
            }
        });
        synchronized (this) {
            looked = r.looked; found = r.found; skipped = r.skipped;
            capped = r.capped; stopped = r.stopped;
            done = true;
        }
        changed.run();
    }

    /** Hands over what is new; the next call gives only what came after. */
    public synchronized News take() {
        News n = new News();
        n.files.addAll(files);
        n.roots.addAll(roots);
        files.clear();
        roots.clear();
        n.looked = looked; n.found = found; n.skipped = skipped;
        n.done = done; n.capped = capped; n.stopped = stopped;
        return n;
    }
}
