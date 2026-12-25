package org.midibottleneck.core.route;

/**
 * Reads a USB MIDI device's IN endpoint on a thread of its own and hands the MIDI bytes (raw, as a keyboard's cable would
 * send them) to a {@link Sink}. A bulk read returns as soon as the device has data, so the wait limit only decides how soon
 * a closed reader ends; it adds no delay to a message.
 *
 * Honest about trouble: a read that ends early with an error is not ignored. If the device is no longer listed the reader
 * reports an unplug at once; otherwise it tries again for about half a second and then reports a failing device. Either way
 * {@link Events#onLost} is called once and the thread ends. Nothing is dropped silently: packets that carry nothing to
 * forward are counted ({@link #skippedPackets()}), and so are reads that failed ({@link #errors()}).
 * Plain Java (host-tested with a fake pipe).
 */
public final class UsbMidiReader {
    public interface Sink {
        /** MIDI bytes read (whole messages; a SysEx may continue in the next call). Called on the reader thread. */
        void bytes(byte[] data, int offset, int length);
    }

    public interface Events {
        /** The device stopped delivering. {@code unplugged} = the system no longer lists it. Called once, on the reader thread. */
        void onLost(String message, boolean unplugged);
    }

    /** How long one read waits (milliseconds): the longest a close can take to be noticed. */
    public static final int POLL_MS = 60;
    /** Early failures in a row (about 20 ms apart) before a device that is still listed counts as failing. */
    static final int MAX_EARLY_FAILURES = 25;

    private final UsbInTransport transport;
    private final int readSize;
    private final Sink sink;
    private final Events events;
    private final String deviceName;
    private final UsbMidiPacketParser parser = new UsbMidiPacketParser();
    private final Thread thread;
    private volatile boolean stop;
    private volatile long bytesRead, errors;
    private volatile boolean ended;

    /**
     * @param packetSize the IN endpoint's packet size (a read is exactly that long)
     * @param deviceName the device's name for the plain sentences
     */
    public UsbMidiReader(UsbInTransport transport, int packetSize, String deviceName, Sink sink, Events events) {
        this.transport = transport;
        // A read is exactly one endpoint packet long: a longer read would not finish when the device sends one full packet.
        this.readSize = packetSize >= 4 ? packetSize : 64;
        this.deviceName = deviceName == null ? "USB MIDI device" : deviceName;
        this.sink = sink;
        this.events = events;
        this.thread = new Thread(new Runnable() {
            @Override public void run() { loop(); }
        }, "midibn-usb-in");
        this.thread.setDaemon(true);
    }

    public void start() { thread.start(); }

    public long bytesRead() { return bytesRead; }

    public long errors() { return errors; }

    public long packets() { return parser.packets(); }

    public long skippedPackets() { return parser.skipped(); }

    public boolean isRunning() { return thread.isAlive() && !ended; }

    /** Stops reading; the sink is not called after this returns. Waits a short time for the thread (never for a stuck read). */
    public void close() {
        stop = true;
        try {
            thread.join(POLL_MS * 3L + 50L);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private void loop() {
        byte[] in = new byte[readSize];
        byte[] out = new byte[UsbMidiPacketParser.maxOutput(readSize)];
        int early = 0;
        while (!stop) {
            long t0 = System.nanoTime();
            int r = transport.bulkIn(in, 0, in.length, POLL_MS);
            if (stop) break;
            if (r > 0) {
                early = 0;
                bytesRead += r;
                int n = parser.parse(in, 0, r, out, 0);
                if (n > 0) sink.bytes(out, 0, n);
                continue;
            }
            if (r == 0) {   // an empty packet: Android's "read, nothing in it", not a failure
                early = 0;
                try {
                    Thread.sleep(1);   // a device that answers every request with one must not keep a processor busy
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                }
                continue;
            }
            long ms = (System.nanoTime() - t0) / 1000000L;
            if (ms >= POLL_MS * 4L / 5L) { early = 0; continue; }   // an ordinary wait with nothing to read
            errors++;
            if (transport.deviceGone()) { finish("The USB MIDI input \"" + deviceName + "\" was unplugged.", true); return; }
            if (++early >= MAX_EARLY_FAILURES) {
                finish("The USB MIDI input \"" + deviceName + "\" stopped answering. Check the cable, or unplug it and plug it in again.", false);
                return;
            }
            try {
                Thread.sleep(20);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                break;
            }
        }
        ended = true;
    }

    private void finish(String message, boolean unplugged) {
        ended = true;
        if (stop) return;
        try { events.onLost(message, unplugged); } catch (RuntimeException ignored) { }
    }
}
