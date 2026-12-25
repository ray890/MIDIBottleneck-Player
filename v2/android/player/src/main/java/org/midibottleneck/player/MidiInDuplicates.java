package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;

/**
 * Step 1.8: a USB MIDI device that has a "(direct USB)" MIDI In entry would also be listed through Android's own
 * MIDI service, so it showed twice. By default only the direct entry is shown for such a device; the option "Show Android's
 * own entries too" (off by default) brings the service entries back (they stay the way out when the direct entry cannot be
 * used, for example when another app holds the device). Plain Java (no Android classes) so a host test can run it.
 */
final class MidiInDuplicates {
    private MidiInDuplicates() { }

    /**
     * The place of the input called {@code name} in the core's list now (entries: a mark, then the name), or -1 when it has gone.
     * a device can come or go between drawing the list and the tap, so the place a row was drawn at is not used.
     */
    static int placeOf(String[] entries, String name) {
        if (entries == null || name == null) return -1;
        for (int i = 0; i < entries.length; i++)
            if (entries[i] != null && !entries[i].isEmpty() && entries[i].substring(1).equals(name)) return i;
        return -1;
    }

    /** The option "Show Android's own entries too" (off by default). Set from the stored setting and from the settings row. */
    static volatile boolean showAndroidEntries = false;

    /**
     * @param directUsbKeys   "vendor:product" of each direct USB entry that is listed (may be empty strings for unknown)
     * @param serviceNames    names of Android's service entries, in order
     * @param serviceUsbKeys  "vendor:product" of each service entry ("" when it is not a USB device), same order
     * @return the service entries to list: all of them when the option is on, otherwise those that are not a USB device with a direct entry
     */
    static List<String> visibleServiceNames(List<String> directUsbKeys, List<String> serviceNames, List<String> serviceUsbKeys, boolean showAll) {
        List<String> out = new ArrayList<String>();
        for (int i = 0; i < serviceNames.size(); i++) {
            String key = i < serviceUsbKeys.size() ? serviceUsbKeys.get(i) : "";
            boolean duplicate = !showAll && key != null && !key.isEmpty() && directUsbKeys.contains(key);
            if (!duplicate) out.add(serviceNames.get(i));
        }
        return out;
    }
}
