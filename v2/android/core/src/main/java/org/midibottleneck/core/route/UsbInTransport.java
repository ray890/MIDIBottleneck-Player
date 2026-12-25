package org.midibottleneck.core.route;

/**
 * The bulk IN pipe of a USB MIDI device (UsbDeviceConnection in the app; a fake in the tests). Only a blocking read is
 * needed: the reader thread calls it again and again.
 */
public interface UsbInTransport {
    /**
     * Waits at most {@code timeoutMs} for data; returns the bytes read (a multiple of 4 for a sound device), 0 or a
     * negative value when nothing came in time or on an error. Android reports a timeout and an error both as -1, so the
     * caller tells them apart by how long the call took.
     */
    int bulkIn(byte[] buffer, int offset, int length, int timeoutMs);

    /**
     * True when the system no longer lists the device (it was unplugged). Called only after a read failed quickly, on the
     * reader thread; may take a few milliseconds.
     */
    boolean deviceGone();
}
