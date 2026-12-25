package org.midibottleneck.core.route;

import java.util.HashMap;
import java.util.Map;

/**
 * One open connection per USB device, shared by whoever uses it (plain Java, host-tested with a fake link).
 *
 * Why: the direct USB output and the direct USB input of the same cable (one MIDI cable that sends and receives) must use
 * the same connection and the same claim of the interface; a second claim would take the interface away from the first (the
 * claim is forced, which detaches Android's own driver). The first user opens the connection and claims the interface, later
 * users share them, and the last one to let go releases the interface and closes the connection (the order Android needs).
 *
 * A {@link Lease} is one user's hold; {@link Lease#release()} may be called more than once. Slow calls on the link
 * (release, close) run while the table is locked on purpose: a new user of the same device must not claim before the
 * previous release has finished. Callers release off the UI thread.
 */
public final class UsbConnections {
    /** The connection to one device (UsbDeviceConnection in the app; a fake in the tests). */
    public interface Link {
        /** Claims the interface, taking it from any driver. False when it cannot be had. */
        boolean claim(Object iface);

        void release(Object iface);

        void close();
    }

    /** Opens the device; null when it cannot be opened. */
    public interface Opener {
        Link open();
    }

    public static final int OK = 0, OPEN_FAILED = 1, CLAIM_FAILED = 2;

    /** The answer of {@link #acquire}: a lease, or a reason ({@link #OPEN_FAILED}, {@link #CLAIM_FAILED}). */
    public static final class Result {
        public final Lease lease;
        public final int failure;

        Result(Lease lease, int failure) {
            this.lease = lease;
            this.failure = failure;
        }
    }

    private static final class Entry {
        final Link link;
        int users;
        final Map<Object, Integer> interfaceUses = new HashMap<Object, Integer>();

        Entry(Link link) { this.link = link; }
    }

    /** One user's hold on a shared connection. */
    public final class Lease {
        private final int deviceId;
        private final Entry entry;
        private final Object iface;
        private boolean released;

        Lease(int deviceId, Entry entry, Object iface) {
            this.deviceId = deviceId;
            this.entry = entry;
            this.iface = iface;
        }

        public Link link() { return entry.link; }

        /** Lets go. The last user releases the interface and closes the connection. Safe to call twice. */
        public void release() {
            synchronized (UsbConnections.this) {
                if (released) return;
                released = true;
                Integer uses = entry.interfaceUses.get(iface);
                if (uses != null && uses <= 1) {
                    entry.interfaceUses.remove(iface);
                    try { entry.link.release(iface); } catch (RuntimeException ignored) { }
                } else if (uses != null) {
                    entry.interfaceUses.put(iface, uses - 1);
                }
                if (--entry.users <= 0) {
                    table.remove(deviceId);
                    try { entry.link.close(); } catch (RuntimeException ignored) { }
                }
            }
        }
    }

    private final Map<Integer, Entry> table = new HashMap<Integer, Entry>();

    /** The table of the app. */
    public static final UsbConnections SHARED = new UsbConnections();

    /** Number of devices with an open connection (tests). */
    public synchronized int openDevices() { return table.size(); }

    /**
     * Takes a share of the connection to {@code deviceId}, opening it with {@code opener} when nobody has it, and claims
     * {@code iface} unless somebody already did.
     */
    public synchronized Result acquire(int deviceId, Opener opener, Object iface) {
        Entry e = table.get(deviceId);
        boolean fresh = e == null;
        if (fresh) {
            Link link = opener.open();
            if (link == null) return new Result(null, OPEN_FAILED);
            e = new Entry(link);
        }
        Integer uses = e.interfaceUses.get(iface);
        if (uses == null) {
            boolean ok = false;
            try { ok = e.link.claim(iface); } catch (RuntimeException ignored) { }
            if (!ok) {
                if (fresh) { try { e.link.close(); } catch (RuntimeException ignored) { } }
                return new Result(null, CLAIM_FAILED);
            }
            e.interfaceUses.put(iface, 1);
        } else {
            e.interfaceUses.put(iface, uses + 1);
        }
        if (fresh) table.put(deviceId, e);
        e.users++;
        return new Result(new Lease(deviceId, e, iface), OK);
    }
}
