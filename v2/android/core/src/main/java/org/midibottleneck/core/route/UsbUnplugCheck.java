package org.midibottleneck.core.route;

/**
 * Tells an unplugged USB device from a failing cable after a transfer failed (plain Java, host-tested).
 *
 * The failed transfer reaches the sender a few milliseconds BEFORE Android's detach notice and before its device list drops
 * the device, so "failed" alone proves nothing. The check waits up to a grace time for either sign of an unplug: the
 * system's detach notice, or the device missing from the system's list. A cable that merely fails stays listed and is
 * reported as a failure after the grace.
 */
public final class UsbUnplugCheck {
    public interface Probe { boolean yes(); }

    private UsbUnplugCheck() {}

    /**
     * @param detachNotice true once the system has reported the removal
     * @param stillListed  true while the system's device list still has the device
     * @param graceMs      how long to wait for a sign (0 = look once)
     * @return true when the device was unplugged
     */
    public static boolean await(Probe detachNotice, Probe stillListed, long graceMs) {
        long end = System.nanoTime() + Math.max(0, graceMs) * 1000000L;
        while (true) {
            if (detachNotice.yes() || !stillListed.yes()) return true;
            if (System.nanoTime() >= end) return false;
            try {
                Thread.sleep(15);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
    }
}
