package org.midibottleneck.player;

/**
 * the "connect pending" marker. Android's Bluetooth MIDI service can take the whole system down while a connect
 * is being made (Bluetooth off, a null GATT inside Android: the user's phone restarted three times). The player writes the
 * marker (address, name, time) synchronously just before asking Android and clears it when Android answers or the wait
 * ends. If it is still there at the next start, the system restarted during the connect: one plain message, the marker is
 * cleared, and nothing is ever connected by itself. The time is SystemClock.elapsedRealtime (it survives a restart of
 * Android's system process; only a real reboot resets it).
 *
 * Not in {@link Prefs}: its own tiny file, written with commit() (see {@link BluetoothPendingStore}).
 */
final class BluetoothPending {
    /** Where the marker lives: one text, written at once (commit), never lost to a crash a moment later. */
    interface Store {
        String get();
        void put(String value);
        void clear();
    }

    /** A marker older than this when found (and not from before a reboot) is no restart report; it is only cleared. */
    static final long FRESH_MS = 10 * 60 * 1000L;

    private final Store store;

    BluetoothPending(Store store) { this.store = store; }

    static String encode(String address, String name, long time) {
        return time + "|" + (address == null ? "" : address.replace('|', ' ')) + "|" + (name == null ? "" : name.replace('|', ' ').replace('\n', ' '));
    }

    /** Writes the marker (before Android is asked). */
    void begin(String address, String name, long now) { store.put(encode(address, name, now)); }

    /** Clears the marker when it is the one of this device (Android answered or the wait ended). */
    void end(String address) {
        String raw = store.get();
        if (raw == null) return;
        String[] p = raw.split("\\|", -1);
        if (p.length >= 2 && !p[1].equalsIgnoreCase(address == null ? "" : address)) return;
        store.clear();
    }

    /**
     * At start: the plain message when a marker is left (the system restarted while connecting), else null. The marker is
     * cleared either way. A marker whose time is after {@code now} comes from before a reboot (the clock restarted): reported
     * as well. An old one (more than {@link #FRESH_MS} before now) is cleared silently.
     */
    String takeRestartMessage(long now) {
        String raw = store.get();
        if (raw == null) return null;
        store.clear();
        String[] p = raw.split("\\|", 3);
        if (p.length < 3) return null;
        long t;
        try { t = Long.parseLong(p[0]); } catch (NumberFormatException e) { return null; }
        if (t <= now && now - t > FRESH_MS) return null;
        return BluetoothTexts.restartedWhileConnecting(p[2]);
    }
}
