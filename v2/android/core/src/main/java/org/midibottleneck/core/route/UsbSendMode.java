package org.midibottleneck.core.route;

/**
 * How the direct USB route sends (the user's choice "USB sending" on the Pages sheet). Immutable; the live choice is held
 * in {@link UsbMidiRoute#SEND_MODE} and read by the sender before every transfer, so a change applies at once.
 *
 * HONEST: exactly one USB-MIDI packet (one message) per bulk transfer, waiting for the transfer to finish (default).
 * ADAPTIVE: several messages per transfer, paced to the speed the device has shown (see {@link UsbAdaptivePacer}).
 * LARGE: the user's own numbers: messages per transfer, how long to wait to fill a transfer, transfers in flight. The device
 * may then hide how slow it really is, and may lose messages.
 * CLASSIC: the direct USB sending of the first version (before 2.1): every transfer takes whatever is waiting, up to the whole
 * endpoint packet (the endpoint's wMaxPacketSize: 8 messages on a 32-byte endpoint, 16 on 64 bytes, 128 on 512 bytes), never
 * waits for company, one blocking transfer at a time. On the transfer level it is LARGE with the most messages per transfer
 * the device allows, no wait and one in flight; it is a choice of its own so the old behaviour is one tap away and the two
 * can be compared. It can hide how slow the device really is.
 * Plain Java.
 */
public final class UsbSendMode {
    public static final int HONEST = 0, ADAPTIVE = 1, LARGE = 2, CLASSIC = 3;
    /** Limits of the custom numbers. The messages per transfer are further limited by the endpoint (packet size / 4). */
    public static final int MIN_PER_TRANSFER = 1, MAX_PER_TRANSFER = 128, MAX_WAIT_MS = 10, MIN_IN_FLIGHT = 1, MAX_IN_FLIGHT = 8;
    public static final int DEFAULT_PER_TRANSFER = 8, DEFAULT_WAIT_MS = 0, DEFAULT_IN_FLIGHT = 1;

    public static final UsbSendMode HONEST_MODE = new UsbSendMode(HONEST, 1, 0, 1);
    public static final UsbSendMode ADAPTIVE_MODE = new UsbSendMode(ADAPTIVE, 1, 0, 1);
    public static final UsbSendMode CLASSIC_MODE = new UsbSendMode(CLASSIC, 1, 0, 1);

    /** A live source of the mode in force (read before every transfer). */
    public interface Source { UsbSendMode get(); }

    public final int kind;
    /** Messages (4-byte packets) per transfer, waitMs and inFlight: meaningful for LARGE only (1, 0, 1 otherwise). */
    public final int perTransfer, waitMs, inFlight;

    private UsbSendMode(int kind, int perTransfer, int waitMs, int inFlight) {
        this.kind = kind;
        this.perTransfer = perTransfer;
        this.waitMs = waitMs;
        this.inFlight = inFlight;
    }

    /** The custom mode; every number is brought into its range. */
    public static UsbSendMode large(int perTransfer, int waitMs, int inFlight) {
        return new UsbSendMode(LARGE, clamp(perTransfer, MIN_PER_TRANSFER, MAX_PER_TRANSFER), clamp(waitMs, 0, MAX_WAIT_MS),
            clamp(inFlight, MIN_IN_FLIGHT, MAX_IN_FLIGHT));
    }

    public static UsbSendMode defaultLarge() { return large(DEFAULT_PER_TRANSFER, DEFAULT_WAIT_MS, DEFAULT_IN_FLIGHT); }

    private static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    /** Text for the remembered settings: "honest", "adaptive", "classic" or "large:8:0:1". */
    public String toStorage() {
        switch (kind) {
            case ADAPTIVE: return "adaptive";
            case CLASSIC: return "classic";
            case LARGE: return "large:" + perTransfer + ":" + waitMs + ":" + inFlight;
            default: return "honest";
        }
    }

    /** Reads {@link #toStorage()} text; anything missing or damaged gives HONEST (the safe default). */
    public static UsbSendMode parse(String text) {
        if (text == null) return HONEST_MODE;
        String t = text.trim();
        if (t.equals("adaptive")) return ADAPTIVE_MODE;
        if (t.equals("classic")) return CLASSIC_MODE;
        if (t.startsWith("large:")) {
            String[] p = t.split(":", -1);
            if (p.length == 4) {
                try {
                    return large(Integer.parseInt(p[1]), Integer.parseInt(p[2]), Integer.parseInt(p[3]));
                } catch (NumberFormatException ignored) {
                }
            }
        }
        return HONEST_MODE;
    }

    /** The short name shown after "USB sending:" on the Pages sheet. */
    public String label() {
        switch (kind) {
            case ADAPTIVE: return "Adaptive";
            case CLASSIC: return "Classic";
            case LARGE: return "Large batches";
            default: return "Honest";
        }
    }

    /** One plain line with the numbers, for the dialog and the statistics. */
    public String describe() {
        if (kind == LARGE) return "Large batches: " + perTransfer + " per transfer, wait " + waitMs + " ms, " + inFlight + " in flight";
        return label();
    }

    @Override public boolean equals(Object o) {
        if (!(o instanceof UsbSendMode)) return false;
        UsbSendMode m = (UsbSendMode) o;
        return kind == m.kind && perTransfer == m.perTransfer && waitMs == m.waitMs && inFlight == m.inFlight;
    }

    @Override public int hashCode() { return ((kind * 31 + perTransfer) * 31 + waitMs) * 31 + inFlight; }

    @Override public String toString() { return toStorage(); }
}
