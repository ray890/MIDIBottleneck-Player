package org.midibottleneck.player;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * Resetting the built-in synth's statistics from the player (P16): Reset statistics on the Live tab, a new playback and a
 * seek start the synth tab's figures afresh, like Live's. The synth itself keeps running totals since it opened (its native
 * code has no reset), so the reset is a baseline: {@link #apply} returns a copy in which every running count is "since the
 * reset" (now minus the value at the reset), and every "most" / "longest" figure is the largest seen since the reset.
 * <p>
 * A "most" figure: when the synth's own value rose after the reset, that value happened after the reset and is shown; else
 * the largest live value seen since the reset (sounding voices, waiting messages, the share of a buffer of the latest
 * buffers), or zero when its counter shows that nothing happened since the reset. Pure Java, host-tested. Also used for the
 * BASSMIDI companion's "most voices at once" (it reports only the voices sounding now).
 */
final class SynthStatsReset {
    /** Running counts since the synth opened: shown as "since the reset". */
    static final int[] COUNTERS = {
            SynthMidiRoute.STAT_DROPPED_WRITES, SynthMidiRoute.STAT_DROPPED_BYTES, SynthMidiRoute.STAT_DROPPED_STOPPED,
            SynthMidiRoute.STAT_DISCARDED_BYTES, SynthMidiRoute.STAT_BYTES_IN, SynthMidiRoute.STAT_BYTES_RENDERED,
            SynthMidiRoute.STAT_BLOCKS, SynthMidiRoute.STAT_SLOW_BUFFERS, SynthMidiRoute.STAT_BUFFERS, SynthMidiRoute.STAT_RENDER_US,
            SynthMidiRoute.STAT_DRAIN_US, SynthMidiRoute.STAT_MIX_US, SynthMidiRoute.STAT_ERRORS, SynthMidiRoute.STAT_CLIP_BUFFERS,
            SynthMidiRoute.STAT_CLIP_SAMPLES, SynthMidiRoute.STAT_LIMITED_BLOCKS, SynthMidiRoute.STAT_NOTES_STOLEN,
            SynthMidiRoute.STAT_NOTES_DROPPED, SynthMidiRoute.STAT_DLS_MISSING, SynthMidiRoute.STAT_BANK_FALLBACKS,
            SynthMidiRoute.STAT_NO_INSTRUMENT, SynthMidiRoute.STAT_LATE_EVENTS, SynthMidiRoute.STAT_VOICES_SHED,
            SynthMidiRoute.STAT_GOVERNOR_BUFFERS, SynthMidiRoute.STAT_EVBUF_QUEUED, SynthMidiRoute.STAT_EVBUF_WAITED,
            SynthMidiRoute.STAT_EVBUF_WAIT_US, SynthMidiRoute.STAT_EVBUF_DROPPED, SynthMidiRoute.STAT_EVBUF_TIMED_OUT,
            SynthMidiRoute.STAT_EVBUF_OTHER, SynthMidiRoute.STAT_EVBUF_DELIVERED,
            SynthMidiRoute.STAT_NO_OUTPUT_DROPS,
            // what the synth's own queue dropped (full, oldest, too late; each all, note-ons, releases) and the event buffer's
            // other counts kept their total since the synth was opened
            SynthMidiRoute.STAT_QUEUE_DROP_FULL, SynthMidiRoute.STAT_QUEUE_DROP_FULL + 1, SynthMidiRoute.STAT_QUEUE_DROP_FULL + 2,
            SynthMidiRoute.STAT_QUEUE_DROP_OLDEST, SynthMidiRoute.STAT_QUEUE_DROP_OLDEST + 1, SynthMidiRoute.STAT_QUEUE_DROP_OLDEST + 2,
            SynthMidiRoute.STAT_QUEUE_DROP_LATE, SynthMidiRoute.STAT_QUEUE_DROP_LATE + 1, SynthMidiRoute.STAT_QUEUE_DROP_LATE + 2,
            SynthMidiRoute.STAT_EVBUF_DROPPED_OLDEST, SynthMidiRoute.STAT_EVBUF_KEPT_RELEASES, SynthMidiRoute.STAT_EVBUF_SYNTH_HOLDS,
            // (review P2-3): "Why the sound gapped" starts afresh with "Slow blocks", as on the BASSMIDI tab
            SynthMidiRoute.STAT_GAPS_SLOW, SynthMidiRoute.STAT_GAPS_DRY };
    /** Running counts where -1 means "not counted" (the output cannot tell): kept at -1, else "since the reset" as above. */
    static final int[] COUNTERS_OR_NONE = { SynthMidiRoute.STAT_UNDERRUNS };

    private long[] base;            // the figures at the reset; null = no reset yet (the synth's own totals are shown)
    private long mostQueued, longestWaitUs, lastWaitUs = -1, mostLateUs;   //
    private long mostVoices, mostWaiting, longestRenderUs, longestRenderPermille;
    private long lastRenderUs = -1, lastBuffers = -1, lastBlocks = -1;
    private long liveRenderUs = -1;  // time of the latest buffers (microseconds per buffer), -1 = none yet
    private long livePermille = -1;  // the same latest buffers as a share of the audio they made (thousandths), -1 = none yet
    private boolean worstRestarted;  // the synth's own worst values were restarted with this reset

    /** Starts the figures afresh at the next {@link #apply}. */
    void reset() { reset(false); }

    /**
     * Starts the figures afresh at the next {@link #apply}. {@code worstRestarted}: the synth itself restarted its worst
     * values (Slowest block, the latest message, the longest hand-over, most waiting, highest clip) at this moment ({@code SynthMidiRoute.restartWorstRender}), so from now on its
     * own values are the worst since the reset and are shown as they are (review P2-2: before, a call that was slow but not
     * slower than one before the reset could only be shown as an average over one screen refresh).
     */
    void reset(boolean worstRestarted) {
        base = new long[0]; mostVoices = mostWaiting = longestRenderUs = longestRenderPermille = 0; liveRenderUs = -1; livePermille = -1;
        mostQueued = longestWaitUs = mostLateUs = 0;
        this.worstRestarted = worstRestarted;
    }

    /** The rendering time of the latest buffers, microseconds per buffer (-1 = no new buffer yet). */
    long liveRenderUs() { return liveRenderUs; }

    /**
     * (review P2-1): the rendering time of the latest buffers as a share of the sound they made, in thousandths
     * (1000 = they took as long as they last; -1 = no new buffer yet). Worked out from the blocks made, so it stays right when
     * the length of a buffer changes in the middle of a song (Sound buffer, Output or Mode restart only the sound output).
     */
    long livePermille() { return livePermille; }

    /**
     * The figures to show. {@code st}: the synth's statistics (null = not open: the baseline is dropped, a new run starts from
     * the synth's own zero). The returned array is a copy when a reset is in force.
     */
    long[] apply(long[] st) {
        if (st == null || st.length < SynthMidiRoute.STAT_COUNT) { base = null; lastRenderUs = lastBuffers = lastBlocks = -1; liveRenderUs = livePermille = -1; worstRestarted = false; return st; }
        // the live rendering time: the time of the buffers made since the previous refresh (kept while no new one came)
        final long r = st[SynthMidiRoute.STAT_RENDER_US], b = st[SynthMidiRoute.STAT_BUFFERS], blocks = st[SynthMidiRoute.STAT_BLOCKS];
        long newPermille = -1;   // the same latest buffers as a share of their own length (thousandths)
        if (lastBuffers >= 0 && b > lastBuffers && r >= lastRenderUs) {
            liveRenderUs = (r - lastRenderUs) / (b - lastBuffers);
            if (blocks > lastBlocks) { newPermille = (r - lastRenderUs) * 1000 * Math.max(1, st[SynthMidiRoute.STAT_SAMPLE_RATE]) / ((blocks - lastBlocks) * 128L * 1000000L); livePermille = newPermille; }
        } else if (b < lastBuffers) liveRenderUs = livePermille = -1;   // the synth was reopened
        lastRenderUs = r; lastBuffers = b; lastBlocks = blocks;
        // the time the player waited since the previous refresh: no single wait in it was longer
        final long wait = st[SynthMidiRoute.STAT_EVBUF_WAIT_US], waitedNow = lastWaitUs >= 0 && wait >= lastWaitUs ? wait - lastWaitUs : 0;
        lastWaitUs = wait;
        if (base == null) return st;
        final boolean first = base.length == 0;
        if (first) base = st.clone();   // first figures after the reset
        else if (b < base[SynthMidiRoute.STAT_BUFFERS]) base = new long[st.length];   // the synth was reopened: its totals began at 0 again (what it had counted before this look was lost)
        final long[] out = st.clone();
        for (int i : COUNTERS) {
            if (st[i] < base[i]) base[i] = 0;   // a count that the synth itself restarted (a volume change restarts the meter counts): count from zero again
            out[i] = Math.max(0, st[i] - base[i]);
        }
        for (int i : COUNTERS_OR_NONE) {
            if (st[i] < 0) { out[i] = -1; continue; }    // not counted now: shown as such
            if (base[i] < 0 || st[i] < base[i]) base[i] = 0;   // counted only since then, or restarted: count from zero
            out[i] = st[i] - base[i];
        }
        mostVoices = Math.max(mostVoices, st[SynthMidiRoute.STAT_VOICES]);
        mostWaiting = Math.max(mostWaiting, st[SynthMidiRoute.STAT_EVBUF_FILL]);
        if (liveRenderUs > 0 && out[SynthMidiRoute.STAT_BUFFERS] > 0) longestRenderUs = Math.max(longestRenderUs, liveRenderUs);
        if (newPermille > 0 && out[SynthMidiRoute.STAT_BUFFERS] > 0) longestRenderPermille = Math.max(longestRenderPermille, newPermille);
        mostQueued = Math.max(mostQueued, st[SynthMidiRoute.STAT_QUEUE_PENDING]);
        if (!first) { longestWaitUs = Math.max(longestWaitUs, waitedNow); mostLateUs = Math.max(mostLateUs, st[SynthMidiRoute.STAT_LATE_NOW_US]); }
        final long lateSince = out[SynthMidiRoute.STAT_LATE_EVENTS];
        out[SynthMidiRoute.STAT_PEAK_VOICES] = peak(st, SynthMidiRoute.STAT_PEAK_VOICES, mostVoices);
        out[SynthMidiRoute.STAT_EVBUF_PEAK] = peak(st, SynthMidiRoute.STAT_EVBUF_PEAK, mostWaiting);
        if (worstRestarted) {   // the synth's own worst figures start at the reset: they are the worst since then
            out[SynthMidiRoute.STAT_MAX_RENDER_US] = st[SynthMidiRoute.STAT_MAX_RENDER_US];
            out[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = st[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE];
            // and these: before, "worst" of Late messages went back to the one before the reset with the first late message after it
            // (out already holds the synth's own values of LATE_MAX_US, MAX_DRAIN_US and CLIP_LEVEL_MILLI)
            out[SynthMidiRoute.STAT_QUEUE_PEAK] = Math.max(mostQueued, st[SynthMidiRoute.STAT_QUEUE_PEAK]);
        } else {
            out[SynthMidiRoute.STAT_QUEUE_PEAK] = peak(st, SynthMidiRoute.STAT_QUEUE_PEAK, mostQueued);
            out[SynthMidiRoute.STAT_MAX_DRAIN_US] = peakOrNone(st, SynthMidiRoute.STAT_MAX_DRAIN_US, out[SynthMidiRoute.STAT_BLOCKS]);
            out[SynthMidiRoute.STAT_LATE_MAX_US] = peak(st, SynthMidiRoute.STAT_LATE_MAX_US, lateSince == 0 ? 0 : mostLateUs);
            out[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = peakOrNone(st, SynthMidiRoute.STAT_CLIP_LEVEL_MILLI, out[SynthMidiRoute.STAT_CLIP_SAMPLES] + out[SynthMidiRoute.STAT_LIMITED_BLOCKS]);   // (limiter on: the level is the limit level, counted with the limited blocks)
            out[SynthMidiRoute.STAT_MAX_RENDER_US] = peak(st, SynthMidiRoute.STAT_MAX_RENDER_US, longestRenderUs);
            out[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = peak(st, SynthMidiRoute.STAT_MAX_RENDER_PERMILLE, longestRenderPermille);
        }
        out[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US] = peak(st, SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US, longestWaitUs);   // it kept the old longest wait as soon as one new message waited
        return out;
    }

    /** The synth's own peak when it rose after the reset, else the largest live value seen since. */
    private long peak(long[] st, int i, long seen) { return st[i] > base[i] ? st[i] : Math.min(seen, st[i]); }

    /** The synth's own peak when it rose after the reset; else zero when nothing was counted since, else its value (an upper bound). */
    private long peakOrNone(long[] st, int i, long countSince) { return st[i] > base[i] ? st[i] : (countSince == 0 ? 0 : st[i]); }

    private long restartsSeen;

    /**
     * true once for every time the player started its statistics again (Play after Stop, a jump of any length, Reset statistics).
     * {@code restarts}: the player's own count of them (PlayerBridge.N_STAT_RESTARTS). Before, a new run was guessed from the state and the
     * position two screen refreshes showed, so a short jump or a quick Stop and Play was missed.
     */
    boolean restarted(long restarts) { final boolean yes = restarts != restartsSeen; restartsSeen = restarts; return yes; }

    // ---- BASSMIDI: the companion reports the voices sounding now; "most at once" is the largest of those seen
    private long bassMostVoices;
    private double bassWorstPercent;

    void resetBass() { bassMostVoices = 0; bassWorstPercent = 0; }

    long bassMostVoices(long soundingNow) { bassMostVoices = Math.max(bassMostVoices, soundingNow); return bassMostVoices; }

    /**
     * (review P2-3, decided for the user): the companion reports the slowest block of its latest report only (about a
     * twentieth of a second); "Slowest block" keeps the largest of those seen since the reset, as "Most at once" does, so it means
     * the same as the built-in synth's (the worst since the reset) and does not flash.
     */
    double bassWorstPercent(double latestReport) { bassWorstPercent = Math.max(bassWorstPercent, latestReport); return bassWorstPercent; }
}
