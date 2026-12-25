package org.midibottleneck.core.route;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * The two small rules that keep an app from leaking connections to Android's MIDI service (Step 1.1). Every
 * {@code MidiManager.openDevice} adds a connection for this app in the system's MIDI service; the connection lives until
 * {@code MidiDevice.close()}. Two ways to forget one: replacing the open device with another without closing it, and an open
 * that answers after the caller gave up. Plain Java (no Android classes), so a fake device manager that counts opens and
 * closes can test it on the PC.
 */
public final class DeviceSlot<D> {
    /** Closes one device (MidiDevice.close in the app, a counter in the tests). Must not throw. */
    public interface Closer<D> { void close(D device); }

    private final Closer<D> closer;
    private D current;

    public DeviceSlot(Closer<D> closer) { this.closer = closer; }

    /** Holds {@code device}; a device held before is closed first (never two at once). */
    public synchronized void set(D device) {
        D old = current;
        current = device;
        if (old != null && old != device) closer.close(old);
    }

    /** The held device, or null. */
    public synchronized D get() { return current; }

    /** Closes the held device (once) and holds nothing. */
    public void clear() {
        D old;
        synchronized (this) { old = current; current = null; }
        if (old != null) closer.close(old);
    }

    /**
     * One asynchronous open: the system calls {@link #deliver} when the device is ready (maybe never, maybe late). If
     * {@link #await} gave up before that, the late device is closed at once instead of being forgotten.
     */
    public static final class OpenAttempt<D> {
        private final Closer<D> closer;
        private final CountDownLatch done = new CountDownLatch(1);
        private D device;
        private boolean abandoned;
        private boolean delivered;

        public OpenAttempt(Closer<D> closer) { this.closer = closer; }

        /** The system's answer (null = it could not open the device). */
        public void deliver(D opened) {
            boolean close = false;
            synchronized (this) {
                if (delivered) { close = opened != null; }          // a second answer: never keep it
                else {
                    delivered = true;
                    if (abandoned) close = opened != null;           // late: nobody wants it
                    else device = opened;
                }
            }
            if (close) closer.close(opened);
            done.countDown();
        }

        /** Waits for the answer. Null on timeout (the attempt is then abandoned) or when the system gave no device. */
        public D await(long timeout, TimeUnit unit) throws InterruptedException {
            boolean in;
            try {
                in = done.await(timeout, unit);
            } catch (InterruptedException e) {
                abandon();
                throw e;
            }
            if (!in) { abandon(); return null; }
            synchronized (this) { return device; }
        }

        /** True when the system has answered (with a device or with nothing), as opposed to not answering at all. */
        public synchronized boolean answered() { return delivered; }

        /** Gives up: a device that arrives later is closed. A device that already arrived is closed now. */
        public void abandon() {
            D late;
            synchronized (this) {
                abandoned = true;
                late = device;
                device = null;
            }
            if (late != null) closer.close(late);
        }
    }
}
