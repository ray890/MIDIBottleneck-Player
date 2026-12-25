package org.midibottleneck.player;

import java.io.File;
import java.io.IOException;
import java.util.HashSet;
import java.util.Set;

/**
 * The working copies a sound bank load makes in the cache folder when the file's provider gives a stream that cannot be read
 * at offsets. Copies left by a load that was cut short are deleted when a screen opens; a copy that a running load is using
 * is not (turning the phone while a bank was being copied deleted it, and the load ended with "could not be
 * opened"). Plain Java (host-tested), any thread.
 */
final class LoadCopies {
    private final String prefix;
    private final Set<String> inUse = new HashSet<String>();

    LoadCopies(String prefix) { this.prefix = prefix; }

    synchronized File create(File folder) throws IOException {
        File f = File.createTempFile(prefix, ".tmp", folder);
        inUse.add(f.getName());
        return f;
    }

    /** The load is done with its copy: it is deleted. */
    synchronized void finish(File copy) {
        inUse.remove(copy.getName());
        //noinspection ResultOfMethodCallIgnored
        copy.delete();
    }

    /** Deletes the copies no running load uses. */
    synchronized void deleteStale(File folder) {
        File[] files = folder == null ? null : folder.listFiles();
        if (files == null) return;
        for (File f : files) //noinspection ResultOfMethodCallIgnored
            if (f.getName().startsWith(prefix) && !inUse.contains(f.getName())) f.delete();
    }
}
