package org.midibottleneck.core.route;

/**
 * The decision logic of the ADAPTIVE USB sending mode (plain Java, no threads, no clock of its own: the sender passes the
 * times in, so a host test can drive it with a fake device).
 *
 * What it knows: a bulk transfer returns when the device has taken the data, so the time a transfer needs is the device's
 * own speed, as long as the device pushes back (NAKs) when it is full. What it cannot know: a device that accepts more than
 * it can forward and then drops the rest in silence looks FASTER, not slower. So it never trusts a speed it has not first
 * seen with one message per transfer:
 *
 *  1. It measures the honest rate R1 (messages per second with one message per transfer while the queue is backed up).
 *  2. It then always tries larger transfers by DOUBLING (2, 4, 8, 16, 32, 64 ... up to the device's own limit and MAX_BATCH).
 *     probing one message more at a time stopped at about 10, because from n to n+1 the gain is at most 1/n and
 *     falls under 10 % there (DreamBlaster X2: 38,000 per second against 196,000 at 63 per transfer). When a doubled size is
 *     not fast enough it halves the gap between the last kept and the first rejected size and settles on the largest size
 *     that still passes. (Before P16 it stopped here when R1 was at or below
 *     1,600 per second, taking "one transfer per USB frame" for a MIDI cable; but a phone-bound USB device is also near
 *     1,000 per second at one message per transfer, so the Dreamblaster X2 never left one message.) A size is kept only if
 *     the measured rate is at least 10 % above the size below it (the device really takes more per second); a device that
 *     pushes back like a DIN cable shows no gain and goes back. It stops at MAX_BATCH or the packet size.
 *  3. Whatever the size, the sending is paced to TRUST (1.5) times the rate the next smaller size has shown (before P16: 1.5
 *     times R1 for every size, which capped the gain at 1.5 times Honest), and a burst is one batch. TRUST decides how much
 *     risk the gain takes. A device that silently drops (a cheap cable chip) looks fast: the user marks it (UsbSendChoice)
 *     and it keeps its own choice, Honest by default.
 *  4. (see 3)
 *  5. If the device gets slower (rate falls below 70 % of what it showed), it starts again from one message per transfer.
 *
 * The statistics stay honest by themselves: the sender's lag and the rate come from the real transfers.
 */
final class UsbAdaptivePacer {
    /** A measurement lasts at least this many saturated transfers and this much device time (a device buffer that is still filling must not pass for speed). */
    static final int WINDOW = 24;
    static final long WINDOW_NS = 150000000L;
    /** A larger batch must be at least this much faster than the size below it. */
    static final double GAIN = 1.10;
    /** The pacing ceiling: the long-run rate never exceeds this multiple of the honest rate. */
    static final double TRUST = 1.5;
    /** The ceiling never exceeds this multiple of the rate of the smaller kept size. */
    static final double MAX_STEP_FACTOR = 32.0;
    /** At or below this many messages per second the device is at the speed of a MIDI cable: no batching. */
    static final double WIRE_RATE = 1600.0;   // no longer a gate (P16): kept for the host tests and the description
    /** The most messages Adaptive puts in one transfer (the device packet size can be lower). */
    static final int MAX_BATCH = UsbSendMode.MAX_PER_TRANSFER;
    /** A rate below this share of the measured one means the device got slower. */
    static final double SLOWDOWN = 0.7;
    /** Windows to wait after a size was rejected. */
    static final int HOLD_WINDOWS = 10;

    private final int maxK;
    private final double[] rateAt;
    /** For each size: the smaller kept size whose rate it is paced to and compared with. */
    private final int[] refOf;
    /** The largest size kept so far (its rate is the yardstick) and the smallest size rejected (0 = none yet). */
    private int lo = 1, hi;
    private boolean settled;
    private volatile int k = 1;
    private volatile double rate1;
    private int hold;
    private int winTransfers;
    private boolean warmUp = true;
    private long winPackets, winNs;
    private long dueNs;

    /** @param maxPackets the most packets one transfer may carry (the endpoint's packet size / 4, capped) */
    UsbAdaptivePacer(int maxPackets) {
        this.maxK = Math.max(1, maxPackets);
        this.rateAt = new double[this.maxK + 2];
        this.refOf = new int[this.maxK + 2];
    }

    /** Packets to put in the next transfer, at most. */
    int batch() { return k; }

    /** The largest size kept so far (the size it settles at; {@link #batch()} may be a size on trial above it). */
    int keptBatch() { return lo; }

    /** The honest rate measured so far in messages per second (0 = not measured yet). */
    double honestRate() { return rate1; }

    /** The pacing ceiling in messages per second, 0 = none (one message per transfer needs no pacing). */
    double ceiling() {
        if (k <= 1 || rate1 <= 0) return 0;
        int ref = refOf[k] >= 1 ? refOf[k] : 1;
        double proven = rateAt[ref] > 0 ? rateAt[ref] : rate1;
        // 1.5 times per message of step above the smaller kept size that has been seen (one message more: 1.5 times, as before;
        // a doubling from 4 to 8: 1.5^4). A flat 1.5 times for a whole doubling would cap the gain below what a device that
        // scales linearly really delivers and make the pacing wait longer than the transfer itself.
        double factor = Math.min(MAX_STEP_FACTOR, Math.pow(TRUST, Math.max(1, k - ref)));
        return factor * proven;
    }

    /**
     * The earliest time (nanoTime) the next transfer may start, or 0 for "now". Allows a burst of one batch after idle time.
     */
    long notBefore() {
        double c = ceiling();
        if (c <= 0 || dueNs == 0) return 0;
        return dueNs - (long) (k * 1e9 / c);
    }

    /** A transfer of {@code packets} packets starts now. */
    void onStart(long nowNs, int packets) {
        double c = ceiling();
        if (c <= 0) { dueNs = 0; return; }
        dueNs = Math.max(dueNs, nowNs) + (long) (packets * 1e9 / c);
    }

    /**
     * A transfer of {@code packets} packets finished after {@code durNs}. {@code saturated} = more packets were already
     * waiting when it started, so the time is the device's, not the player's (a transfer that left the queue empty says
     * nothing about the device's speed and is not measured).
     */
    void onDone(int packets, long durNs, boolean saturated) {
        if (!saturated || durNs <= 0) return;
        winTransfers++;
        winPackets += packets;
        winNs += durNs;
        if (winTransfers < WINDOW || winNs < WINDOW_NS) return;
        double rate = winPackets * 1e9 / winNs;
        if (warmUp) { warmUp = false; winTransfers = 0; winPackets = 0; winNs = 0; return; }   // the first window only fills the device buffer
        winTransfers = 0;
        winPackets = 0;
        winNs = 0;
        evaluate(rate);
    }

    private void restart() {
        k = 1;
        lo = 1;
        hi = 0;
        settled = false;
        warmUp = true;
        rate1 = 0;
        hold = 0;
        dueNs = 0;
        java.util.Arrays.fill(rateAt, 0);
        java.util.Arrays.fill(refOf, 0);
    }

    /** Stays at the largest kept size for a while, measuring it. */
    private void settle() {
        k = lo;
        hold = HOLD_WINDOWS;
        settled = true;
    }

    /** Starts a probing round above the kept size: doubling first. */
    private void startProbe() {
        settled = false;
        hi = 0;
        int next = Math.min(2 * lo, maxK);
        if (next > lo) { k = next; refOf[k] = lo; }
        else settle();
    }

    private void evaluate(double r) {
        int cur = k;
        double old = rateAt[cur];
        if (settled) {                          // staying at a size that was accepted (or at one message): keep measuring it
            hold--;
            if (old > 0 && r < SLOWDOWN * old) { restart(); return; }
            rateAt[cur] = old > 0 ? 0.5 * (old + r) : r;
            if (cur == 1) rate1 = rateAt[1];
            if (hold <= 0) startProbe();
            return;
        }
        if (cur == 1) {
            rateAt[1] = old > 0 ? 0.5 * (old + r) : r;
            rate1 = rateAt[1];
            lo = 1;
            startProbe();                       // always probe two per transfer: a device at one transfer per frame is not at wire speed
            return;
        }
        if (old > 0 && r < SLOWDOWN * old) { restart(); return; }
        boolean faster = r >= GAIN * rateAt[lo];
        if (faster) {                           // the device really takes more per second
            rateAt[cur] = r;
            lo = cur;
            if (hi > 0) {                       // refining between the last kept and the first rejected size
                if (hi - lo > 1) { k = (lo + hi) / 2; refOf[k] = lo; } else settle();
            } else if (cur < maxK) {            // doubling
                k = Math.min(2 * cur, maxK);
                refOf[k] = lo;
            } else settle();
        } else {
            rateAt[cur] = 0;
            hi = cur;
            if (hi - lo > 1) { k = (lo + hi) / 2; refOf[k] = lo; } else settle();
        }
    }
}
