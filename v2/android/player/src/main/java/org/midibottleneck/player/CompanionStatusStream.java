package org.midibottleneck.player;

/**
 * Cuts the bytes that arrive from the companion's status port into whole System Exclusive messages (F0 ... F7) and hands each
 * to a {@link Sink}. Android's MIDI service normally delivers a 75-byte message in one piece, but the bytes of one message may
 * arrive in several calls (and real-time bytes may sit between them), so this keeps what it has until the F7. Anything that is
 * not inside an F0 ... F7 is ignored; a message that grows past {@link #MAX} bytes, or is cut by another status byte, is thrown
 * away and counted in {@link #discarded}. Plain Java (host-tested). One thread feeds it.
 */
final class CompanionStatusStream {
    interface Sink { void message(byte[] data, int length); }

    /** The longest message kept; the version-1 message is 75 bytes and later versions only add a few. */
    static final int MAX = 512;

    private final Sink sink;
    private final byte[] buf = new byte[MAX];
    private int n;
    private boolean inside;
    private int discarded;

    CompanionStatusStream(Sink sink) { this.sink = sink; }

    /** Messages that were cut off or too long. */
    int discarded() { return discarded; }

    void feed(byte[] data, int offset, int count) {
        for (int i = 0; i < count; i++) {
            int b = data[offset + i] & 0xFF;
            if (b >= 0xF8) continue;                 // real-time: may sit anywhere, never part of the message
            if (b == 0xF0) {
                if (inside) discarded++;             // a new message began before the old one ended
                inside = true;
                n = 0;
                buf[n++] = (byte) b;
            } else if (!inside) {
                continue;                            // between messages: not ours
            } else if (b == 0xF7) {
                buf[n++] = (byte) b;
                inside = false;
                int len = n;
                n = 0;
                sink.message(buf, len);
            } else if (b >= 0x80) {
                inside = false;                      // another status byte ends a System Exclusive message without F7
                n = 0;
                discarded++;
            } else if (n >= MAX - 1) {
                inside = false;
                n = 0;
                discarded++;
            } else {
                buf[n++] = (byte) b;
            }
        }
    }

    /** Forgets a half-received message (the port was closed or opened again). */
    void reset() { inside = false; n = 0; }
}
