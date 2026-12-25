package org.midibottleneck.core.route;

/**
 * Bluetooth MIDI with the fewest permissions (project decision). Which way the player offers on each Android version, what that needs, and the small fixed texts the routes and
 * the screens share. Plain Java (host-tested: no Android version may need a permission box).
 *
 * The ways, version by version (design note of an earlier change, section 4):
 *  - Android 8 and newer (API 26+): Android's own device picker (the companion device picker), which searches for the app
 *    without any location or "Nearby devices" permission; then MidiManager.openBluetoothDevice, which needs no permission.
 *  - Android 6 and 7 (API 23-25, only the private Android 6+ build): the list of devices already paired in Android's
 *    Bluetooth settings, read with the old "Bluetooth" permission that Android grants at install (no box), declared only up
 *    to API 25.
 *  - Never: scanning by the player, the paired list on Android 8 and newer, pairing (bonding) calls, "Nearby devices" or
 *    location permissions.
 * On every version a device that another app has already connected is listed like any other device, with no permission.
 */
public final class BluetoothMidiPlan {
    private BluetoothMidiPlan() {}

    /** How the player reaches a Bluetooth MIDI device that is not connected yet. */
    public enum Way {
        /** Android's device picker (API 26 and newer, when the phone has it). */
        PICKER,
        /** The devices paired in Android's Bluetooth settings (API 23 to 25, private Android 6+ build). */
        PAIRED_LIST,
        /** No way inside the player: another Bluetooth MIDI app must connect the device first. */
        NONE
    }

    /** First Android version (API level) with the companion device picker. */
    public static final int PICKER_FROM_API = 26;
    /** Last Android version (API level) on which the paired list is used (the install-time "Bluetooth" permission is declared up to here). */
    public static final int PAIRED_LIST_UP_TO_API = 25;
    /** The oldest Android version the player installs on (the private Android 6+ build). */
    public static final int OLDEST_API = 23;

    /** The standard number of the Bluetooth MIDI service (the picker shows only devices that offer it). */
    public static final String MIDI_SERVICE_UUID = "03B80E5A-EDE8-4B33-A751-6CE34EC4C700";

    /**
     * first Android version (API level) whose picker can filter by that service. Android 8.0 to 10 compare the
     * filter's service with the device's stored service list (BluetoothDevice.getUuids), which a Bluetooth LE device that was
     * never paired does not have: Android 8 and 9 then crash their own picker (a null list; seen on the LG G6, Android 9) and
     * Android 10 never shows the device. Android 11 compares with what the device advertises. So on Android 8 to 10 the
     * picker is asked without the service filter and shows the Bluetooth LE devices nearby by name.
     */
    public static final int PICKER_SERVICE_FILTER_FROM_API = 30;

    /** True when the picker on this Android version may filter by the Bluetooth MIDI service (see {@link #PICKER_SERVICE_FILTER_FROM_API}). */
    public static boolean pickerFiltersByService(int sdk) { return sdk >= PICKER_SERVICE_FILTER_FROM_API; }

    /** Seconds the player waits for Android's Bluetooth MIDI service to connect a device (Bluetooth is slower than USB: 15 instead of 5). */
    public static final int CONNECT_TIMEOUT_SECONDS = 15;

    /** What follows a Bluetooth device's name in the Output and MIDI In lists ("FM-1_BLE (Bluetooth)"). */
    public static final String SUFFIX = " (Bluetooth)";

    /**
     * The way for Android version {@code sdk}. {@code pickerFeature}: the phone declares Android's companion device picker
     * (android.software.companion_device_setup). {@code pairedListPermission}: this build declares the install-time "Bluetooth"
     * permission for this version (only the Android 6+ build, only up to API 25).
     */
    public static Way way(int sdk, boolean pickerFeature, boolean pairedListPermission) {
        if (sdk >= PICKER_FROM_API) return pickerFeature ? Way.PICKER : Way.NONE;
        if (sdk >= OLDEST_API && sdk <= PAIRED_LIST_UP_TO_API && pairedListPermission) return Way.PAIRED_LIST;
        return Way.NONE;
    }

    /**
     * The permission the way needs on Android version {@code sdk}: "" = none; else the permission's name. Every permission
     * named here is one Android grants at install, without a box ({@link #showsBox}).
     */
    public static String permissionFor(Way way, int sdk) {
        if (way == Way.PAIRED_LIST && sdk <= PAIRED_LIST_UP_TO_API) return "android.permission.BLUETOOTH";
        return "";
    }

    /** True when the permission is one Android asks the user about with a box (a "dangerous" or runtime permission). */
    public static boolean showsBox(String permission) {
        if (permission == null || permission.isEmpty()) return false;
        // BLUETOOTH and BLUETOOTH_ADMIN are "normal" permissions (granted at install). Everything else that could reach a
        // Bluetooth device shows a box: location (any version), BLUETOOTH_SCAN / BLUETOOTH_CONNECT ("Nearby devices", 12+).
        return !permission.equals("android.permission.BLUETOOTH") && !permission.equals("android.permission.BLUETOOTH_ADMIN");
    }

    /**
     * The identity of a Bluetooth device for the output that comes back after an unplug (OutputReturn): "bt-" and the
     * device's address without the colons, upper case ("bt-A1B2C3D4E5F6"). No colon, so it is never mistaken for a USB
     * identity ("vendor:product:serial"). "" for an empty or unreadable address.
     */
    public static String identity(String address) {
        if (address == null) return "";
        StringBuilder hex = new StringBuilder();
        for (int i = 0; i < address.length(); i++) {
            char c = Character.toUpperCase(address.charAt(i));
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) hex.append(c);
            else if (c != ':' && c != '-') return "";
        }
        return hex.length() == 12 ? "bt-" + hex : "";
    }

    /** The address ("A1:B2:C3:D4:E5:F6") back from an {@link #identity}, or "" when {@code identity} is not a Bluetooth identity. */
    public static String addressOf(String identity) {
        if (identity == null || !identity.startsWith("bt-") || identity.length() != 15) return "";
        StringBuilder a = new StringBuilder();
        for (int i = 0; i < 12; i += 2) {
            if (a.length() > 0) a.append(':');
            a.append(identity, 3 + i, 5 + i);
        }
        return a.toString();
    }

    /** True when {@code identity} is a Bluetooth identity (made by {@link #identity}). */
    public static boolean isBluetoothIdentity(String identity) { return !addressOf(identity).isEmpty(); }

    /** The list entry of a Bluetooth device: its name and " (Bluetooth)" (an empty name becomes "Bluetooth MIDI device"). */
    public static String entryName(String deviceName) {
        String n = deviceName == null ? "" : deviceName.trim();
        if (n.isEmpty()) n = "Bluetooth MIDI device";
        return n.endsWith(SUFFIX) ? n : n + SUFFIX;
    }

    /** True when a list entry is a Bluetooth device entry ("... (Bluetooth)", also with a port name after it: "X (Bluetooth) - port 2"). */
    public static boolean isEntry(String entry) {
        return entry != null && (entry.endsWith(SUFFIX) || entry.contains(SUFFIX + " - "));
    }

    /** The device name of a Bluetooth entry without " (Bluetooth)" (the text unchanged when it is no such entry). */
    public static String deviceName(String entry) {
        if (entry == null) return "";
        int at = entry.indexOf(SUFFIX);
        return at < 0 ? entry : entry.substring(0, at);
    }
}
