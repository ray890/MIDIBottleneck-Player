package org.midibottleneck.core.route;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/**
 * The Bluetooth MIDI connections the player made itself. Android connects a Bluetooth MIDI device only when an app
 * asks for it (MidiManager.openBluetoothDevice) and keeps it connected while that app holds the device it got back; the
 * device is then listed by Android's MIDI service like a USB device, and the player's ordinary output and MIDI In routes
 * open it from that list. This class holds those connections, one per device address:
 *  - connect: one attempt at a time per device, a bounded wait ({@link BluetoothMidiPlan#CONNECT_TIMEOUT_SECONDS}); a device
 *    that arrives after the wait is closed at once (as {@link DeviceSlot} does for USB), never forgotten;
 *  - disconnect (the user's Disconnect): closed, and never connected again by itself; {@link #endSoon} and
 *    {@link #finishEnd} keep the connection a moment longer first, so the silence sent just before reaches the device;
 *  - lost (the device was switched off or went out of range; Android does not reconnect by itself): retried every few
 *    seconds ({@link #RETRY_EVERY_MS}) for {@link #GIVE_UP_AFTER_MS}, then given up once, with one note.
 *
 * What Android's answer means (read in Android's own source, the same from Android 6 to 16): Android's Bluetooth
 * MIDI service hands the device back, and lists it, as soon as it has STARTED its one connection attempt (its
 * BluetoothMidiDevice calls connectGatt without automatic reconnection and creates the listed MIDI device in the same
 * step), not once the radio link exists. When the attempt fails (the device is off or away; the Bluetooth stack gives up
 * after about 30 seconds), Android closes the device and it leaves the list ("removed"). So a device handed back is only
 * "being tried" for the first {@link #ATTEMPT_MS}: a removal within that time is a failed attempt, not a new loss (the
 * 3-minute limit keeps counting from the first loss), and a device that stays longer is really connected.
 *
 * Plain Java (no Android classes): the Android side ({@link BluetoothMidi}) gives it an {@link Opener} and the time; the host
 * test gives it fakes. Times are milliseconds of any steady clock.
 */
public final class BluetoothLinks<D> {
    /** Starts Android's connection; the answer comes later through {@code attempt.deliver} (null = Android refused at once). */
    public interface Opener<D> {
        /** False when the connection could not even be started (no Bluetooth on this phone, an unusable address). */
        boolean start(String address, DeviceSlot.OpenAttempt<D> attempt);

        /**
         * true when Bluetooth is fully on. Asked on the connecting thread right before {@link #start}: Android's
         * Bluetooth MIDI service crashes the whole system when it is asked to connect while Bluetooth is off.
         */
        boolean bluetoothOn();
    }

    /**
     * told around each ask to Android (the "connect pending" marker, written at once and cleared when Android
     * answers or the wait ends), so a system restart in the middle can be reported at the next start.
     */
    public interface Guard {
        void begin(String address, String name);
        void end(String address);
    }

    /** The outcome of {@link #connect}. */
    public enum Result {
        CONNECTED,        // Android took the device and lists it (its connection attempt runs: see the class comment)
        ALREADY,          // it was connected already
        BUSY,             // a connection to it is being made already
        NOT_STARTED,      // Bluetooth is not available, or the address is unusable
        BLUETOOTH_OFF,    // Bluetooth is off (or turning on or off): Android was not asked
        REFUSED,          // Android answered without a device
        NO_ANSWER,        // Android did not answer within the wait
        ENDED             // the user chose Disconnect while it was connecting
    }

    /** What a removal reported by Android meant ({@link #lose}). */
    public enum Loss {
        IGNORED,          // not a device the player holds, or the user ended it: nothing to do
        LOST,             // a working connection went away: retries start
        ATTEMPT_FAILED,   // a retry's connection attempt failed (the device is still away): retries go on, the limit keeps counting
        NOT_REACHED;      // the user's connect never got through (the device is off or away): retries start from that connect

        /** True when retries run after this loss. */
        public boolean retries() { return this != IGNORED; }
    }

    /** First retry after a loss, then every {@link #RETRY_EVERY_MS}; given up after {@link #GIVE_UP_AFTER_MS}. */
    public static final long RETRY_FIRST_MS = 2000, RETRY_EVERY_MS = 5000, GIVE_UP_AFTER_MS = 3 * 60 * 1000;

    /**
     * How long a device handed back by Android counts as "Android is still trying to reach it": longer than
     * Android's one connection attempt (about 30 seconds), so a device removed within this time never got connected.
     */
    public static final long ATTEMPT_MS = 40000;

    /**
     * Disconnect: how long the connection is kept after the output was closed, so the all-notes-off still queued in Android's
     * Bluetooth MIDI service reaches the device (Android drops what is queued when the last holder lets go). Android gives no
     * signal for "sent", so this is a fixed, bounded wait.
     */
    public static final long DRAIN_MS = 2000;

    private static final class Link<D> {
        final String address;
        String name;
        final DeviceSlot<D> slot;
        DeviceSlot.OpenAttempt<D> pending;   // the connection being made, or null
        boolean userEnded;                   // the user chose Disconnect: never connected again by itself
        long lostAt = -1;                    // when the device was lost (retries run while >= 0, also while a retry's attempt runs)
        long nextTry;
        long heldSince = -1;                 // when Android took the held device (its attempt runs until + ATTEMPT_MS); -1 = settled
        long endToken;                       // changes with every Disconnect and every cancelling of one

        Link(String address, DeviceSlot.Closer<D> closer) {
            this.address = address;
            this.slot = new DeviceSlot<D>(closer);
        }

        boolean trying(long now) { return slot.get() != null && heldSince >= 0 && now - heldSince < ATTEMPT_MS; }
    }

    private final Opener<D> opener;
    private final DeviceSlot.Closer<D> closer;
    private final Map<String, Link<D>> links = new LinkedHashMap<String, Link<D>>();
    private volatile Guard guard;

    public void setGuard(Guard guard) { this.guard = guard; }

    /** The address Android's own service cannot connect (it answers with a null GATT, which crashes the system). */
    public static final String ZERO_ADDRESS = "00:00:00:00:00:00";

    private static void endGuard(Guard g, String k) {
        if (g != null) { try { g.end(k); } catch (RuntimeException ignored) { } }
    }

    public BluetoothLinks(Opener<D> opener, DeviceSlot.Closer<D> closer) {
        this.opener = opener;
        this.closer = closer;
    }

    private static String key(String address) { return address == null ? "" : address.trim().toUpperCase(java.util.Locale.ROOT); }

    /**
     * Connects the device at {@code address} and waits for Android's answer (at most {@code timeoutMs}). Blocks: never call on
     * the main thread. {@code name} is kept for the notes (the name the picker or the paired list showed). {@code now}: the
     * time of the call (Android's connection attempt starts then).
     */
    public Result connect(String address, String name, long timeoutMs, long now) {
        String k = key(address);
        if (k.isEmpty() || k.equals(ZERO_ADDRESS)) return Result.NOT_STARTED;
        DeviceSlot.OpenAttempt<D> attempt = new DeviceSlot.OpenAttempt<D>(closer);
        Link<D> link;
        synchronized (this) {
            link = links.get(k);
            if (link == null) { link = new Link<D>(k, closer); links.put(k, link); }
            if (name != null && !name.trim().isEmpty()) link.name = name.trim();
            if (link.slot.get() != null) {
                if (link.userEnded) { link.userEnded = false; link.endToken++; }   // chosen again during Disconnect's short wait: kept
                return Result.ALREADY;
            }
            if (link.pending != null) return Result.BUSY;
            // Bluetooth off: Android is not asked (the caller does not count a retry as failed)
            boolean on;
            try { on = opener.bluetoothOn(); } catch (RuntimeException e) { on = false; }
            if (!on) return Result.BLUETOOTH_OFF;
            link.userEnded = false;
            link.pending = attempt;
        }
        Guard g = guard;
        if (g != null) { try { g.begin(k, link.name); } catch (RuntimeException ignored) { } }
        boolean started;
        try {
            started = opener.start(k, attempt);
        } catch (RuntimeException e) {
            started = false;
        }
        if (!started) {
            endGuard(g, k);
            synchronized (this) { if (link.pending == attempt) link.pending = null; }
            attempt.abandon();
            return Result.NOT_STARTED;
        }
        D device;
        try {
            device = attempt.await(timeoutMs, TimeUnit.MILLISECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            device = null;
        }
        boolean answered = attempt.answered();
        endGuard(g, k);
        synchronized (this) {
            if (link.pending == attempt) link.pending = null;
            if (device != null && link.userEnded) {
                // Disconnect was chosen while connecting: the late device is not kept.
                closer.close(device);
                return Result.ENDED;
            }
            if (device != null) {
                link.slot.set(device);
                // Android's attempt runs from now: a retry stays "retrying" (lostAt kept) until the device has stayed for
                // ATTEMPT_MS (settled by retriesDue and givenUp); a removal before that is a failed attempt (lose).
                link.heldSince = now;
                return Result.CONNECTED;
            }
            if (link.userEnded) return Result.ENDED;
        }
        return answered ? Result.REFUSED : Result.NO_ANSWER;
    }

    /** Closes the connection at once (a connection being made is abandoned); never retried. */
    public void disconnect(String address) {
        Link<D> link;
        DeviceSlot.OpenAttempt<D> pending;
        synchronized (this) {
            link = links.get(key(address));
            if (link == null) return;
            link.userEnded = true;
            link.lostAt = -1;
            link.heldSince = -1;
            link.endToken++;
            pending = link.pending;
        }
        if (pending != null) pending.abandon();
        link.slot.clear();
    }

    /**
     * The user's Disconnect, first step: from now on the device is never retried, but the connection is kept
     * until {@link #finishEnd} with the returned token, so what the output sent last (all notes off) still reaches the
     * device. Returns -1 when the player holds no connection to it (nothing is left to finish). A connect in between (the
     * user chose the device again) cancels the end.
     */
    public long endSoon(String address) {
        DeviceSlot.OpenAttempt<D> pending;
        long token;
        synchronized (this) {
            Link<D> link = links.get(key(address));
            if (link == null) return -1;
            link.userEnded = true;
            link.lostAt = -1;
            link.heldSince = -1;
            token = ++link.endToken;
            pending = link.pending;
            if (link.slot.get() == null) token = -1;
        }
        if (pending != null) pending.abandon();
        return token;
    }

    /** The second step: closes the connection kept by {@link #endSoon}, unless it was chosen again since. True when closed. */
    public boolean finishEnd(String address, long token) {
        Link<D> link;
        synchronized (this) {
            link = links.get(key(address));
            if (link == null || token < 0 || link.endToken != token || !link.userEnded) return false;
            link.endToken++;   // finished: once only
        }
        link.slot.clear();
        return true;
    }

    /** The device is wanted again after {@link #endSoon} (it became the output again): kept, and retried again after a loss. */
    public synchronized void cancelEnd(String address, long token) {
        Link<D> link = links.get(key(address));
        if (link == null || token < 0 || link.endToken != token || !link.userEnded) return;
        link.userEnded = false;
        link.endToken++;
    }

    /** Closes every connection (the app ends). Nothing is retried afterwards. */
    public void disconnectAll() {
        List<String> all;
        synchronized (this) { all = new ArrayList<String>(links.keySet()); }
        for (String a : all) disconnect(a);
    }

    /**
     * Android reported that the device went away (switched off, out of range, or Android's connection attempt failed). The
     * player's hold on it is closed. Returns true when retries run.
     */
    public boolean lost(String address, long now) { return lose(address, now).retries(); }

    /** As {@link #lost}, saying what the removal meant (see {@link Loss}). */
    public Loss lose(String address, long now) {
        Link<D> link;
        Loss loss;
        synchronized (this) {
            link = links.get(key(address));
            if (link == null) return Loss.IGNORED;
            boolean held = link.slot.get() != null;
            if (!held || link.userEnded) {
                loss = Loss.IGNORED;
            } else if (link.trying(now)) {
                if (link.lostAt >= 0) {
                    loss = Loss.ATTEMPT_FAILED;            // still away; the limit counts from the first loss
                } else {
                    loss = Loss.NOT_REACHED;               // never reached: the limit counts from the user's connect
                    link.lostAt = link.heldSince;
                }
                link.nextTry = now + RETRY_FIRST_MS;
            } else {
                loss = Loss.LOST;
                link.lostAt = now;
                link.nextTry = now + RETRY_FIRST_MS;
            }
            link.heldSince = -1;
            if (!held) return loss;
        }
        link.slot.clear();
        return loss;
    }

    /** A retry's device that stayed past Android's attempt is really back: its retries end. Caller holds the lock. */
    private void settleLocked(long now) {
        for (Link<D> l : links.values()) {
            if (l.slot.get() != null && l.heldSince >= 0 && now - l.heldSince >= ATTEMPT_MS) {
                l.heldSince = -1;
                l.lostAt = -1;
            }
        }
    }

    /** The devices whose next retry is due now (not held, not being connected, not given up, not ended by the user). */
    public synchronized List<String> retriesDue(long now) {
        settleLocked(now);
        List<String> due = new ArrayList<String>();
        for (Link<D> l : links.values()) {
            if (l.lostAt < 0 || l.userEnded || l.pending != null || l.slot.get() != null) continue;
            if (now - l.lostAt >= GIVE_UP_AFTER_MS) continue;
            if (now >= l.nextTry) due.add(l.address);
        }
        return due;
    }

    /** After a retry that did not connect: the next one in {@link #RETRY_EVERY_MS}. */
    public synchronized void retryFailed(String address, long now) {
        Link<D> l = links.get(key(address));
        if (l != null && l.lostAt >= 0) l.nextTry = now + RETRY_EVERY_MS;
    }

    /**
     * The devices given up on now ({@link #GIVE_UP_AFTER_MS} after the loss); each is reported once, then no longer retried.
     * A device whose retry attempt still runs is not given up until that attempt has failed (or it is back for good).
     */
    public synchronized List<String> givenUp(long now) {
        settleLocked(now);
        List<String> out = new ArrayList<String>();
        for (Link<D> l : links.values()) {
            if (l.lostAt >= 0 && l.pending == null && l.slot.get() == null && now - l.lostAt >= GIVE_UP_AFTER_MS) {
                l.lostAt = -1;
                out.add(l.address);
            }
        }
        return out;
    }

    /** True while the player holds a connection to the device (also while Android's attempt to reach it still runs). */
    public synchronized boolean isHeld(String address) {
        Link<D> l = links.get(key(address));
        return l != null && l.slot.get() != null;
    }

    /** True while a connection to the device is being made. */
    public synchronized boolean isConnecting(String address) {
        Link<D> l = links.get(key(address));
        return l != null && l.pending != null;
    }

    /** True while the lost device is being retried (until it is back for good, given up, or disconnected by the user). */
    public synchronized boolean isRetrying(String address) {
        Link<D> l = links.get(key(address));
        return l != null && l.lostAt >= 0 && !l.userEnded;
    }

    /** True when any lost device is still being retried (the caller keeps its retry timer running). */
    public synchronized boolean anyRetrying() {
        for (Link<D> l : links.values()) if (l.lostAt >= 0 && !l.userEnded) return true;
        return false;
    }

    /** The addresses the player holds a connection to. */
    public synchronized List<String> held() {
        List<String> out = new ArrayList<String>();
        for (Link<D> l : links.values()) if (l.slot.get() != null) out.add(l.address);
        return out;
    }

    /** The name kept for the device ("" when none is known). */
    public synchronized String nameOf(String address) {
        Link<D> l = links.get(key(address));
        return l == null || l.name == null ? "" : l.name;
    }
}
