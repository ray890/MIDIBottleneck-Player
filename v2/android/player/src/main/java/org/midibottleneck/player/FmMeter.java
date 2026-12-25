package org.midibottleneck.player;

/**
 * One reading of the built-in FM synth's level meter and the words that go with it, as plain Java so the host
 * tests run it. Levels are shares of full scale (1.0 = 0 dB); above 1.0 is how far the sound was over the loudest it can be,
 * before the limiter turned it down or it was cut. The words are the Windows FM window's (fm_settings_page.inc).
 */
final class FmMeter {
    private static final double FULL = 1 << 24;   // FmCore::kMeterFull

    final boolean running, limiter;
    final double level, peak;
    final long over;

    /** @param v FmMidiRoute.meter(): running, limiter, level, highest level, blocks above 0 dB; null = nothing read yet */
    FmMeter(int[] v) {
        final boolean ok = v != null && v.length >= 5;
        running = ok && v[0] != 0;
        limiter = ok && v[1] != 0;
        peak = running ? v[3] / FULL : 0;
        level = running ? Math.min(v[2] / FULL, peak) : 0;   // after a reset the level is still falling: never above the highest
        over = running ? v[4] : 0;
    }

    static final String GAIN_HELP = "Sets how loud the sound goes into the limiter, from -24 to +12 dB. Higher makes quiet passages louder, "
            + "and the limiter turns loud ones down more often. Lower it if LIMIT or CLIP on the Sound tab lights up often.";
    static final String LIMITER_HELP = "On: loud passages are turned down smoothly, to just under full level, instead of being cut, which "
            + "distorts them. Quieter sound is not changed. Off: whatever is too loud is cut.";

    /** The lines under the meter. */
    static String note(boolean limiter) {
        return limiter
                ? "LIMIT lights up when the limiter turns a loud passage down. To stop that, lower FM gain on the Advanced tab; Volume makes "
                    + "everything quieter but does not change it. Limited blocks: how many short pieces of sound the limiter turned down."
                : "CLIP lights up when the sound is too loud and gets cut (clipped), which distorts it. To stop that, lower FM gain or turn on "
                    + "the Limiter, both on the Advanced tab. Clipped blocks: how many short pieces of sound were too loud and got cut.";
    }

    /** What a screen reader says for the whole meter. {@code lit}: the light is on. */
    String spoken(boolean lit) {
        if (!running) return "Level meter. Nothing is playing.";
        return "Level meter. Level " + said(LevelText.level(level)) + ". Peak " + said(LevelText.peak(peak)) + ". "
                + (limiter ? "Limited" : "Clipped") + " blocks " + over + ". " + (limiter ? "LIMIT" : "CLIP") + " light " + (lit ? "on." : "off.");
    }

    private static String said(String db) { return db.startsWith("--") ? "silent" : db.replace("-", "minus ").replace("+", "plus "); }
}
