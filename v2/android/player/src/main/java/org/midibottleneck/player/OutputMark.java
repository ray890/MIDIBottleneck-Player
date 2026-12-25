package org.midibottleneck.player;

import org.midibottleneck.core.route.BluetoothLinks;
import org.midibottleneck.core.route.BluetoothMidiPlan;

/**
 * the one Output entry drawn in a colour of its own because it is not a usable output:
 *  - LOST: the output went away and is waited for (red): "FM-1 (direct USB) (unplugged)", "FM1 (Bluetooth) (disconnected)";
 *  - CONNECTING: a Bluetooth device chosen from the Output list that Android is connecting (amber): "FM1 (Bluetooth)";
 *  - FAILED: that connection did not succeed (red): "FM1 (Bluetooth) (not connected)".
 * The entry is drawn last in the list and selected while it exists; the core never knows it (it plays as before: None for a
 * lost device), a pick of it changes nothing and saves nothing. The brief texts are the tooltip under the Output box.
 * Plain Java (host-tested).
 */
final class OutputMark {
    enum Kind { LOST, CONNECTING, FAILED }

    /** Ends the entry of a Bluetooth device whose connection failed. */
    static final String NOT_CONNECTED = " (not connected)";

    final String text;
    final Kind kind;

    private OutputMark(String text, Kind kind) { this.text = text; this.kind = kind; }

    /** The red entry of an output that went away, or null when it has no name. */
    static OutputMark lost(String device, boolean bluetooth) {
        String t = OutputChoice.unpluggedText(device, bluetooth);
        return t.isEmpty() ? null : new OutputMark(t, Kind.LOST);
    }

    /** The amber entry while the Bluetooth device {@code name} is being connected from the Output list. */
    static OutputMark connecting(String name) { return new OutputMark(entry(name), Kind.CONNECTING); }

    /** The red entry after that connection failed. */
    static OutputMark failed(String name) { return new OutputMark(entry(name) + NOT_CONNECTED, Kind.FAILED); }

    /** "NAME (Bluetooth)" for a device name with or without the suffix. */
    private static String entry(String name) {
        return BluetoothMidiPlan.entryName(name == null ? "" : BluetoothMidiPlan.deviceName(name.trim()).trim());
    }

    /** The entry shown: a Bluetooth connection the user started from the Output list wins over a lost device (the later action). */
    static OutputMark shown(OutputMark bluetooth, OutputMark lost) { return bluetooth != null ? bluetooth : lost; }

    /** Red (lost, failed) or amber (connecting). */
    boolean red() { return kind != Kind.CONNECTING; }

    /** The entry's colour in the Output box and its open list. */
    int colour(Palette p) { return red() ? p.warn : p.connecting(); }

    /** The colour of the output name in the top bar. */
    int barColour(Palette p) { return red() ? p.onBarError : p.onBarConnecting(); }

    // ---------------------------------------------------------------- the tooltip texts (one or two short lines)

    /** While connecting. */
    static String connectingTip(String name) { return BluetoothTexts.connecting(name); }

    /** Bluetooth is off (nothing was asked of Android). */
    static String bluetoothOffTip() { return "Bluetooth is off.\nTurn it on, then choose the device again."; }

    /** After a failed connection: what happened, then what to do. */
    static String failedTip(String name, BluetoothLinks.Result result) {
        if (result == BluetoothLinks.Result.BLUETOOTH_OFF) return bluetoothOffTip();
        if (result == BluetoothLinks.Result.NOT_STARTED) return "Bluetooth is not available.\nTurn Bluetooth on, then try again.";
        return BluetoothTexts.shownName(name) + " is not connected.\nTurn it on, bring it near, try again.";
    }

    /** Android took the device but could not reach it (about 30 s after the tap); the player keeps trying for a few minutes. */
    static String notReachedTip(String name) {
        return BluetoothTexts.shownName(name) + " did not answer.\nTurn it on nearby; it comes back by itself.";
    }

    /** The output went away. {@code device}: the entry's name as listed ("FM1 (Bluetooth)", "FM-1 (direct USB)"). */
    static String lostTip(String device, boolean bluetooth) {
        if (bluetooth) return BluetoothTexts.shownName(device) + " was disconnected.\nTurn it on nearby; it comes back by itself.";
        String n = OutputChoice.shown(device);
        return (n == null || n.trim().isEmpty() ? "The output" : n) + " was unplugged.\nPlug it in again; it comes back by itself.";
    }

    /** The status line after a failed connection (the tooltip's first line, as a line). */
    static String failedLine(String name, BluetoothLinks.Result result) {
        String tip = failedTip(name, result);
        int nl = tip.indexOf('\n');
        String first = nl < 0 ? tip : tip.substring(0, nl);
        return first.endsWith(".") ? first.substring(0, first.length() - 1) : first;
    }
}
