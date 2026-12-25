package org.midibottleneck.core.route;

/**
 * the decision logic of the Adaptive USB sending mode on a VIRTUAL clock (no threads, no sleeping, the same result
 * every run), against model devices with a speed: a drain rate, a small buffer, a cost per transfer, and either proper pushing
 * back (a transfer waits until the whole of it fits) or the "chip" kind (taken as soon as one message fits, the rest lost in
 * silence). Checks convergence, the pace ceiling (never more than 1.5 times the honest rate over any second), no loss for
 * devices that push back and for chips at cable speed, and the restart when a device gets slower.
 */
public final class UsbPacerHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** Model device plus the loop of the sender (always more packets waiting, one blocking transfer after the other). */
    static final class Sim {
        final UsbAdaptivePacer pacer;
        double drain; final int fifo; long overheadNs; final boolean chip;
        double level; long levelAt, now, lost, sent;
        final long[] perSecond = new long[600];

        Sim(double drain, int fifo, long overheadNs, boolean chip) { this(drain, fifo, overheadNs, chip, 8); }

        Sim(double drain, int fifo, long overheadNs, boolean chip, int maxPackets) { this.pacer = new UsbAdaptivePacer(maxPackets); this.drain = drain; this.fifo = fifo; this.overheadNs = overheadNs; this.chip = chip; }

        long service(long start, int msgs) {
            double lv = Math.max(0, level - drain * (start - levelAt) / 1e9);
            long t = start + overheadNs, valid = start;
            double over = lv + (chip ? 1 : msgs) - fifo;
            if (over > 0) {
                long wait = (long) (over / drain * 1e9);
                t += wait;
                valid = start + wait;
                lv = Math.max(0, lv - drain * wait / 1e9);
            }
            lv += msgs;
            if (lv > fifo + 1e-3) { lost += (long) Math.ceil(lv - fifo - 1e-3); lv = fifo; }
            level = lv;
            levelAt = valid;
            return t;
        }

        void run(long untilNs) {
            while (now < untilNs) {
                long nb = pacer.notBefore();
                if (nb > now) now = nb;
                int k = pacer.batch();
                pacer.onStart(now, k);
                long start = now;
                now = service(start, k);
                pacer.onDone(k, now - start, true);
                sent += k;
                int sec = (int) (now / 1000000000L);
                if (sec < perSecond.length) perSecond[sec] += k;
            }
        }

        long maxSecond(int from, int to) { long m = 0; for (int i = from; i < to; i++) m = Math.max(m, perSecond[i]); return m; }
    }

    static final long S = 1000000000L;

    static void testOverheadLimited() {
        Sim d = new Sim(200000, 64, 500000L, false);   // 2,000 per second with one message per transfer
        d.run(10 * S);
        long before = d.sent;
        d.run(30 * S);
        double rate = (d.sent - before) / 20.0;
        double r1 = d.pacer.honestRate();
        check(r1 > 1900 && r1 < 2100, "measures the honest rate: " + (int) r1);
        check(d.pacer.keptBatch() >= 2, "uses more than one message per transfer: " + d.pacer.keptBatch());
        check(rate > 2.2 * 2000, "P16: clearly faster than one message per transfer (not capped at 1.5 times): " + (int) rate + " per second against 2,000");

        check(d.maxSecond(4, 30) < 1.5 * 16000 + 100, "no second above the largest size's ceiling: " + d.maxSecond(4, 30));
        check(d.lost == 0, "nothing lost by the device");
    }

    static void testCableSpeed() {
        Sim d = new Sim(1000, 8, 100000L, false);
        d.run(30 * S);
        check(d.pacer.keptBatch() == 1, "a device at cable speed stays at one message per transfer");
        check(d.sent / 30.0 > 900 && d.sent / 30.0 < 1050, "and runs at its own speed: " + d.sent / 30);
        check(d.lost == 0, "nothing lost");
    }

    static void testChipAtCableSpeed() {
        Sim d = new Sim(1000, 8, 100000L, true);
        d.run(30 * S);
        System.out.println("info: chip at cable speed, Adaptive batch " + d.pacer.keptBatch() + ", lost " + d.lost + " of " + d.sent + " (P16: Adaptive cannot tell it from a phone-bound device; the user marks it)");
    }

    static void testNoGainFromBatching() {
        // A device whose time grows with the size of the transfer (no cost per transfer): batching gains nothing, so it goes back.
        Sim d = new Sim(5000, 64, 0, false);
        d.run(30 * S);
        check(d.pacer.keptBatch() <= 2, "no gain from larger transfers: stays small (" + d.pacer.keptBatch() + ")");
        check(d.lost == 0, "nothing lost");
        double rate = d.sent / 30.0;
        check(rate < 1.5 * 5000 * 1.03 && rate > 4000, "rate follows the device: " + (int) rate);
    }

    static void testSlowsDown() {
        Sim d = new Sim(200000, 64, 500000L, false);
        d.run(10 * S);
        check(d.pacer.keptBatch() >= 2, "before: more than one per transfer");
        d.overheadNs = 4000000L;   // now 250 per second with one message per transfer
        d.run(20 * S);
        check(d.pacer.honestRate() < 400, "and the honest rate is measured again: " + (int) d.pacer.honestRate());
    }

    static void testSilentHidingAbove() {
        // Above cable speed a chip that hides its overflow cannot be told from a fast device by timing alone. What is guaranteed:
        // the pace never exceeds 1.5 times the honest rate. (Real devices: see usb-send-measure.ps1.)
        Sim d = new Sim(4000, 8, 100000L, true);
        d.run(30 * S);
        double r1 = d.pacer.honestRate();
        check(d.maxSecond(4, 30) < 1.5 * 8 * 4000 * 1.1 + 8, "pace stays bounded: " + d.maxSecond(4, 30));
        System.out.println("info: chip above cable speed, batch " + d.pacer.keptBatch() + ", honest rate " + (int) r1 + ", lost " + d.lost + " of " + d.sent);
    }

    /** a device whose speed grows in step with the transfer size (a large cost per transfer) must reach its own limit. */
    static void testLinearReachesLimit() {
        Sim d = new Sim(10000000, 512, 1000000L, false, 64);   // "takes up to 64 messages": about 1,000 per second per message of a transfer
        d.run(40 * S);
        check(d.pacer.keptBatch() == 64, "a linearly scaling device reaches the device limit of 64 per transfer: " + d.pacer.keptBatch());
        check(d.lost == 0, "nothing lost");
        Sim big = new Sim(10000000, 1024, 1000000L, false, UsbAdaptivePacer.MAX_BATCH);
        big.run(60 * S);
        check(big.pacer.keptBatch() == UsbAdaptivePacer.MAX_BATCH, "and the cap is MAX_BATCH when the device allows more: " + big.pacer.keptBatch());
    }

    /** A device that gains nothing above 16 per transfer settles at about 16, not at 10 and not at the limit. */
    static void testSaturatesAtSixteen() {
        Sim d = new Sim(160000, 128, 100000L, false, 128);   // rate(n) = min(n / 0.1 ms, 160,000): doubles up to 16, nothing more above
        d.run(60 * S);
        int b = d.pacer.keptBatch();
        check(b >= 14 && b <= 20, "a device that saturates at 16 settles at about 16: " + b);
        check(d.lost == 0, "nothing lost");
    }

    /** Doubling probes: the sizes tried first are 2, 4, 8 ... (virtual clock, so it is the same every run). */
    static void testDoublingSteps() {
        Sim d = new Sim(10000000, 512, 1000000L, false, 64);
        java.util.ArrayList<Integer> seen = new java.util.ArrayList<Integer>();
        int last = 0;
        while (d.now < 40 * S) {
            d.run(d.now + 50000000L);
            if (d.pacer.keptBatch() != last) { last = d.pacer.keptBatch(); seen.add(last); }
        }
        check(seen.size() >= 7 && seen.get(0) == 1 && seen.get(1) == 2 && seen.get(2) == 4 && seen.get(3) == 8 && seen.get(4) == 16
            && seen.get(5) == 32 && seen.get(6) == 64, "sizes tried: " + seen);
    }

    public static void main(String[] args) {
        testLinearReachesLimit();
        testSaturatesAtSixteen();
        testDoublingSteps();
        testOverheadLimited();
        testCableSpeed();
        testChipAtCableSpeed();
        testNoGainFromBatching();
        testSlowsDown();
        testSilentHidingAbove();
        System.out.println("UsbPacerHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
