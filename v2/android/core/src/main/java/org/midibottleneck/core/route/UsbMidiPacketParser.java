package org.midibottleneck.core.route;

/**
 * USB-MIDI 1.0 event packets (what a device's bulk IN endpoint delivers) to raw MIDI bytes, the reverse of
 * {@link UsbMidiPackets}. Each packet is 4 bytes: cable number (high nibble) and Code Index Number (low nibble) of byte 0,
 * then up to three MIDI bytes. The number of MIDI bytes comes from the Code Index Number:
 * 2, 6 and C, D take two bytes (after the status byte for C and D: one data byte), 3, 4, 7 and 8, 9, A, B, E take three,
 * 5 and F take one. Code 0 and 1 are reserved ("miscellaneous", "cable events") and are skipped.
 *
 * Cheap devices are not always exact, so the parser is forgiving in two ways and counts both ({@link #repaired()}):
 * a packet whose Code Index Number is 0 or 1 but whose first MIDI byte is a status byte is read by that status byte
 * (a few devices leave the code at 0), and a bulk transfer that does not end on a packet boundary keeps the loose bytes
 * for the next call. Padding (all zero) is skipped silently. All cables are merged into one stream of bytes (the player's
 * MIDI In has one stream per input). Plain Java (host-tested), one thread at a time.
 */
public final class UsbMidiPacketParser {
    private final byte[] carry = new byte[3];
    private int carried;
    private long packets, skipped, repaired;

    /** Packets turned into MIDI bytes so far. */
    public long packets() { return packets; }

    /** Packets that carried nothing to forward (padding, reserved codes). */
    public long skipped() { return skipped; }

    /** Packets read by their status byte because their code was reserved, plus loose bytes joined across transfers. */
    public long repaired() { return repaired; }

    /** Forgets loose bytes (a new connection). */
    public void reset() { carried = 0; }

    /** Largest output for {@code inputLength} input bytes. */
    public static int maxOutput(int inputLength) { return (inputLength + 3) / 4 * 3 + 3; }

    /**
     * Turns {@code length} bytes of packets into MIDI bytes written to {@code out} from {@code outOffset} (room for
     * {@link #maxOutput(int)} bytes). Returns the number of MIDI bytes written.
     */
    public int parse(byte[] in, int offset, int length, byte[] out, int outOffset) {
        int o = outOffset;
        int i = offset;
        final int end = offset + length;
        byte[] pkt = new byte[4];
        if (carried > 0) {
            int need = 4 - carried;
            if (length < need) {                       // still not a whole packet
                for (int k = 0; k < length; k++) carry[carried + k] = in[offset + k];
                carried += length;
                return 0;
            }
            for (int k = 0; k < carried; k++) pkt[k] = carry[k];
            for (int k = 0; k < need; k++) pkt[carried + k] = in[offset + k];
            i += need;
            carried = 0;
            repaired++;
            o = one(pkt, 0, out, o);
        }
        while (end - i >= 4) {
            o = one(in, i, out, o);
            i += 4;
        }
        carried = end - i;
        for (int k = 0; k < carried; k++) carry[k] = in[i + k];
        return o - outOffset;
    }

    private int one(byte[] p, int s, byte[] out, int o) {
        int cin = p[s] & 0x0F;
        int b1 = p[s + 1] & 0xFF;
        int count;
        switch (cin) {
            case 0x5: case 0xF: count = 1; break;
            case 0x2: case 0x6: case 0xC: case 0xD: count = 2; break;
            case 0x0: case 0x1:
                if (b1 >= 0x80) { count = lengthOfStatus(b1); repaired++; }   // a device that left the code at "reserved"
                else { skipped++; return o; }
                break;
            default: count = 3;
        }
        packets++;
        for (int k = 0; k < count; k++) out[o++] = p[s + 1 + k];
        return o;
    }

    /** MIDI bytes of a short message with this status byte (status included); real-time and 0xF7 take one. */
    static int lengthOfStatus(int status) {
        if (status >= 0xF8 || status == 0xF7 || status == 0xF6) return 1;
        if (status >= 0xF0) return status == 0xF2 ? 3 : status == 0xF0 ? 3 : 2;   // F0 as a start of a SysEx chunk: three bytes
        int type = status & 0xF0;
        return type == 0xC0 || type == 0xD0 ? 2 : 3;
    }
}
