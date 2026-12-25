package org.midibottleneck.player.picker;

import java.util.List;

/** The "gray" states of a remembered file or folder: fine, its disk is not connected, or it was moved or deleted. */
public final class Availability {
    private Availability() { }

    public static final int OK = 0, DISK_NOT_CONNECTED = 1, NOT_FOUND = 2;

    public static int of(Backend backend, List<Volume> connected, PickerStore.Place place, String path) {
        boolean disk = false;
        for (Volume v : connected) if (v.root.equals(place.root) || v.contains(path)) { disk = true; break; }
        if (!disk) return DISK_NOT_CONNECTED;
        return backend.exists(path) ? OK : NOT_FOUND;
    }

    /** "not connected", "not found" or "" for the second line of a gray row. */
    public static String note(int state) {
        return state == DISK_NOT_CONNECTED ? "not connected" : state == NOT_FOUND ? "not found" : "";
    }

    /** The sentence shown when a gray row is tapped (plain sentence; nothing technical to add). */
    public static String message(int state, boolean folder) {
        String what = folder ? "This folder" : "This file";
        return state == DISK_NOT_CONNECTED ? what + " is on a disk that is not connected now. It comes back when the disk does."
                : what + " is not there any more. It may have been moved or deleted.";
    }
}
