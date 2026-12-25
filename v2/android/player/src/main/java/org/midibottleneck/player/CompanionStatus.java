package org.midibottleneck.player;

/**
 * The status message of the BASSMIDI Synth companion app: a System Exclusive message of 75 bytes, version 1,
 * that the companion sends every 250 ms on its own MIDI output port. This class is the PARSER half of the companion's
 * own class {@code org.midibottleneck.bassynth.CompanionStatus} (v2/android/companion-bass), copied here so the player
 * (GPL) never links the companion's code or BASS: it is plain Java with no dependency. The format is documented in the
 * companion's class and in an internal design note; the host test round-trips messages made by the companion's real
 * encoder, so a change on either side is caught.
 *
 * <pre>
 *   F0 7D 4D 42 53 59 (="MBSY") VV  payload...  CC F7
 *   CC = the sum of every byte after VV up to (not including) CC, and 0x7F.
 *   Numbers are big-endian 7-bit groups (u7 = 1 byte, u14 = 2, u21 = 3, u28 = 4, u35 = 5).
 *   A later version only APPENDS fields before CC: a version-1 parser reads a longer message.
 * </pre>
 * <b>Version 2</b> appends 59 fixed bytes and an error text after the version-1 fields (the table of every
 * field is in the companion's class and in internal design notes): soundfont state,
 * the "ready" counter, sample rate and buffer, render time per block, buffer fill, level / peak / clipped blocks, limiter,
 * state restored, errors. A message with version 2 but fewer than 59 appended bytes is read as version 1 ({@link #hasV2} false).
 * <p>
 * <b>Version 3</b> appends 49 fixed bytes AFTER the error text: the companion's event buffer (size, waiting now, most
 * waiting, flags wait / audio thread / OmniMIDI timing, accepted, dropped because full, waits, total and longest wait, waits at the
 * time limit, waits cut short) and {@code appliedMessages}, the number of messages handed to BASSMIDI (35 bits, never reset). A
 * message of an older companion has {@link #hasV3} false: the player shows "not reported", never zeros.
 * <p>
 * Additions to the copy: {@link #check} says WHY a message was refused (so the player can count bad checksums and bad versions),
 * and the player never encodes.
 */
final class CompanionStatus {
    static final int VERSION = 9;
    static final int POLICY_WAIT = 0, POLICY_DROP = 1, POLICY_DROP_KEEP_OFFS = 2, POLICY_BUSY = 3, POLICY_DROP_OLDEST = 4, POLICY_DROP_OLDEST_NOTES = 5;   // "Drop oldest events"
    static final int FLAG_BUSY = 1, FLAG_ASYNC = 2, FLAG_STARTING = 4, FLAG_RUNNING = 8, FLAG_LOADING = 16, FLAG_FONTS_READY = 32;
    static final int F2_LIMITER_ON = 1, F2_LIMITING = 2, F2_EFFECTS = 4, F2_CLOCK_FALLBACK = 8, F2_FOREGROUND = 16, F2_BOOST = 32;
    static final int ERR_NONE = 0, ERR_LIBS = 1, ERR_OUTPUT = 2, ERR_SYNTH = 3, ERR_FONT = 4, ERR_NO_FONT = 5, ERR_ADVANCED = 6;
    /** The shortest version-1 message, and the fixed bytes of the version-2 block (the error text follows it). */
    static final int LENGTH = 75, V2_FIXED = 59, V3_FIXED = 49, V4_FIXED = 12, V5_FIXED = 5, V6_FIXED = 5, V7_FIXED = 5, V8_FIXED = 13, V9_FIXED = 3;

    /** Results of {@link #check}. */
    static final int OK = 0, NOT_OURS = 1, TRUNCATED = 2, BAD_CHECKSUM = 3, BAD_VERSION = 4, BAD_FRAMING = 5;

    private static final byte[] SIGNATURE = { (byte) 0xF0, 0x7D, 0x4D, 0x42, 0x53, 0x59 };

    int seq, policy, flags;
    long queueDepth, queueLimit, queueAgeMs, queuePeak;
    long accepted, dropped, blockedMs, refused, lostNoteOffs;
    long delayTenthMs, late, maxLateTenthMs;
    long cpuTenthPct, renderTenthPct, voices, voiceLimit, asyncBacklog, outputGaps;
    // version 2 (all zero / empty when hasV2 is false)
    int flags2, fontsEnabled, fontsLoaded, fontsFailed, errorCode;
    long fontLoadMs, readyCount, bootId, sampleRate, bufferMs, blockFrames, deviceLatencyMs, fixedDelayTenthMs;
    long renderAvgTenthPct, renderPeakTenthPct, slowBlocks, renderAheadTenthMs, renderTargetTenthMs, samplesLoading;
    long levelRmsTenthPct, peakTenthPct, peakOutTenthPct, clippedBlocks, limiterTenthDb, stateRestored, volumePct, bassError;
    String errorText = "";
    // version 3 (all zero when hasV3 is false)
    int evFlags;
    long evSize, evFill, evPeak, evQueued, evDropped, evWaited, evWaitTotalMs, evWaitMaxMs, evTimedOut, evAborted, appliedMessages;
    static final int EV_WAIT = 1, EV_AUDIO_THREAD = 2, EV_OMNI = 4;
    // version 4 (all zero when hasV4 is false): the stream's own CPU usage (BASS_ATTRIB_CPU, live), the render-time limit
    // in force (0 = off), and the companion's measured stages in 0.1 ms: arrival -> applied, applied -> speaker (estimate), the total
    long streamCpuTenthPct, cpuLimitPct, latQueueTenthMs, latOutTenthMs, latTotalTenthMs, liveMarginTenthMs;
    /** True when the message carried the version-4 block; false for an older companion (the player shows "not reported"). */
    boolean hasV4;
    /** Version 5: every message the companion finished with (applied + dropped + refused), never reset; hasV5 false = older companion. */
    long handledMessages;
    boolean hasV5;

    /** The number the send gate subtracts from what was written: the handled figure (version 5), else applied only (older companion). */
    long gateFigure() { return hasV5 ? handledMessages : appliedMessages; }
    /**
     * Version 6: flags6 (bit 0 {@link #F6_HANDLED_QUEUED}: the handled figure counts a message once it left the
     * companion's event buffer, so its sound buffer no longer counts as backlog) and the companion's Wait limit in ms (0 = no limit).
     */
    long flags6, waitLimitMs;
    boolean hasV6;
    static final int F6_HANDLED_QUEUED = 1;
    /** bit 1 = "Keep each audio block on time" is on in the companion; bit 2 = the companion reported it (an older one leaves both 0). */
    static final int F6_KEEP_BLOCK = 2, F6_KEEP_BLOCK_REPORTED = 4;
    /** How long the send gate may hold one write: the companion's own Wait limit (0 = no limit); an older companion: 0.5 s as before. */
    long gateMaxWaitMs() { return hasV6 ? waitLimitMs : 500; }
    /**
     * Version 7: the handled figure WITHOUT the late messages subtracted (finished - handled = the companion's pile of
     * late messages). hasV7 false = older companion.
     */
    long finishedMessages;
    boolean hasV7;
    /**
     * Version 8 ("Why the sound gapped"): how many sound gaps had each reason (slow block, too little prepared, the output ran
     * dry) and the reason of the newest gap (0 none yet, 1, 2, 3 in that order). hasV8 false = older companion ("not reported").
     */
    long gapsSlow, gapsLittle, gapsDry;
    int lastGapReason;
    boolean hasV8;
    /** Version 9: the voice limit in force while the app's automatic voice limit has lowered it (0 = not lowered, or an older app). */
    long voiceLimitNow;
    boolean hasV9;
    /**
     * The base the send gate starts its count from when it re-arms (sound restart, changed limit): the finished figure (version 7), so
     * a pile of late messages still counts as in flight after the re-arm and gives no unchecked room when it plays (review P2-2);
     * an older companion: the gate figure, as before.
     */
    long gateArmFigure() { return hasV7 ? Math.max(finishedMessages, gateFigure()) : gateFigure(); }
    /** Changes when the companion's sound restarts or the companion itself restarts (version 2); -1 without it. */
    long soundEpoch() { return hasV2 ? (bootId << 14) | (readyCount & 0x3FFF) : -1; }
    boolean hasV2;
    /** True when the message carried the version-3 block (event buffer figures and appliedMessages); false for an older companion. */
    boolean hasV3;
    int version = VERSION;

    /** The BUSY flag exactly as the companion sent it. */
    boolean busyFlag() { return (flags & FLAG_BUSY) != 0; }

    /**
     * True when nothing is waiting any more: the synth's queue is at or under a quarter of its limit and so is the event buffer
     * (the companion's own "no longer busy" level). the companion keeps BUSY set until it next receives a message, and a
     * player that holds its sending sends none, so a stale BUSY with an empty queue held the player for the full 2 s every time.
     */
    boolean drained() {
        final boolean queueLow = queueLimit <= 0 || queueDepth * 4 <= queueLimit;
        final boolean bufferLow = !hasV3 || evSize <= 0 || evFill * 4 <= evSize;
        return queueLow && bufferLow;
    }

    /** BUSY as the player acts on and shows it: reported by the companion and something is really waiting. */
    boolean busy() { return busyFlag() && !drained(); }

    /** Why the bytes are (not) a usable status message. NOT_OURS = some other System Exclusive message: not counted as damage. */
    static int check(byte[] d, int off, int len) {
        if (d == null || off < 0 || len < 0 || off + len > d.length) return BAD_FRAMING;
        if (!isStatus(d, off, len)) return NOT_OURS;
        if (len < LENGTH) return TRUNCATED;
        if ((d[off + len - 1] & 0xFF) != 0xF7) return BAD_FRAMING;
        if (d[off + 6] < 1) return BAD_VERSION;   // (0 and damaged values with the high bit set; later versions only append)
        int start = off + 7, chk = off + len - 2, sum = 0;
        for (int i = start; i < chk; i++) {
            if ((d[i] & 0x80) != 0) return BAD_FRAMING;
            sum += d[i];
        }
        return (sum & 0x7F) == d[chk] ? OK : BAD_CHECKSUM;
    }

    /** Parses one status message; null if it is not ours, is damaged (checksum), has an unknown version, or is too short. */
    static CompanionStatus parse(byte[] d, int off, int len) {
        if (check(d, off, len) != OK) return null;
        CompanionStatus s = new CompanionStatus();
        s.version = d[off + 6];
        int[] p = { off + 7 };
        s.seq = (int) get(d, p, 1); s.policy = (int) get(d, p, 1); s.flags = (int) get(d, p, 1);
        s.queueDepth = get(d, p, 3); s.queueLimit = get(d, p, 3); s.queueAgeMs = get(d, p, 3); s.queuePeak = get(d, p, 3);
        s.accepted = get(d, p, 5); s.dropped = get(d, p, 5); s.blockedMs = get(d, p, 5); s.refused = get(d, p, 5);
        s.lostNoteOffs = get(d, p, 3);
        s.delayTenthMs = get(d, p, 3); s.late = get(d, p, 5); s.maxLateTenthMs = get(d, p, 3);
        s.cpuTenthPct = get(d, p, 2); s.renderTenthPct = get(d, p, 2);
        s.voices = get(d, p, 3); s.voiceLimit = get(d, p, 3); s.asyncBacklog = get(d, p, 3); s.outputGaps = get(d, p, 4);
        int chk = off + len - 2;
        s.hasV2 = s.version >= 2 && chk - p[0] >= V2_FIXED;
        if (s.hasV2) {
            s.flags2 = (int) get(d, p, 1); s.fontsEnabled = (int) get(d, p, 1); s.fontsLoaded = (int) get(d, p, 1); s.fontsFailed = (int) get(d, p, 1);
            s.fontLoadMs = get(d, p, 3); s.readyCount = get(d, p, 2); s.bootId = get(d, p, 2);
            s.sampleRate = get(d, p, 3); s.bufferMs = get(d, p, 2); s.blockFrames = get(d, p, 2); s.deviceLatencyMs = get(d, p, 2);
            s.fixedDelayTenthMs = get(d, p, 3); s.renderAvgTenthPct = get(d, p, 2); s.renderPeakTenthPct = get(d, p, 2);
            s.slowBlocks = get(d, p, 4); s.renderAheadTenthMs = get(d, p, 2); s.renderTargetTenthMs = get(d, p, 2);
            s.samplesLoading = get(d, p, 3); s.levelRmsTenthPct = get(d, p, 2); s.peakTenthPct = get(d, p, 2);
            s.peakOutTenthPct = get(d, p, 2); s.clippedBlocks = get(d, p, 4); s.limiterTenthDb = get(d, p, 2);
            s.stateRestored = get(d, p, 3); s.volumePct = get(d, p, 2); s.errorCode = (int) get(d, p, 1); s.bassError = get(d, p, 2);
            int n = Math.min((int) get(d, p, 1), chk - p[0]);
            StringBuilder t = new StringBuilder();
            for (int i = 0; i < n; i++) t.append((char) (d[p[0]++] & 0x7F));
            s.errorText = t.toString();
        }
        s.hasV3 = s.hasV2 && s.version >= 3 && chk - p[0] >= V3_FIXED;
        if (s.hasV3) {
            s.evSize = get(d, p, 3); s.evFill = get(d, p, 3); s.evPeak = get(d, p, 3); s.evFlags = (int) get(d, p, 1);
            s.evQueued = get(d, p, 5); s.evDropped = get(d, p, 5); s.evWaited = get(d, p, 5); s.evWaitTotalMs = get(d, p, 5);
            s.evWaitMaxMs = get(d, p, 4); s.evTimedOut = get(d, p, 5); s.evAborted = get(d, p, 5); s.appliedMessages = get(d, p, 5);
        }
        s.hasV4 = s.hasV3 && s.version >= 4 && chk - p[0] >= V4_FIXED;
        if (s.hasV4) {
            s.streamCpuTenthPct = get(d, p, 2); s.cpuLimitPct = get(d, p, 2); s.latQueueTenthMs = get(d, p, 2);
            s.latOutTenthMs = get(d, p, 2); s.latTotalTenthMs = get(d, p, 2); s.liveMarginTenthMs = get(d, p, 2);
        }
        s.hasV5 = s.hasV4 && s.version >= 5 && chk - p[0] >= V5_FIXED;
        if (s.hasV5) s.handledMessages = get(d, p, 5);
        s.hasV6 = s.hasV5 && s.version >= 6 && chk - p[0] >= V6_FIXED;
        if (s.hasV6) { s.flags6 = get(d, p, 1); s.waitLimitMs = get(d, p, 4); }
        s.hasV7 = s.hasV6 && s.version >= 7 && chk - p[0] >= V7_FIXED;
        if (s.hasV7) s.finishedMessages = get(d, p, 5);
        s.hasV8 = s.hasV7 && s.version >= 8 && chk - p[0] >= V8_FIXED;
        if (s.hasV8) { s.gapsSlow = get(d, p, 4); s.gapsLittle = get(d, p, 4); s.gapsDry = get(d, p, 4); s.lastGapReason = (int) get(d, p, 1); }
        s.hasV9 = s.hasV8 && s.version >= 9 && chk - p[0] >= V9_FIXED;
        if (s.hasV9) s.voiceLimitNow = get(d, p, 3);
        return s;
    }

    /** True if the bytes begin with our signature. */
    static boolean isStatus(byte[] d, int off, int len) {
        if (d == null || len < SIGNATURE.length || off < 0 || off + len > d.length) return false;
        for (int i = 0; i < SIGNATURE.length; i++) if (d[off + i] != SIGNATURE[i]) return false;
        return true;
    }

    private static long get(byte[] d, int[] p, int n) {
        long v = 0;
        for (int i = 0; i < n; i++) v = (v << 7) | (d[p[0]++] & 0x7F);
        return v;
    }
}
