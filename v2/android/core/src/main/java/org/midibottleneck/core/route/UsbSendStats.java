package org.midibottleneck.core.route;

/**
 * The figure "Messages per transfer" for the statistics and the USB sending dialog (plain Java, host-tested): how many
 * messages (USB-MIDI packets of 4 bytes) the open device took per bulk transfer, so the user can see that batching really
 * happens. Two numbers: {@code recent} over the last second or two (it follows a setting that was just changed) and
 * {@code overall} since the device was opened. Both are real counts of finished transfers, nothing is estimated.
 */
public final class UsbSendStats {
    /** Messages per transfer over the last window (0 = no transfer in the window yet). */
    public final double recent;
    /** Messages per transfer since the device was opened (0 = no transfer yet). */
    public final double overall;
    public final long transfers, messages;
    /** The most messages one transfer can carry on this device (its endpoint's packet size / 4); 0 = not known. */
    public final int capacity;

    UsbSendStats(double recent, double overall, long transfers, long messages) {
        this(recent, overall, transfers, messages, 0);
    }

    UsbSendStats(double recent, double overall, long transfers, long messages, int capacity) {
        this.recent = recent;
        this.overall = overall;
        this.transfers = transfers;
        this.messages = messages;
        this.capacity = capacity;
    }

    UsbSendStats withCapacity(int messagesPerTransfer) {
        return new UsbSendStats(recent, overall, transfers, messages, messagesPerTransfer);
    }

    /** "7.9 now, 6.2 overall"; "none yet" before the first transfer. */
    public String text() {
        if (transfers <= 0) return "none yet";
        if (recent <= 0) return format(overall) + " overall";
        return format(recent) + " now, " + format(overall) + " overall";
    }

    /** One decimal, a dot (the figure is a count, not a localized number). */
    public static String format(double v) {
        long tenths = Math.round(v * 10.0);
        return (tenths / 10) + "." + (tenths % 10);
    }

    /** Remembers older counter readings to give the figure of the last window. One thread at a time. */
    public static final class Meter {
        private static final long WINDOW_NS = 1000000000L;
        private long markNs, markTransfers, markMessages;
        private long prevNs, prevTransfers, prevMessages;
        private boolean haveMark;
        private double lastRecent;

        /** Reads the counters (finished transfers and the messages in them) at time {@code nowNs} and returns the figures. */
        public UsbSendStats update(long nowNs, long transfers, long messages) {
            if (!haveMark || transfers < markTransfers) {   // first reading, or the counters restarted (a new device)
                haveMark = true;
                markNs = prevNs = nowNs;
                markTransfers = prevTransfers = transfers;
                markMessages = prevMessages = messages;
                lastRecent = 0;
            } else if (nowNs - prevNs >= WINDOW_NS) {
                // two marks, one second apart: the window is between one and two seconds wide
                markNs = prevNs; markTransfers = prevTransfers; markMessages = prevMessages;
                prevNs = nowNs; prevTransfers = transfers; prevMessages = messages;
            }
            long dt = transfers - markTransfers;
            if (dt > 0) lastRecent = (messages - markMessages) / (double) dt;
            double overall = transfers > 0 ? messages / (double) transfers : 0;
            return new UsbSendStats(lastRecent, overall, transfers, messages);
        }
    }
}
