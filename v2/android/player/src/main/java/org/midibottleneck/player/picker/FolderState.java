package org.midibottleneck.player.picker;

import java.util.List;

/**
 * The folder a tab of the file page shows, and the listing on its way (plain Java, host-tested). Folders are read in the
 * background, so an answer can come after the user went elsewhere: only the answer to the newest question counts, and leaving a
 * folder ends its question (after leaving a folder that was still being read, a Fave or "Show in folder" stayed on
 * "Listing" for good, or showed the other folder's files under the new name).
 */
public final class FolderState {
    public String path;            // null = no folder (the list of storage places)
    public List<Entry> entries;    // null while unknown
    public String error;
    public boolean loading;
    public int sort = Entries.BY_NAME;
    private volatile int gen;      // the background count of folder rows looks at it too

    /** A folder is asked for: returns the number its answer must carry. */
    public int begin(String folder) {
        path = folder;
        entries = null;
        error = null;
        loading = true;
        return ++gen;
    }

    /** Back to no folder at all; an answer still on its way is no longer wanted. */
    public void leave() {
        path = null;
        entries = null;
        error = null;
        loading = false;
        gen++;
    }

    /** True while the answer (or the row counts) numbered {@code number} is still wanted. */
    public boolean current(int number) { return number == gen; }

    /** The answer came: false (and nothing changed) when it is no longer wanted. */
    public boolean answered(int number, List<Entry> listed, String problem) {
        if (!current(number)) return false;
        loading = false;
        entries = listed;
        error = problem;
        return true;
    }

    /** True when a folder is known but neither read nor being read (one that could not be read is tried again). */
    public boolean mustRead() { return path != null && entries == null && !loading; }
}
