package org.midibottleneck.player;

/**
 * What the player knows about the companion synth from its status messages: the latest message, when it arrived,
 * how many messages were good and how many were refused (and why), the worst lateness and the most messages waiting since
 * the status started. Plain Java; every method takes the time in milliseconds (host tests use a fake clock). Written by the
 * thread of the MIDI receiver, read by the screen: all under one lock.
 *
 * "Fresh": a status counts only while its latest message is at most {@link #STALE_MS} (2 s) old; after that nothing is shown
 * from it (no number of an old message is presented as current).
 */
final class CompanionStatusState {
    static final long STALE_MS = 2000;

    /** Where the status link stands (what the screen may say when there is no fresh message). */
    static final int LINK_NONE = 0, LINK_OPENING = 1, LINK_NO_PORT = 2, LINK_OPEN = 3, LINK_FAILED = 4;

    /** An immutable copy for the screen. */
    static final class Snapshot {
        final CompanionStatus status;      // the latest good message, or null if none arrived since the link opened
        final long ageMs;                  // since it arrived (meaningful when status != null)
        final boolean fresh;
        final int link;
        final int good, badChecksum, badVersion, truncated, otherBad, seqGaps;
        final long worstLateTenthMs, mostWaiting;
        /** How many "ready" events (a soundfont load finished, or the synth restarted) were seen since the link opened. */
        final int readyEvents;

        Snapshot(CompanionStatus status, long ageMs, boolean fresh, int link, int good, int badChecksum, int badVersion,
                 int truncated, int otherBad, int seqGaps, long worstLateTenthMs, long mostWaiting, int readyEvents) {
            this.status = status; this.ageMs = ageMs; this.fresh = fresh; this.link = link; this.good = good;
            this.badChecksum = badChecksum; this.badVersion = badVersion; this.truncated = truncated; this.otherBad = otherBad;
            this.seqGaps = seqGaps; this.worstLateTenthMs = worstLateTenthMs; this.mostWaiting = mostWaiting;
            this.readyEvents = readyEvents;
        }

        int damaged() { return badChecksum + badVersion + truncated + otherBad; }
    }

    private CompanionStatus last;
    private long lastAt;
    private int link = LINK_NONE;
    private int good, badChecksum, badVersion, truncated, otherBad, seqGaps, lastSeq = -1;
    private long worstLate, mostWaiting;
    private int readyEvents;
    private boolean seenV2, readyPending;
    private long lastReadyCount, lastBootId;
    private Listener listener;
    private long version;   // counts every change that a snapshot could show (see stamp)

    /** Told when the synth says "ready" (see {@link #offer}); called on the thread that offered the message, outside the lock. */
    interface Listener { void ready(); }

    synchronized void setListener(Listener l) { listener = l; }

    /** Forgets everything (a new link, or the synth is no longer the output). */
    synchronized void clear() {
        version++;
        last = null;
        lastAt = 0;
        link = LINK_NONE;
        good = badChecksum = badVersion = truncated = otherBad = seqGaps = 0;
        lastSeq = -1;
        worstLate = mostWaiting = 0;
        readyEvents = 0;
        seenV2 = readyPending = false;
        lastReadyCount = lastBootId = 0;
    }

    /** The link was closed and will open again (the synth may have been restarted): the next message counts as a first one. */
    synchronized void linkReset() { seenV2 = false; lastSeq = -1; }

    synchronized void setLink(int link) { if (this.link != link) version++; this.link = link; }

    /**
     * Offers one System Exclusive message. Returns the result of {@link CompanionStatus#check}; a good message becomes the
     * latest status. Other people's System Exclusive messages (NOT_OURS) are ignored and not counted.
     */
    int offer(byte[] data, int length, long nowMs) {
        final int why;
        final boolean event;
        final Listener l;
        synchronized (this) {
            readyPending = false;
            why = offerLocked(data, length, nowMs);
            if (why != CompanionStatus.NOT_OURS) version++;
            event = readyPending;
            l = listener;
        }
        if (event && l != null) l.ready();
        return why;
    }

    private int offerLocked(byte[] data, int length, long nowMs) {
        int why = CompanionStatus.check(data, 0, length);
        switch (why) {
            case CompanionStatus.OK: {
                CompanionStatus s = CompanionStatus.parse(data, 0, length);
                if (s == null) { otherBad++; return CompanionStatus.BAD_FRAMING; }
                if (lastSeq >= 0 && s.seq != ((lastSeq + 1) & 0x7F)) seqGaps++;
                lastSeq = s.seq;
                last = s;
                lastAt = nowMs;
                good++;
                if (s.hasV2) {
                    // THE "READY" EVENT. A different ready counter, or a different boot number (the synth was restarted), means a soundfont
                    // load has finished since the last message. The first message after the link opened counts too when the synth is
                    // already ready: the player has just connected to it and a chase is wanted.
                    boolean ready = (s.flags & CompanionStatus.FLAG_FONTS_READY) != 0;
                    boolean changed = seenV2 && (s.readyCount != lastReadyCount || s.bootId != lastBootId);
                    if (changed || (!seenV2 && ready)) { readyEvents++; readyPending = true; }
                    seenV2 = true;
                    lastReadyCount = s.readyCount;
                    lastBootId = s.bootId;
                }
                if (s.maxLateTenthMs > worstLate) worstLate = s.maxLateTenthMs;
                if (s.queuePeak > mostWaiting) mostWaiting = s.queuePeak;
                if (s.queueDepth > mostWaiting) mostWaiting = s.queueDepth;
                return why;
            }
            case CompanionStatus.BAD_CHECKSUM: badChecksum++; break;
            case CompanionStatus.BAD_VERSION: badVersion++; break;
            case CompanionStatus.TRUNCATED: truncated++; break;
            case CompanionStatus.BAD_FRAMING: otherBad++; break;
            default: break;   // NOT_OURS
        }
        return why;
    }

    /** The latest good message if it is fresh at {@code nowMs}, else null. */
    synchronized CompanionStatus fresh(long nowMs) {
        return last != null && nowMs - lastAt <= STALE_MS ? last : null;
    }

    /**
     * one number that changes whenever a {@link #snapshot} taken now would show something different (a message
     * arrived or was refused, the link changed, the status went stale), without building the snapshot. While no message is fresh
     * the number also changes every quarter second (the sentence "the last one arrived N s ago" counts the age).
     */
    synchronized long stamp(long nowMs) {
        final long age = last == null ? 0 : Math.max(0, nowMs - lastAt);
        final boolean fresh = last != null && age <= STALE_MS;
        final long bucket = last == null || fresh ? 0 : Math.min(0x3FFFFF, age / 250);
        return (version << 24) | (fresh ? 1L << 23 : 0) | bucket;
    }

    synchronized Snapshot snapshot(long nowMs) {
        long age = last == null ? 0 : Math.max(0, nowMs - lastAt);
        return new Snapshot(last, age, last != null && age <= STALE_MS, link, good, badChecksum, badVersion, truncated, otherBad,
                seqGaps, worstLate, mostWaiting, readyEvents);
    }
}
