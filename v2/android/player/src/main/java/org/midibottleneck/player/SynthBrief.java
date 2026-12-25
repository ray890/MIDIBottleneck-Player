package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

/**
 * SYNTH STATISTICS, the few key figures of the synth tab shown on Live and on Setup (P16), in the style of Setup's PLAYBACK
 * STATISTICS: a caption per line with its value on the right. The figures are the synth tab's own boxes (same values, same
 * reset), so the three places never disagree. Pure Java, host-tested.
 */
final class SynthBrief {
    private SynthBrief() { }

    static final String[] CAPTIONS = { UiWords.RENDER_TIME, UiWords.VOICES, UiWords.QUEUE_FILL, UiWords.LATENESS };   // verified: the figure is the share of the synth's own queue that is filled; had renamed it "Waiting to play")
    /**
     * line {@code i}'s caption: Sonivox tells how late the sound is now ({@code lateness}); FM and the BASSMIDI
     * companion report only how many messages were late, so their last line stays Late messages.
     */
    static String caption(int i, boolean lateness) { return i == 3 && !lateness ? UiWords.LATE_MESSAGES : CAPTIONS[i]; }

    /** The widest values, reserved so a value that grows never moves its line (voices up to the companion's 100,000; Sonivox's 65,535 is narrower). */
    static final String[] LONGEST = { "100.0 %\nlimit 100 %", "100,000\n/ 100,000", "Synth 100.0 % (busy)", "999,999\nworst 9,999.9 ms" };

    /**
     * (project decision of 12-07): the same lines for the built-in synth (FM), from FmMidiRoute.load() (running, busy percent, voices,
     * most, limit, in force) and counts() (too late, in, blocks, slow blocks). Render time is the engine's load, Voices
     * "sounding / limit in force", Late messages the messages skipped as too late. The engine has no queue-fill figure: that
     * value stays the "no value" sign and the screen hides its line.
     */
    static String[] fmValues(int[] load, int[] counts, boolean[] problems) {
        String[] out = { SynthTabModel.NONE, SynthTabModel.NONE, SynthTabModel.NONE, SynthTabModel.NONE };
        if (problems != null) java.util.Arrays.fill(problems, false);
        if (load == null || load.length < 6 || load[0] == 0) return out;
        out[0] = FastFormat.num(load[1]) + " %";
        out[1] = PairText.slash(FastFormat.num(load[2]), FastFormat.num(load[5] != 0 ? load[5] : load[4]));
        if (counts != null && counts.length >= 1) out[3] = FastFormat.num(counts[0]);
        if (problems != null && problems.length >= 4) {
            problems[0] = load[1] >= 100;
            problems[3] = counts != null && counts.length >= 1 && counts[0] > 0;
        }
        return out;
    }

    /** The four values (and whether each one shows a problem) from a synth tab model. */
    static String[] values(SynthTabModel m, boolean[] problems) {
        // BASSMIDI's "load.late" is its Late messages box; Sonivox's "load.late" is Slow blocks, its lateness "load.lateness".
        String[] ids = m.bass ? new String[] { "render.bass", "voices.sounding", "queue.fill", "load.late" }
                : new String[] { "render.now", "voices.sounding", "queue.fill", "load.lateness" };
        String[] out = new String[ids.length];
        for (int i = 0; i < ids.length; i++) {
            SynthTabModel.Cell c = m.cell(ids[i]);
            out[i] = c == null ? SynthTabModel.NONE : c.value;
            if (problems != null && i < problems.length) problems[i] = c != null && c.problem;
        }
        // QUEUE FILL shows the event buffer's share and the synth's own share, on two lines (the second value with its prefix on the second line)
        {
            SynthTabModel.Cell ev = m.cell("evbuf.fill");
            String evPct = SynthTabModel.NONE;
            if (ev != null && ev.value != null) {
                int a = ev.value.indexOf('('), b = ev.value.indexOf(')', a + 1);
                if (a >= 0 && b > a) evPct = ev.value.substring(a + 1, b);
            }
            out[2] = "Events " + evPct + "\nSynth " + out[2];
        }
        if (!m.bass) {   // Sonivox: "sounding / limit", like BASSMIDI's box
            final SynthTabModel.Cell midi = m.cell("load.midi");   // the worst so far, on the second line, from the Late messages box
            final int nl = midi == null || midi.value == null ? -1 : midi.value.indexOf('\n');
            if (nl >= 0 && !SynthTabModel.NONE.equals(out[3])) out[3] += midi.value.substring(nl);
            SynthTabModel.Cell limit = m.cell("voices.limit");
            if (limit != null && !SynthTabModel.NONE.equals(out[1])) out[1] = PairText.slash(out[1], limit.value);
        }
        return out;
    }
}
