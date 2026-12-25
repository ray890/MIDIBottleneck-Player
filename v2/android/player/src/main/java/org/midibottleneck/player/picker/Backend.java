package org.midibottleneck.player.picker;

import java.io.IOException;
import java.util.List;

/**
 * How the picker reaches files. Backend A ({@link FileBackend}) reads plain paths through the "All files" permission; a
 * later backend for folders the user grants once can implement the same four calls, so the screens do not know which is used.
 * Every call may block (a slow card): the screens call them from a background thread.
 */
public interface Backend {
    /** The storage places the phone sees now (internal, SD cards, USB disks), internal first. */
    List<Volume> volumes();

    /**
     * Every folder and every file whose name {@code filter} accepts, directly inside {@code path}, unsorted; names that
     * start with a dot are left out. Throws when the folder cannot be read.
     */
    List<Entry> list(String path, NameFilter filter) throws IOException;

    /** True when the file or folder can be reached now (its disk is connected and it was not moved). */
    boolean exists(String path);

    /** A name that is the same for two paths of one folder (symbolic links, aliases): guards a walk against loops. */
    String identity(String path);
}
