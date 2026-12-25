package org.midibottleneck.player;

/**
 * what the player's own sending gate and busy-synth hold counted, kept apart (the user's decision: a "Send limit used"
 * percentage, and the time held by the send limit and the time held because the synth was busy counted separately).
 * Pure data and arithmetic; built by {@link CompanionStatusReader} from {@code RouteNative.sendGateStats()} and
 * {@code RouteNative.busyHoldStats()}, minus the figures at the moment the synth became the output.
 */
final class HeldFigures {
    /** Nothing counted (no native library, or the host tests). */
    static final HeldFigures NONE = new HeldFigures(false, false, 0, 0, 0, 0, 0, 0, 0, false);

    /** False when the figures could not be read: their boxes are then left out. */
    final boolean counted;
    /** True while a write is held now because too many messages are in flight (the send limit). */
    final boolean sendHeldNow;
    /** Send limit: how many holds, the time held in all (ms) and the longest single hold (ms). */
    final long sendWaits, sendMs, sendLongestMs;
    /** Busy synth: how many holds and the time held in all (ms). */
    final long busyWaits, busyMs;
    /** Messages in flight now and the send limit (messages); the limit is 0 when the player is not holding to a limit (Drop mode). */
    final long backlog, limit;
    /** True while the busy-synth hold is running now. */
    final boolean busyHeldNow;

    HeldFigures(boolean counted, boolean sendHeldNow, long sendWaits, long sendMs, long sendLongestMs, long busyWaits, long busyMs,
                long backlog, long limit, boolean busyHeldNow) {
        this.counted = counted; this.sendHeldNow = sendHeldNow;
        this.sendWaits = sendWaits; this.sendMs = sendMs; this.sendLongestMs = sendLongestMs;
        this.busyWaits = busyWaits; this.busyMs = busyMs;
        this.backlog = backlog; this.limit = limit; this.busyHeldNow = busyHeldNow;
    }

    /**
     * Reads the two native arrays. {@code gate}: {@code RouteNative.sendGateStats()} (10 values, an older library fewer); {@code busy}:
     * {@code RouteNative.busyHoldStats()}; {@code base}: the same figures {waits, ms} when the synth became the output (subtracted).
     * Any null array: {@link #NONE}.
     */
    static HeldFigures from(long[] gate, long[] busy, long[] gateBase, long[] busyBase, boolean busyHeldNow) {
        if (gate == null || gate.length < 7 || busy == null || busy.length < 2) return NONE;
        final long gw0 = gateBase == null ? 0 : gateBase[0], gm0 = gateBase == null ? 0 : gateBase[1];
        final long bw0 = busyBase == null ? 0 : busyBase[0], bm0 = busyBase == null ? 0 : busyBase[1];
        return new HeldFigures(true, gate.length > 8 && gate[8] != 0,
                Math.max(0, gate[3] - gw0), Math.max(0, gate[4] - gm0), gate.length > 9 ? gate[9] : 0,
                Math.max(0, busy[0] - bw0), Math.max(0, busy[1] - bm0),
                gate[6], gate[1], busyHeldNow);
    }

    /** "Send limit used": messages in flight over the send limit, 0 to 100 (not more: a write may overshoot a little). -1 = no limit in force. */
    int usedPercent() {
        if (!counted || limit <= 0) return -1;
        final long p = (backlog * 100 + limit / 2) / limit;
        return (int) Math.max(0, Math.min(100, p));
    }

    /** True while the player is held now, by either cause (the "Queue fill" box is tinted). */
    boolean heldNow() { return sendHeldNow || busyHeldNow; }
}
