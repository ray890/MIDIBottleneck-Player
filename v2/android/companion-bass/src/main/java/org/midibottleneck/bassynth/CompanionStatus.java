package org.midibottleneck.bassynth;

/**
 * The status message the companion sends every 250 ms (10 ms while the event buffer is full in Wait mode) on its own MIDI OUTPUT port ("Status"), and the parser for it.
 * Pure Java, no Android and no BASS classes, no other dependency: the player (or any other program) can copy this one
 * file as it is. Other MIDI players ignore the message (it is a System Exclusive message with the non-commercial /
 * educational manufacturer ID 0x7D).
 *
 * <pre>
 *   F0 7D 4D 42 53 59 (="MBSY") VV  payload...  CC F7
 *   VV  = format version (3). A later version only APPENDS fields before CC; a parser for version N reads the version N
 *         fields of a longer message and ignores the rest. A version-1 reader reads the first 75 bytes of a version-2
 *         message as before.
 *   CC  = checksum: the sum of every byte after VV up to (not including) CC, and 0x7F.
 *   Every number is written big-endian in 7-bit groups (each byte 0..127): u7 = 1 byte, u14 = 2, u21 = 3, u28 = 4,
 *   u35 = 5. A value that does not fit is sent as the largest value (saturates). All totals count from the last
 *   "Reset counters" in the companion (or its start), so the receiver takes differences between two messages.
 *
 *   VERSION 1 FIELDS
 *   field            type  meaning
 *   seq              u7    message number, wraps 127 -> 0 (a gap means lost status messages, not lost notes)
 *   policy           u7    0 wait, 1 drop, 2 drop newest notes, 3 drop and report busy, 4 drop oldest events, 5 drop oldest notes
 *   flags            u7    bit0 BUSY (the synth buffer is more than half full: slow down), bit1 async on,
 *                          bit2 starting (soundfonts loading, nothing plays yet), bit3 running,
 *                          bit4 loading soundfonts now (also on a reload while running), bit5 soundfonts ready
 *   queueDepth       u21   messages waiting in the "synth buffer"
 *   queueLimit       u21   the limit of that buffer for the chosen policy (messages)
 *   queueAgeMs       u21   age of the oldest waiting message (ms since it arrived)
 *   queuePeak        u21   most messages waiting since the previous status message
 *   accepted         u35   messages accepted into the synth buffer
 *   dropped          u35   messages thrown away by the Drop and Report busy policies
 *   blockedMs        u35   time the receiving thread was held up by the Wait policy (ms, total)
 *   refused          u35   messages refused after a Wait ran out of time (the synth was stuck)
 *   lostNoteOffs     u21   note-offs that could not be kept even in the reserve (a note may hang; the companion
 *                          releases them as soon as there is room)
 *   delayTenthMs     u21   mean time from arrival to sound over the last interval, in 0.1 ms (fixed delay plus lateness)
 *   late             u35   messages heard later than planned (total)
 *   maxLateTenthMs   u21   worst lateness since the previous status message, in 0.1 ms
 *   cpuTenthPct      u14   BASS processor load in 0.1 percent
 *   renderTenthPct   u14   share of time the render thread was busy over the last interval, in 0.1 percent
 *   voices           u21   voices sounding
 *   voiceLimit       u21   voice limit
 *   asyncBacklog     u21   events waiting in BASSMIDI's own async queue (0 when async is off)
 *   outputGaps       u28   times the audio output ran dry (total)
 *
 *   VERSION 2 FIELDS (59 fixed bytes after outputGaps, then the error text)
 *   flags2           u7    bit0 limiter on, bit1 limiter reducing now, bit2 reverb/chorus on, bit3 render clock fell back
 *                          to the wall clock, bit4 foreground state accepted by Android, bit5 volume above 100 percent
 *   fontsEnabled     u7    soundfonts switched on in the list
 *   fontsLoaded      u7    of those, loaded without error
 *   fontsFailed      u7    of those, refused by BASSMIDI or unreadable
 *   fontLoadMs       u21   how long the last soundfont load took (ms; 0 = none yet)
 *   readyCount       u14   how many times soundfont loading has finished since the companion started (wraps 16383 -> 0).
 *                          THE "READY" EVENT: when this number differs from the previous message's, a load has just
 *                          finished and the synth is ready; the player re-sends its chase of the MIDI state. (A counter,
 *                          not a one-shot flag, so a lost status message cannot lose the event.)
 *   bootId           u14   a number chosen when the companion process starts: a different bootId means the companion was
 *                          restarted (its state is empty even if readyCount looks the same)
 *   sampleRate       u21   the real output sample rate (Hz)
 *   bufferMs         u14   the "Sound buffer" setting (ms)
 *   blockFrames      u14   render block (frames)
 *   deviceLatencyMs  u14   BASS's report of the device latency (ms)
 *   fixedDelayTenthMs u21  the fixed delay between a message's stamp and its sound, in 0.1 ms
 *   renderAvgTenthPct u14  average time to render one block, as a share of the block's duration, in 0.1 percent
 *                          (over the last interval). 1000 = the whole block time; above that the sound breaks up.
 *   renderPeakTenthPct u14 the slowest block of the last interval, same unit
 *   slowBlocks       u28   blocks that took longer than their own duration (total)
 *   renderAheadTenthMs u14 sound rendered ahead of what is playing, in 0.1 ms (the "buffer fill")
 *   renderTargetTenthMs u14 the amount the renderer tries to keep ahead (0.1 ms); fill = ahead / target
 *   samplesLoading   u21   soundfont samples still being read in the background (BASS_CONFIG_MIDI_SAMPLELOADING)
 *   levelRmsTenthPct u14   RMS level of the final output over the last interval, in 0.1 percent of full scale
 *   peakTenthPct     u14   highest sample after volume, before the limiter, last interval, 0.1 percent (over 1000 = would clip)
 *   peakOutTenthPct  u14   highest sample of the final output, last interval, 0.1 percent
 *   clippedBlocks    u28   blocks whose final output went above full scale (total)
 *   limiterTenthDb   u14   deepest gain reduction of the limiter in the last interval, 0.1 dB
 *   stateRestored    u21   MIDI state messages (program, bank, volume, pitch bend ...) the companion re-applied by itself
 *                          after loading or after losing messages (total)
 *   volumePct        u14   the output volume setting, percent
 *   errorCode        u7    0 none, 1 BASS files missing, 2 sound output could not start, 3 synthesizer could not be created,
 *                          4 a soundfont could not be loaded, 5 no soundfont chosen, 6 advanced settings were rejected and
 *                          the defaults are in use
 *   bassError        u14   BASS's own error code behind it (0 = none)
 *   errLen           u7    number of text bytes that follow (0..120)
 *   errText          bytes 7-bit ASCII: the plain sentence, then " Details: ..." (cut at 120 bytes)
 *
 *   VERSION 3 FIELDS (49 fixed bytes AFTER errText, so a version-2 reader, which stops after errText, is not
 *   disturbed; a version-3 reader of a version-2 message sees hasV3 false and shows "not reported")
 *   evSize           u21   event buffer size (messages)
 *   evFill           u21   messages waiting in the event buffer now
 *   evPeak           u21   most that waited at once (since "Reset counters")
 *   evFlags          u7    bit0 Wait when full (else Drop), bit1 messages moved on by the audio thread (else separate event
 *                          thread), bit2 OmniMIDI timing
 *   evQueued         u35   messages accepted into the event buffer
 *   evDropped        u35   messages refused because the buffer was full (Drop modes)
 *   evWaited         u35   times a sender had to wait for room (Wait mode)
 *   evWaitTotalMs    u35   total time senders waited (ms)
 *   evWaitMaxMs      u28   longest single wait (ms)
 *   evTimedOut       u35   waits that ran into the wait limit (2 s by default): the message was refused
 *   evAborted        u35   waits cut short by stop / close / panic
 *   appliedMessages  u35   messages the render thread has handed to BASSMIDI since the companion started (never reset, so
 *                          a sender can compare it with what it sent). While the buffer is full in Wait mode the status
 *                          goes out every 10 ms instead of the normal interval.
 *
 *   VERSION 4 FIELDS (12 fixed bytes AFTER the version-3 block; an older reader stops before them, a version-4
 *   reader of an older message sees hasV4 false and shows "not reported")
 *   streamCpuTenthPct u14  BASS_ATTRIB_CPU of the MIDI stream: the stream's own CPU usage as BASS measures it (read-only, live, not
 *                          an average), in 0.1 percent. (BASS_GetCPU, the whole BASS device, stays in cpuTenthPct.)
 *   cpuLimitPct      u14   the render-time limit in force (BASS_ATTRIB_MIDI_CPU), percent; 0 = off (voices are never killed for time)
 *   latQueueTenthMs  u14   mean time from a message's arrival to its being applied to BASSMIDI, last interval, 0.1 ms
 *   latOutTenthMs    u14   estimated time from being applied to the speaker (rendered-ahead sound + device buffer), 0.1 ms
 *   latTotalTenthMs  u14   the sum: arrival to sound, mean over the last interval, 0.1 ms. Since an earlier change the three latency fields average
 *                          timed messages and live-port messages (Port 2, applied at the next block) weighted by how many of each were applied
 *                          (see LatencyStages); the message layout is unchanged, so the version stays 4.
 *   liveMarginTenthMs u14  the timing margin in use (0.1 ms; the debug broadcast can change it)
 *
 *   VERSION 5 FIELDS (5 fixed bytes AFTER the version-4 block; an older reader stops before them)
 *   handledMessages  u35   the number of messages the companion counts as FINISHED with (never reset), in the sense of version 6 below: those
 *                          that left the event buffer and are only waiting out the fixed delay, plus those that ended (played, dropped,
 *                          refused, cleared or ignored). The sender subtracts THIS from what it wrote to know what is still in flight.
 *                          appliedMessages stays the number handed to BASSMIDI; it is no longer what the sender counts.
 *
 *   VERSION 6 FIELDS (5 fixed bytes AFTER the version-5 block; an older reader stops before them)
 *   flags6           u7    bit 0 F6_HANDLED_QUEUED: handledMessages counts a message as finished once it has LEFT THE EVENT BUFFER while it
 *                          only waits out the fixed delay, and once it has ended (played, dropped, timed out, freed by Stop, cleared,
 *                          ignored or dropped by the framer, refused while stopped); live-queue messages count when accepted. A message
 *                          whose time to be heard has PASSED and that has still not played (the synth is behind) counts as still in
 *                          flight, so the sender is held back when the synth really falls behind (P2-1). The sound buffer size and the
 *                          fixed delay never hold the sender back, and a sound restart or clear cannot leave the sender waiting for
 *                          messages already thrown away.
 *                          bit 1 F6_KEEP_BLOCK: "Keep each audio block on time" is on. bit 2 F6_KEEP_BLOCK_REPORTED: this
 *                          companion reports bit 1 (an older one sends 0 in both, so the player can say "not reported"). No version
 *                          change: an older player ignores the two bits.
 *   waitLimitMs     u28   the companion's Wait limit in ms ("Limit the wait"); 0 = no limit. A sender that holds messages back
 *                          for the companion uses the same limit (an older companion: the sender's own 0.5 s).
 *
 *   VERSION 7 FIELDS (5 fixed bytes AFTER the version-6 block; an older reader stops before them)
 *   finishedMessages u35   the same total as handledMessages but WITHOUT subtracting the late messages (never goes back, never below
 *                          handledMessages). finishedMessages - handledMessages is the pile of late messages still in flight. A sender
 *                          that starts its count again (re-arms: a sound restart, a changed limit) takes finishedMessages as its base,
 *                          so the late pile still counts as in flight and gives it no unchecked room when it plays (review P2-2).
 *
 *   VERSION 8 FIELDS ("Why the sound gapped"; 13 fixed bytes AFTER the version-7 block; an older reader stops before them)
 *   gapsSlow         u28   sound gaps (total; "Reset counters" zeroes it) where the block before the gap took longer to make than it lasts
 *   gapsLittle       u28   gaps where rendering kept up but less sound than one block was prepared ahead
 *   gapsDry          u28   gaps with neither (the output's own buffer ran dry: the position it reports stood still)
 *   lastGapReason    u7    reason of the newest gap: 0 none yet, 1 slow block, 2 too little prepared, 3 output ran dry
 *
 *   VERSION 9 FIELDS ("Automatic voice limit"; 3 fixed bytes AFTER the version-8 block; an older reader stops before them)
 *   voiceLimitNow    u21   the voice limit in force while the automatic limit has lowered it below voiceLimit; 0 = not lowered (or the box is off)
 * </pre>
 * The status says nothing the sender can be forced to obey: Android MIDI has no way to tell a sender "wait". A player
 * that reads BUSY and slows down avoids drops; one that does not read it just loses messages under the Drop policies.
 */
public final class CompanionStatus {
    public static final int VERSION = 9;
    /** Bytes of the version-1 message, of the fixed part of the version-2 block (the error text follows it), and the longest text. */
    public static final int LENGTH_V1 = 75, V2_FIXED = 59, V3_FIXED = 49, V4_FIXED = 12, V5_FIXED = 5, V6_FIXED = 5, V7_FIXED = 5, V8_FIXED = 13, V9_FIXED = 3, MAX_ERR_TEXT = 120;
    /** Version 6 flags6 bit: handledMessages counts messages once they left the event buffer (see the table). */
    public static final int F6_HANDLED_QUEUED = 1;
    /** flags6 bits: "Keep each audio block on time" is on; and this companion reports that bit (see the table). */
    public static final int F6_KEEP_BLOCK = 2, F6_KEEP_BLOCK_REPORTED = 4;
    public static final int POLICY_WAIT = 0, POLICY_DROP = 1, POLICY_DROP_KEEP_OFFS = 2, POLICY_BUSY = 3, POLICY_DROP_OLDEST = 4, POLICY_DROP_OLDEST_NOTES = 5;   // "Drop oldest events"
    public static final int FLAG_BUSY = 1, FLAG_ASYNC = 2, FLAG_STARTING = 4, FLAG_RUNNING = 8, FLAG_LOADING = 16, FLAG_FONTS_READY = 32;
    public static final int F2_LIMITER_ON = 1, F2_LIMITING = 2, F2_EFFECTS = 4, F2_CLOCK_FALLBACK = 8, F2_FOREGROUND = 16, F2_BOOST = 32;
    public static final int ERR_NONE = 0, ERR_LIBS = 1, ERR_OUTPUT = 2, ERR_SYNTH = 3, ERR_FONT = 4, ERR_NO_FONT = 5, ERR_ADVANCED = 6;
    private static final byte[] SIGNATURE = { (byte) 0xF0, 0x7D, 0x4D, 0x42, 0x53, 0x59 };

    public int seq, policy, flags;
    public long queueDepth, queueLimit, queueAgeMs, queuePeak;
    public long accepted, dropped, blockedMs, refused, lostNoteOffs;
    public long delayTenthMs, late, maxLateTenthMs;
    public long cpuTenthPct, renderTenthPct, voices, voiceLimit, asyncBacklog, outputGaps;
    // ---- version 2 (see the table above)
    public int flags2, fontsEnabled, fontsLoaded, fontsFailed;
    public long fontLoadMs, readyCount, bootId, sampleRate, bufferMs, blockFrames, deviceLatencyMs, fixedDelayTenthMs;
    public long renderAvgTenthPct, renderPeakTenthPct, slowBlocks, renderAheadTenthMs, renderTargetTenthMs, samplesLoading;
    public long levelRmsTenthPct, peakTenthPct, peakOutTenthPct, clippedBlocks, limiterTenthDb, stateRestored, volumePct;
    public int errorCode;
    public long bassError;
    public String errorText = "";
    // ---- version 3 (see the table above)
    public int evFlags;
    public long evSize, evFill, evPeak, evQueued, evDropped, evWaited, evWaitTotalMs, evWaitMaxMs, evTimedOut, evAborted, appliedMessages;
    public static final int EV_WAIT = 1, EV_AUDIO_THREAD = 2, EV_OMNI = 4;
    // ---- version 4 (see the table above)
    public long streamCpuTenthPct, cpuLimitPct, latQueueTenthMs, latOutTenthMs, latTotalTenthMs, liveMarginTenthMs;
    /** True when the message carried the version-4 block. */
    public boolean hasV4 = true;
    /** Version 5: every message the companion finished with (applied + dropped + refused + cleared), never reset. */
    public long handledMessages;
    public boolean hasV5 = true;
    /** Version 6: flags6 (F6_HANDLED_QUEUED) and the Wait limit in ms (0 = no limit). */
    public long flags6, waitLimitMs;
    public boolean hasV6 = true;
    /** Version 7: handledMessages without the late messages subtracted (the base a sender re-arms against). */
    public long finishedMessages;
    public boolean hasV7 = true;
    /** Version 8 ("Why the sound gapped"): how many sound gaps had each reason (total) and the reason of the newest gap (GAP_*). */
    public long gapsSlow, gapsLittle, gapsDry;
    public int lastGapReason;
    public boolean hasV8 = true;
    /** Version 9: the limit in force while the automatic voice limit has lowered it (0 = not lowered). */
    public long voiceLimitNow;
    public boolean hasV9 = true;
    public static final int GAP_NONE = 0, GAP_SLOW = 1, GAP_LITTLE = 2, GAP_DRY = 3;
    /** Format version of a parsed message (the encoder writes VERSION). */
    public int version = VERSION;
    /** True when the message carried the version-2 block. */
    public boolean hasV2 = true;
    /** True when the message carried the version-3 block (the event buffer figures and appliedMessages). */
    public boolean hasV3 = true;

    public boolean busy() { return (flags & FLAG_BUSY) != 0; }

    /** The full (newest) message. */
    public byte[] encode() { return encode(VERSION); }

    /** {@code v2 = false}: the 75-byte version-1 message; true: the newest (kept so tests can check how an older reader copes). */
    public byte[] encode(boolean v2) { return encode(v2 ? VERSION : 1); }

    /** The message of format version 1, 2 or 3 (an older companion's message, for tests). */
    public byte[] encode(int ver) {
        final boolean v2 = ver >= 2, v3 = ver >= 3, v4 = ver >= 4, v5 = ver >= 5, v6 = ver >= 6, v7 = ver >= 7, v8 = ver >= 8, v9 = ver >= 9;
        byte[] text = v2 ? asciiText(errorText) : new byte[0];
        byte[] b = new byte[LENGTH_V1 + (v2 ? V2_FIXED + text.length : 0) + (v3 ? V3_FIXED : 0) + (v4 ? V4_FIXED : 0) + (v5 ? V5_FIXED : 0)
                + (v6 ? V6_FIXED : 0) + (v7 ? V7_FIXED : 0) + (v8 ? V8_FIXED : 0) + (v9 ? V9_FIXED : 0)];
        int p = 0;
        for (byte s : SIGNATURE) b[p++] = s;
        b[p++] = (byte) (v9 ? 9 : v8 ? 8 : v7 ? 7 : v6 ? 6 : v5 ? 5 : v4 ? 4 : v3 ? 3 : v2 ? 2 : 1);
        int start = p;
        p = put(b, p, seq, 1); p = put(b, p, policy, 1); p = put(b, p, flags, 1);
        p = put(b, p, queueDepth, 3); p = put(b, p, queueLimit, 3); p = put(b, p, queueAgeMs, 3); p = put(b, p, queuePeak, 3);
        p = put(b, p, accepted, 5); p = put(b, p, dropped, 5); p = put(b, p, blockedMs, 5); p = put(b, p, refused, 5);
        p = put(b, p, lostNoteOffs, 3);
        p = put(b, p, delayTenthMs, 3); p = put(b, p, late, 5); p = put(b, p, maxLateTenthMs, 3);
        p = put(b, p, cpuTenthPct, 2); p = put(b, p, renderTenthPct, 2);
        p = put(b, p, voices, 3); p = put(b, p, voiceLimit, 3); p = put(b, p, asyncBacklog, 3); p = put(b, p, outputGaps, 4);
        if (v2) {
            p = put(b, p, flags2, 1); p = put(b, p, fontsEnabled, 1); p = put(b, p, fontsLoaded, 1); p = put(b, p, fontsFailed, 1);
            p = put(b, p, fontLoadMs, 3); p = put(b, p, readyCount, 2); p = put(b, p, bootId, 2);
            p = put(b, p, sampleRate, 3); p = put(b, p, bufferMs, 2); p = put(b, p, blockFrames, 2); p = put(b, p, deviceLatencyMs, 2);
            p = put(b, p, fixedDelayTenthMs, 3); p = put(b, p, renderAvgTenthPct, 2); p = put(b, p, renderPeakTenthPct, 2);
            p = put(b, p, slowBlocks, 4); p = put(b, p, renderAheadTenthMs, 2); p = put(b, p, renderTargetTenthMs, 2);
            p = put(b, p, samplesLoading, 3); p = put(b, p, levelRmsTenthPct, 2); p = put(b, p, peakTenthPct, 2);
            p = put(b, p, peakOutTenthPct, 2); p = put(b, p, clippedBlocks, 4); p = put(b, p, limiterTenthDb, 2);
            p = put(b, p, stateRestored, 3); p = put(b, p, volumePct, 2); p = put(b, p, errorCode, 1); p = put(b, p, bassError, 2);
            p = put(b, p, text.length, 1);
            for (byte t : text) b[p++] = t;
        }
        if (v3) {
            p = put(b, p, evSize, 3); p = put(b, p, evFill, 3); p = put(b, p, evPeak, 3); p = put(b, p, evFlags, 1);
            p = put(b, p, evQueued, 5); p = put(b, p, evDropped, 5); p = put(b, p, evWaited, 5); p = put(b, p, evWaitTotalMs, 5);
            p = put(b, p, evWaitMaxMs, 4); p = put(b, p, evTimedOut, 5); p = put(b, p, evAborted, 5); p = put(b, p, appliedMessages, 5);
        }
        if (v4) {
            p = put(b, p, streamCpuTenthPct, 2); p = put(b, p, cpuLimitPct, 2); p = put(b, p, latQueueTenthMs, 2);
            p = put(b, p, latOutTenthMs, 2); p = put(b, p, latTotalTenthMs, 2); p = put(b, p, liveMarginTenthMs, 2);
        }
        if (v5) p = put(b, p, handledMessages, 5);
        if (v6) { p = put(b, p, flags6, 1); p = put(b, p, waitLimitMs, 4); }
        if (v7) p = put(b, p, finishedMessages, 5);
        if (v8) { p = put(b, p, gapsSlow, 4); p = put(b, p, gapsLittle, 4); p = put(b, p, gapsDry, 4); p = put(b, p, lastGapReason, 1); }
        if (v9) p = put(b, p, voiceLimitNow, 3);
        int sum = 0;
        for (int i = start; i < p; i++) sum += b[i];
        b[p++] = (byte) (sum & 0x7F);
        b[p++] = (byte) 0xF7;
        return b;
    }

    /** Parses one status message; null if it is not ours, is damaged (checksum), or too short for version 1. */
    public static CompanionStatus parse(byte[] d, int off, int len) {
        if (d == null || len < LENGTH_V1 || off < 0 || off + len > d.length) return null;
        for (int i = 0; i < SIGNATURE.length; i++) if (d[off + i] != SIGNATURE[i]) return null;
        if ((d[off + len - 1] & 0xFF) != 0xF7) return null;
        int version = d[off + 6];
        if (version < 1) return null;
        int start = off + 7, chk = off + len - 2;
        int sum = 0;
        for (int i = start; i < chk; i++) {
            if ((d[i] & 0x80) != 0) return null;
            sum += d[i];
        }
        if ((sum & 0x7F) != d[chk]) return null;
        CompanionStatus s = new CompanionStatus();
        s.version = version;
        int[] p = { start };
        s.seq = (int) get(d, p, 1); s.policy = (int) get(d, p, 1); s.flags = (int) get(d, p, 1);
        s.queueDepth = get(d, p, 3); s.queueLimit = get(d, p, 3); s.queueAgeMs = get(d, p, 3); s.queuePeak = get(d, p, 3);
        s.accepted = get(d, p, 5); s.dropped = get(d, p, 5); s.blockedMs = get(d, p, 5); s.refused = get(d, p, 5);
        s.lostNoteOffs = get(d, p, 3);
        s.delayTenthMs = get(d, p, 3); s.late = get(d, p, 5); s.maxLateTenthMs = get(d, p, 3);
        s.cpuTenthPct = get(d, p, 2); s.renderTenthPct = get(d, p, 2);
        s.voices = get(d, p, 3); s.voiceLimit = get(d, p, 3); s.asyncBacklog = get(d, p, 3); s.outputGaps = get(d, p, 4);
        s.hasV2 = version >= 2 && chk - p[0] >= V2_FIXED;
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
        s.hasV3 = s.hasV2 && version >= 3 && chk - p[0] >= V3_FIXED;
        if (s.hasV3) {
            s.evSize = get(d, p, 3); s.evFill = get(d, p, 3); s.evPeak = get(d, p, 3); s.evFlags = (int) get(d, p, 1);
            s.evQueued = get(d, p, 5); s.evDropped = get(d, p, 5); s.evWaited = get(d, p, 5); s.evWaitTotalMs = get(d, p, 5);
            s.evWaitMaxMs = get(d, p, 4); s.evTimedOut = get(d, p, 5); s.evAborted = get(d, p, 5); s.appliedMessages = get(d, p, 5);
        }
        s.hasV4 = s.hasV3 && version >= 4 && chk - p[0] >= V4_FIXED;
        if (s.hasV4) {
            s.streamCpuTenthPct = get(d, p, 2); s.cpuLimitPct = get(d, p, 2); s.latQueueTenthMs = get(d, p, 2);
            s.latOutTenthMs = get(d, p, 2); s.latTotalTenthMs = get(d, p, 2); s.liveMarginTenthMs = get(d, p, 2);
        }
        s.hasV5 = s.hasV4 && version >= 5 && chk - p[0] >= V5_FIXED;
        if (s.hasV5) s.handledMessages = get(d, p, 5);
        s.hasV6 = s.hasV5 && version >= 6 && chk - p[0] >= V6_FIXED;
        if (s.hasV6) { s.flags6 = get(d, p, 1); s.waitLimitMs = get(d, p, 4); }
        s.hasV7 = s.hasV6 && version >= 7 && chk - p[0] >= V7_FIXED;
        if (s.hasV7) s.finishedMessages = get(d, p, 5);
        s.hasV8 = s.hasV7 && version >= 8 && chk - p[0] >= V8_FIXED;
        if (s.hasV8) { s.gapsSlow = get(d, p, 4); s.gapsLittle = get(d, p, 4); s.gapsDry = get(d, p, 4); s.lastGapReason = (int) get(d, p, 1); }
        s.hasV9 = s.hasV8 && version >= 9 && chk - p[0] >= V9_FIXED;
        if (s.hasV9) s.voiceLimitNow = get(d, p, 3);
        return s;
    }

    /** True if the bytes look like one of our status messages (signature only), so a player can hide or route it. */
    public static boolean isStatus(byte[] d, int off, int len) {
        if (len < SIGNATURE.length) return false;
        for (int i = 0; i < SIGNATURE.length; i++) if (d[off + i] != SIGNATURE[i]) return false;
        return true;
    }

    /** The text as 7-bit ASCII bytes (anything else becomes '?'; line breaks become spaces), at most {@link #MAX_ERR_TEXT} bytes. */
    static byte[] asciiText(String t) {
        if (t == null) return new byte[0];
        int n = Math.min(t.length(), MAX_ERR_TEXT);
        byte[] r = new byte[n];
        for (int i = 0; i < n; i++) {
            char c = t.charAt(i);
            r[i] = (byte) (c >= 32 && c < 127 ? c : (c == '\n' || c == '\r' || c == '\t') ? ' ' : '?');
        }
        return r;
    }

    private static int put(byte[] b, int p, long v, int n) {
        long max = (1L << (7 * n)) - 1;
        if (v < 0) v = 0;
        if (v > max) v = max;
        for (int i = n - 1; i >= 0; i--) b[p++] = (byte) ((v >> (7 * i)) & 0x7F);
        return p;
    }

    private static long get(byte[] d, int[] p, int n) {
        long v = 0;
        for (int i = 0; i < n; i++) v = (v << 7) | (d[p[0]++] & 0x7F);
        return v;
    }
}
