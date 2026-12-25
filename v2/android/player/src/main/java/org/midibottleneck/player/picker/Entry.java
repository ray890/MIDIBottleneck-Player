package org.midibottleneck.player.picker;

/** One folder or file of a listing: a name, the full path, and what the picker shows. Plain Java (host-tested). */
public final class Entry {
    public final String name, path;
    public final boolean dir;
    public final long size, modified;   // files only; 0 for a folder
    public int items = -1;              // folders: number of shown items once counted, else -1

    public Entry(String name, String path, boolean dir, long size, long modified) {
        this.name = name; this.path = path; this.dir = dir; this.size = size; this.modified = modified;
    }
}
