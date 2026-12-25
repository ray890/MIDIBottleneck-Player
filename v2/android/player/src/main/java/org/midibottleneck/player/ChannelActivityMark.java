package org.midibottleneck.player;

/**
 * The small activity mark on a channel number on the Channels page: lit while notes sound on that channel and fading out over a
 * short time after the last one ended, so a note shorter than one refresh still shows as a brief glow. It reads the channel's
 * Polyphony figure (the notes sounding now) that the core already reports for every channel, even while that column is not on
 * show. Pure Java, host-tested.
 */
final class ChannelActivityMark {
    private ChannelActivityMark() { }

    /** How long the mark takes to fade after the last note ended. */
    static final long FADE_MS = 280;

    /** The number of notes sounding from the Polyphony cell text ("3", "1,024", "-", ""); 0 when it is not a number. */
    static int polyphony(String cellText) {
        if (cellText == null) return 0;
        long v = 0;
        boolean any = false;
        for (int i = 0; i < cellText.length(); i++) {
            char ch = cellText.charAt(i);
            if (ch >= '0' && ch <= '9') { v = Math.min(1000000L, v * 10 + (ch - '0')); any = true; }
            else if (ch == ',' || ch == ' ') continue;
            else return 0;
        }
        return any ? (int) v : 0;
    }

    /** The mark's strength 0..255 for a channel: full while sounding, then a linear fade from the time it was last seen sounding. */
    static int alpha(boolean soundingNow, long nowMs, long lastSoundingMs) {
        if (soundingNow) return 255;
        if (lastSoundingMs <= 0 || nowMs < lastSoundingMs) return 0;
        long age = nowMs - lastSoundingMs;
        if (age >= FADE_MS) return 0;
        return (int) (255 * (FADE_MS - age) / FADE_MS);
    }
}
