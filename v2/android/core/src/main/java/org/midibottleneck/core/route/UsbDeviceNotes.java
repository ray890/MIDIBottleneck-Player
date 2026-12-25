package org.midibottleneck.core.route;

/**
 * Diagnostics text for a USB MIDI device: the ids and, where public sources say so, what chip it is. This is a LABEL for the
 * device details and the logs only. It never changes how the player behaves: nothing in the sending, the output choice or the
 * auto-selection looks at it (the player is device-agnostic; a device that loses notes is marked by the user, see
 * {@link UsbSendChoice}). Plain Java.
 */
public final class UsbDeviceNotes {
    private UsbDeviceNotes() { }

    /** "1a86:752d, version 2.54, packet 32 bytes; WCH CH345 type chip (...)" - the parts that are known. */
    public static String info(int vendorId, int productId, String version, int outPacketBytes) {
        StringBuilder sb = new StringBuilder(String.format("%04x:%04x", vendorId & 0xffff, productId & 0xffff));
        if (version != null && !version.isEmpty()) sb.append(", version ").append(version);
        if (outPacketBytes > 0) sb.append(", output packet ").append(outPacketBytes).append(" bytes");
        String chip = chipNote(vendorId, productId);
        if (!chip.isEmpty()) sb.append("; ").append(chip);
        return sb.toString();
    }

    /**
     * Public knowledge only (the Linux kernel's snd-usb-audio, sound/usb/midi.c: for USB id 1a86:752d it limits the transfer to
     * 4 bytes, one message, and repairs the chip's broken SysEx input). Empty when nothing is known.
     */
    static String chipNote(int vendorId, int productId) {
        if ((vendorId & 0xffff) == 0x1a86 && (productId & 0xffff) == 0x752d) {
            return "WCH (QinHeng) CH345 type MIDI chip; the Linux kernel limits this id to one message per transfer";
        }
        return "";
    }

    /** USB bcdDevice as text ("2.54") from the 16-bit value. */
    public static String bcd(int bcd) {
        return ((bcd >> 12) & 0xf) * 10 + ((bcd >> 8) & 0xf) + "." + ((bcd >> 4) & 0xf) + (bcd & 0xf);
    }
}
