package org.midibottleneck.player;

import java.util.Locale;

/**
 * The numbers and words of the synth's level meter, as plain Java (no Android classes, so the host tests run it).
 *
 * The meter shows, above its bar: on the left "LEVEL -16 dB" (the level right now, the number red when it is above 0 dB), on
 * the right "PEAK -4.7 dB" (the highest level reached since the meter was last cleared) and "CLIPPED BUFFERS 0". A level is a
 * share of full scale (1.0 = 0 dB). A level above 1.0 can only be an estimate of what a clipped buffer would have reached
 * (the synth's "highest clip" figure); it is shown with a plus sign and in red.
 *
 * {@link #normalizedVolume} is what holding CLIP for over a second does when nothing has clipped: it raises a volume that is
 * too low so the highest level reached would sit just under 0 dB.
 */
final class LevelText {
    private LevelText() { }

    /** Below this share of full scale the level is shown as silence (-60 dB). */
    static final double SILENT = 0.001;
    /** Where holding CLIP puts the highest level: -0.5 dB. */
    static final double NORMALIZE_TARGET = 0.944;

    static double db(double fraction) { return 20.0 * Math.log10(fraction); }

    /** True when the level is above 0 dB (clipped, or estimated above full scale): the number is shown in red. */
    static boolean over(double fraction) { return fraction > 1.0005; }

    /** "-16 dB" (whole decibels), "+3.2 dB" above 0 dB (one decimal: the real value, never cut off), or "-- dB" for silence. */
    static String level(double fraction) {
        if (fraction < SILENT) return "-- dB";
        double exact = db(fraction);
        if (exact > 0.049) return String.format(Locale.US, "+%.1f dB", exact);
        long d = Math.round(exact);
        return d + " dB";
    }

    /** "-4.7 dB" (one decimal), "+2.4 dB", or "-- dB" before anything was heard. */
    static String peak(double fraction) {
        if (fraction < SILENT) return "-- dB";
        double d = db(fraction);
        if (Math.abs(d) < 0.05) d = 0;   // a peak just under full scale said "-0.0 dB"
        return String.format(Locale.US, "%s%.1f dB", d > 0.049 ? "+" : "", d);
    }

    /** The longest forms, for reserving room (see {@link SteadyText#reserveWidth}). */
    static final String LEVEL_LONGEST = "+99.9 dB", PEAK_LONGEST = "+99.9 dB";

    /** The highest level reached: the biggest of everything fed to it, until {@link #clear}. */
    static final class PeakHold {
        private double max;

        void add(double fraction) { if (fraction > max) max = fraction; }

        double max() { return max; }

        void clear() { max = 0; }
    }

    /**
     * The volume (percent) that brings the highest level reached to just under 0 dB, or -1 when nothing audible has been
     * played yet. Never lowers the volume: when the level is already near 0 dB (or above) the current volume comes back.
     * The result is an estimate (the synth scales the sound before its final step, so the level follows the volume).
     */
    static int normalizedVolume(int volume, double peakFraction, int volumeMax) {
        if (peakFraction < SILENT || volume <= 0) return -1;
        long v = Math.round(volume * NORMALIZE_TARGET / peakFraction);
        if (v <= volume) return volume;
        return (int) Math.min(volumeMax, v);
    }
}
