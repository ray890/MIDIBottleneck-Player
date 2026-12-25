package org.midibottleneck.player;

import org.midibottleneck.core.route.BluetoothLinks;
import org.midibottleneck.core.route.BluetoothMidiPlan;

import java.util.ArrayList;
import java.util.List;

/**
 * Bluetooth MIDI on the player's screens: the words of the Output and MIDI In entries, the notes and messages
 * (design note section 5), and the list of devices the player connected before ("ADDRESS|name" lines, newest first, so the
 * next time the device is one tap away without Android's picker). Plain Java (host-tested: every note is a plain, complete
 * sentence that says what to do).
 */
final class BluetoothTexts {
    private BluetoothTexts() {}

    /** The last entry of the Output list and the MIDI In window: opens Android's device picker (or the paired list on Android 6-7). */
    static final String CONNECT_ENTRY = "Connect a Bluetooth MIDI device...";
    /** Before the name of a device connected before, in the Output list: "Connect FM-1_BLE (Bluetooth)". */
    static final String CONNECT_PREFIX = "Connect ";
    /** The button beside the Output list while a Bluetooth device the player connected is the output. */
    static final String DISCONNECT = "Disconnect";
    /** Title of the Android 6-7 list. */
    static final String PAIRED_TITLE = "Paired Bluetooth devices";

    static final String CANCELLED = "No Bluetooth device was chosen";
    static final String NO_PICKER_TITLE = "No Bluetooth device picker";
    static final String NO_PICKER = "This phone does not offer Android's Bluetooth device picker. Connect the device with another "
        + "Bluetooth MIDI app; it will then appear in this list.";
    static final String NO_PAIRED_TITLE = "No paired Bluetooth device";
    static final String NO_PAIRED = "Pair the device in Android's Bluetooth settings first, then choose this again.";
    static final String PICKER_FAILED_TITLE = "Android's device search did not work";
    static final String PICKER_FAILED = "Turn on Bluetooth (and Location, which Android's device search needs on this phone), "
        + "switch the device on and keep it near the phone, then try again. The player does not get your location.";
    /**
     * Android's search finds only devices that are announcing themselves; a device that is still
     * connected to this phone (or that the phone is busy reaching) stays quiet until it is switched off and on again.
     */
    static final String SEARCH_HINT = "A device that is still connected to this phone does not show up in the search; switching it "
        + "off and on again makes it visible.";
    /** Android 13 and newer: the picker searched for 20 seconds and found nothing (Android's reason "discovery_timeout"). */
    static final String PICKER_NOTHING_TITLE = "No Bluetooth MIDI device found";
    static final String PICKER_NOTHING = "Android's search found no Bluetooth MIDI device. Check that Bluetooth is on, switch the "
        + "device on, keep it near the phone and make sure it is not connected to another phone or computer, then try again. "
        + SEARCH_HINT;
    static final String CONNECT_FAILED_TITLE = "Bluetooth device not connected";
    /** after Android's search closed without a choice (also when it showed nothing): the cancel note with a hint. */
    static final String NOTHING_CHOSEN = CANCELLED + " - if yours was not in the list, switch it off and on again near the phone, then search again";

    /** a second tap, or Android's answer "a connection is already being made": never silence. */
    static String stillConnecting(String name) { return "Still connecting to " + shownName(name) + " - please wait a moment"; }

    /** Disconnect was chosen while connecting. */
    static String connectStopped(String name) { return "Connecting to " + shownName(name) + " was stopped"; }

    /** Bluetooth is off (or turning on or off): nothing was asked of Android, because Android restarts the phone then. */
    static final String BLUETOOTH_OFF = "Bluetooth is off. Turn it on, then choose the device again.";

    /** shown once at start when the system restarted while a connect was being made. */
    static String restartedWhileConnecting(String name) {
        return "Android restarted while connecting to " + shownName(name) + ". Make sure Bluetooth is on; if it happens again, "
            + "forget the device in Android's Bluetooth settings and pair it again.";
    }

    /** Android's search opens while the player is still reaching a device that went away (see SEARCH_HINT). */
    static String searchWhileRetrying(String name) {
        return "The player is still trying to reconnect " + shownName(name) + " - switch it on near the phone and it comes back by itself";
    }

    /**
     * true when Android's picker reported the user's own closing of it, not a failure: "canceled" (a tap outside,
     * the screen locked), "user_rejected" (Android 13 and newer: Cancel or "Don't allow"), or an older version's "cancel"
     * wording. The activity result says "nothing chosen" anyway, so no message box is shown for these.
     */
    static boolean pickerClosedByUser(String reason) {
        String r = reason == null ? "" : reason.trim().toLowerCase(java.util.Locale.ROOT);
        return r.contains("cancel") || r.equals("user_rejected");
    }

    /** true when Android's picker found no device in its search time (Android 13 and newer: "discovery_timeout"). */
    static boolean pickerFoundNothing(String reason) {
        return reason != null && reason.trim().equalsIgnoreCase("discovery_timeout");
    }

    /** The short note while connecting. */
    static String connecting(String name) { return "Connecting to " + shownName(name) + "..."; }

    /** The short note once connected. */
    static String connected(String name) { return shownName(name) + " is connected"; }

    /** Connected while a song plays on another output: the list is read again only after Stop (as for a plugged-in USB device). */
    static String connectedAfterStop(String name) {
        return shownName(name) + " is connected - it appears in the Output list after Stop";
    }

    /** Connected, but no output entry appeared: a device that only sends MIDI (a keyboard). */
    static String connectedNoOutput(String name) {
        return shownName(name) + " is connected but cannot play sound - it is in the MIDI In list";
    }

    /** The message after a connection that failed (the plain sentence; the technical outcome is the Details line). */
    static String connectFailed(String name, BluetoothLinks.Result result) {
        String n = shownName(name);
        switch (result) {
            case NO_ANSWER:
                return n + " did not answer within " + BluetoothMidiPlan.CONNECT_TIMEOUT_SECONDS + " seconds. Check that it is "
                    + "switched on, near the phone and not connected to another phone or computer, then try again. " + OFF_ON + "\n\nDetails: "
                    + "Android's Bluetooth MIDI service gave no answer.";
            case BLUETOOTH_OFF:
                return BLUETOOTH_OFF;
            case NOT_STARTED:
                return "Bluetooth is not available. Turn on Bluetooth, then try again.\n\nDetails: Android's Bluetooth MIDI service "
                    + "could not start a connection to " + n + ".";
            case REFUSED:
            default:
                return n + " could not be connected. Check that it is switched on, near the phone and not connected to another "
                    + "phone or computer, then try again. " + OFF_ON + "\n\nDetails: Android's Bluetooth MIDI service answered without a device.";
        }
    }

    /** the last hint of a failed connection. */
    static final String OFF_ON = "Switching the device off and on again can help.";

    /** The short note after Disconnect. */
    static String disconnected(String name) { return shownName(name) + " was disconnected"; }

    /**
     * the note when Android, which had taken the device at once, could not reach it within its one attempt
     * (about 30 seconds; the device is off, away or connected elsewhere). {@code keepsTrying}: the player still wants the
     * device (it is the output, or MIDI In is on), so it tries again for a few minutes; otherwise it is left alone.
     */
    static String notReached(String name, boolean keepsTrying) {
        String s = shownName(name) + " did not answer - check that it is switched on and near the phone";
        return keepsTrying ? s + "; the player keeps trying for " + (BluetoothLinks.GIVE_UP_AFTER_MS / 60000) + " minutes"
            : s + ", then connect it again";
    }

    /** The note when a lost device did not come back. */
    static String gaveUp(String name) {
        return shownName(name) + " did not come back within " + (BluetoothLinks.GIVE_UP_AFTER_MS / 60000)
            + " minutes - choose it in the Output list to connect it again";
    }

    /** The device's name for a sentence ("the Bluetooth device" when none is known). */
    static String shownName(String name) {
        String n = name == null ? "" : BluetoothMidiPlan.deviceName(name.trim()).trim();
        return n.isEmpty() ? "the Bluetooth device" : n;
    }

    /** The Output list entry of a device connected before: "Connect FM-1_BLE (Bluetooth)". */
    static String connectEntry(String name) { return CONNECT_PREFIX + BluetoothMidiPlan.entryName(name); }

    /** True when an entry of the Output list is one of the Bluetooth actions (not an output). */
    static boolean isAction(String entry) {
        return entry != null && (entry.equals(CONNECT_ENTRY) || entry.startsWith(CONNECT_PREFIX) && entry.endsWith(BluetoothMidiPlan.SUFFIX));
    }

    // ---------------------------------------------------------------- the devices connected before

    /** One device the player connected before. */
    static final class Known {
        final String address, name;

        Known(String address, String name) {
            this.address = address == null ? "" : address.trim().toUpperCase(java.util.Locale.ROOT);
            this.name = name == null ? "" : name.trim().replace('|', ' ').replace('\n', ' ');
        }
    }

    static final int KNOWN_MAX = 8;

    static List<Known> decode(String stored) {
        List<Known> out = new ArrayList<Known>();
        if (stored == null) return out;
        for (String line : stored.split("\n")) {
            int bar = line.indexOf('|');
            if (bar <= 0) continue;
            Known k = new Known(line.substring(0, bar), line.substring(bar + 1));
            if (!BluetoothMidiPlan.identity(k.address).isEmpty()) out.add(k);
        }
        return out;
    }

    static String encode(List<Known> list) {
        StringBuilder b = new StringBuilder();
        for (Known k : list) {
            if (b.length() > 0) b.append('\n');
            b.append(k.address).append('|').append(k.name);
        }
        return b.toString();
    }

    /** The list with {@code k} first (a device already in it moves to the front and keeps its newest name), at most {@link #KNOWN_MAX}. */
    static List<Known> remember(List<Known> list, Known k) {
        List<Known> out = new ArrayList<Known>();
        out.add(k);
        for (Known old : list) if (!old.address.equals(k.address) && out.size() < KNOWN_MAX) out.add(old);
        return out;
    }

    /**
     * The extra entries at the end of the Output list: a "Connect NAME (Bluetooth)" entry for each device connected before that
     * is not listed now (the list holds its "NAME (Bluetooth)" entry while it is connected), then "Connect a Bluetooth MIDI
     * device...". {@code listedIds}: the Bluetooth identities of the listed entries.
     */
    static List<String> actions(List<Known> known, java.util.Set<String> listedIds, boolean offered) {
        return actions(known, listedIds, offered, true);
    }

    /** (project decision of 12-06): {@code on} false adds {@link #OFF_SUFFIX}. */
    static List<String> actions(List<Known> known, java.util.Set<String> listedIds, boolean offered, boolean on) {
        List<String> out = new ArrayList<String>();
        if (!offered) return out;
        String suffix = on ? "" : OFF_SUFFIX;
        for (Known k : known) {
            if (listedIds.contains(BluetoothMidiPlan.identity(k.address))) continue;
            String e = connectEntry(k.name) + suffix;
            if (!out.contains(e)) out.add(e);
        }
        out.add(CONNECT_ENTRY + suffix);
        return out;
    }

    /** What follows an Output list Bluetooth entry while Bluetooth is off; the entry is greyed. */
    static final String OFF_SUFFIX = " (Bluetooth is off)";

    static boolean isOffEntry(String entry) { return entry != null && entry.endsWith(OFF_SUFFIX); }

    /** The entry without {@link #OFF_SUFFIX}. */
    static String withoutOff(String entry) { return isOffEntry(entry) ? entry.substring(0, entry.length() - OFF_SUFFIX.length()) : entry; }

    /** The device behind a "Connect NAME (Bluetooth)" entry, or null (also for the general connect entry). */
    static Known knownFor(String entry, List<Known> known) { return knownFor(entry, known, java.util.Collections.<String>emptySet()); }

    /**
     * The same, for two devices of one name: the one that is not in the Output list already ({@code listedIds}, as in
     * {@link #actions}) is meant, because only that one has the entry (the connected one was connected again).
     */
    static Known knownFor(String entry, List<Known> known, java.util.Set<String> listedIds) {
        entry = withoutOff(entry);
        if (entry == null || entry.equals(CONNECT_ENTRY)) return null;
        Known listed = null;
        for (Known k : known) {
            if (!connectEntry(k.name).equals(entry)) continue;
            if (!listedIds.contains(BluetoothMidiPlan.identity(k.address))) return k;
            if (listed == null) listed = k;
        }
        return listed;
    }
}
