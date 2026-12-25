package org.midibottleneck.player.picker;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * Backend A: plain files (java.io). Where the volumes come from is passed in (Android's storage service, or fixed in tests).
 * One lookup per entry tells folders from files; size and time are read only for the files that are shown.
 */
public final class FileBackend implements Backend {
    public interface VolumeSource { List<Volume> volumes(); }

    private final VolumeSource source;

    public FileBackend(VolumeSource source) { this.source = source; }

    @Override public List<Volume> volumes() { return source.volumes(); }

    @Override public List<Entry> list(String path, NameFilter filter) throws IOException {
        File dir = new File(path);
        String[] names = dir.list();
        if (names == null) throw new IOException(dir.isDirectory() ? "the folder cannot be read" : "the folder is not there");
        List<Entry> out = new ArrayList<Entry>(Math.min(names.length, 4096));
        String base = path.endsWith("/") ? path : path + "/";
        for (String n : names) {
            if (n.isEmpty() || n.charAt(0) == '.') continue;
            File f = new File(base + n);
            if (f.isDirectory()) out.add(new Entry(n, base + n, true, 0, 0));
            else if (filter == null || filter.accept(n)) out.add(new Entry(n, base + n, false, f.length(), f.lastModified()));
        }
        return out;
    }

    @Override public boolean exists(String path) { return path != null && new File(path).exists(); }

    @Override public String identity(String path) {
        try { return new File(path).getCanonicalPath(); } catch (IOException e) { return path; }
    }
}
