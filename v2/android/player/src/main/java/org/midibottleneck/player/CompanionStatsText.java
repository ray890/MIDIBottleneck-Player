package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

import java.util.Locale;

/**
 * The "BASSMIDI Synth" figures of the Live tab, as plain data in the model {@link SynthStatsText} uses, so the
 * same steady-number tiles show them. Pure Java (host-tested).
 *
 * Honest by construction: every number is a field of the latest status message the synth really sent (or a counter the
 * player kept itself); when no message arrived for {@link CompanionStatusState#STALE_MS} (2 s) there are no tiles at all,
 * only one sentence that says so. The synth's totals count from its own last "Reset counters" (or its start), not from
 * the player's Reset statistics.
 *
 * Groups: <b>Synth</b> (queue in the synth with its limit, delay from arrival to sound, late messages, render load, voices),
 * <b>Sender</b> (how long the synth held the player up, how long the player held its own sending because the synth said
 * BUSY) and <b>Not played</b> (dropped, refused after waiting, note-offs that could not be kept, audio gaps, and the status
 * messages themselves: good, and damaged ones when there are any).
 */
final class CompanionStatsText {
    private CompanionStatsText() { }

    static final String[] GROUP_TITLES = { "BASSMIDI Synth", "Sender", "Not played" };
    static final String NO_STATUS = "No status from the synth.";

    private static String num(long v) { return String.format(Locale.US, "%,d", v); }

    private static String tenthsMs(long tenths) { return String.format(Locale.US, "%.1f ms", tenths / 10.0); }

    private static String tenthsPct(long tenths) { return String.format(Locale.US, "%.1f %%", tenths / 10.0); }

    /**
     * @param snap the state of the link
     * @param holding the player is holding its sending now (BUSY rule)
     * @param heldMs the time the player really held its sending since the link opened (native counter), or -1 if not counted
     */
    static SynthStatsText.Model model(CompanionStatusState.Snapshot snap, boolean holding, long heldMs) { return model(snap, holding, heldMs, null); }

    /**
     * with the player's own two holds counted apart ({@code f}, as on the synth tab's details; null = only {@code heldMs},
     * the busy-synth hold, is known): "Held by send limit", "Held by busy synth" and the companion's own "Blocked by the synth".
     */
    static SynthStatsText.Model model(CompanionStatusState.Snapshot snap, boolean holding, long heldMs, HeldFigures f) {
        SynthStatsText.Model m = new SynthStatsText.Model();
        if (snap == null || !snap.fresh || snap.status == null) {
            m.message = message(snap);
            return m;
        }
        final CompanionStatus s = snap.status;
        final boolean busy = s.busy();
        String queue = s.queueLimit > 0 ? PairText.of(num(s.queueDepth), num(s.queueLimit)) : num(s.queueDepth);
        if (busy) queue += " (busy)";
        String delay = s.delayTenthMs == 0 && s.accepted == 0 ? "none yet" : tenthsMs(s.delayTenthMs);
        String late = s.late > 0 ? PairText.worst(num(s.late), tenthsMs(Math.max(snap.worstLateTenthMs, s.maxLateTenthMs))) : "0";
        String voices = s.voiceLimit > 0 ? PairText.of(num(s.voices), num(s.voiceLimit)) : num(s.voices);
        m.groups.add(group(GROUP_TITLES[0])
                .add("In the synth", queue, busy)
                .add("Delay", delay)
                .add(UiWords.LATE_MESSAGES, late, s.late > 0)
                .add(UiWords.RENDER_TIME, tenthsPct(s.renderTenthPct))
                .add("Voices", voices));
        // (project decision of 12-23): a hold the player has no counter for has no tile
        final SynthStatsText.Group sender = group(GROUP_TITLES[1]);
        final boolean counted = f != null && f.counted;
        if (counted) sender.add(UiWords.HELD_BY_SEND_LIMIT, SynthTabText.heldBySendLimit(f));
        if (counted || heldMs >= 0) sender.add(UiWords.HELD_BY_BUSY_SYNTH, counted ? SynthTabText.heldByBusySynth(f, holding) : (holding ? "holding now" : num(heldMs) + " ms"));
        m.groups.add(sender.add("Blocked by the synth", num(s.blockedMs) + " ms"));
        int damaged = snap.damaged();
        m.groups.add(group(GROUP_TITLES[2])
                .add(UiWords.NOT_PLAYED, num(s.dropped), s.dropped > 0)
                .add("Refused", num(s.refused), s.refused > 0)
                .add("Lost note-offs", num(s.lostNoteOffs), s.lostNoteOffs > 0)
                .add(UiWords.SOUND_GAPS, num(s.outputGaps), s.outputGaps > 0)
                .add("Status messages", damaged > 0 ? num(snap.good) + ", " + num(damaged) + " damaged" : num(snap.good), damaged > 0));
        return m;
    }

    /** The one sentence shown instead of tiles. */
    static String message(CompanionStatusState.Snapshot snap) {
        if (snap == null || snap.link == CompanionStatusState.LINK_NONE) return NO_STATUS;
        switch (snap.link) {
            case CompanionStatusState.LINK_NO_PORT:
                return NO_STATUS + " This version of the synth app has no status port, so its figures cannot be shown.";
            case CompanionStatusState.LINK_OPENING:
                return NO_STATUS + " Opening its status port...";
            case CompanionStatusState.LINK_FAILED:
                return NO_STATUS + " Its status port could not be opened.";
            default:
                break;
        }
        if (snap.status == null) return NO_STATUS + " Nothing has arrived from it yet.";
        return NO_STATUS + String.format(Locale.US, " The last one arrived %.0f s ago.", snap.ageMs / 1000.0);
    }

    private static SynthStatsText.Group group(String title) { return new SynthStatsText.Group(title); }
}
