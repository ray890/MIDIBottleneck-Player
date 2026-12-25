package org.midibottleneck.core.route;

/**
 * The bulk OUT pipe of a USB MIDI device (UsbDeviceConnection in the app; a fake in the tests).
 *
 * Two ways to send. {@link #bulkOut} is one blocking transfer and is all a transport must have. A transport that can also
 * queue several transfers (the app's UsbRequest queueing, Android 8 and later) says so with {@link #maxInFlight()} above 1
 * and implements {@link #submit} and {@link #awaitOne}; the sender then keeps up to that many transfers in flight when the
 * user chose it ("Large batches" with more than one transfer in flight).
 */
public interface UsbTransport {
    /**
     * One transfer of up to {@code length} bytes; waits for the device (bulk transfers complete when the device took the
     * data) at most {@code timeoutMs}. Returns the bytes transferred, or a negative value on error or timeout.
     */
    int bulkOut(byte[] data, int offset, int length, int timeoutMs);

    /** How many transfers {@link #submit} may have queued at once (1 = only {@link #bulkOut} is available). */
    default int maxInFlight() { return 1; }

    /**
     * Queues one transfer without waiting; the bytes are copied before it returns. False when it cannot be queued (the
     * sender then treats the device as failed). Only called while fewer than {@link #maxInFlight()} are in flight.
     */
    default boolean submit(byte[] data, int offset, int length) { return false; }

    /**
     * Waits (at most {@code timeoutMs}) for the OLDEST queued transfer to finish; returns the bytes it transferred, or a
     * negative value on error or timeout. Transfers on one bulk pipe finish in the order they were queued.
     */
    default int awaitOne(int timeoutMs) { return -1; }

    /** Releases the interface and closes the connection. May be slow; the sender calls it off every important thread. */
    void close();
}
