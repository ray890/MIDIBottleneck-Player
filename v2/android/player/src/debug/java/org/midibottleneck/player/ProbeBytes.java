package org.midibottleneck.player;

/**
 * Debug builds only: the MIDI bytes {@link LatencyProbeReceiver} is asked to send, as hex text ("F07E7F0901F7,C005"): each part
 * between commas is one send, two hex digits per byte, nothing else (spaces neither). Anything malformed refuses the whole text,
 * so that never a part of it is sent. Plain Java, tested by ProbeBytesHostTest.
 */
final class ProbeBytes {
    static final int MAX_BYTES = 256;

    private ProbeBytes() { }

    /** The parts in order; throws IllegalArgumentException with the reason when the text is not exactly what the class says. */
    static byte[][] parse(String text) {
        if (text == null || text.isEmpty()) throw new IllegalArgumentException("no bytes given");
        if (text.length() > 3 * MAX_BYTES) throw new IllegalArgumentException("too long: at most " + MAX_BYTES + " bytes");
        final String[] parts = text.split(",", -1);
        final byte[][] out = new byte[parts.length][];
        int total = 0;
        for (int p = 0; p < parts.length; p++) {
            final int n = parts[p].length();
            if (n == 0 || n % 2 != 0) throw new IllegalArgumentException("part " + (p + 1) + " is empty or has half a byte");
            total += n / 2;
            if (total > MAX_BYTES) throw new IllegalArgumentException("too long: at most " + MAX_BYTES + " bytes");
            out[p] = new byte[n / 2];
            for (int i = 0; i < n; i += 2) out[p][i / 2] = (byte) (digit(parts[p].charAt(i), p) << 4 | digit(parts[p].charAt(i + 1), p));
        }
        return out;
    }

    private static int digit(char c, int part) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        throw new IllegalArgumentException("part " + (part + 1) + " has a character that is not a hex digit");
    }
}
