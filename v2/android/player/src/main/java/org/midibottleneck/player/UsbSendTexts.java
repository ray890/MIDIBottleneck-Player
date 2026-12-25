package org.midibottleneck.player;

/**
 * The words of the "USB sending" window (plain Java, no Android classes, so a host test can check them). Every block is a
 * one-line summary that is always visible and a short help that opens with the "?" button next to it.
 */
final class UsbSendTexts {
    private UsbSendTexts() { }

    static final String SUMMARY = "How the phone packs MIDI messages into USB transfers. Honest is the safe choice; every change applies at once, also while a song plays.";

    static final String MARK_TITLE = "This device loses notes when several messages share a transfer";
    static final String MARK_HELP = "Some cheap MIDI cables accept a transfer that holds several messages but only play the first one, so notes go missing while the statistics look fine.\n\n"
        + "Tick this for the device that is open now. A ticked device keeps its own choice below (it starts at Honest, one message per transfer); "
        + "every other device keeps the normal choice.\n\n"
        + "The player remembers the tick by the device's USB numbers and name. Untick it to undo.\n\n"
        + "The player has no list of devices: only you decide which device is marked.";
    static final String MARK_NONE = "No direct USB device is open. What you choose now is the normal choice for all devices that are not marked. Open a USB output (Output list) to mark that device.";

    static final String HONEST_SUMMARY = "One message per transfer: the safest way.";
    static final String HONEST_HELP = "The phone waits until the device has taken each message, so the statistics show the device's real speed and lag. Nothing is hidden.\n\nIt is the slowest way and the safest one.";
    static final String ADAPTIVE_SUMMARY = "Measures the device, then sends it as many messages together as it can take.";
    static final String ADAPTIVE_HELP = "It tries 2, 4, 8, 16 ... messages per transfer (up to what the device says it takes, at most 128) and keeps a size only while the device really gets at least 10 % faster, then tries the sizes in between.\n\n"
        + "Its speed is capped a little above what the last kept size measured, so it cannot run far ahead of the device.\n\n"
        + "A device that takes messages only as fast as an ordinary MIDI cable carries them gets no faster this way, so it stays at one message per transfer.\n\n"
        + "It cannot tell a device that silently drops messages: such a device looks fast. If notes go missing with Adaptive, tick the box above for that device.";
    static final String CLASSIC_SUMMARY = "Sends everything that is waiting at once, up to one whole packet of the device.";
    static final String CLASSIC_HELP = "This is how direct USB sending worked before version 2.1: every transfer takes everything that is waiting, up to one whole packet of the device (the number is shown at the bottom), and never waits for more.\n\n"
        + "It is usually much faster than Honest, but it can hide how slow the device really is, and a device that cannot take that much may lose notes.";
    static final String LARGE_SUMMARY = "Uses your own numbers below.";
    static final String LARGE_HELP = "You choose the messages per transfer, the wait and the transfers in flight.\n\nA device that cannot keep up may lose notes with no sign in the statistics. A cheap MIDI cable may fail with more than one message per transfer.";

    static final String PER_SUMMARY = "More is faster, up to what the device takes.";
    static final String PER_HELP = "How many messages go into one USB transfer. The device's packet size is the limit (8 on a 32-byte packet, 16 on 64 bytes, up to 128 on a high-speed device).\n\nA device that says it takes up to 64 gains nothing above 64. The player uses fewer if the device allows fewer.";
    static final String WAIT_SUMMARY = "Only matters when the music has few notes.";
    static final String WAIT_HELP = "When fewer messages are waiting than fit in a transfer, the phone waits this long for more before it sends.\n\n"
        + "In a dense passage the messages are already waiting, so the wait never starts and changes nothing.\n\n"
        + "In sparse music it only adds delay to every note and does not make anything faster. Leave it at none unless you are testing how a device behaves.";
    static final String FLIGHT_SUMMARY = "Only matters when the phone, not the device, is the slow part.";
    static final String FLIGHT_HELP = "How many transfers the phone hands to USB before the first one has finished (Android 8 or later).\n\n"
        + "It helps only if the time between two transfers on the phone is the limit. When the device itself is the limit (it takes only so many messages a second), more transfers wait in line and nothing gets faster.";

    static final String FIGURE_SUMMARY = "Messages per transfer, as measured";
    static final String FIGURE_HELP = "\"Now\" is the average over the last second or two, so it follows a setting you just changed. \"Overall\" is the average since the device was opened.\n\n"
        + "Both are real counts of finished transfers. Honest shows 1.0.";

    static String overQueueNote() { return "More than one transfer in flight needs Android 8 or later; this phone sends one at a time."; }
}
